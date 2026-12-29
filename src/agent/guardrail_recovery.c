#include "guardrail_recovery.h"
#include "agent/tool_registry.h"
#include "agent/tool_model.h"
#include "config/models.h"
#include "models/llm.h"
#include "persistence/orm/runtime_store.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/hash.h>
#include <nb/thread.h>
#include <nb/time.h>
#include <nb/vec.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

struct recovery_entry {
	struct tool_target target;
	struct tool_failure failure;
	char tool[TOOL_NAME_MAX];
	char arguments[65];
	char fixed[65];
	char refused_call[65];
	bool retrying;
	unsigned corrections;
};

struct media_endpoint {
	char key[65];
	bool busy;
	bool available;
};

struct media_requirement {
	char key[65];
};

struct guardrail_recovery {
	nb_mutex *mutex;
	nb_cond *changed;
	nb_vec entries;
	nb_vec endpoints;
	nb_vec requirements;
	bool sealed;
	bool exhausted;
	char objective[65];
};

struct guardrail_recovery *guardrail_recovery_create(void)
{
	struct guardrail_recovery *state = calloc(1, sizeof(*state));
	if (!state)
		return NULL;

	state->mutex = nb_mutex_new(0);
	if (!state->mutex) {
		free(state);
		return NULL;
	}

	state->changed = nb_cond_new();
	if (!state->changed) {
		nb_mutex_free(state->mutex);
		free(state);
		return NULL;
	}

	nb_vec_init(&state->entries, sizeof(struct recovery_entry));
	nb_vec_init(&state->endpoints, sizeof(struct media_endpoint));
	nb_vec_init(&state->requirements, sizeof(struct media_requirement));
	return state;
}

void guardrail_recovery_free(struct guardrail_recovery *state)
{
	if (!state)
		return;

	nb_vec_destroy(&state->entries);
	nb_vec_destroy(&state->endpoints);
	nb_vec_destroy(&state->requirements);
	nb_cond_free(state->changed);
	nb_mutex_free(state->mutex);
	free(state);
}

void guardrail_recovery_reset(struct guardrail_recovery *state)
{
	if (!state)
		return;

	nb_mutex_lock(state->mutex);
	nb_vec_clear(&state->entries);
	nb_vec_clear(&state->endpoints);
	nb_vec_clear(&state->requirements);
	state->sealed = false;
	state->exhausted = false;
	state->objective[0] = 0;
	nb_mutex_unlock(state->mutex);
}

int guardrail_fingerprint(const char *domain, const char *value, char out[65])
{
	nb_sha256_ctx hash;
	unsigned char digest[32];
	nb_buf hex NB_CLEANUP(nb_buf_destroy) = {0};
	nb_str text = nb_str_trim(nb_str_from_cstr(value));
	nb_sha256_init(&hash);
	nb_sha256_update(&hash, domain, strlen(domain) + 1);
	nb_sha256_update(&hash, text.ptr, text.len);
	nb_sha256_final(&hash, digest);
	int rc = nb_hex_encode(digest, sizeof(digest), false, &hex, NULL);
	return rc ? rc : nb_str_copy_to(nb_buf_str(&hex), out, 65);
}

int guardrail_recovery_objective(struct guardrail_recovery *state, const char *objective)
{
	if (!state || !objective || !*objective)
		return NB_OK;

	nb_mutex_lock(state->mutex);
	int rc = guardrail_fingerprint("objective", objective, state->objective);
	nb_mutex_unlock(state->mutex);
	return rc;
}

const char *guardrail_failure_code(enum tool_failure_kind kind)
{
	switch (kind) {
	case TOOL_FAILURE_PRIVACY: return "media_privacy";
	case TOOL_FAILURE_COPYRIGHT: return "media_copyright";
	case TOOL_FAILURE_POLICY: return "media_policy";
	case TOOL_FAILURE_ENDPOINT_CLOSED: return "endpoint_closed";
	case TOOL_FAILURE_PREPARATION: return "preparation_failed";
	case TOOL_FAILURE_PENDING: return "submission_pending";
	case TOOL_FAILURE_CONCURRENCY_LIMIT: return "concurrency_limit";
	case TOOL_FAILURE_RATE_LIMIT: return "rate_limit";
	case TOOL_FAILURE_LIMIT_EXHAUSTED: return "limit_retries_exhausted";
	case TOOL_FAILURE_EXHAUSTED:
	case TOOL_FAILURE_TRANSIENT: return "transient";
	case TOOL_FAILURE_CORRECTABLE: return "correctable";
	case TOOL_FAILURE_NEEDS_USER: return "needs_user";
	default: return "fatal";
	}
}

const char *guardrail_failure_message(enum tool_failure_kind kind)
{
	switch (kind) {
	case TOOL_FAILURE_PRIVACY:
		return "Provider privacy review rejected the input (possible real person). "
		       "Stop this output. The user must replace the rejected reference. "
		       "Continue independent work.";
	case TOOL_FAILURE_COPYRIGHT:
		return "Provider review flagged possible copyright restrictions. "
		       "Stop this output until the user changes the creative content. "
		       "Continue independent work.";
	case TOOL_FAILURE_POLICY:
		return "Provider content review rejected this request. Stop this output. "
		       "A new submission requires explicit user confirmation. "
		       "Continue independent work.";
	case TOOL_FAILURE_ENDPOINT_CLOSED:
		return "This model endpoint is unavailable. No job was accepted. "
		       "If allowed, switch to a different compatible configured model_key. "
		       "Skip unavailable aliases. If none remain, report the blocker. "
		       "Preserve the prompt and inputs. For Canvas, "
		       "the owner should configure the failed card with canvas_apply and "
		       "start a fresh canvas_run for failed outputs only. Do not poll.";
	case TOOL_FAILURE_PREPARATION:
		return "Preparation failed before generation. No generation was submitted. "
		       "Check the references and retry preparation.";
	case TOOL_FAILURE_PENDING:
		return "Submission outcome is uncertain. Check the existing job. Do not resubmit.";
	case TOOL_FAILURE_NEEDS_USER:
		return "User action required. Check access, credentials and available quota.";
	case TOOL_FAILURE_CORRECTABLE:
		return "Correct the invalid input before retrying.";
	case TOOL_FAILURE_CONCURRENCY_LIMIT:
		return "Concurrency limit (HTTP 429). This request was not accepted. "
		       "Keep successful outputs. Reduce concurrency for this model based on "
		       "its batch results. Retry only refused requests with the same inputs "
		       "in smaller batches or one at a time. Other models may differ.";
	case TOOL_FAILURE_RATE_LIMIT:
		return "Rate limit (HTTP 429). This request was not accepted. Keep successful "
		       "outputs. Wait before retrying only refused requests for this model "
		       "at a slower pace.";
	case TOOL_FAILURE_LIMIT_EXHAUSTED:
		return "Repeated provider limit (HTTP 429). Stop retrying this request this "
		       "turn. Keep successful outputs and report any unfinished work.";
	case TOOL_FAILURE_EXHAUSTED:
	case TOOL_FAILURE_TRANSIENT:
		return "Temporary failure. Retry budget exhausted.";
	default:
		return "Operation stopped. No automatic retry.";
	}
}

static const char *field(const cJSON *object, const char *key)
{
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
	return value ? value : "";
}

const char *guardrail_media_phase(enum media_phase phase)
{
	static const char *const names[] = {"", "prepare", "submit", "query", "download"};
	return (unsigned)phase < NB_ARRAY_SIZE(names) ? names[phase] : "";
}

const char *guardrail_media_guidance(const struct tool_failure *failure)
{
	if (failure->kind == TOOL_FAILURE_FATAL && !strcmp(failure->field, "prompt"))
		return "The provider rejected the prompt. Do not rewrite it or retry this "
		       "output. Continue independent work.";

	if (failure->phase == MEDIA_PHASE_DOWNLOAD && failure->kind == TOOL_FAILURE_PENDING)
		return "The provider returned an output but it could not be verified or saved. "
		       "Check the existing result. Do not resubmit.";

	return guardrail_failure_message(failure->kind);
}

static int annotate(struct tool_result *result, unsigned retries, bool blocked)
{
	const struct tool_failure *failure = &result->failure;
	enum tool_failure_kind kind = failure->kind;
	cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) = result->meta ?
		cJSON_Duplicate(result->meta, true) : cJSON_CreateObject();
	cJSON *info = meta ? cJSON_AddObjectToObject(meta, "recovery") : NULL;
	const char *policy = kind == TOOL_FAILURE_CORRECTABLE ? "after_correction" :
		kind == TOOL_FAILURE_CONCURRENCY_LIMIT ? "reduce_concurrency" :
		kind == TOOL_FAILURE_RATE_LIMIT ? "after_backoff" :
		kind == TOOL_FAILURE_ENDPOINT_CLOSED ? "change_model" :
		kind == TOOL_FAILURE_PENDING ? "query_only" :
		kind == TOOL_FAILURE_PREPARATION ? "prepare_again" :
		kind == TOOL_FAILURE_NEEDS_USER ? "needs_user" :
		kind == TOOL_FAILURE_NONE ? "completed" : "never";
	const char *phase = guardrail_media_phase(failure->phase);
	if (!info || !cJSON_AddStringToObject(info, "retry", policy) ||
	    (*phase && !cJSON_AddStringToObject(info, "phase", phase)) ||
	    (*failure->field && !cJSON_AddStringToObject(info, "field", failure->field)) ||
	    !cJSON_AddBoolToObject(info, "blocked", blocked) ||
	    !cJSON_AddNumberToObject(info, "retries", retries) ||
	    (kind && !cJSON_AddStringToObject(info, "reason", guardrail_failure_code(kind))) ||
	    (*failure->stage && !cJSON_AddStringToObject(info, "stage", failure->stage)) ||
	    (failure->input_index && !cJSON_AddNumberToObject(info, "input_index",
							     failure->input_index)) ||
	    (*failure->provider_code && !cJSON_AddStringToObject(info, "provider_code",
								failure->provider_code)))
		return NB_ERR_NOMEM;

	return tool_result_set_meta_take(result, &meta);
}

int guardrail_schema_rejection(struct tool_result *result)
{
	/* Schema validation always precedes the retry gate. Do not reserve or
	 * consume an attempt for a call that cannot reach that gate. */
	result->failure.kind = TOOL_FAILURE_CORRECTABLE;
	result->failure.phase = MEDIA_PHASE_PREPARE;
	int rc = annotate(result, 0, false);
	return rc ? rc : NB_ERR_INVAL;
}

static bool same_branch(const struct tool_target *a, const struct tool_target *b)
{
	if (a->requirement && b->requirement)
		return a->requirement == b->requirement;

	return !*a->workflow || strcmp(a->workflow, b->workflow) || !strcmp(a->node, b->node);
}

static bool generates(const char *name, const cJSON *input)
{
	return tool_media_operation_for_name(name) == TOOL_MEDIA_GENERATION &&
		(strcmp(name, "vid_gen") || (strcmp(field(input, "action"), "resume") &&
					   strcmp(field(input, "action"), "list")));
}

/* Allocate the identity here, before any sibling can receive a rejection.
 * A later model response cannot mint a new identity by changing a prompt,
 * alias, call ID or agent. Only digests live in the shared turn state. */
static size_t requirement_find(struct guardrail_recovery *state,
			       const struct media_requirement *item)
{
	for (size_t i = 0; i < state->requirements.len; i++) {
		const struct media_requirement *other = nb_vec_at(&state->requirements, i);
		if (!strcmp(item->key, other->key))
			return i + 1;
	}

	return 0;
}

static int reserve_outputs(struct guardrail_recovery *state,
			   const struct media_requirement *items, size_t count)
{
	int rc = NB_OK;
	nb_mutex_lock(state->mutex);
	if (state->sealed)
		rc = MORPH_ERR_RETRY_BLOCKED;

	/* A changed prompt cannot count as a parameter correction. Existing
	 * siblings already have identities and can proceed while it is fixed. */
	for (size_t i = 0; !rc && i < state->entries.len; i++) {
		struct recovery_entry *entry = nb_vec_at(&state->entries, i);
		if (entry->failure.kind == TOOL_FAILURE_CORRECTABLE &&
		    entry->failure.phase == MEDIA_PHASE_SUBMIT && !entry->corrections &&
		    tool_media_operation_for_name(entry->tool) == TOOL_MEDIA_GENERATION)
			rc = MORPH_ERR_RETRY_BLOCKED;
	}

	if (!rc && !nb_vec_reserve(&state->requirements, state->requirements.len + count))
		rc = NB_ERR_NOMEM;

	for (size_t i = 0; !rc && i < count; i++) {
		if (!requirement_find(state, &items[i]) &&
		    !nb_vec_push_copy(&state->requirements, &items[i]))
			rc = NB_ERR_NOMEM;
	}

	nb_mutex_unlock(state->mutex);
	return rc;
}

int guardrail_reserve_media(struct guardrail_recovery *state, const char *name,
			    const char *prompt)
{
	if (!state || !prompt || !nb_str_trim(nb_str_from_cstr(prompt)).len ||
	    tool_media_operation_for_name(name) != TOOL_MEDIA_GENERATION)
		return NB_ERR_INVAL;

	struct media_requirement item = {0};
	int rc = guardrail_fingerprint(name, prompt, item.key);
	return rc ? rc : reserve_outputs(state, &item, 1);
}

int guardrail_plan_media(const cJSON *outputs, struct tool_result *result)
{
	struct media_requirement items[32] = {0};
	int count = cJSON_GetArraySize(outputs);
	if (!cJSON_IsArray(outputs) || count < 1 || count > (int)NB_ARRAY_SIZE(items)) {
		int rc = tool_result_error_copy(result, "invalid_arguments",
			"plan: outputs must contain 1 to 32 independent generation requests.");
		return rc ? rc : NB_ERR_INVAL;
	}

	for (int i = 0; i < count; i++) {
		const cJSON *item = cJSON_GetArrayItem(outputs, i);
		const char *name = field(item, "tool");
		const char *prompt = field(item, "prompt");
		if (tool_media_operation_for_name(name) != TOOL_MEDIA_GENERATION) {
			int rc = tool_result_error_format(result, "invalid_arguments",
				"plan: outputs[%d].tool must be img_gen, vid_gen or audio_gen.", i);
			return rc ? rc : NB_ERR_INVAL;
		}

		if (!nb_str_trim(nb_str_from_cstr(prompt)).len) {
			int rc = tool_result_error_format(result, "invalid_arguments",
				"plan: outputs[%d].prompt must contain non-whitespace text. "
				"Use the exact prompt for this output.", i);
			return rc ? rc : NB_ERR_INVAL;
		}

		int rc = guardrail_fingerprint(name, prompt, items[i].key);
		if (rc)
			return rc;
	}

	if (!result->runtime || !result->runtime->recovery || result->runtime->task)
		return NB_ERR_NOT_PERMITTED;

	int rc = reserve_outputs(result->runtime->recovery, items, (size_t)count);
	if (rc == MORPH_ERR_RETRY_BLOCKED) {
		int err = tool_result_error_copy(result, "retry_blocked",
			"plan: new outputs cannot be registered during recovery. Continue "
			"previously planned independent work and respect review decisions.");
		return err ? err : rc;
	}

	return rc ? rc : tool_result_success_text_copy(result,
		"Outputs registered for this turn. Use each exact tool and prompt. "
		"No generation was submitted.");
}

/* Called with the recovery mutex held. Never retain a slot across a wait. */
static struct media_endpoint *endpoint_find(struct guardrail_recovery *state,
					   const char *key)
{
	for (size_t i = 0; i < state->endpoints.len; i++) {
		struct media_endpoint *entry = nb_vec_at(&state->endpoints, i);
		if (!strcmp(key, entry->key))
			return entry;
	}

	return NULL;
}

/* The first real call probes availability. No extra provider requests,
 * application locks or concurrency permits are needed while siblings wait. */
int guardrail_probe_begin(const char *name, const char *args,
			  const struct tool_runtime_context *runtime, struct tool_target *target)
{
	if (!runtime || !runtime->recovery ||
	    tool_media_operation_for_name(name) != TOOL_MEDIA_GENERATION)
		return NB_OK;

	cJSON *input NB_CLEANUP(cJSON_DeleteOwner) = args ? cJSON_Parse(args) : NULL;
	if (!generates(name, input))
		return NB_OK;

	int rc = tool_model_endpoint(runtime, name, input, target);
	if (rc)
		return rc;

	struct guardrail_recovery *state = runtime->recovery;
	int64_t end = nb_time_monotonic_ms() + 300000;
	if (runtime->deadline_ms > 0 && runtime->deadline_ms < end)
		end = runtime->deadline_ms;

	if (runtime->worker_deadline_ms > 0 && runtime->worker_deadline_ms < end)
		end = runtime->worker_deadline_ms;

	nb_mutex_lock(state->mutex);
	for (;;) {
		if (runtime->http.cancel_token && nb_cancel_requested(runtime->http.cancel_token)) {
			rc = NB_ERR_CANCELLED;
			break;
		}

		int64_t left = end - nb_time_monotonic_ms();
		if (left <= 0) {
			rc = NB_ERR_TIMEOUT;
			break;
		}

		struct media_endpoint *entry = endpoint_find(state, target->endpoint);
		if (!entry) {
			struct media_endpoint fresh = {0};
			memcpy(fresh.key, target->endpoint, sizeof(fresh.key));
			if (!nb_vec_push_copy(&state->endpoints, &fresh)) {
				rc = NB_ERR_NOMEM;
				break;
			}

			entry = nb_vec_at(&state->endpoints, state->endpoints.len - 1);
		}

		if (entry->available)
			break;

		if (!entry->busy) {
			entry->busy = true;
			target->probe = state;
			break;
		}

		int wait = nb_cond_timedwait(state->changed, state->mutex,
					     (left < 50 ? left : 50) * 1000000);
		if (wait && wait != NB_ERR_TIMEOUT) {
			rc = wait;
			break;
		}
	}

	nb_mutex_unlock(state->mutex);
	return rc;
}

static void endpoint_available(const struct tool_target *target)
{
	if (!target || !target->probe)
		return;

	struct guardrail_recovery *state = target->probe;
	nb_mutex_lock(state->mutex);
	struct media_endpoint *entry = endpoint_find(state, target->endpoint);
	if (entry)
		entry->available = true;

	nb_cond_broadcast(state->changed);
	nb_mutex_unlock(state->mutex);
}

void guardrail_probe_end(struct tool_target *target)
{
	struct guardrail_recovery *state = target->probe;
	if (!state)
		return;

	nb_mutex_lock(state->mutex);
	struct media_endpoint *entry = endpoint_find(state, target->endpoint);
	if (entry)
		entry->busy = false;

	nb_cond_broadcast(state->changed);
	nb_mutex_unlock(state->mutex);
	target->probe = NULL;
}

/* A bound output keeps its contract across attempts. Unbound siblings can
 * share the tool and user objective while requesting different outputs. */
static bool same_submission(const struct recovery_entry *entry,
			    const struct tool_target *target, const char *key)
{
	if (*target->workflow || *entry->target.workflow)
		return !strcmp(entry->target.workflow, target->workflow) &&
		       !strcmp(entry->target.node, target->node);

	return !strcmp(entry->arguments, key);
}

bool guardrail_submission_refused(struct guardrail_recovery *state, const char *workflow,
				 const char *node, const char *call_id)
{
	char digest[65];
	if (!state || !workflow || !*workflow || !node || !*node || !call_id || !*call_id ||
	    guardrail_fingerprint("refused_call", call_id, digest))
		return false;

	bool refused = false;
	nb_mutex_lock(state->mutex);
	for (size_t i = 0; i < state->entries.len; i++) {
		const struct recovery_entry *entry = nb_vec_at(&state->entries, i);
		if (tool_failure_is_limit(entry->failure.kind) &&
		    !strcmp(entry->refused_call, digest) &&
		    !strcmp(entry->target.workflow, workflow) &&
		    !strcmp(entry->target.node, node)) {
			refused = true;
			break;
		}
	}

	nb_mutex_unlock(state->mutex);
	return refused;
}

static int compare_fields(const void *left, const void *right)
{
	cJSON *const *a = left;
	cJSON *const *b = right;
	return strcmp((*a)->string, (*b)->string);
}

/* JSON property order is immaterial. Project out only the field named by
 * the adapter when checking a correction, retaining the rest of the input. */
static int argument_key(const char *name, const char *args, const cJSON *input,
			const char *omit, char key[65])
{
	cJSON *ordered NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (cJSON_IsObject(input) && tool_media_operation_for_name(name) == TOOL_MEDIA_GENERATION) {
		nb_vec fields NB_CLEANUP(nb_vec_cleanup) = {0};
		nb_vec_init(&fields, sizeof(cJSON *));
		for (cJSON *item = input->child; item; item = item->next) {
			if (omit && !strcmp(item->string, omit))
				continue;

			if (!nb_vec_push_copy(&fields, &item))
				return NB_ERR_NOMEM;
		}

		if (fields.len > 1)
			qsort(fields.data, fields.len, fields.elem_size, compare_fields);

		ordered = cJSON_CreateObject();
		if (!ordered)
			return NB_ERR_NOMEM;

		for (size_t i = 0; i < fields.len; i++) {
			cJSON *const *item = nb_vec_at(&fields, i);
			if (!cJSON_AddItemReferenceToObject(ordered, (*item)->string, *item))
				return NB_ERR_NOMEM;
		}

		input = ordered;
	}

	char *printed NB_CLEANUP(nb_charp_cleanup) = input ? cJSON_PrintUnformatted(input) : NULL;
	if (input && !printed)
		return NB_ERR_NOMEM;

	return guardrail_fingerprint(name, printed ? printed : args ? args : "", key);
}

static bool local_rejection(const struct tool_failure *failure)
{
	return failure->kind == TOOL_FAILURE_CORRECTABLE &&
	       failure->phase == MEDIA_PHASE_PREPARE;
}

static bool starts_related_work(const char *name, const cJSON *input,
				const struct tool_target *previous)
{
	if (!strcmp(name, "canvas_apply") || !strcmp(name, "canvas_create") ||
	    !strcmp(name, "followup_task"))
		return true;

	bool spawn = !strcmp(name, "spawn_agent");
	if (!spawn && strcmp(name, "canvas_run"))
		return false;

	/* The binding adapter validates membership and ownership before a
	 * sibling can execute. Never restrict status collection or cancellation. */
	const char *run = field(input, spawn ? "canvas_run_id" : "request_id");
	const cJSON *ids = cJSON_GetObjectItemCaseSensitive(input, "node_ids");
	const char *node = spawn ? field(input, "canvas_node_id") :
		cJSON_GetArraySize(ids) == 1 ? cJSON_GetStringValue(ids->child) : NULL;
	return !*run || strcmp(run, previous->workflow) || !node || !*node ||
		!strcmp(node, previous->node);
}

static bool model_refused(const struct recovery_entry *entry, const struct tool_target *target)
{
	if (entry->failure.kind == TOOL_FAILURE_ENDPOINT_CLOSED)
		return *target->endpoint && !strcmp(entry->target.endpoint, target->endpoint);

	return entry->failure.kind == TOOL_FAILURE_NEEDS_USER &&
	       entry->failure.phase == MEDIA_PHASE_SUBMIT && *target->account &&
	       !strcmp(entry->target.account, target->account);
}

/* Offer only configured keys. The owning Chat checks the user's selection
 * and the output contract before making any change. */
static int next_model(const struct tool_runtime_context *runtime, const char *name, nb_buf *hint)
{
	if (!runtime || !runtime->config || !runtime->recovery)
		return NB_OK;

	const char *type = !strcmp(name, "img_gen") ? "image" :
			   !strcmp(name, "vid_gen") ? "video" : "audio";
	struct guardrail_recovery *state = runtime->recovery;
	cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = config_model_keys_copy(runtime->config, type, &keys);
	if (rc)
		return rc;

	for (int i = -1; i < cJSON_GetArraySize(keys); i++) {
		const char *key = i < 0 ? "" : cJSON_GetStringValue(cJSON_GetArrayItem(keys, i));
		struct tool_target candidate = {0};
		cJSON *input NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!input || !cJSON_AddStringToObject(input, "model_key", key))
			return NB_ERR_NOMEM;

		rc = tool_model_endpoint(runtime, name, input, &candidate);
		if (rc)
			return rc;

		if (!*candidate.account)
			continue;

		bool blocked = false;
		nb_mutex_lock(state->mutex);
		for (size_t j = 0; !blocked && j < state->entries.len; j++)
			blocked = model_refused(nb_vec_at(&state->entries, j), &candidate);

		nb_mutex_unlock(state->mutex);
		if (!blocked)
			return nb_buf_printf(hint, " If allowed and compatible, try "
					     "model_key=\"%s\".", key) ? NB_OK : NB_ERR_NOMEM;
	}

	return nb_buf_append_cstr(hint, " No configured alternative remains. Stop "
				   "generation for this output.") ? NB_OK : NB_ERR_NOMEM;
}

static int recovery_check(struct guardrail_recovery *state, const char *name,
			  const char *args, struct tool_target *target,
			  const cJSON *input, bool media, struct tool_failure *failure)
{
	char key[65];
	int rc = argument_key(name, args, input, NULL, key);
	if (rc)
		return rc;

	struct recovery_entry *retry = NULL;
	struct recovery_entry *correction = NULL;
	nb_mutex_lock(state->mutex);
	if (state->exhausted)
		rc = NB_ERR_NOMEM;

	for (size_t i = 0; !rc && i < state->entries.len; i++) {
		struct recovery_entry *entry = nb_vec_at(&state->entries, i);
		enum tool_failure_kind kind = entry->failure.kind;
		if (!kind)
			continue;

		bool same = !strcmp(entry->tool, name);
		/* Account and endpoint refusals hold across the entire turn,
		 * including aliases, independent outputs and child workers. */
		if (kind == TOOL_FAILURE_ENDPOINT_CLOSED ||
		    (kind == TOOL_FAILURE_NEEDS_USER &&
		     entry->failure.phase == MEDIA_PHASE_SUBMIT)) {
			if (media && model_refused(entry, target)) {
				*failure = entry->failure;
				break;
			}

			continue;
		}

		if (!same_branch(&entry->target, target))
			continue;

		bool previous_media = tool_media_operation_for_name(entry->tool)
				      == TOOL_MEDIA_GENERATION;
		if (previous_media && tool_failure_stops_generation(kind) &&
		    (media || starts_related_work(name, input, &entry->target))) {
			*failure = entry->failure;
			break;
		}

		if (same && media && same_submission(entry, target, key)) {
			if (kind == TOOL_FAILURE_LIMIT_EXHAUSTED) {
				*failure = entry->failure;
				break;
			}

			if (tool_failure_is_limit(kind))
				retry = entry;
		}

		if (same && !previous_media && !strcmp(entry->arguments, key)) {
			*failure = entry->failure;
			break;
		}

		if (!same || (!media && previous_media) || kind != TOOL_FAILURE_CORRECTABLE)
			continue;

		if (entry->corrections || !strcmp(entry->arguments, key)) {
			*failure = entry->failure;
			if (entry->corrections)
				failure->kind = TOOL_FAILURE_FATAL;

			break;
		}

		if (media && entry->failure.phase == MEDIA_PHASE_SUBMIT) {
			char fixed[65];
			rc = *entry->failure.field ?
				argument_key(name, args, input, entry->failure.field, fixed) :
				guardrail_fingerprint(name, field(input, "prompt"), fixed);
			if (rc || strcmp(entry->fixed, fixed)) {
				*failure = entry->failure;
				break;
			}

			correction = entry;
		}
	}

	if (!rc && !failure->kind && (retry || correction)) {
		struct recovery_entry *attempt = retry ? retry : correction;
		if (attempt->retrying) {
			rc = NB_ERR_BUSY;
		} else {
			attempt->retrying = true;
			if (retry)
				target->limit_retries = retry->target.limit_retries + 1;
		}
	}

	nb_mutex_unlock(state->mutex);
	return rc;
}

static void recovery_record(struct guardrail_recovery *state, const char *name,
			    const char *args, const struct tool_target *target,
			    const struct tool_failure *failure, const cJSON *input,
			    const char *call_id)
{
	struct recovery_entry record = {.target = *target, .failure = *failure};
	record.target.probe = NULL;
	int rc = argument_key(name, args, input, NULL, record.arguments);
	if (!rc && failure->kind == TOOL_FAILURE_CORRECTABLE &&
	    failure->phase == MEDIA_PHASE_SUBMIT &&
	    tool_media_operation_for_name(name) == TOOL_MEDIA_GENERATION)
		rc = *failure->field ?
			argument_key(name, args, input, failure->field, record.fixed) :
			guardrail_fingerprint(name, field(input, "prompt"), record.fixed);

	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(name), record.tool, sizeof(record.tool));

	if (!rc && *target->workflow && call_id && tool_failure_is_limit(failure->kind))
		rc = guardrail_fingerprint("refused_call", call_id, record.refused_call);

	nb_mutex_lock(state->mutex);
	if (tool_failure_is_review(failure->kind) || failure->kind == TOOL_FAILURE_PENDING ||
	    (failure->kind == TOOL_FAILURE_FATAL && !strcmp(failure->field, "prompt")))
		state->sealed = true;

	for (size_t i = 0; !rc && i < state->entries.len; i++) {
		struct recovery_entry *entry = nb_vec_at(&state->entries, i);
		if (strcmp(name, entry->tool) || !same_branch(&entry->target, target))
			continue;

		if (tool_failure_is_limit(entry->failure.kind) &&
		    (target->limit_retries || tool_failure_is_limit(failure->kind)) &&
		    same_submission(entry, target, record.arguments)) {
			/* Only the reserved attempt can replace an outstanding refusal. */
			if (target->limit_retries)
				*entry = record;

			nb_mutex_unlock(state->mutex);
			return;
		}

		if (entry->failure.kind == TOOL_FAILURE_CORRECTABLE) {
			if (failure->kind == TOOL_FAILURE_CORRECTABLE &&
			    !strcmp(entry->arguments, record.arguments)) {
				nb_mutex_unlock(state->mutex);
				return;
			}

			/* Nothing was submitted for a local rejection. Keep its exact
			 * replay guard separate from every other call, including a
			 * provider rejection awaiting a corrected submission. */
			if (local_rejection(&entry->failure) || local_rejection(failure)) {
				entry->retrying = false;
				continue;
			}

			if (!failure->kind && entry->failure.phase == MEDIA_PHASE_SUBMIT &&
			    entry->target.requirement) {
				entry->corrections++;
				entry->retrying = false;
				nb_mutex_unlock(state->mutex);
				return;
			}

			record.corrections = entry->corrections + 1;
			*entry = record;
			nb_mutex_unlock(state->mutex);
			return;
		}
	}

	if (rc || (failure->kind && !nb_vec_push_copy(&state->entries, &record)))
		state->exhausted = true;

	nb_mutex_unlock(state->mutex);
}

struct confirmation_answers {
	char **items;
	int count;
};

static void confirmation_cleanup(struct confirmation_answers *answers)
{
	if (answers->items) {
		for (int i = 0; i < answers->count; i++)
			free(answers->items[i]);

		free(answers->items);
	}
}

static int confirm_review(const struct tool_runtime_context *runtime)
{
	if (!runtime->ask_user_fn)
		return NB_ERR_NOT_PERMITTED;

	const char *const choices[] = {"Cancel", "Submit once"};
	struct ask_user_options options = {.cancel_token = runtime->http.cancel_token};
	struct confirmation_answers answers NB_CLEANUP(confirmation_cleanup) = {0};
	int rc = runtime->ask_user_fn(
		"The provider previously rejected this content. Submit it once more? "
		"This may incur charges.", choices, 2, "single", 1, 1, &options,
		&answers.items, &answers.count, runtime->ask_user_user_data);
	if (rc)
		return rc;

	return answers.items && answers.count == 1 && answers.items[0] &&
	       !strcmp(answers.items[0], choices[1]) ? NB_OK : NB_ERR_NOT_PERMITTED;
}

static int64_t root_session(const struct tool_runtime_context *runtime)
{
	return runtime->root_session_id > 0 ? runtime->root_session_id :
		runtime->memory_session_id;
}

static int check_key(const struct tool_runtime_context *runtime, const char *key,
		     struct tool_failure *failure, bool save)
{
	int64_t session = root_session(runtime);
	if (save)
		return runtime_rejection_save(runtime->db, session, key, (int)failure->kind,
					      "", "");

	int kind = 0;
	int rc = runtime_rejection_get(runtime->db, session, key, &kind);
	if (!rc && kind)
		failure->kind = (enum tool_failure_kind)kind;

	return rc;
}

static int file_key(const struct tool_runtime_context *runtime, const char *path, char key[65])
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return nb_status_from_errno(errno, NULL);

	struct stat info;
	int rc = fstat(fd, &info) ? nb_status_from_errno(errno, NULL) : NB_OK;
	if (!rc && !S_ISREG(info.st_mode))
		rc = NB_ERR_INVAL;

	nb_sha256_ctx hash;
	nb_sha256_init(&hash);
	unsigned char bytes[BUFSIZ];
	while (!rc) {
		if (nb_cancel_requested(runtime->http.cancel_token)) {
			rc = NB_ERR_CANCELLED;
			break;
		}

		ssize_t count = read(fd, bytes, sizeof(bytes));
		if (count < 0 && errno == EINTR)
			continue;

		if (count < 0)
			rc = nb_status_from_errno(errno, NULL);

		if (count <= 0)
			break;

		nb_sha256_update(&hash, bytes, (size_t)count);
	}

	close(fd);
	unsigned char digest[32];
	nb_sha256_final(&hash, digest);
	return rc ? rc : nb_hex_encode_to(digest, sizeof(digest), false, key, 65, NULL);
}

int guardrail_check_reference(struct tool_result *result, const char *authorized_path)
{
	const struct tool_runtime_context *runtime = result->runtime;
	if (!runtime || !runtime->recovery || !runtime->db || root_session(runtime) <= 0)
		return NB_OK;

	char key[65];
	bool uri = !strncmp(authorized_path, "https://", 8) ||
		!strncmp(authorized_path, "http://", 7) || !strncmp(authorized_path, "tos://", 6) ||
		!strncmp(authorized_path, "speaker://", 10) ||
		!strncmp(authorized_path, "file://file-v-", 14);
	int rc = uri ? guardrail_fingerprint("reference", authorized_path, key)
		     : file_key(runtime, authorized_path, key);
	if (rc)
		return rc;

	if (!result->reference_keys)
		result->reference_keys = cJSON_CreateArray();

	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateString(key);
	if (!result->reference_keys || !value ||
	    !cJSON_AddItemToArray(result->reference_keys, value))
		return NB_ERR_NOMEM;

	value = NULL;
	rc = check_key(runtime, key, &result->failure, false);
	if (rc || !result->failure.kind)
		return rc;

	result->failure.input_index = cJSON_GetArraySize(result->reference_keys);
	return MORPH_ERR_RETRY_BLOCKED;
}

/* Only digests are saved, so a resumed task can apply a later review to
 * the original inputs without retaining prompts, paths or credentials. */
static int identity_key(cJSON *keys, const char *name, const char *value)
{
	char digest[65];
	int rc = guardrail_fingerprint(name, value, digest);
	if (rc)
		return rc;

	return cJSON_AddStringToObject(keys, name, digest) ? NB_OK : NB_ERR_NOMEM;
}

static int media_identity(const cJSON *input, const struct tool_target *target,
			  const struct tool_result *result, cJSON *keys)
{
	const char *prompt = field(input, "prompt");
	const char *node = target ? target->node : "";
	const char *scope = *node ? node :
		target && *target->prompt_hash ? target->prompt_hash : prompt;
	int rc = identity_key(keys, "prompt", prompt);
	if (!rc)
		rc = identity_key(keys, *node ? "pending_node" : "pending_prompt", scope);

	/* A replay can move from a batch to a single-output turn or back. */
	if (!rc && !*node)
		rc = identity_key(keys, "pending_raw", prompt);

	if (!rc)
		rc = identity_key(keys, *node ? "missing_node" : "missing_prompt",
				  *node ? node : prompt);

	if (!rc && *node)
		rc = identity_key(keys, "policy_node", node);

	if (rc)
		return rc;

	if (*node && *target->prompt_hash &&
	    !cJSON_AddStringToObject(keys, "original", target->prompt_hash))
		return NB_ERR_NOMEM;

	/* Before path authorization only check presence. The tool collects
	 * digests in wire order before the first upload or submission. */
	const char *const names[] = {"reference_images", "reference_image",
		"reference_videos", "reference_video", "reference_audios"};
	bool present = false;
	for (size_t i = 0; i < NB_ARRAY_SIZE(names); i++) {
		const cJSON *list = cJSON_GetObjectItemCaseSensitive(input, names[i]);
		if (cJSON_GetArraySize(list) || *field(input, names[i]))
			present = true;
	}

	if (!cJSON_AddBoolToObject(keys, "has_refs", present))
		return NB_ERR_NOMEM;

	if (result->reference_keys) {
		cJSON *refs NB_CLEANUP(cJSON_DeleteOwner) =
			cJSON_Duplicate(result->reference_keys, true);
		if (!refs || !cJSON_AddItemToObject(keys, "refs", refs))
			return NB_ERR_NOMEM;

		refs = NULL;
	}

	return NB_OK;
}

static const char *pending_key(const cJSON *keys)
{
	return *field(keys, "pending_node") ? field(keys, "pending_node") :
		field(keys, "pending_prompt");
}

static int review_keys(const struct tool_runtime_context *runtime, const cJSON *keys,
		       struct tool_failure *failure, bool save)
{
	const cJSON *refs = cJSON_GetObjectItemCaseSensitive(keys, "refs");
	int count = cJSON_GetArraySize(refs);
	bool privacy = failure->kind == TOOL_FAILURE_PRIVACY;
	bool missing = !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(keys, "has_refs"));
	if (!save || failure->kind == TOOL_FAILURE_PENDING) {
		int rc = check_key(runtime, pending_key(keys), failure, save);
		const char *raw = field(keys, "pending_raw");
		if (!rc && *raw && (save || !failure->kind))
			rc = check_key(runtime, raw, failure, save);

		if (rc || failure->kind)
			return rc;
	}

	if (!save || privacy) {
		for (int i = 0; i < count; i++) {
			if (save && failure->input_index > 0 && failure->input_index <= count &&
			    failure->input_index != i + 1)
				continue;

			const char *key = cJSON_GetStringValue(cJSON_GetArrayItem(refs, i));
			if (!key || !*key)
				continue;

			int rc = check_key(runtime, key, failure, save);
			if (rc || (!save && failure->kind))
				return rc;
		}

		if (missing || privacy) {
			const char *key = *field(keys, "missing_node") ?
				field(keys, "missing_node") : field(keys, "missing_prompt");
			int rc = check_key(runtime, key, failure, save);
			if (rc || failure->kind)
				return rc;
		}
	}

	const char *const names[] = {"prompt", "original", "policy_node"};
	for (size_t i = 0; i < NB_ARRAY_SIZE(names); i++) {
		const char *key = field(keys, names[i]);
		if (!*key || (save && i == 2 && failure->kind != TOOL_FAILURE_POLICY))
			continue;

		int rc = check_key(runtime, key, failure, save);
		if (rc || (!save && failure->kind))
			return rc;
	}

	return NB_OK;
}

static int media_restriction(const struct tool_runtime_context *runtime, const cJSON *input,
			     const struct tool_target *target, struct tool_result *result,
			     struct tool_failure *failure, bool save)
{
	if (!runtime->db || root_session(runtime) <= 0)
		return NB_OK;

	cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	int rc = keys ? media_identity(input, target, result, keys) : NB_ERR_NOMEM;
	return rc ? rc : review_keys(runtime, keys, failure, save);
}

int guardrail_video_accepted(struct tool_result *result, const cJSON *input,
			     const char *scope, const char *id)
{
	const struct tool_runtime_context *runtime = result->runtime;
	if (!runtime || !runtime->recovery)
		return NB_OK;

	char task[65];
	int rc = guardrail_fingerprint(scope, id, task);
	if (rc)
		return rc;

	cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	rc = keys ? media_identity(input, runtime->target, result, keys) : NB_ERR_NOMEM;
	if (rc)
		return rc;

	char *evidence NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(keys);
	if (!evidence)
		return NB_ERR_NOMEM;

	rc = runtime_rejection_save(runtime->db, root_session(runtime), pending_key(keys),
				    TOOL_FAILURE_PENDING, task, evidence);
	const char *raw = field(keys, "pending_raw");
	if (!rc && *raw)
		rc = runtime_rejection_save(runtime->db, root_session(runtime), raw,
					    TOOL_FAILURE_PENDING, task, evidence);

	/* Publish acceptance after saving the replay guard and before polling. */
	if (!rc)
		endpoint_available(runtime->target);

	return rc;
}

int guardrail_video_finished(struct tool_result *result, const char *scope, const char *id)
{
	const struct tool_runtime_context *runtime = result->runtime;
	if (!runtime || !runtime->recovery || !runtime->db || root_session(runtime) <= 0)
		return NB_OK;

	char task[65];
	int rc = guardrail_fingerprint(scope, id, task);
	int64_t session = root_session(runtime);
	if (!rc && tool_failure_is_review(result->failure.kind)) {
		char *data NB_CLEANUP(nb_charp_cleanup) = NULL;
		rc = runtime_rejection_evidence(runtime->db, session, task, &data);
		if (!rc && data) {
			cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(data);
			rc = keys ? review_keys(runtime, keys, &result->failure, true)
				  : NB_ERR_PARSE;
		}
	}

	return rc ? rc : runtime_rejection_remove(runtime->db, session, task);
}

int guardrail_before_tool(const char *name, const char *args, struct tool_result *result,
			  struct tool_target *target)
{
	const struct tool_runtime_context *runtime = result->runtime;
	if (!runtime || !runtime->recovery)
		return NB_OK;

	cJSON *input NB_CLEANUP(cJSON_DeleteOwner) =
		args ? cJSON_ParseWithOpts(args, NULL, true) : NULL;
	bool media = generates(name, input);
	if (media && !*target->endpoint) {
		int fingerprint = tool_model_endpoint(runtime, name, input, target);
		if (fingerprint)
			return fingerprint;
	}

	if (media && !*target->workflow) {
		struct media_requirement item = {0};
		int rc = guardrail_fingerprint(name, field(input, "prompt"), item.key);
		if (rc)
			return rc;

		nb_mutex_lock(runtime->recovery->mutex);
		target->requirement = requirement_find(runtime->recovery, &item);
		if (runtime->recovery->requirements.len <= 1)
			memcpy(target->prompt_hash, runtime->recovery->objective,
			       sizeof(target->prompt_hash));

		nb_mutex_unlock(runtime->recovery->mutex);
	}

	struct tool_failure failure = {0};
	int rc = recovery_check(runtime->recovery, name, args, target, input, media, &failure);
	if (rc == NB_ERR_BUSY) {
		int error = tool_result_error_format(result, "retry_in_progress",
			"%s: a retry is already in progress. Wait for its result.", name);
		return error ? error : rc;
	}

	bool persistent = !rc && media && !failure.kind;
	if (persistent) {
		rc = media_restriction(runtime, input, target, result, &failure, false);
		if (!rc && failure.kind == TOOL_FAILURE_POLICY) {
			rc = confirm_review(runtime);
			if (!rc)
				return NB_OK;

			if (rc == NB_ERR_NOT_PERMITTED || rc == NB_ERR_UNSUPPORTED)
				rc = NB_OK;
		}
	}

	if (rc || !failure.kind)
		return rc;

	result->failure = failure;
	if (failure.kind == TOOL_FAILURE_CORRECTABLE && *failure.field) {
		rc = tool_result_error_format(result, guardrail_failure_code(failure.kind),
			"%s: correct only %s. Keep the original prompt and all other inputs. "
			"No new operation was submitted.", name, failure.field);
	} else {
		rc = tool_result_error_format(result, guardrail_failure_code(failure.kind),
			"%s: %s No new operation was submitted.", name,
			guardrail_media_guidance(&failure));
	}

	if (!rc)
		rc = annotate(result, 0, true);

	if (!rc && persistent && tool_failure_stops_generation(failure.kind))
		recovery_record(runtime->recovery, name, args, target, &failure, input, NULL);

	return rc ? rc : MORPH_ERR_RETRY_BLOCKED;
}

int guardrail_after_tool(const char *name, const char *args, struct tool_result *result,
			 const struct tool_target *target, int rc, unsigned retries)
{
	const struct tool_runtime_context *runtime = result->runtime;
	struct tool_failure *failure = &result->failure;
	bool declared = failure->kind != TOOL_FAILURE_NONE;
	if (rc && !declared) {
		if (rc == NB_ERR_PERMISSION || rc == NB_ERR_NOT_PERMITTED ||
		    rc == MORPH_ERR_NOT_CONFIGURED)
			failure->kind = TOOL_FAILURE_NEEDS_USER;
		else if (rc == NB_ERR_INVAL || rc == NB_ERR_RANGE)
			failure->kind = TOOL_FAILURE_CORRECTABLE;
		else if (rc == NB_ERR_UNSUPPORTED)
			failure->kind = TOOL_FAILURE_FATAL;
	}

	if (failure->kind == TOOL_FAILURE_TRANSIENT)
		failure->kind = TOOL_FAILURE_EXHAUSTED;

	if (failure->kind == TOOL_FAILURE_CORRECTABLE &&
	    failure->phase == MEDIA_PHASE_SUBMIT && !strcmp(failure->field, "prompt"))
		failure->kind = TOOL_FAILURE_FATAL;

	if (tool_failure_is_limit(failure->kind) && target->limit_retries >= 2)
		failure->kind = TOOL_FAILURE_LIMIT_EXHAUSTED;

	cJSON *input NB_CLEANUP(cJSON_DeleteOwner) =
		args ? cJSON_ParseWithOpts(args, NULL, true) : NULL;
	bool media = generates(name, input);
	if (runtime && runtime->recovery) {
		if (!rc)
			endpoint_available(target);

		bool generation_tool = tool_media_operation_for_name(name) == TOOL_MEDIA_GENERATION;
		if (media || local_rejection(failure) || (!generation_tool && (declared || !rc ||
		    failure->kind == TOOL_FAILURE_NEEDS_USER)) ||
		    (generation_tool && tool_failure_is_review(failure->kind)))
			recovery_record(runtime->recovery, name, args, target, failure, input,
					runtime->tool_call_id);

		int saved = NB_OK;
		if (media && rc != MORPH_ERR_RETRY_BLOCKED &&
		    (tool_failure_is_review(failure->kind) ||
		     (failure->kind == TOOL_FAILURE_PENDING && !*failure->task)))
			saved = media_restriction(runtime, input, target, result, failure, true);

		if (saved)
			nb_log_write(runtime->http.logger, NB_LOG_WARN,
				     "Could not persist recovery state (%d)", saved);
	}

	if (tool_failure_is_review(failure->kind) ||
	    (declared && media && !*failure->task)) {
		const char *code = guardrail_failure_code(failure->kind);
		int err;
		nb_buf hint NB_CLEANUP(nb_buf_destroy) = {0};
		nb_buf_init(&hint);
		if (failure->kind == TOOL_FAILURE_ENDPOINT_CLOSED) {
			err = next_model(runtime, name, &hint);
			if (err)
				return err;
		}

		if (failure->kind == TOOL_FAILURE_CORRECTABLE && *failure->field) {
			err = tool_result_error_format(result, code,
				"%s: %s was rejected. Use a value supported by the selected "
				"model. Change only this setting. Keep the prompt and inputs. "
				"Omit it only if optional.%s%s", name, failure->field,
				*failure->provider_code ? " Provider code " : "",
				failure->provider_code);
		} else {
			err = tool_result_error_format(result, code, "%s: %s%s%s%s", name,
				guardrail_media_guidance(failure),
				hint.len ? nb_buf_cstr(&hint) : "",
				*failure->provider_code ? " Provider code " : "",
				failure->provider_code);
		}

		if (err)
			return err;
	}

	if (failure->kind || retries) {
		int err = annotate(result, retries, false);
		if (err)
			return err;
	}

	return rc;
}

int guardrail_retry_delay(const struct tool_runtime_context *runtime, unsigned retries)
{
	int64_t end = nb_time_monotonic_ms() + (retries ? 500 : 250);
	while (nb_time_monotonic_ms() < end) {
		if (runtime && runtime->http.cancel_token &&
		    nb_cancel_requested(runtime->http.cancel_token))
			return NB_ERR_CANCELLED;

		if (runtime && runtime->deadline_ms > 0 && end >= runtime->deadline_ms)
			return NB_ERR_TIMEOUT;

		nb_time_sleep_ms(10);
	}

	return NB_OK;
}
