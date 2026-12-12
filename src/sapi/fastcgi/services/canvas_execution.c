#include "sapi/fastcgi/services/canvas_execution.h"
#include "errors.h"
#include "sapi/fastcgi/services/canvas_run_document.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_artifacts.h"
#include <nb/cleanup.h>
#include <nb/map.h>
#include <nb/str.h>
#include <nb/thread.h>
#include <nb/time.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

struct canvas_execution {
	struct fcgi_bridge *bridge;
	struct session_store *store;
	nb_thread *thread;
	nb_mutex *lock;
	nb_cond *changed;
	bool stopping;
	nb_map *deadlines;
};

static const char *execution_text(const cJSON *value, const char *key)
{
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, key));
	return text ? text : "";
}

static int execution_integer(const cJSON *value, const char *key)
{
	const cJSON *number = cJSON_GetObjectItemCaseSensitive(value, key);
	return cJSON_IsNumber(number) ? number->valueint : 0;
}

static bool execution_active(const cJSON *value)
{
	const char *status = execution_text(value, "status");
	return !strcmp(status, "queued") || !strcmp(status, "running") ||
	       !strcmp(status, "cancelling");
}

static bool execution_set(cJSON *value, const char *key, const char *text)
{
	cJSON *replacement NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateString(text);
	if (!replacement)
		return false;

	cJSON_DeleteItemFromObjectCaseSensitive(value, key);
	if (!cJSON_AddItemToObject(value, key, replacement))
		return false;

	replacement = NULL;
	return true;
}

static bool execution_done(const cJSON *step)
{
	const char *status = execution_text(step, "status");
	return !strcmp(status, "completed") || !strcmp(status, "reused");
}

static int execution_slot(const cJSON *step)
{
	return execution_integer(step, "slot");
}

static bool execution_key(const cJSON *record, const cJSON *step, nb_buf *key)
{
	const char *run = execution_text(record, "id");
	const char *node = execution_text(step, "node_id");
	return nb_buf_printf(key, "%zu:%s%zu:%s", strlen(run), run, strlen(node), node);
}

static void execution_deadline_free(void *value, void *context)
{
	(void)context;
	free(value);
}

static void execution_deadline_cleanup(int64_t **owner)
{
	free(*owner);
}

static int execution_expired(struct canvas_execution *service, const cJSON *record,
			     const cJSON *step, bool *expired)
{
	*expired = false;
	const cJSON *saved = cJSON_GetObjectItemCaseSensitive(step, "deadline_at");
	if (!cJSON_IsNumber(saved))
		return NB_OK;

	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	if (!execution_key(record, step, &key))
		return NB_ERR_NOMEM;

	int64_t *deadline = nb_map_get(service->deadlines, nb_buf_str(&key));
	if (!deadline) {
		int64_t *created NB_CLEANUP(execution_deadline_cleanup) = malloc(sizeof(*created));
		if (!created)
			return NB_ERR_NOMEM;

		double remaining =
			fmax(0, fmin(15 * 60000, saved->valuedouble - (double)nb_time_now_ms()));
		*created = nb_time_monotonic_ms() + (int64_t)remaining;
		if (!nb_map_put(service->deadlines, nb_buf_str(&key), created, NULL))
			return NB_ERR_NOMEM;

		deadline = created;
		created = NULL;
	}

	*expired = nb_time_monotonic_ms() >= *deadline;
	return NB_OK;
}

static int execution_save(struct session_store *store, cJSON *record)
{
	char *result NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_put(
		store, execution_text(record, "session_id"), execution_text(record, "author"),
		"run", execution_text(record, "id"), execution_text(record, "revision"),
		cJSON_GetObjectItemCaseSensitive(record, "value"), &result);
	if (!rc) {
		cJSON *updated NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(result);
		if (!execution_set(record, "revision", execution_text(updated, "revision")))
			return NB_ERR_NOMEM;

		events_publish(store, execution_text(record, "session_id"), "canvas.run.updated",
			       result);
	}

	return rc;
}

static int execution_settings_validate(const cJSON *node, const cJSON *choice)
{
	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
	const cJSON *controls = cJSON_GetObjectItemCaseSensitive(choice, "controls");
	const char *size = execution_text(settings, "size");
	if (*size) {
		bool supported = !strcmp(execution_text(node, "modality"), "image") &&
			!strcmp(size, "2k") &&
			!strcmp(execution_text(controls, "default_size"), "2048x2048");
		const cJSON *sizes = cJSON_GetObjectItemCaseSensitive(controls, "sizes");
		for (const cJSON *item = sizes ? sizes->child : NULL; item; item = item->next) {
			if (!strcmp(size, execution_text(item, "value")))
				supported = true;
		}

		if (!supported)
			return NB_ERR_INVAL;
	}

	const cJSON *duration = cJSON_GetObjectItemCaseSensitive(settings, "duration");
	if (duration) {
		const char *mode = execution_text(controls, "duration_mode");
		if (!strcmp(mode, "none") || !*mode ||
		    duration->valuedouble < execution_integer(controls, "min_duration") ||
		    duration->valuedouble > execution_integer(controls, "max_duration") ||
		    (!strcmp(mode, "exact") &&
		     floor(duration->valuedouble) != duration->valuedouble))
			return NB_ERR_INVAL;
	}

	return NB_OK;
}

static int execution_models_validate(struct fcgi_bridge *bridge, const char *session,
	const char *actor, const cJSON *document, const cJSON *plan)
{
	cJSON *models NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_bridge_session_request(bridge, actor, session, "model.get", NULL, &models);
	if (rc != NB_OK)
		return rc;

	const cJSON *catalog = cJSON_GetObjectItemCaseSensitive(models, "model_catalog");
	const cJSON *steps = cJSON_GetObjectItemCaseSensitive(plan, "steps");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		const cJSON *node = NULL;
		for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
			if (!strcmp(execution_text(item, "id"), execution_text(step, "node_id")))
				node = item;
		}

		const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
		if (cJSON_GetObjectItemCaseSensitive(settings, "model"))
			return NB_ERR_INVAL;

		const char *key = execution_text(settings, "model_key");
		const cJSON *choices = cJSON_GetObjectItemCaseSensitive(catalog,
			execution_text(node, "modality"));
		bool found = false;
		for (const cJSON *choice = choices ? choices->child : NULL; choice;
		     choice = choice->next) {
			if (!strcmp(execution_text(choice, "key"), key) &&
			    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(choice, "configured"))) {
				int settings_rc = execution_settings_validate(node, choice);
				if (settings_rc != NB_OK)
					return settings_rc;

				found = true;
			}
		}

		if (!found)
			return NB_ERR_NOT_FOUND;
	}

	return NB_OK;
}

int canvas_execution_submit(struct fcgi_bridge *bridge, struct session_store *store,
	const char *session, const char *actor, const cJSON *request, bool preview, char **out)
{
	const char *id = execution_text(request, "request_id");
	const char *revision = execution_text(request, "revision");
	if (!*id || strlen(id) > 96 || !*revision || !out || *out)
		return NB_ERR_INVAL;

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(store, session, actor, &board);
	if (!rc && strcmp(board.role, "owner"))
		rc = NB_ERR_NOT_PERMITTED;

	if (rc)
		return rc;

	char *existing NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = canvas_resource_get(store, session, actor, "run", id, &existing);
	if (!rc) {
		cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(existing);
		const cJSON *original = cJSON_GetObjectItemCaseSensitive(
			cJSON_GetObjectItemCaseSensitive(record, "value"), "request");
		if (!cJSON_Compare(original, request, true))
			return NB_ERR_EXISTS;

		*out = existing;
		existing = NULL;
		return NB_OK;
	}

	if (rc != NB_ERR_NOT_FOUND)
		return rc;

	if (strcmp(revision, board.revision))
		return NB_ERR_AGAIN;

	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = canvas_run_plan(document, request, &plan);
	if (rc == NB_OK)
		rc = execution_models_validate(bridge, session, actor, document, plan);

	if (rc)
		return rc;

	if (preview) {
		*out = cJSON_PrintUnformatted(plan);
		return *out ? NB_OK : NB_ERR_NOMEM;
	}

	char *runs NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = canvas_resource_list(store, session, actor, "run", &runs);
	if (rc)
		return rc;

	cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(runs);
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
	for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
		if (execution_active(cJSON_GetObjectItemCaseSensitive(item, "value")))
			return NB_ERR_BUSY;
	}

	return canvas_resource_put(store, session, actor, "run", id, "0", plan, out);
}

static int execution_interrupt(struct fcgi_bridge *bridge, const char *session, const char *actor,
			       int slot, const char *turn)
{
	if (!*turn)
		return NB_OK;

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !cJSON_AddStringToObject(params, "turn_id", turn))
		return NB_ERR_NOMEM;

	return fcgi_bridge_canvas_request(bridge, actor, session, slot, "turn.interrupt", params,
					  NULL);
}

static int execution_interrupt_step(struct canvas_execution *service, const cJSON *record,
				    const cJSON *step)
{
	const char *session = execution_text(record, "session_id");
	const char *actor = execution_text(record, "author");
	const char *turn = execution_text(step, "turn_id");
	cJSON *accepted NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!*turn && *execution_text(step, "input")) {
		nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!params || !execution_key(record, step, &key) ||
		    !nb_buf_printf(&key, ":%d", execution_integer(step, "variant")) ||
		    !cJSON_AddStringToObject(params, "idempotency_key", nb_buf_cstr(&key)))
			return NB_ERR_NOMEM;

		int rc = fcgi_bridge_canvas_request(service->bridge, actor, session,
						    execution_slot(step), "turn.get", params,
						    &accepted);
		if (rc == NB_ERR_NOT_FOUND)
			return NB_OK;

		if (rc)
			return rc;

		turn = execution_text(accepted, "turn_id");
	}

	return execution_interrupt(service->bridge, session, actor, execution_slot(step), turn);
}

int canvas_execution_cancel(struct fcgi_bridge *bridge, struct session_store *store,
			    const char *session, const char *actor, const char *id, char **out)
{
	if (!bridge)
		return NB_ERR_INVAL;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(store, session, actor, &board);
	if (!rc && strcmp(board.role, "owner"))
		rc = NB_ERR_NOT_PERMITTED;

	if (!rc)
		rc = canvas_resource_get(store, session, actor, "run", id, &json);

	if (rc)
		return rc;

	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	if (execution_active(value)) {
		execution_set(value, "status", "cancelling");
		rc = execution_save(store, record);
	}

	if (!rc) {
		*out = cJSON_PrintUnformatted(record);
		if (!*out)
			rc = NB_ERR_NOMEM;
	}

	return rc;
}

static int execution_finish(struct canvas_execution *service, cJSON *record, const char *status,
			    const char *error)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	if (!execution_set(value, "status", status) || !execution_set(value, "error", error))
		return NB_ERR_NOMEM;

	int rc = execution_save(service->store, record);
	if (rc == NB_ERR_NOT_FOUND || (!rc && !execution_active(value))) {
		const cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
		for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
			nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
			if (execution_key(record, step, &key))
				free(nb_map_del(service->deadlines, nb_buf_str(&key)));
		}
	}

	return rc;
}

static cJSON *execution_node(cJSON *document, const char *id)
{
	cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (cJSON *item = items ? items->child : NULL; item; item = item->next) {
		if (!strcmp(execution_text(item, "id"), id))
			return item;
	}

	return NULL;
}

static int execution_advance(struct canvas_execution *service, cJSON *record, cJSON *step,
			     const char *status)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	if (!execution_set(step, "status", status))
		return NB_ERR_NOMEM;

	int completed = 0;
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	for (const cJSON *entry = steps->child; entry; entry = entry->next) {
		if (execution_done(entry))
			completed++;
	}

	cJSON_DeleteItemFromObjectCaseSensitive(value, "completed");
	if (!cJSON_AddNumberToObject(value, "completed", completed))
		return NB_ERR_NOMEM;

	if (completed == cJSON_GetArraySize(steps))
		return execution_finish(service, record, "completed", "");

	return execution_save(service->store, record);
}

static int execution_start(struct canvas_execution *service, cJSON *record, cJSON *document,
			   cJSON *node, cJSON *step)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const cJSON *request = cJSON_GetObjectItemCaseSensitive(value, "request");
	const char *session = execution_text(record, "session_id");
	const char *actor = execution_text(record, "author");
	if (!*execution_text(step, "input")) {
		if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(node, "locked")))
			return NB_ERR_NOT_PERMITTED;

		char definition[65];
		int definition_rc = canvas_run_definition(document, execution_text(step, "node_id"),
							  definition);
		if (definition_rc)
			return definition_rc;

		const char *planned_definition = execution_text(step, "definition");
		if (*planned_definition && strcmp(planned_definition, definition))
			return NB_ERR_STALE;

		char fingerprint[65];
		int rc = canvas_run_fingerprint(document, execution_text(step, "node_id"),
						fingerprint);
		if (rc)
			return rc;

		bool target = false;
		const cJSON *targets = cJSON_GetObjectItemCaseSensitive(request, "node_ids");
		for (const cJSON *id = targets ? targets->child : NULL; id; id = id->next) {
			if (cJSON_IsString(id) &&
			    !strcmp(id->valuestring, execution_text(step, "node_id")))
				target = true;
		}

		if (!target && !execution_integer(step, "variant") &&
		    !strcmp(execution_text(node, "status"), "completed") &&
		    !strcmp(execution_text(node, "fingerprint"), fingerprint))
			return execution_advance(service, record, step, "reused");

		const char *planned = execution_text(step, "planned_fingerprint");
		if (*planned && strcmp(planned, fingerprint))
			return NB_ERR_STALE;

		if (!*planned && !execution_set(step, "planned_fingerprint", fingerprint))
			return NB_ERR_NOMEM;

		cJSON *variant_node NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(node, true);
		if (!variant_node)
			return NB_ERR_NOMEM;

		cJSON *options = cJSON_GetObjectItemCaseSensitive(variant_node, "settings");
		if (!options)
			options = cJSON_AddObjectToObject(variant_node, "settings");

		if (!options)
			return NB_ERR_NOMEM;

		double total =
			cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(options, "count"));
		int variant = execution_integer(step, "variant");
		if (!cJSON_GetObjectItemCaseSensitive(step, "variant_total") &&
		    !cJSON_AddNumberToObject(step, "variant_total", isfinite(total) ? total : 1))
			return NB_ERR_NOMEM;

		cJSON_DeleteItemFromObjectCaseSensitive(options, "count");
		if (!cJSON_AddNumberToObject(options, "count", 1))
			return NB_ERR_NOMEM;

		cJSON *seed = cJSON_GetObjectItemCaseSensitive(options, "seed");
		if (seed) {
			double variant_seed = seed->valuedouble + variant;
			if (variant_seed > 2147483647)
				return NB_ERR_RANGE;

			cJSON_SetNumberValue(seed, variant_seed);
		}

		char *input NB_CLEANUP(nb_charp_cleanup) = NULL;
		rc = canvas_run_input(service->bridge, actor, document, variant_node, request,
				      &input);
		if (rc)
			return rc;

		if (!execution_set(step, "input", input) ||
		    !execution_set(step, "prompt", execution_text(node, "prompt")) ||
		    !execution_set(step, "fingerprint", fingerprint) ||
		    !execution_set(step, "status", "starting") ||
		    !execution_set(value, "status", "running"))
			return NB_ERR_NOMEM;

		if (!cJSON_GetObjectItemCaseSensitive(step, "deadline_at") &&
		    !cJSON_AddNumberToObject(step, "deadline_at",
					     (double)nb_time_now_ms() + 15 * 60000))
			return NB_ERR_NOMEM;

		if (!cJSON_AddItemToObject(step, "settings", cJSON_Duplicate(options, true)))
			return NB_ERR_NOMEM;

		rc = execution_save(service->store, record);
		if (rc)
			return rc;
	}

	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	if (!execution_key(record, step, &key) ||
	    !nb_buf_printf(&key, ":%d", execution_integer(step, "variant")))
		return NB_ERR_NOMEM;

	cJSON *accepted NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_bridge_canvas_prepare(service->bridge, actor, session, execution_slot(step));
	if (rc == NB_ERR_BUSY)
		return NB_OK;

	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(step, "settings");
	if (cJSON_GetObjectItemCaseSensitive(settings, "model"))
		return NB_ERR_INVAL;

	if (!rc) {
		cJSON *options NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!options || !cJSON_AddStringToObject(options, "type",
		    execution_text(node, "modality")) ||
		    !cJSON_AddStringToObject(options, "model_key",
		    execution_text(settings, "model_key")))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_canvas_request(service->bridge, actor, session,
						execution_slot(step), "model.update", options,
						NULL);
		if (rc == NB_ERR_BUSY)
			return NB_OK;
	}

	if (!rc)
		rc = fcgi_bridge_canvas_start(service->bridge, actor, session, execution_slot(step),
					      execution_text(step, "input"),
					      execution_text(node, "prompt"), nb_buf_cstr(&key),
					      &accepted);
	if (rc == NB_ERR_BUSY || rc == NB_ERR_TIMEOUT || rc == NB_ERR_AGAIN)
		return NB_OK;

	if (rc)
		return rc;

	const char *turn = execution_text(accepted, "turn_id");
	if (!*turn || !execution_set(step, "turn_id", turn) ||
	    !execution_set(step, "status", "running"))
		return NB_ERR_NOMEM;

	rc = execution_save(service->store, record);
	if (rc == NB_ERR_AGAIN) {
		char *latest NB_CLEANUP(nb_charp_cleanup) = NULL;
		int read_rc = canvas_resource_get(service->store, session, actor, "run",
						  execution_text(record, "id"), &latest);
		cJSON *fresh NB_CLEANUP(cJSON_DeleteOwner) = read_rc ? NULL : cJSON_Parse(latest);
		const char *status =
			execution_text(cJSON_GetObjectItemCaseSensitive(fresh, "value"), "status");
		if (!strcmp(status, "cancelling") || !strcmp(status, "cancelled"))
			execution_interrupt(service->bridge, session, actor, execution_slot(step),
					    turn);
	}

	return rc;
}

static int execution_step_tick(struct canvas_execution *service, cJSON *record, cJSON *step)
{
	const char *session = execution_text(record, "session_id");
	const char *actor = execution_text(record, "author");
	const char *turn = execution_text(step, "turn_id");
	bool expired = false;
	int deadline_rc = execution_expired(service, record, step, &expired);
	if (deadline_rc)
		return deadline_rc;

	if (expired) {
		execution_interrupt_step(service, record, step);
		execution_set(cJSON_GetObjectItemCaseSensitive(record, "value"), "error",
			      "The step exceeded its 15 minute total deadline.");
		return NB_ERR_STATE;
	}

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(service->store, session, actor, &board);
	if (rc)
		return rc;

	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
	cJSON *node = execution_node(document, execution_text(step, "node_id"));
	if (!node)
		return NB_ERR_NOT_FOUND;

	if (!*turn)
		return execution_start(service, record, document, node, step);

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params || !cJSON_AddStringToObject(params, "turn_id", turn))
		return NB_ERR_NOMEM;

	rc = fcgi_bridge_canvas_request(service->bridge, actor, session, execution_slot(step),
					"turn.get", params, &result);
	if (rc)
		return rc;

	const char *status = execution_text(result, "status");
	if (!strcmp(status, "queued") || !strcmp(status, "running") || !strcmp(status, "waiting"))
		return NB_OK;

	if (strcmp(status, "completed")) {
		const char *detail = execution_text(result, "error_detail");
		if (!*detail)
			detail = "The owning turn was interrupted or failed. Retry the remaining "
				 "step explicitly.";

		if (!execution_set(cJSON_GetObjectItemCaseSensitive(record, "value"), "error",
				   detail) ||
		    !execution_set(step, "error", detail) ||
		    !execution_set(step, "status", "failed"))
			return NB_ERR_NOMEM;

		return NB_ERR_STATE;
	}

	rc = canvas_run_record(service->store, session, actor, execution_text(step, "node_id"),
			       turn, execution_text(result, "final_text"),
			       execution_text(step, "fingerprint"),
			       execution_text(step, "result_asset"), step);
	if (rc == NB_ERR_NOT_FOUND) {
		double finished = cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(step, "collect_after"));
		if (!isfinite(finished)) {
			if (!cJSON_AddNumberToObject(step, "collect_after",
						     (double)nb_time_now_ms()))
				return NB_ERR_NOMEM;

			return execution_save(service->store, record);
		}

		if ((double)nb_time_now_ms() - finished < 10000)
			return NB_OK;
	}

	if (rc)
		return rc;

	struct fcgi_canvas_board fresh NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	rc = canvas_board_get(service->store, session, actor, &fresh);
	cJSON *latest NB_CLEANUP(cJSON_DeleteOwner) = rc ? NULL : cJSON_Parse(fresh.document);
	const cJSON *saved_node = execution_node(latest, execution_text(step, "node_id"));
	if (rc || !strcmp(execution_text(saved_node, "status"), "stale"))
		return rc ? rc : NB_ERR_STALE;

	int variant = execution_integer(step, "variant") + 1;
	if (variant < execution_integer(step, "variant_total")) {
		const char *const fields[] = {"turn_id",      "input",	       "settings",
					      "result_asset", "collect_after", "variant"};
		for (size_t index = 0; index < NB_ARRAY_SIZE(fields); index++)
			cJSON_DeleteItemFromObjectCaseSensitive(step, fields[index]);

		if (!cJSON_AddNumberToObject(step, "variant", variant) ||
		    !execution_set(step, "status", "pending"))
			return NB_ERR_NOMEM;

		return execution_save(service->store, record);
	}

	return execution_advance(service, record, step, "completed");
}

static bool execution_ready(const cJSON *document, const cJSON *steps, const cJSON *step)
{
	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		if (strcmp(execution_text(edge, "target"), execution_text(step, "node_id")))
			continue;

		for (const cJSON *input = steps->child; input; input = input->next) {
			if (!strcmp(execution_text(input, "node_id"),
				    execution_text(edge, "source")) &&
			    !execution_done(input))
				return false;
		}
	}

	return true;
}

static int execution_tick(struct canvas_execution *service, cJSON *record)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	const char *session = execution_text(record, "session_id");
	const char *actor = execution_text(record, "author");
	if (!strcmp(execution_text(value, "status"), "cancelling")) {
		for (const cJSON *step = steps->child; step; step = step->next) {
			if (execution_done(step))
				continue;

			int rc = execution_interrupt_step(service, record, step);
			if (rc && rc != NB_ERR_NOT_FOUND)
				return rc;
		}

		const char *terminal = execution_text(value, "terminal");
		return execution_finish(service, record, *terminal ? terminal : "cancelled",
					*terminal ? execution_text(value, "error")
						  : "Cancellation requested. Completed effects and "
						    "files remain available.");
	}

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(service->store, session, actor, &board);
	if (rc)
		return rc;

	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
	bool occupied[4] = {0};
	for (const cJSON *step = steps->child; step; step = step->next) {
		int slot = execution_slot(step);
		if (!execution_done(step) && slot > 0 && slot <= 3)
			occupied[slot] = true;
	}

	for (cJSON *step = steps->child; step; step = step->next) {
		if (execution_done(step) || !execution_ready(document, steps, step))
			continue;

		if (!execution_slot(step)) {
			int slot = 1;
			while (slot <= 3 && occupied[slot])
				slot++;

			if (slot > 3)
				continue;

			if (!cJSON_AddNumberToObject(step, "slot", slot) ||
			    !cJSON_AddNumberToObject(step, "deadline_at",
						     (double)nb_time_now_ms() + 15 * 60000))
				return NB_ERR_NOMEM;

			rc = execution_save(service->store, record);
			if (rc)
				return rc;

			occupied[slot] = true;
		}

		rc = execution_step_tick(service, record, step);
		if (rc)
			return rc;

		if (!execution_active(value))
			break;
	}

	return NB_OK;
}

static void *execution_main(void *data)
{
	struct canvas_execution *service = data;
	for (;;) {
		nb_mutex_lock(service->lock);
		if (!service->stopping)
			nb_cond_wait_until(service->changed, service->lock,
					   nb_time_deadline_after_ns(INT64_C(500000000)));

		bool stopping = service->stopping;
		nb_mutex_unlock(service->lock);
		if (stopping)
			return NULL;

		char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = canvas_runs_pending(service->store, &json);
		cJSON *records NB_CLEANUP(cJSON_DeleteOwner) = rc ? NULL : cJSON_Parse(json);
		for (cJSON *record = records ? records->child : NULL; record;
		     record = record->next) {
			rc = execution_tick(service, record);
			if (rc && rc != NB_ERR_AGAIN && rc != NB_ERR_TIMEOUT) {
				cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
				execution_set(value, "terminal", "failed");
				execution_finish(service, record, "cancelling",
						 *execution_text(value, "error")
							 ? execution_text(value, "error")
							 : nb_err_str(morph_error_descriptions(),
								      MORPH_ERROR_COUNT, rc));
			}
		}
	}
}

int canvas_execution_result(struct session_store *store, const char *session, const char *actor,
			    const char *turn_id, const char *asset_id)
{
	struct artifact_record asset = {0};
	int rc = store_artifact_get(store, asset_id, actor, &asset);
	if (rc || strcmp(asset.session_id, session) || strcmp(asset.status, "ready"))
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	char *metadata NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = store_artifact_generation_copy(store, actor, asset.relative_path, &metadata);
	cJSON *generation NB_CLEANUP(cJSON_DeleteOwner) = metadata ? cJSON_Parse(metadata) : NULL;
	if (rc || strcmp(execution_text(generation, "turn_id"), turn_id))
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = canvas_resource_list(store, session, actor, "run", &json);
	cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = json ? cJSON_Parse(json) : NULL;
	cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
	for (cJSON *record = items ? items->child : NULL; !rc && record; record = record->next) {
		cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
		if (!execution_active(value))
			continue;

		cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
		for (cJSON *step = steps->child; step; step = step->next) {
			if (strcmp(execution_text(step, "turn_id"), turn_id))
				continue;

			if (!execution_set(step, "result_asset", asset_id))
				return NB_ERR_NOMEM;

			return execution_save(store, record);
		}
	}

	return rc ? rc : NB_ERR_NOT_FOUND;
}

int canvas_execution_open(struct fcgi_bridge *bridge, struct session_store *store,
			  struct canvas_execution **out)
{
	if (!bridge || !store || !out || *out)
		return NB_ERR_INVAL;

	struct canvas_execution *service = calloc(1, sizeof(*service));
	if (!service)
		return NB_ERR_NOMEM;

	service->bridge = bridge;
	service->store = store;
	service->lock = nb_mutex_new(0);
	service->changed = nb_cond_new();
	service->deadlines = nb_map_new();
	if (service->deadlines)
		nb_map_set_value_dtor(service->deadlines, execution_deadline_free, NULL);

	int rc = !service->lock || !service->changed || !service->deadlines
			 ? NB_ERR_NOMEM
			 : nb_thread_create(&service->thread, execution_main, service, NULL);
	if (rc) {
		canvas_execution_close(service);
		return rc;
	}

	*out = service;
	return NB_OK;
}

void canvas_execution_stop(struct canvas_execution *service)
{
	if (!service || !service->lock)
		return;

	nb_mutex_lock(service->lock);
	service->stopping = true;
	if (service->changed)
		nb_cond_broadcast(service->changed);

	nb_mutex_unlock(service->lock);
}

void canvas_execution_close(struct canvas_execution *service)
{
	if (!service)
		return;

	canvas_execution_stop(service);
	if (service->thread)
		nb_thread_join_take(&service->thread, NULL);

	nb_map_free(service->deadlines);
	nb_cond_free(service->changed);
	nb_mutex_free(service->lock);
	free(service);
}
