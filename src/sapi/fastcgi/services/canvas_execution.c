#include "sapi/fastcgi/services/canvas_execution.h"
#include "errors.h"
#include "agent/tool_runtime.h"
#include "agent/tool_model.h"
#include "sapi/fastcgi/services/canvas_run_document.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_artifacts.h"
#include <nb/cleanup.h>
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

static int execution_settings_validate(const cJSON *document, const cJSON *node,
				       const cJSON *choice)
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
			return NB_ERR_INVAL;
	}

	const char *ratio = execution_text(settings, "ratio");
	if (*ratio) {
		bool supported = false;
		const cJSON *ratios = cJSON_GetObjectItemCaseSensitive(controls, "ratios");
		for (const cJSON *item = ratios ? ratios->child : NULL; item; item = item->next) {
			if (cJSON_IsString(item) && !strcmp(item->valuestring, ratio))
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
						choice);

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
			return NB_ERR_NOT_FOUND;
	}

	return NB_OK;
}

int canvas_execution_submit(struct fcgi_bridge *bridge, struct session_store *store,
			    const char *session, const char *actor, const cJSON *request,
			    bool preview, char **out, struct canvas_reference_error *error)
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
	rc = canvas_run_plan(bridge, actor, document, request, &plan);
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
	rc = canvas_resource_list(store, session, actor, "run", &runs);
	if (rc)
		return rc;

	cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(runs);
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
	for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
		if (execution_active(cJSON_GetObjectItemCaseSensitive(item, "value")))
			return NB_ERR_BUSY;
	}

	if (!cJSON_AddStringToObject(plan, "execution", "chat") ||
	    !cJSON_AddNumberToObject(plan, "submitted_at", (double)nb_time_now_ms()))
		return NB_ERR_NOMEM;

	return canvas_resource_put(store, session, actor, "run", id, "0", plan, out);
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

static int execution_title_input(struct session_store *store, const char *session,
				 const char *actor, const cJSON *value, nb_buf *intent)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(store, session, actor, &board);
	if (rc)
		return rc;

	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
	const cJSON *request = cJSON_GetObjectItemCaseSensitive(value, "request");
	const cJSON *targets = cJSON_GetObjectItemCaseSensitive(request, "node_ids");
	for (const cJSON *target = targets ? targets->child : NULL; target; target = target->next) {
		const char *id = cJSON_GetStringValue(target);
		const cJSON *node = id ? execution_node(document, id) : NULL;
		if (!node || !nb_buf_printf(intent, "%s: %s\n", execution_text(node, "modality"),
					  execution_text(node, "prompt")))
			return node ? NB_ERR_NOMEM : NB_ERR_NOT_FOUND;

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
	rc = execution_title_input(store, session, actor, value, &title_input);
	if (rc)
		return rc;

	cJSON *summary NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(value, true);
	if (!summary)
		return NB_ERR_NOMEM;

	cJSON *steps = cJSON_GetObjectItemCaseSensitive(summary, "steps");
	for (cJSON *step = steps ? steps->child : NULL; step; step = step->next)
		cJSON_DeleteItemFromObjectCaseSensitive(step, "follow_controls");

	char *plan NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(summary);
	if (!plan || !nb_buf_printf(&key, "canvas:%s", id) ||
	    !nb_buf_printf(&display, "Generate the selected Canvas workflow (%d steps).",
			   execution_integer(value, "total")) ||
	    !nb_buf_printf(
		    &prompt,
		    "Execute this Canvas request in this conversation. Chat is the only generation "
		    "executor. Inspect the nodes and connections with canvas_inspect. Use normal "
		    "generation tools and permissions. The root coordinates only. Execute every "
		    "generation step in a Chat child agent, including default text and media. "
		    "Use spawn_agent or followup_task on an idle worker for a fresh turn; "
		    "each worker calls "
		    "canvas_run({run_id:\"%s\",node_id:...}) to claim its step and receive the "
		    "exact "
		    "inputs. Use fork_turns=none and model_key for a configured text choice, "
		    "including model_key=\"\" for default text; media "
		    "tools receive model_key except vid_depth, which uses only its exact fields. "
		    "The server already marked valid dependencies reused. Skip those steps. "
		    "Only dispatch pending steps after all inputs are completed or reused. "
		    "Follow configured thread limits and collect workers "
		    "before dispatching more branches. Call "
		    "canvas_result({run_id:\"%s\",node_id:...,text:... or asset_id:...}) for every "
		    "chosen output. Do not invent assets or claim dependency steps before their "
		    "inputs finish. Each variant requires a fresh agent turn. Collect all child "
		    "results before finishing. A task tool never starts a hidden model loop.\n"
		    "Run plan:\n%s\n",
		    id, id, plan))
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
	for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		if (execution_done(step))
			completed++;
	}

	cJSON_DeleteItemFromObjectCaseSensitive(value, "completed");
	if (!cJSON_AddNumberToObject(value, "completed", completed))
		return NB_ERR_NOMEM;

	return NB_OK;
}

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

	if (strcmp(execution_text(value, "status"), "running"))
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
				 "Dependency %s is not ready. Complete it before claiming this "
				 "step. Do not retry until its status changes.", blocker);

		return NB_ERR_IN_PROGRESS;
	}

	if (cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(node, "versions")) >= 300 &&
	    !complete)
		return NB_ERR_RANGE;

	const char *agent = runtime->agent_id ? runtime->agent_id : "/root";
	bool owned = !strcmp(execution_text(step, "turn_id"), runtime->turn_id) &&
		     !strcmp(execution_text(step, "agent_id"), agent);
	if (complete) {
		if (!owned)
			return NB_ERR_NOT_PERMITTED;

		if (execution_done(step) || !strcmp(execution_text(step, "status"), "pending"))
			return execution_return(record, out);

		const char *asset = execution_text(request, "asset_id");
		const char *text = execution_text(request, "text");
		if (!strcmp(execution_text(node, "modality"), "text") ? !*text : !*asset)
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

	if (execution_done(step) || (owned && !strcmp(execution_text(step, "status"), "running")))
		return execution_return(record, out);

	if (!strcmp(execution_text(step, "status"), "running") ||
	    (execution_integer(step, "variant") && owned))
		return NB_ERR_BUSY;

	rc = canvas_run_check_inputs(bridge, actor, document, steps, step);
	if (rc)
		return rc;

	char definition[65], fingerprint[65];
	rc = canvas_run_definition(document, node_id, definition);
	if (!rc && strcmp(definition, execution_text(step, "definition")))
		rc = NB_ERR_STALE;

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
	if (runtime->agent_depth <= 0 || !strcmp(agent, "/root"))
		return NB_ERR_NOT_PERMITTED;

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

	const cJSON *controls = cJSON_GetObjectItemCaseSensitive(step, "follow_controls");
	if (controls) {
		struct canvas_reference_error message = {0};
		rc = canvas_run_follow(bridge, actor, document, variant_node, controls,
			original_request, false, &message);
		if (rc)
			return rc;
	}

	int count = execution_integer(settings, "count");
	if (!count)
		count = 1;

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

	if (!execution_set(step, "input", input) ||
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

static int execution_validate_once(struct session_store *store,
				   const struct tool_runtime_context *runtime,
				   const char *tool, const cJSON *parameters, bool authorized)
{
	char session[64];
	int rc = canvas_tool_session(store, runtime, session);
	if (rc)
		return rc;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = canvas_resource_list(store, session, runtime->user_id, "run", &json);
	if (rc)
		return rc;

	cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
	const char *agent = runtime->agent_id ? runtime->agent_id : "/root";
	for (cJSON *record = items ? items->child : NULL; record; record = record->next) {
		cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
		cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
		for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
			if (strcmp(execution_text(step, "turn_id"), runtime->turn_id) ||
			    strcmp(execution_text(step, "agent_id"), agent))
				continue;

			if (strcmp(execution_text(step, "status"), "running") ||
			    strcmp(execution_text(value, "status"), "running"))
				return NB_ERR_CANCELLED;

			rc = canvas_run_contract_validate(
				cJSON_GetObjectItemCaseSensitive(step, "contract"), tool,
				parameters);
			if (rc)
				return rc;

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

			cJSON *calls = cJSON_GetObjectItemCaseSensitive(step, "tool_call_ids");
			if (!calls || !runtime->tool_call_id || !*runtime->tool_call_id)
				return NB_ERR_INVAL;

			for (const cJSON *call = calls->child; call; call = call->next) {
				const char *id = cJSON_GetStringValue(call);
				if (id && !strcmp(id, runtime->tool_call_id))
					return NB_OK;
			}

			if (cJSON_GetArraySize(calls) >= 64 ||
			    !cJSON_AddItemToArray(calls, cJSON_CreateString(runtime->tool_call_id)))
				return NB_ERR_RANGE;

			return execution_save(store, record);
		}

		if (execution_active(value))
			return NB_ERR_NOT_PERMITTED;
	}

	return NB_OK;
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
				      const char *node_id, char **out)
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
				 const char *node_id, char **out)
{
	if (!node_id || !*node_id)
		return NB_ERR_INVAL;

	for (int attempt = 0; attempt < 4; attempt++) {
		int rc = execution_cancel_step_once(bridge, store, session, actor, id,
						   node_id, out);
		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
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
	if (!strcmp(status, "running") || !strcmp(status, "queued") || !strcmp(status, "waiting"))
		return NB_OK;

	if (!strcmp(status, "completed") &&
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
