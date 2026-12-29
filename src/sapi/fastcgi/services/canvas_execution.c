#include "sapi/fastcgi/services/canvas_execution.h"
#include "errors.h"
#include "agent/tool_runtime.h"
#include "agent/react.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_model.h"
#include "runtime/model.h"
#include "agent/tool_context.h"
#include "sapi/fastcgi/services/canvas_run_document.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_artifacts.h"
#include <nb/cleanup.h>
#include <nb/cancel.h>
#include <nb/str.h>
#include <nb/thread.h>
#include <nb/time.h>
#include <stdio.h>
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

static bool execution_terminal(const cJSON *step)
{
	const char *status = execution_text(step, "status");
	return execution_done(step) || !strcmp(status, "cancelled") || !strcmp(status, "failed");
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

static int setting_error(const cJSON *node, const char *field, const char *received,
			 const cJSON *options, const char *hint, struct canvas_reference_error *error)
{
	if (!error)
		return NB_ERR_INVAL;

	nb_buf choices NB_CLEANUP(nb_buf_destroy) = {0};
	for (const cJSON *option = options ? options->child : NULL; option; option = option->next) {
		const char *value = cJSON_IsString(option) ? option->valuestring :
			execution_text(option, "value");
		if (*value && !nb_buf_printf(&choices, "%s%s", choices.len ? ", " : "", value))
			return NB_ERR_NOMEM;
	}

	/* Only echo short format literals, never a prompt or an arbitrary string. */
	bool literal = received && *received && strlen(received) <= 24 &&
		strspn(received, "0123456789xX:pPkK.-") == strlen(received);
	error->invalid_settings = true;
	snprintf(error->message, sizeof(error->message),
		 "node %s (%s) settings.%s is unsupported%s%s. %s%s%s%s "
		 "Omit unrequested settings. Check canvas_inspect view=models before retrying.",
		 execution_text(node, "id"), execution_text(node, "modality"), field,
		 literal ? ", received " : "", literal ? received : "", hint,
		 choices.len ? " Allowed values: " : "", choices.len ? nb_buf_cstr(&choices) : "",
		 choices.len ? "." : "");
	return NB_ERR_INVAL;
}

static int execution_settings_validate(const cJSON *document, const cJSON *node,
				       const cJSON *choice, struct canvas_reference_error *error)
{
	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
	const cJSON *controls = cJSON_GetObjectItemCaseSensitive(choice, "controls");
	const char *size = execution_text(settings, "size");
	const char *operation = execution_text(settings, "operation");
	bool masked = false;
	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		if (!strcmp(execution_text(edge, "target"), execution_text(node, "id")) &&
		    !strcmp(execution_text(edge, "role"), "mask"))
			masked = true;
	}

	if (masked && cJSON_GetObjectItemCaseSensitive(settings, "edits"))
		return NB_ERR_INVAL;

	if ((!strcmp(operation, "inpaint") || !strcmp(operation, "expand")) &&
	    !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(controls, "supports_edit")))
		return NB_ERR_UNSUPPORTED;

	if ((!strcmp(operation, "expand") || (!strcmp(operation, "inpaint") && masked)) &&
	    !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(controls, "supports_mask")))
		return NB_ERR_UNSUPPORTED;

	if (!strcmp(operation, "remove_background") &&
	    !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(controls, "supports_background")))
		return NB_ERR_UNSUPPORTED;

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
			return setting_error(node, "size", size, sizes,
				!strcmp(execution_text(node, "modality"), "image") ?
				"Image size encodes the aspect ratio. Remove settings.ratio." :
				"Use the model's size preset, not pixel dimensions.", error);
	}

	const char *ratio = execution_text(settings, "ratio");
	if (*ratio) {
		bool supported = false;
		const cJSON *ratios = cJSON_GetObjectItemCaseSensitive(controls, "ratios");
		for (const cJSON *item = ratios ? ratios->child : NULL; item; item = item->next) {
			if (cJSON_IsString(item) && !strcmp(item->valuestring, ratio))
				supported = true;
		}

		if (!supported) {
			if (!strcmp(execution_text(node, "modality"), "image"))
				return setting_error(node, "ratio", ratio,
					cJSON_GetObjectItemCaseSensitive(controls, "sizes"),
					"Remove ratio. Select an image size instead.", error);

			return setting_error(node, "ratio", ratio, ratios,
				"Use a supported aspect ratio or omit ratio.", error);
		}
	}

	const cJSON *duration = cJSON_GetObjectItemCaseSensitive(settings, "duration");
	if (duration) {
		const char *mode = execution_text(controls, "duration_mode");
		if (!strcmp(mode, "none") || !*mode ||
		    duration->valuedouble < execution_integer(controls, "min_duration") ||
		    duration->valuedouble > execution_integer(controls, "max_duration") ||
		    (!strcmp(mode, "exact") &&
		     floor(duration->valuedouble) != duration->valuedouble)) {
			char received[32], hint[128];
			snprintf(received, sizeof(received), "%.12g", duration->valuedouble);
			if (!strcmp(mode, "none") || !*mode)
				snprintf(hint, sizeof(hint), "Remove duration for this model.");
			else
				snprintf(hint, sizeof(hint), "Use %sseconds from %d to %d.",
					 !strcmp(mode, "exact") ? "whole " : "",
					 execution_integer(controls, "min_duration"),
					 execution_integer(controls, "max_duration"));

			return setting_error(node, "duration", received, NULL, hint, error);
		}
	}

	return NB_OK;
}

static int execution_reference_check(const cJSON *document, const cJSON *node,
				     const cJSON *choice, const cJSON *request,
				     struct canvas_reference_error *error)
{
	const cJSON *controls = cJSON_GetObjectItemCaseSensitive(choice, "controls");
	const cJSON *total = cJSON_GetObjectItemCaseSensitive(controls, "max_total_references");
	if (!total)
		return NB_OK;

	struct reference_limits limits = {
		.images = (int)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(
			controls, "max_reference_images")),
		.videos = (int)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(
			controls, "max_reference_videos")),
		.audios = (int)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(
			controls, "max_reference_audios")),
		.total = total->valueint,
	};
	const char *id = execution_text(node, "id");
	const char *const kinds[] = {"image", "video", "audio"};
	int counts[3] = {0};
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	const cJSON *edge;
	cJSON_ArrayForEach(edge, edges) {
		if (strcmp(execution_text(edge, "target"), id) ||
		    !strcmp(execution_text(edge, "role"), "mask"))
			continue;

		const char *kind = execution_text(edge, "type");
		if (!*kind) {
			const cJSON *item;
			cJSON_ArrayForEach(item, items) {
				if (strcmp(execution_text(item, "id"), execution_text(edge, "source")))
					continue;

				const cJSON *file = cJSON_GetObjectItemCaseSensitive(item, "file");
				kind = file ? execution_text(file, "mime") :
					      execution_text(item, "modality");
				break;
			}
		}

		for (size_t i = 0; i < NB_ARRAY_SIZE(kinds); i++) {
			if (!strncmp(kind, kinds[i], strlen(kinds[i])))
				counts[i]++;
		}
	}

	if (!strcmp(execution_text(request, "revision_node"), id)) {
		for (size_t i = 0; i < NB_ARRAY_SIZE(kinds); i++) {
			if (!strcmp(execution_text(node, "modality"), kinds[i]))
				counts[i]++;
		}
	}

	return reference_counts_check(limits, counts[0], counts[1], counts[2],
				      error->message, sizeof(error->message));
}

static int model_key_error(const cJSON *node, const cJSON *choices,
			   struct canvas_reference_error *error)
{
	if (error)
		error->invalid_settings = true;

	nb_buf keys NB_CLEANUP(nb_buf_destroy) = {0};
	for (const cJSON *item = choices ? choices->child : NULL; item; item = item->next) {
		const char *key = execution_text(item, "key");
		if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "configured")) &&
		    !nb_buf_printf(&keys, "%s%s", keys.len ? ", " : "", *key ? key : "default"))
			return NB_ERR_NOMEM;
	}

	if (error)
		snprintf(error->message, sizeof(error->message),
			 "node %s (%s) settings.model_key is unavailable. %s%s. "
			 "Inspect view=models. Use an empty key for a configured default.",
			 execution_text(node, "id"), execution_text(node, "modality"),
			 keys.len ? "Configured keys: " : "Configure this modality first",
			 keys.len ? nb_buf_cstr(&keys) : "");

	return NB_ERR_NOT_FOUND;
}

static int execution_models_validate(struct fcgi_bridge *bridge, const char *session,
				     const char *actor, cJSON *document, const cJSON *plan,
				     const cJSON *request, bool preview,
				     struct canvas_reference_error *error)
{
	cJSON *models NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_bridge_session_request(bridge, actor, session, "model.get", NULL, &models);
	if (rc != NB_OK)
		return rc;

	const cJSON *catalog = cJSON_GetObjectItemCaseSensitive(models, "model_catalog");
	const cJSON *steps = cJSON_GetObjectItemCaseSensitive(plan, "steps");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (execution_done(step))
			continue;

		cJSON *node = NULL;
		for (cJSON *item = items ? items->child : NULL; item; item = item->next) {
			if (!strcmp(execution_text(item, "id"), execution_text(step, "node_id")))
				node = item;
		}

		/* This private validation copy must not supply a pending step's old
		 * media to downstream format/duration inference. */
		if (node && strcmp(execution_text(request, "revision_node"),
				   execution_text(node, "id"))) {
			cJSON_DeleteItemFromObjectCaseSensitive(node, "versions");
			cJSON_DeleteItemFromObjectCaseSensitive(node, "output_ids");
		}

		const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
		if (execution_integer(plan, "total") - execution_integer(plan, "completed") == 1 &&
		    execution_integer(settings, "count") <= 1 &&
		    strcmp(execution_text(node, "modality"), "text") &&
		    !execution_set(step, "dispatch", "direct"))
			return NB_ERR_NOMEM;

		if (cJSON_GetObjectItemCaseSensitive(settings, "model"))
			return NB_ERR_INVAL;

		if (!strcmp(execution_text(settings, "operation"), "depth")) {
			if (strcmp(execution_text(node, "modality"), "video"))
				return NB_ERR_INVAL;

			if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(
				    models, "video_depth_available")))
				return NB_ERR_UNSUPPORTED;

			const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
			int sources = 0;
			for (const cJSON *edge = edges ? edges->child : NULL; edge;
			     edge = edge->next) {
				if (strcmp(execution_text(edge, "target"), execution_text(node, "id")))
					continue;

				if (strcmp(execution_text(edge, "type"), "video") ||
				    !strcmp(execution_text(edge, "role"), "mask"))
					return NB_ERR_INVAL;

				sources++;
			}

			if (sources != 1)
				return NB_ERR_INVAL;

			continue;
		}

		const char *key = execution_text(settings, "model_key");
		const cJSON *choices =
			cJSON_GetObjectItemCaseSensitive(catalog, execution_text(node, "modality"));
		bool found = false;
		for (const cJSON *choice = choices ? choices->child : NULL; choice;
		     choice = choice->next) {
			if (!strcmp(execution_text(choice, "key"), key) &&
			    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(choice, "configured"))) {
				int settings_rc = execution_reference_check(document, node,
					choice, request, error);
				const cJSON *controls = cJSON_GetObjectItemCaseSensitive(
					choice, "controls");
				cJSON *check NB_CLEANUP(cJSON_DeleteOwner) =
					cJSON_Duplicate(node, true);
				if (!check)
					return NB_ERR_NOMEM;

				if (!settings_rc)
					settings_rc = canvas_run_follow(bridge, actor, document,
						check, controls, request, true, error);

				if (!settings_rc)
					settings_rc = execution_settings_validate(document, check,
						choice, error);

				const char *type = execution_text(node, "modality");
				if (!preview && !settings_rc && controls &&
				    (!strcmp(type, "video") ||
				    !strcmp(type, "image")) && !cJSON_AddItemToObject(step,
						"follow_controls", cJSON_Duplicate(controls, true)))
					return NB_ERR_NOMEM;

				if (preview && !settings_rc && (!strcmp(type, "video") ||
				    !strcmp(type, "image")) &&
				    !cJSON_AddItemToObject(step, "resolved_settings", cJSON_Duplicate(
					    cJSON_GetObjectItemCaseSensitive(check, "settings"), true)))
					return NB_ERR_NOMEM;

				if (settings_rc != NB_OK)
					return settings_rc;

				found = true;
			}
		}

		if (!found)
			return model_key_error(node, choices, error);
	}

	return NB_OK;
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

static const cJSON *execution_step(const cJSON *steps, const char *id)
{
	for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (!strcmp(execution_text(step, "node_id"), id))
			return step;
	}

	return NULL;
}

int canvas_validate_changes(const struct tool_runtime_context *runtime, const char *json,
			    const cJSON *changes, struct canvas_reference_error *error)
{
	if (!runtime->config)
		return NB_OK;

	cJSON *catalog NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int index = 0;
	for (const cJSON *item = changes->child; item; item = item->next, index++) {
		error->operation_index = index;
		const char *op = execution_text(item, "op");
		if (strcmp(op, "configure") && strcmp(op, "add_generation"))
			continue;

		if (!catalog) {
			int rc = runtime_model_catalog_copy(runtime->config, &catalog);
			if (rc)
				return rc;

			document = cJSON_Parse(json);
			if (!document)
				return NB_ERR_NOMEM;
		}

		const char *id = execution_text(item, "node_id");
		const cJSON *node = execution_node(document, id);
		if (!node)
			continue;

		const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
		const char *operation = execution_text(settings, "operation");
		if (*operation && strcmp(operation, "generate") && strcmp(operation, "inpaint") &&
		    strcmp(operation, "expand") && strcmp(operation, "remove_background"))
			continue;

		/* Validate the final configuration once, after resolving batch refs. */
		const cJSON *later = item->next;
		while (later && (strcmp(execution_text(later, "op"), "configure") ||
		       strcmp(execution_text(later, "node_id"), id)))
			later = later->next;

		if (later)
			continue;

		const char *key = execution_text(settings, "model_key");
		const cJSON *options = cJSON_GetObjectItemCaseSensitive(catalog,
			execution_text(node, "modality"));
		const cJSON *choice = options ? options->child : NULL;
		while (choice && (strcmp(execution_text(choice, "key"), key) ||
		       !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(choice, "configured"))))
			choice = choice->next;

		int rc = choice ? execution_settings_validate(document, node, choice, error)
				: model_key_error(node, options, error);
		if (rc) {
			if (!*error->message)
				snprintf(error->message, sizeof(error->message),
					 "node %s settings.operation is incompatible with the "
					 "selected model or mask. Inspect view=models.", id);

			return rc;
		}
	}

	return NB_OK;
}

static int execution_retry_plan(struct session_store *store, const char *session,
				const char *actor, cJSON *document, const cJSON *request,
				cJSON *plan)
{
	const cJSON *retry = cJSON_GetObjectItemCaseSensitive(request, "retry_of");
	if (!retry)
		return NB_OK;

	const char *id = cJSON_GetStringValue(retry);
	if (!id || !*id || strlen(id) > 96)
		return NB_ERR_INVAL;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_get(store, session, actor, "run", id, &json);
	if (rc)
		return rc;

	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	const cJSON *prior = cJSON_GetObjectItemCaseSensitive(record, "value");
	const char *status = execution_text(prior, "status");
	if (strcmp(status, "failed") && strcmp(status, "cancelled"))
		return NB_ERR_INVAL;

	const cJSON *previous = cJSON_GetObjectItemCaseSensitive(prior, "steps");
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(plan, "steps");
	for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (execution_done(step))
			continue;

		const char *node = execution_text(step, "node_id");
		const cJSON *old = execution_step(previous, node);
		if (!old || execution_done(old))
			return NB_ERR_STALE;

		if (*execution_text(old, "retry"))
			return MORPH_ERR_RETRY_BLOCKED;

		int variant = execution_integer(old, "variant");
		if (variant > 0) {
			char fingerprint[65];
			rc = canvas_run_fingerprint(document, node, fingerprint);
			if (rc || strcmp(fingerprint, execution_text(old, "fingerprint")) ||
			    strcmp(execution_text(step, "definition"), execution_text(old, "definition")))
				return rc ? rc : NB_ERR_STALE;

			if (!cJSON_AddNumberToObject(step, "variant", variant))
				return NB_ERR_NOMEM;
		}
	}

	return NB_OK;
}

static int execution_busy(const cJSON *record, const char *turn,
			  struct canvas_reference_error *error)
{
	if (!error || !turn)
		return NB_ERR_BUSY;

	const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	const char *node = "";
	const char *action = "Wait for the owning Chat turn. Check canvas_inspect view=runs.";
	if (!strcmp(execution_text(value, "turn_id"), turn) &&
	    !strcmp(execution_text(value, "status"), "running")) {
		action = "Use canvas_run with the original request for a single output, "
			 "spawn_agent for branches or wait_agent for existing workers.";
		for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
			if (strcmp(execution_text(step, "status"), "running") ||
			    strcmp(execution_text(step, "turn_id"), turn))
				continue;

			node = execution_text(step, "node_id");
			const cJSON *calls = cJSON_GetObjectItemCaseSensitive(step, "tool_call_ids");
			action = cJSON_GetArraySize(calls) ?
				"Check canvas_inspect view=assets. Record the matching ready asset "
				"with canvas_result(run_id, node_id, asset_id), then inspect the "
				"new revision and submit only remaining targets together." :
				"Finish the bound step using its assigned input first.";
			break;
		}
	}

	snprintf(error->message, sizeof(error->message),
		 "canvas_run: run_id=%s is %s (%d/%d completed). %s%s%s%s "
		 "No new run started. Do not resubmit media or search source or memory.",
		 execution_text(record, "id"), execution_text(value, "status"),
		 execution_integer(value, "completed"), execution_integer(value, "total"),
		 *node ? "Bound node_id=" : "", node, *node ? ". " : "", action);
	return NB_ERR_BUSY;
}

/* A card stores one result per producing turn. Never dispatch a second direct
 * generation that would be discarded as a replay by run_record_document. */
static int execution_check_targets(cJSON *document, const cJSON *plan, const char *turn,
				   struct canvas_reference_error *error)
{
	const cJSON *steps = cJSON_GetObjectItemCaseSensitive(plan, "steps");
	for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (execution_done(step))
			continue;

		const char *id = execution_text(step, "node_id");
		const cJSON *node = execution_node(document, id);
		const cJSON *versions = cJSON_GetObjectItemCaseSensitive(node, "versions");
		for (const cJSON *version = versions ? versions->child : NULL; version;
		     version = version->next) {
			if (strcmp(execution_text(version, "turn_id"), turn))
				continue;

			if (error)
				snprintf(error->message, sizeof(error->message),
					 "canvas_run: node_ids includes %s already recorded in "
					 "this turn. Submit only remaining targets together.", id);

			return NB_ERR_EXISTS;
		}
	}

	return NB_OK;
}

int canvas_execution_submit(struct fcgi_bridge *bridge, struct session_store *store,
			    const char *session, const char *actor, const cJSON *request,
			    const char *turn, bool preview, char **out,
			    struct canvas_reference_error *error)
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
		if (!cJSON_Compare(original, request, true)) {
			if (error && turn)
				snprintf(error->message, sizeof(error->message),
					 "%s: request_id already identifies a different request. "
					 "Inspect view=runs. For the existing ready step use "
					 "canvas_run with the exact saved request.",
					 preview ? "canvas_plan" : "canvas_run");

			return NB_ERR_EXISTS;
		}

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
	rc = canvas_run_plan(bridge, actor, document, request, &plan);
	if (!rc)
		rc = execution_retry_plan(store, session, actor, document, request, plan);

	if (rc == MORPH_ERR_RETRY_BLOCKED && error) {
		snprintf(error->message, sizeof(error->message),
			 "Retry is blocked. Check the original step and resolve its blocker.");
		return NB_ERR_INVAL;
	}

	if (rc == NB_ERR_STALE && error)
		snprintf(error->message, sizeof(error->message),
			 "A saved dependency or variant changed. Inspect the board and start a new run.");

	if (!rc && !preview && turn)
		rc = execution_check_targets(document, plan, turn, error);

	if (!rc && !preview)
		rc = canvas_run_questions(document, plan, false);

	if (rc == NB_OK)
		rc = execution_models_validate(bridge, session, actor, document, plan, request,
					       preview, error);

	if (rc)
		return rc;

	if (preview) {
		*out = cJSON_PrintUnformatted(plan);
		return *out ? NB_OK : NB_ERR_NOMEM;
	}

	char *runs NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = canvas_active_runs(store, session, actor, &runs);
	if (rc)
		return rc;

	cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(runs);
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
	for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
		if (execution_active(cJSON_GetObjectItemCaseSensitive(item, "value")))
			return execution_busy(item, turn, error);
	}

	if (!cJSON_AddStringToObject(plan, "execution", "chat") ||
	    !cJSON_AddNumberToObject(plan, "submitted_at", (double)nb_time_now_ms()))
		return NB_ERR_NOMEM;

	return canvas_resource_put(store, session, actor, "run", id, "0", plan, out);
}

static bool execution_dependencies_known(const cJSON *steps)
{
	for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		const cJSON *dependencies = cJSON_GetObjectItemCaseSensitive(step, "dependencies");
		if (!cJSON_IsArray(dependencies))
			return false;

		for (const cJSON *dependency = dependencies->child; dependency;
		     dependency = dependency->next) {
			const char *id = cJSON_GetStringValue(dependency);
			if (!id || !*id || !execution_step(steps, id))
				return false;
		}
	}

	return true;
}

static const char *execution_blocker(const cJSON *steps, const cJSON *step)
{
	const cJSON *dependencies = cJSON_GetObjectItemCaseSensitive(step, "dependencies");
	for (const cJSON *dependency = dependencies ? dependencies->child : NULL; dependency;
	     dependency = dependency->next) {
		const cJSON *input = execution_step(steps, cJSON_GetStringValue(dependency));
		if (!input || !execution_done(input))
			return cJSON_GetStringValue(dependency);
	}

	return NULL;
}

static int execution_return(cJSON *record, char **out)
{
	*out = cJSON_PrintUnformatted(record);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

static int execution_complete(struct session_store *store, cJSON *record, const char *status,
			      const char *error)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	if (!execution_set(value, "status", status) || !execution_set(value, "error", error))
		return NB_ERR_NOMEM;

	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (!execution_terminal(step) && !execution_set(step, "status", status))
			return NB_ERR_NOMEM;
	}

	return execution_save(store, record);
}

static int execution_bind_once(struct session_store *store, const char *session, const char *actor,
			       const char *id, const char *turn, char **out)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_get(store, session, actor, "run", id, &json);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = json ? cJSON_Parse(json) : NULL;
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const char *bound = execution_text(value, "turn_id");
	if (rc || !turn || !*turn)
		return rc ? rc : NB_ERR_INVAL;

	if (*bound && strcmp(bound, turn))
		return NB_ERR_NOT_PERMITTED;

	if (!*bound) {
		if (!execution_set(value, "turn_id", turn) ||
		    !execution_set(value, "status", "running"))
			return NB_ERR_NOMEM;

		rc = execution_save(store, record);
	}

	return rc ? rc : execution_return(record, out);
}

int canvas_execution_bind(struct session_store *store, const char *session, const char *actor,
			  const char *id, const char *turn, char **out)
{
	for (int attempt = 0; attempt < 4; attempt++) {
		int rc = execution_bind_once(store, session, actor, id, turn, out);
		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
}

static int execution_title_input(const cJSON *value, nb_buf *intent)
{
	const cJSON *node;
	cJSON_ArrayForEach (node, cJSON_GetObjectItemCaseSensitive(value, "questions")) {
		if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(node, "target")))
			continue;

		if (!nb_buf_printf(intent, "%s: %s\n", execution_text(node, "modality"),
				   execution_text(node, "prompt")))
			return NB_ERR_NOMEM;

		const cJSON *edits = cJSON_GetObjectItemCaseSensitive(
			cJSON_GetObjectItemCaseSensitive(node, "settings"), "edits");
		for (const cJSON *edit = edits ? edits->child : NULL; edit; edit = edit->next) {
			if (!nb_buf_printf(intent, "%s\n", execution_text(edit, "label")))
				return NB_ERR_NOMEM;
		}

		if (intent->len >= 4096)
			break;
	}

	return nb_buf_ok(intent) ? NB_OK : NB_ERR_NOMEM;
}

int canvas_execution_chat_start(struct fcgi_bridge *bridge, struct session_store *store,
				const char *session, const char *actor, const char *id, char **out)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_get(store, session, actor, "run", id, &json);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = json ? cJSON_Parse(json) : NULL;
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	if (rc)
		return rc;

	if (*execution_text(value, "turn_id") || !execution_active(value))
		return execution_return(record, out);

	nb_buf prompt NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf display NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf title_input NB_CLEANUP(nb_buf_destroy) = {0};
	rc = execution_title_input(value, &title_input);
	if (rc)
		return rc;

	cJSON *summary NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(value, true);
	if (!summary)
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(summary, "questions");
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(summary, "steps");
	for (cJSON *step = steps ? steps->child : NULL; step; step = step->next)
		cJSON_DeleteItemFromObjectCaseSensitive(step, "follow_controls");

	char *plan NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(summary);
	if (!plan || !nb_buf_printf(&key, "canvas:%s", id) ||
	    !nb_buf_printf(&display, "Canvas request:\n%s", nb_buf_cstr(&title_input)) ||
	    !nb_buf_printf(
		    &prompt,
		    "Execute this Canvas request in this conversation. Chat is the only generation "
		    "executor. Inspect the nodes and connections with canvas_inspect. Use normal "
		    "generation tools and permissions. This run has already started. "
		    "Do not create another run or cancel to recover. Skip reused steps. "
		    "For one ready output with a matching model call canvas_run once, "
		    "copying the request object below unchanged including request_id. "
		    "Follow the returned input. Handle dispatch=direct in this turn. "
		    "Continue variant numbering "
		    "from the saved variant. Otherwise spawn_agent with canvas_run_id=\"%s\" and "
		    "canvas_node_id for each ready step. For text use fork_turns=none and "
		    "model_key (empty for default). Chat supplies exact inputs and records the "
		    "final text or generated asset automatically. Workers should not call "
		    "canvas_run again, search files or call canvas_result. Wait for completed upstream "
		    "outputs. Run independent branches in parallel within thread limits. "
		    "Respect terminal failures. Report the blocked branch without rewriting, "
		    "reassigning or investigating history. Continue only independent work. "
		    "Collect workers before finishing. Use a fresh worker for each variant.\n"
		    "Run plan:\n%s\n",
		    id, plan))
		return NB_ERR_NOMEM;

	cJSON *accepted NB_CLEANUP(cJSON_DeleteOwner) = NULL;

	rc = fcgi_bridge_start_key(bridge, actor, session, nb_buf_cstr(&prompt),
				   nb_buf_cstr(&display), nb_buf_cstr(&title_input),
				   nb_buf_cstr(&key), &accepted);
	if (rc) {
		if (rc != NB_ERR_TIMEOUT && rc != NB_ERR_CLOSED)
			execution_complete(store, record, "failed", nb_status_str(rc));

		return rc;
	}

	return canvas_execution_bind(store, session, actor, id, execution_text(accepted, "turn_id"),
				     out);
}

static int execution_progress_value(cJSON *record)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	int completed = 0;
	bool terminal = true, failed = false;
	for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (execution_done(step))
			completed++;

		terminal = terminal && execution_terminal(step);
		failed = failed || !strcmp(execution_text(step, "status"), "failed");
	}

	if (terminal && failed && !execution_set(value, "status", "failed"))
		return NB_ERR_NOMEM;

	/* The verified last result and release of run.active share one commit.
	 * Waiting for the owner to finish would block its next Canvas request. */
	if (terminal && completed > 0 && completed == execution_integer(value, "total") &&
	    completed == cJSON_GetArraySize(steps) &&
	    !strcmp(execution_text(value, "status"), "running") &&
	    (!execution_set(value, "status", "completed") || !execution_set(value, "error", "")))
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(value, "completed");
	if (!cJSON_AddNumberToObject(value, "completed", completed))
		return NB_ERR_NOMEM;

	return NB_OK;
}

static int execution_fail_branch(struct session_store *store, cJSON *record, cJSON *selected,
				 const char *code, const char *reason);

static int execution_task_once(struct fcgi_bridge *bridge, struct session_store *store,
			       const char *session, const struct tool_runtime_context *runtime,
			       const cJSON *request, bool complete, char **out,
			       struct canvas_reference_error *diagnostic)
{
	const char *actor = runtime->user_id;
	const char *id = execution_text(request, "run_id");
	const char *node_id = execution_text(request, "node_id");
	if (!runtime->turn_id || !*id || !*node_id)
		return NB_ERR_INVAL;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_get(store, session, actor, "run", id, &json);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = json ? cJSON_Parse(json) : NULL;
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	cJSON *step = NULL;
	for (cJSON *entry = steps ? steps->child : NULL; entry; entry = entry->next) {
		if (!strcmp(execution_text(entry, "node_id"), node_id))
			step = entry;
	}

	if (rc || !step)
		return rc ? rc : NB_ERR_NOT_FOUND;

	const char *revision = execution_text(request, "revision");
	if (*revision && strcmp(revision, execution_text(
		    cJSON_GetObjectItemCaseSensitive(value, "request"), "revision")))
		return NB_ERR_AGAIN;

	const cJSON *task = runtime->task;
	bool automatic = task != NULL;
	if (automatic &&
	    (strcmp(execution_text(task, "owner_turn"), execution_text(value, "turn_id")) ||
	     strcmp(id, execution_text(task, "run_id")) ||
	     strcmp(node_id, execution_text(task, "node_id"))))
		return NB_ERR_NOT_PERMITTED;

	const char *agent = runtime->agent_id ? runtime->agent_id : "/root";
	bool owned = !strcmp(execution_text(step, "turn_id"), runtime->turn_id) &&
		     !strcmp(execution_text(step, "agent_id"), agent);
	if (complete && owned && execution_done(step) &&
	    !strcmp(execution_text(value, "status"), "completed"))
		return execution_return(record, out);

	if (strcmp(execution_text(value, "status"), "running"))
		return NB_ERR_STALE;

	if (!strcmp(execution_text(step, "status"), "failed"))
		return NB_ERR_STALE;

	if (!strcmp(execution_text(step, "status"), "cancelled"))
		return NB_ERR_CANCELLED;

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	rc = canvas_board_get(store, session, actor, &board);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = rc ? NULL : cJSON_Parse(board.document);
	cJSON *node = execution_node(document, node_id);
	if (rc || !node)
		return rc ? rc : NB_ERR_NOT_FOUND;

	if (strcmp(board.role, "owner"))
		return NB_ERR_NOT_PERMITTED;

	bool frozen_dependencies = execution_dependencies_known(steps);
	if (!frozen_dependencies && !complete)
		return NB_ERR_UNSUPPORTED;

	const char *blocker = frozen_dependencies ? execution_blocker(steps, step) : NULL;
	if (blocker) {
		if (diagnostic)
			snprintf(diagnostic->message, sizeof(diagnostic->message),
				 "Dependency %s is not ready. Complete it before starting this "
				 "step. Do not retry until its status changes.", blocker);

		return NB_ERR_IN_PROGRESS;
	}

	if (cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(node, "versions")) >= 300 &&
	    !complete)
		return NB_ERR_RANGE;

	if (complete) {
		if (!owned) {
			if (diagnostic)
				snprintf(diagnostic->message, sizeof(diagnostic->message),
					 "canvas_result: this turn does not own the step. "
					 "For one pending output use canvas_run with the "
					 "original request first. Leave assigned steps to "
					 "their workers.");

			return NB_ERR_NOT_PERMITTED;
		}

		if (execution_done(step) || !strcmp(execution_text(step, "status"), "pending"))
			return execution_return(record, out);

		const char *asset = execution_text(request, "asset_id");
		const char *text = execution_text(request, "text");
		bool text_step = !strcmp(execution_text(node, "modality"), "text");
		if (text_step ? !*text : (!*asset && !automatic))
			return NB_ERR_INVAL;

		struct fcgi_canvas_board before NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
		char *prepared NB_CLEANUP(nb_charp_cleanup) = NULL;
		rc = canvas_run_prepare(store, session, actor, node_id, runtime->turn_id, text,
			execution_text(step, "fingerprint"), asset, step, &before, &prepared);
		if (rc)
			return rc;

		cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(prepared);
		if (!saved)
			return NB_ERR_NOMEM;

		bool stale = !strcmp(execution_text(execution_node(saved, node_id), "status"),
			"stale");
		if (!stale) {
			cJSON_DeleteItemFromObjectCaseSensitive(step, "verify_until");
			int variant = execution_integer(step, "variant") + 1;
			if (!execution_set(step, "status",
				variant < execution_integer(step, "variant_total")
					? "pending" : "completed"))
				return NB_ERR_NOMEM;

			cJSON_DeleteItemFromObjectCaseSensitive(step, "variant");
			if (!cJSON_AddNumberToObject(step, "variant", variant))
				return NB_ERR_NOMEM;

			rc = execution_progress_value(record);
		}

		char *committed NB_CLEANUP(nb_charp_cleanup) = NULL;
		if (!rc)
			rc = canvas_run_commit_result(store, session, actor, id,
				execution_text(record, "revision"), value, before.revision,
				prepared, &committed);

		if (rc)
			return rc;

		events_publish(store, session, "canvas.run.updated", committed);
		if (stale)
			return NB_ERR_STALE;

		*out = nb_charp_steal(&committed);
		return NB_OK;
	}

	if (automatic && execution_done(step))
		return NB_ERR_EXISTS;

	if (execution_done(step) || (owned && !strcmp(execution_text(step, "status"), "running")))
		return execution_return(record, out);

	if (!strcmp(execution_text(step, "status"), "running") ||
	    (execution_integer(step, "variant") && owned))
		return NB_ERR_BUSY;

	rc = canvas_run_check_inputs(bridge, actor, document, steps, step);
	char definition[65], fingerprint[65];
	if (!rc)
		rc = canvas_run_definition(document, node_id, definition);

	if (!rc && strcmp(definition, execution_text(step, "definition"))) {
		char fixed[65];
		const cJSON *controls = cJSON_GetObjectItemCaseSensitive(step, "follow_controls");
		rc = canvas_run_fixed_inputs(document, node_id, fixed);
		if (rc || !controls || execution_integer(step, "variant") ||
		    strcmp(execution_text(step, "status"), "pending") ||
		    strcmp(fixed, execution_text(step, "fixed_inputs")))
			rc = rc ? rc : NB_ERR_STALE;
		else if (!execution_set(step, "definition", definition))
			return NB_ERR_NOMEM;
	}

	if (rc == NB_ERR_STALE && automatic) {
		int failure = execution_fail_branch(store, record, step, "inputs_changed",
			"Canvas inputs changed. Inspect the board and retry this branch.");
		return failure ? failure : rc;
	}

	if (!rc)
		rc = canvas_run_fingerprint(document, node_id, fingerprint);

	if (rc || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(node, "locked")))
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	for (const cJSON *other = steps->child; other; other = other->next) {
		if (other != step && !strcmp(execution_text(other, "status"), "running") &&
		    !strcmp(execution_text(other, "turn_id"), runtime->turn_id) &&
		    !strcmp(execution_text(other, "agent_id"), agent))
			return NB_ERR_BUSY;
	}

	const cJSON *original_request = cJSON_GetObjectItemCaseSensitive(value, "request");
	if (runtime->agent_depth <= 0 || !strcmp(agent, "/root")) {
		if (!automatic || strcmp(runtime->turn_id, execution_text(value, "turn_id")) ||
		    execution_integer(value, "total") - execution_integer(value, "completed") != 1)
			return NB_ERR_NOT_PERMITTED;
	}

	if (!strcmp(execution_text(node, "modality"), "text")) {
		const char *key = execution_text(cJSON_GetObjectItemCaseSensitive(node, "settings"),
						"model_key");
		rc = tool_model_check_text(runtime, key);
		if (rc)
			return rc;
	}

	cJSON *variant_node NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(node, true);
	cJSON *settings = cJSON_GetObjectItemCaseSensitive(variant_node, "settings");
	if (!settings)
		settings = cJSON_AddObjectToObject(variant_node, "settings");

	if (!settings)
		return NB_ERR_NOMEM;

	cJSON *controls = cJSON_GetObjectItemCaseSensitive(step, "follow_controls");
	if (controls) {
		struct canvas_reference_error message = {0};
		rc = canvas_run_follow(bridge, actor, document, variant_node, controls,
			original_request, false, diagnostic ? diagnostic : &message);
		if (rc)
			return rc;

		cJSON *choice NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!choice || !cJSON_AddItemReferenceToObject(choice, "controls",
							      controls))
			return NB_ERR_NOMEM;

		rc = execution_settings_validate(document, variant_node, choice, diagnostic);
		if (rc)
			return rc;
	}

	int count = execution_integer(settings, "count");
	if (!count)
		count = 1;

	if (runtime->agent_depth <= 0 && count != 1)
		return NB_ERR_NOT_PERMITTED;

	cJSON_DeleteItemFromObjectCaseSensitive(settings, "count");
	cJSON_AddNumberToObject(settings, "count", 1);
	cJSON *seed = cJSON_GetObjectItemCaseSensitive(settings, "seed");
	if (seed) {
		double selected_seed = seed->valuedouble + execution_integer(step, "variant");
		if (selected_seed > 2147483647)
			return NB_ERR_RANGE;

		cJSON_SetNumberValue(seed, selected_seed);
	}

	char *input NB_CLEANUP(nb_charp_cleanup) = NULL;
	cJSON *contract NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = canvas_run_input(bridge, actor, document, variant_node, original_request, &input,
			      &contract);
	if (rc)
		return rc;

	const char *const reset[] = {
		"input", "settings", "variant_total", "contract", "tool_call_ids"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(reset); index++)
		cJSON_DeleteItemFromObjectCaseSensitive(step, reset[index]);

	cJSON_DeleteItemFromObjectCaseSensitive(step, "automatic");
	if ((automatic && !cJSON_AddTrueToObject(step, "automatic")) ||
	    !execution_set(step, "input", input) ||
	    !execution_set(step, "prompt", execution_text(node, "prompt")) ||
	    !execution_set(step, "fingerprint", fingerprint) ||
	    !execution_set(step, "status", "running") ||
	    !execution_set(step, "turn_id", runtime->turn_id) ||
	    !execution_set(step, "agent_id", agent) ||
	    !cJSON_AddNumberToObject(step, "variant_total", count) ||
	    !cJSON_AddItemToObject(step, "contract", cJSON_Duplicate(contract, true)) ||
	    !cJSON_AddArrayToObject(step, "tool_call_ids") ||
	    !cJSON_AddItemToObject(step, "settings", cJSON_Duplicate(settings, true)))
		return NB_ERR_NOMEM;

	rc = execution_save(store, record);
	return rc ? rc : execution_return(record, out);
}

int canvas_execution_task(struct fcgi_bridge *bridge, struct session_store *store,
			  const char *session, const struct tool_runtime_context *runtime,
			  const cJSON *request, bool complete, char **out,
			  struct canvas_reference_error *diagnostic)
{
	for (int attempt = 0; attempt < 4; attempt++) {
		int rc = execution_task_once(bridge, store, session, runtime, request, complete,
					     out, diagnostic);
		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
}

/* End an unsuccessful branch without cancelling independent Chat workers.
 * Steps are stored in dependency order. Never overwrite a newer owner. */
static int execution_fail_branch(struct session_store *store, cJSON *record, cJSON *selected,
				 const char *code, const char *reason)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	bool terminal = true;
	for (cJSON *step = steps->child; step; step = step->next) {
		if (execution_terminal(step))
			continue;

		const cJSON *deps = cJSON_GetObjectItemCaseSensitive(step, "dependencies");
		bool failed = step == selected;
		bool restricted = false;
		for (const cJSON *dep = deps ? deps->child : NULL; dep; dep = dep->next) {
			const cJSON *source = execution_step(steps, cJSON_GetStringValue(dep));
			if (!strcmp(execution_text(source, "status"), "failed")) {
				failed = true;
				if (*execution_text(source, "retry"))
					restricted = true;
			}
		}

		if (!failed) {
			terminal = false;
			continue;
		}

		if (!execution_set(step, "status", "failed") ||
		    !execution_set(step, "error_code", step == selected ? code :
				   restricted ? "dependency_blocked" : "dependency_failed") ||
		    (restricted && !execution_set(step, "retry", "never")) ||
		    !execution_set(step, "error", step == selected ? reason :
				"An upstream step failed. Retry after restoring its output."))
			return NB_ERR_NOMEM;
	}

	if (terminal)
		return execution_complete(store, record, "failed", reason);

	return execution_save(store, record);
}

int canvas_execution_check_spawn(struct session_store *store,
				 const struct tool_runtime_context *parent, const char *id,
				 const char *target, const char **diagnostic)
{
	char session[64];
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_tool_session(store, parent, session);
	if (!rc)
		rc = canvas_resource_get(store, session, parent->user_id, "run", id, &json);

	if (rc)
		return rc;

	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	const cJSON *step = execution_step(steps, target);
	if (!step || strcmp(execution_text(value, "turn_id"), parent->turn_id) ||
	    strcmp(execution_text(value, "status"), "running")) {
		*diagnostic = "spawn_agent: check canvas_run_id and canvas_node_id "
			      "against the current Chat run.";
		return NB_ERR_NOT_PERMITTED;
	}

	if (strcmp(execution_text(step, "status"), "pending")) {
		*diagnostic = "spawn_agent: this Canvas step is already assigned or closed. "
			      "Check existing results before requesting another output.";
		return NB_ERR_BUSY;
	}

	if (!strcmp(execution_text(step, "dispatch"), "direct")) {
		*diagnostic = "spawn_agent: use canvas_run with the original request "
			      "for this single media output.";
		return NB_ERR_INVAL;
	}

	if (execution_blocker(steps, step)) {
		*diagnostic = "spawn_agent: wait for upstream Canvas results before dispatch.";
		return NB_ERR_IN_PROGRESS;
	}

	return NB_OK;
}

int canvas_execution_dispatch(struct fcgi_bridge *bridge, struct session_store *store,
			      const struct tool_runtime_context *runtime, nb_buf *input)
{
	const cJSON *task = runtime->task;
	const char *node = execution_text(task, "node_id");
	char session[64];
	int rc = canvas_tool_session(store, runtime, session);
	if (rc)
		return rc;

	struct permission_policy policy = {0};
	if (!*execution_text(task, "run_id") || !*node || !*execution_text(task, "owner_turn") ||
	    !runtime->turn_id || !*runtime->turn_id)
		return NB_ERR_INVAL;

	if (!runtime->permission_context ||
	    tool_context_get_permission_policy(runtime->permission_context, &policy) ||
	    policy.access == PERMISSION_READ_ONLY)
		return NB_ERR_NOT_PERMITTED;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	struct canvas_reference_error diagnostic = {0};
	rc = canvas_execution_task(bridge, store, session, runtime, task, false, &json,
				   &diagnostic);
	if (rc) {
		if (!nb_buf_append_cstr(input, *diagnostic.message ? diagnostic.message :
			rc == NB_ERR_NOT_PERMITTED ?
			"Check the owning turn, selected model, variant count and permissions. "
			"Delegate separate variants to fresh workers with the configured model." :
			rc == NB_ERR_STALE ?
			"Canvas inputs changed. Inspect the run before resubmitting." :
			"Canvas dispatch failed. Inspect the run and its dependencies."))
			return NB_ERR_NOMEM;

		return rc;
	}

	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const cJSON *step = execution_step(cJSON_GetObjectItemCaseSensitive(value, "steps"),
					  node);
	if (!step || strcmp(execution_text(step, "turn_id"), runtime->turn_id))
		return NB_ERR_STATE;

	const cJSON *contract = cJSON_GetObjectItemCaseSensitive(step, "contract");
	if (runtime->agent_depth == 0 && *execution_text(contract, "tool"))
		return nb_buf_printf(input,
			"Chat already bound this Canvas step. Use the exact parameters below "
			"once. Chat saves the result "
			"when this turn ends. To continue with other targets in this turn, "
			"first inspect view=assets and record this ready asset with canvas_result "
			"using run_id, node_id and asset_id. Inspect the new revision and submit "
			"only remaining targets together. Do not search files. Retry only when "
			"the media tool reports a refused request and advises a slower retry.\n%s",
			execution_text(step, "input")) ? NB_OK : NB_ERR_NOMEM;

	return nb_buf_printf(input,
		"Chat already bound this Canvas step. Do not run it again or edit the "
		"board. For text return the complete work as your final answer. For media "
		"use the exact parameters below once. Retry only when the media tool reports "
		"a refused request and advises a slower retry. Chat saves the result. "
		"Do not search for files or call canvas_result unless choosing among outputs.\n%s",
		execution_text(step, "input")) ? NB_OK : NB_ERR_NOMEM;
}

/* An assigned worker already has a trusted run ID. Direct Chat calls have
 * no assignment and must also check for other active work in this session. */
static int execution_records(struct session_store *store, const char *session,
			     const struct tool_runtime_context *runtime, bool active, cJSON **out)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	const char *id = execution_text(runtime->task, "run_id");
	int rc = *id ? canvas_resource_get(store, session, runtime->user_id, "run", id, &json)
		     : active ? canvas_active_runs(store, session, runtime->user_id, &json)
		     : canvas_resource_list(store, session, runtime->user_id, "run", &json);
	if (rc)
		return rc;

	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	if (!data)
		return NB_ERR_NOMEM;

	if (!*id) {
		*out = cJSON_DetachItemFromObjectCaseSensitive(data, "items");
		return *out ? NB_OK : NB_ERR_PROTOCOL;
	}

	*out = cJSON_CreateArray();
	if (!*out || !cJSON_AddItemToArray(*out, data))
		return NB_ERR_NOMEM;

	data = NULL;
	return NB_OK;
}

void canvas_approval_source(struct session_store *store, const char *session,
			    const char *user, cJSON *request)
{
	const char *agent = execution_text(request, "agent_id");
	const char *turn = execution_text(request, "source_turn_id");
	if (!*agent || !*turn)
		return;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (canvas_active_runs(store, session, user, &json))
		return;

	cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
	for (const cJSON *run = items ? items->child : NULL; run; run = run->next) {
		const cJSON *value = cJSON_GetObjectItemCaseSensitive(run, "value");
		const cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
		for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
			if (!strcmp(execution_text(step, "status"), "running") &&
			    !strcmp(execution_text(step, "turn_id"), turn) &&
			    !strcmp(execution_text(step, "agent_id"), agent)) {
				execution_set(request, "canvas_node_id", execution_text(step, "node_id"));
				return;
			}
		}
	}
}

static int execution_finish_once(struct fcgi_bridge *bridge, struct session_store *store,
				 const char *session, const struct tool_runtime_context *runtime,
				 const char *answer, int64_t *deadline,
				 const struct react_step *observations)
{
	cJSON *items NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = execution_records(store, session, runtime, true, &items);
	if (rc)
		return rc;

	for (cJSON *record = items ? items->child : NULL; record; record = record->next) {
		cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
		if (strcmp(execution_text(value, "status"), "running"))
			continue;

		cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
		for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
			if (strcmp(execution_text(step, "status"), "running") ||
			    !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(step, "automatic")) ||
			    strcmp(execution_text(step, "turn_id"), runtime->turn_id) ||
			    strcmp(execution_text(step, "agent_id"), runtime->agent_id))
				continue;

			const char *id = execution_text(record, "id");
			const char *node = execution_text(step, "node_id");
			struct tool_runtime_context bound = *runtime;
			cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (!request || !cJSON_AddStringToObject(request, "run_id", id) ||
			    !cJSON_AddStringToObject(request, "node_id", node) ||
			    !cJSON_AddStringToObject(request, "owner_turn",
						     execution_text(value, "turn_id")) ||
			    !cJSON_AddStringToObject(request, "text", answer ? answer : ""))
				return NB_ERR_NOMEM;

			const cJSON *calls = cJSON_GetObjectItemCaseSensitive(step, "tool_call_ids");
			const char *call = cJSON_GetStringValue(cJSON_GetArrayItem(calls, 0));
			const cJSON *contract = cJSON_GetObjectItemCaseSensitive(step, "contract");
			int failure = NB_OK;
			struct tool_failure detail = {0};
			for (const struct react_step *obs = observations; obs; obs = obs->next) {
				if (obs->type != REACT_STEP_OBSERVATION || !obs->tool_name ||
				    strcmp(obs->tool_name, execution_text(contract, "tool")) ||
				    (call && (!obs->tool_call_id || strcmp(call, obs->tool_call_id))))
					continue;

				failure = obs->error_code;
				detail = obs->failure;
				if (call)
					break;
			}

			/* Media provenance is independent of the final text response.
			 * A cancelled turn must never publish late output. */
			bool cancelled = runtime->http.cancel_token &&
				nb_cancel_requested(runtime->http.cancel_token);
			char *out NB_CLEANUP(nb_charp_cleanup) = NULL;
			bound.task = request;
			rc = !cancelled && (answer || call) ?
				canvas_execution_task(bridge, store, session, &bound, request,
						      true, &out, NULL) : NB_ERR_CANCELLED;
			if (!rc || rc == NB_ERR_AGAIN)
				return rc;

			/* Give normal artifact delivery a short grace period, then let
			 * the existing run observer reconcile late events after restart. */
			if (rc == NB_ERR_NOT_FOUND && call && !failure) {
				if (nb_time_monotonic_ms() < *deadline)
					return NB_ERR_IN_PROGRESS;

				if (!cJSON_GetObjectItemCaseSensitive(step, "verify_until") &&
				    !cJSON_AddNumberToObject(step, "verify_until",
							     (double)nb_time_now_ms() + 60000))
					return NB_ERR_NOMEM;

				int pending = execution_save(store, record);
				if (!pending)
					*deadline = 0;

				return pending ? pending : NB_ERR_IN_PROGRESS;
			}

			const char *code = "output_missing";
			const char *reason = "No verified output was retained. Check existing assets.";
			const char *phase = guardrail_media_phase(detail.phase);
			if ((*phase && !execution_set(step, "phase", phase)) ||
			    (*detail.field && !execution_set(step, "field", detail.field)))
				return NB_ERR_NOMEM;

			if (tool_failure_is_limit(detail.kind) ||
			    detail.kind == TOOL_FAILURE_LIMIT_EXHAUSTED) {
				code = guardrail_failure_code(detail.kind);
				reason = "Provider limit reached. Retry this step later with fewer "
					 "simultaneous requests.";
				if (!execution_set(step, "provider_code", detail.provider_code))
					return NB_ERR_NOMEM;
			} else if (tool_failure_stops_generation(detail.kind) &&
			    failure != NB_ERR_PERMISSION && failure != NB_ERR_NOT_PERMITTED) {
				code = guardrail_failure_code(detail.kind);
				reason = guardrail_media_guidance(&detail);
				const char *retry = detail.kind == TOOL_FAILURE_PENDING
					? "query_only" :
					detail.kind == TOOL_FAILURE_ENDPOINT_CLOSED ?
					"change_model" : "never";
				if (!execution_set(step, "retry", retry) ||
				    !execution_set(step, "provider_code", detail.provider_code) ||
				    !execution_set(step, "stage", detail.stage))
					return NB_ERR_NOMEM;
			} else if (failure == NB_ERR_PERMISSION || failure == NB_ERR_NOT_PERMITTED) {
				code = "permission_denied";
				if (!execution_set(step, "retry", "never"))
					return NB_ERR_NOMEM;

				reason = "Generation permission was denied. Check the approval decision.";
				rc = NB_ERR_PERMISSION;
			} else if (detail.kind == TOOL_FAILURE_PREPARATION ||
				   detail.kind == TOOL_FAILURE_CORRECTABLE) {
				code = guardrail_failure_code(detail.kind);
				reason = guardrail_media_guidance(&detail);
				if (!execution_set(step, "provider_code", detail.provider_code))
					return NB_ERR_NOMEM;
			} else if (failure) {
				code = "generation_failed";
				reason = "Generation failed. Check the provider job before retrying.";
			} else if (rc == NB_ERR_STALE) {
				code = "inputs_changed";
				reason = "Inputs changed. Check retained versions before retrying.";
			} else if (rc == NB_ERR_CANCELLED) {
				code = "turn_stopped";
				reason = "Chat stopped before the output was recorded.";
			}

			int saved = execution_fail_branch(store, record, step, code, reason);
			/* A recorded refusal completes this assignment. The owner can
			 * collect other steps and report the failed one in Chat. */
			if (!cancelled && failure && tool_failure_stops_generation(detail.kind) &&
			    (rc == NB_ERR_NOT_FOUND || (!call && rc == NB_ERR_CANCELLED)))
				return saved;

			return saved ? saved : rc;
		}
	}

	return NB_OK;
}

int canvas_execution_finish(struct fcgi_bridge *bridge, struct session_store *store,
			    const struct tool_runtime_context *runtime, const char *answer,
			    const struct react_step *observations)
{
	char session[64];
	int rc = canvas_tool_session(store, runtime, session);
	if (rc)
		return rc;

	int64_t deadline = nb_time_monotonic_ms() + 3000;
	int conflicts = 0;
	do {
		if (runtime->http.cancel_token && nb_cancel_requested(runtime->http.cancel_token))
			answer = NULL;

		rc = execution_finish_once(bridge, store, session, runtime, answer, &deadline,
					   observations);
		if (rc == NB_ERR_IN_PROGRESS) {
			if (!deadline)
				return rc;

			if (nb_time_monotonic_ms() >= deadline + 1000)
				return NB_ERR_TIMEOUT;

			nb_time_sleep_ms(100);
		} else if (rc != NB_ERR_AGAIN || ++conflicts >= 4)
			return rc;
	} while (true);
}

static int execution_validate_once(struct session_store *store,
				   const struct tool_runtime_context *runtime,
				   const char *tool, const cJSON *parameters, bool authorized)
{
	char session[64];
	int rc = canvas_tool_session(store, runtime, session);
	if (rc)
		return rc;

	cJSON *items NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = execution_records(store, session, runtime, false, &items);
	if (rc)
		return rc;

	const char *agent = runtime->agent_id ? runtime->agent_id : "/root";
	bool closed = false;
	for (cJSON *record = items ? items->child : NULL; record; record = record->next) {
		cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
		cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
		for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
			if (strcmp(execution_text(step, "turn_id"), runtime->turn_id) ||
			    strcmp(execution_text(step, "agent_id"), agent))
				continue;

			/* A prior direct run may share the owner and even the timestamp
			 * of the active one. Its contract cannot authorize another call. */
			if (!runtime->task && !execution_active(value)) {
				closed = true;
				continue;
			}

			if (strcmp(execution_text(step, "status"), "running") ||
			    strcmp(execution_text(value, "status"), "running"))
				return NB_ERR_CANCELLED;

			rc = canvas_run_contract_validate(
				cJSON_GetObjectItemCaseSensitive(step, "contract"), tool,
				parameters);
			if (rc)
				return rc;

			cJSON *calls = cJSON_GetObjectItemCaseSensitive(step, "tool_call_ids");
			/* Only a trusted refusal for the exact previous call permits a
			 * replacement. Recheck the contract and revision on every attempt. */
			if (cJSON_GetArraySize(calls)) {
				const char *previous = cJSON_GetStringValue(calls->child);
				if (cJSON_GetArraySize(calls) != 1 || !previous ||
				    !runtime->tool_call_id ||
				    !strcmp(previous, runtime->tool_call_id) ||
				    (authorized && (!runtime->target ||
						    !runtime->target->limit_retries)) ||
				    !guardrail_submission_refused(runtime->recovery,
						execution_text(record, "id"),
						execution_text(step, "node_id"), previous))
					return NB_ERR_EXISTS;
			}

			if (!authorized && runtime->target) {
				struct tool_target *target = runtime->target;
				if (nb_str_copy_to(nb_str_from_cstr(execution_text(record, "id")),
						   target->workflow, sizeof(target->workflow)) ||
				    nb_str_copy_to(nb_str_from_cstr(execution_text(step, "node_id")),
						   target->node, sizeof(target->node)))
					return NB_ERR_RANGE;

				return guardrail_fingerprint("prompt", execution_text(step, "prompt"),
							     target->prompt_hash);
			}

			if (!authorized)
				return NB_OK;

			if (!strcmp(tool, "img_gen")) {
				const cJSON *settings =
					cJSON_GetObjectItemCaseSensitive(step, "settings");
				const char *hash = execution_text(settings, "source_sha256");
				const cJSON *width = cJSON_GetObjectItemCaseSensitive(
					settings, "source_width");
				const cJSON *height = cJSON_GetObjectItemCaseSensitive(
					settings, "source_height");
				struct tool_image_source *source = runtime->image_source;
				if (!source || (width && !height) || (height && !width))
					return NB_ERR_INVAL;

				if (nb_str_copy_to(nb_str_from_cstr(hash), source->sha256,
						   sizeof(source->sha256)))
					return NB_ERR_RANGE;

				source->width = width ? width->valueint : 0;
				source->height = height ? height->valueint : 0;
			}

			if (!calls || !runtime->tool_call_id || !*runtime->tool_call_id)
				return NB_ERR_INVAL;

			cJSON_DeleteItemFromArray(calls, 0);
			if (!cJSON_AddItemToArray(calls, cJSON_CreateString(runtime->tool_call_id)))
				return NB_ERR_NOMEM;

			return execution_save(store, record);
		}

		if (runtime->task || execution_active(value))
			return NB_ERR_NOT_PERMITTED;
	}

	return closed ? NB_ERR_CANCELLED : NB_OK;
}

int canvas_execution_validate_call(struct session_store *store,
				   const struct tool_runtime_context *runtime,
				   const char *tool, const char *input, bool authorized)
{
	if (!runtime || !runtime->turn_id || !tool ||
	    (strcmp(tool, "img_gen") && strcmp(tool, "vid_gen") &&
	     strcmp(tool, "vid_depth") && strcmp(tool, "audio_gen")))
		return NB_OK;

	cJSON *parameters NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(input);
	if (!cJSON_IsObject(parameters))
		return NB_ERR_INVAL;

	for (int attempt = 0; attempt < 4; attempt++) {
		int rc = execution_validate_once(store, runtime, tool, parameters, authorized);
		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
}

int canvas_execution_cancel(struct fcgi_bridge *bridge, struct session_store *store,
			    const char *session, const char *actor, const char *id, char **out)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_get(store, session, actor, "run", id, &json);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = json ? cJSON_Parse(json) : NULL;
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	if (rc)
		return rc;

	if (execution_active(value)) {
		struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
		rc = canvas_board_get(store, session, actor, &board);
		if (rc || strcmp(board.role, "owner"))
			return rc ? rc : NB_ERR_NOT_PERMITTED;

		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!params ||
		    !cJSON_AddStringToObject(params, "turn_id", execution_text(value, "turn_id")))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_action(bridge, actor, session, "cancel", params);
		if (rc && rc != NB_ERR_STALE)
			return rc;

		if (!execution_set(value, "status", "cancelling"))
			return NB_ERR_NOMEM;

		rc = execution_save(store, record);
	}

	return rc ? rc : execution_return(record, out);
}

static bool execution_id_contains(const cJSON *ids, const char *id)
{
	for (const cJSON *entry = ids ? ids->child : NULL; entry; entry = entry->next) {
		const char *text = cJSON_GetStringValue(entry);
		if (text && !strcmp(text, id))
			return true;
	}

	return false;
}

static int execution_cancel_step_once(struct fcgi_bridge *bridge, struct session_store *store,
				      const char *session, const char *actor, const char *id,
				      const char *node_id, const char *caller_turn, char **out)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_get(store, session, actor, "run", id, &json);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = json ? cJSON_Parse(json) : NULL;
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	cJSON *selected = NULL;
	if (rc)
		return rc;

	for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (!strcmp(execution_text(step, "node_id"), node_id))
			selected = step;
	}

	if (!selected)
		return NB_ERR_NOT_FOUND;

	if (execution_terminal(selected))
		return execution_return(record, out);

	if (strcmp(execution_text(value, "status"), "running"))
		return NB_ERR_STALE;

	if (!execution_dependencies_known(steps))
		return NB_ERR_UNSUPPORTED;

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	rc = canvas_board_get(store, session, actor, &board);
	if (rc || strcmp(board.role, "owner"))
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	cJSON *ids NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!ids || !cJSON_AddItemToArray(ids, cJSON_CreateString(node_id)))
		return NB_ERR_NOMEM;

	for (int pass = 0; pass < 300; pass++) {
		int before = cJSON_GetArraySize(ids);
		for (const cJSON *step = steps->child; step; step = step->next) {
			const char *target = execution_text(step, "node_id");
			const cJSON *dependencies =
				cJSON_GetObjectItemCaseSensitive(step, "dependencies");
			for (const cJSON *dependency = dependencies->child; dependency;
			     dependency = dependency->next) {
				if (execution_id_contains(ids, dependency->valuestring) &&
				    !execution_id_contains(ids, target) &&
				    !cJSON_AddItemToArray(ids, cJSON_CreateString(target)))
					return NB_ERR_NOMEM;
			}
		}

		if (before == cJSON_GetArraySize(ids))
			break;
	}

	const char *agent = execution_text(selected, "agent_id");
	if (caller_turn) {
		/* A model may stop a branch, never the whole run or its own turn.
		 * The authenticated UI can still explicitly stop either. */
		if (strcmp(caller_turn, execution_text(value, "turn_id")) ||
		    !strcmp(agent, "/root"))
			return NB_ERR_NOT_PERMITTED;

		bool independent = false;
		for (const cJSON *step = steps->child; step; step = step->next) {
			if (!execution_terminal(step) &&
			    !execution_id_contains(ids, execution_text(step, "node_id")))
				independent = true;
		}

		if (!independent)
			return NB_ERR_NOT_PERMITTED;
	}

	if (!strcmp(execution_text(selected, "status"), "running")) {
		if (!*agent || !strcmp(agent, "/root"))
			return NB_ERR_UNSUPPORTED;

		for (const cJSON *step = steps->child; step; step = step->next) {
			const char *other = execution_text(step, "agent_id");
			if (!execution_terminal(step) && !strncmp(other, agent, strlen(agent)) &&
			    other[strlen(agent)] == '/' &&
			    !execution_id_contains(ids, execution_text(step, "node_id")))
				return NB_ERR_UNSUPPORTED;
		}

		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!params || !cJSON_AddStringToObject(params, "agent_id", agent) ||
		    !cJSON_AddStringToObject(params, "turn_id",
					   execution_text(selected, "turn_id")))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_session_request(bridge, actor, session, "agent.interrupt",
					 params, NULL);
		if (rc && rc != NB_ERR_STALE)
			return rc;
	}

	for (cJSON *step = steps->child; step; step = step->next) {
		if (!execution_terminal(step) &&
		    execution_id_contains(ids, execution_text(step, "node_id")) &&
		    (!execution_set(step, "status", "cancelled") ||
		     !execution_set(step, "error",
			"This branch was stopped. Completed outputs remain available.")))
			return NB_ERR_NOMEM;
	}

	rc = execution_save(store, record);
	return rc ? rc : execution_return(record, out);
}

int canvas_execution_cancel_step(struct fcgi_bridge *bridge, struct session_store *store,
				 const char *session, const char *actor, const char *id,
				 const char *node_id, const char *caller_turn, char **out)
{
	if (!node_id || !*node_id)
		return NB_ERR_INVAL;

	for (int attempt = 0; attempt < 4; attempt++) {
		int rc = execution_cancel_step_once(bridge, store, session, actor, id,
						   node_id, caller_turn, out);
		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
}

/* Reconcile only previously authorized output. Never run a model here. */
int canvas_execution_reconcile(struct fcgi_bridge *bridge, struct session_store *store,
			       cJSON *record)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	if (strcmp(execution_text(value, "status"), "running"))
		return NB_OK;

	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	bool pending = false;
	for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		const cJSON *until = cJSON_GetObjectItemCaseSensitive(step, "verify_until");
		if (!cJSON_IsNumber(until) || strcmp(execution_text(step, "status"), "running"))
			continue;

		cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!request ||
		    !cJSON_AddStringToObject(request, "run_id", execution_text(record, "id")) ||
		    !cJSON_AddStringToObject(request, "node_id", execution_text(step, "node_id")) ||
		    !cJSON_AddStringToObject(request, "owner_turn", execution_text(value, "turn_id")))
			return NB_ERR_NOMEM;

		struct tool_runtime_context runtime = {
			.user_id = execution_text(record, "author"),
			.turn_id = execution_text(step, "turn_id"),
			.agent_id = execution_text(step, "agent_id"),
			.task = request,
		};
		char *out NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = canvas_execution_task(bridge, store, execution_text(record, "session_id"),
					       &runtime, request, true, &out, NULL);
		if (!rc || rc == NB_ERR_AGAIN)
			return NB_ERR_IN_PROGRESS;

		if ((double)nb_time_now_ms() < until->valuedouble && rc != NB_ERR_STALE) {
			pending = true;
			continue;
		}

		int saved = execution_fail_branch(store, record, step,
			rc == NB_ERR_STALE ? "inputs_changed" : "output_timeout",
			"Output could not be verified. Check existing assets before resubmitting.");
		return saved ? saved : NB_ERR_IN_PROGRESS;
	}

	return pending ? NB_ERR_IN_PROGRESS : NB_OK;
}

static int execution_observe(struct canvas_execution *service, cJSON *record)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const char *turn = execution_text(value, "turn_id");
	if (!*turn) {
		/* Recover a lost Chat acceptance by key; never start work from this observer. */
		if (!strcmp(execution_text(value, "execution"), "chat")) {
			nb_buf key NB_CLEANUP(nb_buf_cleanup) = {0};
			cJSON *query NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			cJSON *accepted NB_CLEANUP(cJSON_DeleteOwner) = NULL;
			if (!query ||
			    !nb_buf_printf(&key, "canvas:%s", execution_text(record, "id")) ||
			    !cJSON_AddStringToObject(query, "idempotency_key", nb_buf_cstr(&key)))
				return NB_ERR_NOMEM;

			int rc = fcgi_bridge_session_request(
				service->bridge, execution_text(record, "author"),
				execution_text(record, "session_id"), "turn.get", query, &accepted);
			if (!rc) {
				char *bound NB_CLEANUP(nb_charp_cleanup) = NULL;
				return canvas_execution_bind(
					service->store, execution_text(record, "session_id"),
					execution_text(record, "author"),
					execution_text(record, "id"),
					execution_text(accepted, "turn_id"), &bound);
			}

			if (rc != NB_ERR_NOT_FOUND)
				return rc;
		}

		double submitted = cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(value, "submitted_at"));
		if (!isfinite(submitted) || (double)nb_time_now_ms() - submitted > 30000)
			return execution_complete(service->store, record, "failed",
						  "This workflow has no owning Chat turn. Run it "
						  "again from the conversation.");

		return NB_OK;
	}

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params || !cJSON_AddStringToObject(params, "turn_id", turn))
		return NB_ERR_NOMEM;

	int rc = fcgi_bridge_session_request(service->bridge, execution_text(record, "author"),
					     execution_text(record, "session_id"), "turn.get",
					     params, &result);
	if (rc)
		return rc;

	const char *status = execution_text(result, "status");
	if (strcmp(status, "cancelled") && strcmp(status, "interrupted")) {
		rc = canvas_execution_reconcile(service->bridge, service->store, record);
		if (rc)
			return rc;
	}

	if (!strcmp(status, "running") || !strcmp(status, "queued") || !strcmp(status, "waiting"))
		return NB_OK;

	if (strcmp(status, "cancelled") && strcmp(status, "interrupted") &&
	    !strcmp(execution_text(value, "status"), "running") &&
	    execution_integer(value, "completed") == execution_integer(value, "total"))
		return execution_complete(service->store, record, "completed", "");

	if (!strcmp(status, "completed")) {
		bool terminal = true;
		bool cancelled_step = false;
		const cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
		for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
			terminal = terminal && execution_terminal(step);
			cancelled_step = cancelled_step ||
				!strcmp(execution_text(step, "status"), "cancelled");
		}

		if (terminal && cancelled_step)
			return execution_complete(service->store, record, "cancelled",
				"Selected branches were stopped. "
				"Other completed results are retained.");
	}

	bool cancelled = !strcmp(status, "interrupted") || !strcmp(status, "cancelled");
	return execution_complete(
		service->store, record, cancelled ? "cancelled" : "failed",
		cancelled ? "Chat stopped. Completed outputs and effects are retained."
			  : "Chat ended before all Canvas results were recorded. Check the "
			    "conversation before retrying.");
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
		for (cJSON *record = records ? records->child : NULL; record; record = record->next)
			execution_observe(service, record);
	}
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
	int rc = !service->lock || !service->changed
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

	nb_cond_free(service->changed);
	nb_mutex_free(service->lock);
	free(service);
}
