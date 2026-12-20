#include "sapi/fastcgi/services/canvas_execution.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "agent/tool.h"
#include "agent/react.h"
#include "errors.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include "agent/tool_model.h"
#include <nb/cleanup.h>
#include <stdlib.h>
#include <string.h>

enum execution_operation {
	EXECUTION_PLAN,
	EXECUTION_RUN,
	EXECUTION_RESULT,
	EXECUTION_CANCEL,
};

struct canvas_execution_tool {
	struct fcgi_bridge *bridge;
	struct session_store *store;
	enum execution_operation operation;
	const char *name;
};

static int execution_begin(void *data, const struct tool_runtime_context *runtime, nb_buf *input)
{
	struct canvas_execution_tool *context = data;
	return canvas_execution_dispatch(context->bridge, context->store, runtime, input);
}

static int execution_end(void *data, const struct tool_runtime_context *runtime,
			 const char *answer, const struct react_step *steps)
{
	struct canvas_execution_tool *context = data;
	return canvas_execution_finish(context->bridge, context->store, runtime, answer, steps);
}

static int execution_spawn_schema(cJSON *fields)
{
	cJSON *run = cJSON_AddObjectToObject(fields, "canvas_run_id");
	cJSON *node = cJSON_AddObjectToObject(fields, "canvas_node_id");
	if (!run || !node || !cJSON_AddStringToObject(run, "type", "string") ||
	    !cJSON_AddNumberToObject(run, "minLength", 1) ||
	    !cJSON_AddNumberToObject(run, "maxLength", 96) ||
	    !cJSON_AddStringToObject(run, "description",
		"For Canvas dispatch, pair with canvas_node_id. Chat binds the step, "
		"injects inputs and records the result automatically.") ||
	    !cJSON_AddStringToObject(node, "type", "string") ||
	    !cJSON_AddNumberToObject(node, "minLength", 1) ||
	    !cJSON_AddNumberToObject(node, "maxLength", 200))
		return NB_ERR_NOMEM;

	return NB_OK;
}

static cJSON *execution_assignment(const char *id, const char *node, const char *turn)
{
	cJSON *task NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!task || !cJSON_AddStringToObject(task, "run_id", id) ||
	    !cJSON_AddStringToObject(task, "node_id", node) ||
	    !cJSON_AddStringToObject(task, "owner_turn", turn))
		return NULL;

	return cJSON_StealOwner(&task);
}

static int execution_prepare_spawn(void *data, cJSON *args,
				   const struct tool_runtime_context *parent,
				   cJSON **task, const char **diagnostic)
{
	const cJSON *run = cJSON_GetObjectItemCaseSensitive(args, "canvas_run_id");
	const cJSON *node = cJSON_GetObjectItemCaseSensitive(args, "canvas_node_id");
	if (!run && !node)
		return NB_OK;

	const char *id = cJSON_GetStringValue(run);
	const char *target = cJSON_GetStringValue(node);
	if (!id || !*id || !target || !*target || strlen(id) > 96 || strlen(target) > 200) {
		*diagnostic = "spawn_agent: supply canvas_run_id and canvas_node_id together "
			      "for one ready step, or omit both.";
		return NB_ERR_INVAL;
	}

	if (parent->agent_depth || !parent->turn_id || !*parent->turn_id) {
		*diagnostic = "spawn_agent: only the owning Chat turn can assign a Canvas step.";
		return NB_ERR_NOT_PERMITTED;
	}

	struct canvas_execution_tool *context = data;
	int rc = canvas_execution_check_spawn(context->store, parent, id, target, diagnostic);
	if (rc)
		return rc;

	*task = execution_assignment(id, target, parent->turn_id);
	if (!*task)
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(args, "canvas_run_id");
	cJSON_DeleteItemFromObjectCaseSensitive(args, "canvas_node_id");
	return NB_OK;
}

static bool execution_request_tool(const char *name)
{
	return !strcmp(name, "canvas_plan") || !strcmp(name, "canvas_run") ||
	       !strcmp(name, "canvas_apply") || !strcmp(name, "canvas_create");
}

static bool execution_same_request(const struct react_step *failure, const char *name,
				   const char *args)
{
	if (!failure->tool_args || !args)
		return false;

	bool edit = !strcmp(name, "canvas_apply") || !strcmp(name, "canvas_create");
	bool previous_edit = !strcmp(failure->tool_name, "canvas_apply") ||
			     !strcmp(failure->tool_name, "canvas_create");
	if (edit != previous_edit)
		return false;

	cJSON *previous NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(failure->tool_args);
	cJSON *current NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(args);
	if (!previous || !current)
		return false;

	const char *id = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(previous, "request_id"));
	if (id && *id && strlen(id) <= (edit ? 100U : 96U)) {
		cJSON_DeleteItemFromObjectCaseSensitive(previous, "request_id");
		cJSON_DeleteItemFromObjectCaseSensitive(current, "request_id");
	}

	return cJSON_Compare(previous, current, true);
}

/* Count only repeated reads of the first run page between worker events.
 * Pagination and ordinary inspection outside a dispatched run remain available. */
static bool execution_run_page(const char *args)
{
	cJSON *input NB_CLEANUP(cJSON_DeleteOwner) = args ? cJSON_Parse(args) : NULL;
	const char *view = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, "view"));
	const cJSON *offset = cJSON_GetObjectItemCaseSensitive(input, "offset");
	return view && !strcmp(view, "runs") && (!offset || cJSON_GetNumberValue(offset) == 0);
}

static bool execution_still_running(const char *content, const char *request)
{
	cJSON *reply NB_CLEANUP(cJSON_DeleteOwner) = content ? cJSON_Parse(content) : NULL;
	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = request ? cJSON_Parse(request) : NULL;
	const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args, "request_id"));
	const cJSON *data = cJSON_GetObjectItemCaseSensitive(reply, "data");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(data, "items");
	for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
		const char *run = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(item, "id"));
		const char *status = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(item, "status"));
		if (id && run && !strcmp(id, run) && status && !strcmp(status, "running"))
			return true;
	}

	return false;
}

static const char *execution_poll_guard(const struct react_step *steps, const char *name,
					const char *args)
{
	bool shell = !strcmp(name, "exec");
	if (!shell && !execution_run_page(args))
		return NULL;

	const char *request = NULL;
	const char *latest = NULL;
	unsigned reads = 0;
	for (const struct react_step *step = steps; step; step = step->next) {
		if (step->type != REACT_STEP_OBSERVATION || !step->tool_name || step->error_code)
			continue;

		const char *tool = step->tool_name;
		if (!strcmp(tool, "canvas_run") || !strcmp(tool, "canvas_result") ||
		    !strcmp(tool, "canvas_cancel")) {
			request = !strcmp(tool, "canvas_run") ? step->tool_args : NULL;
			reads = 0;
		} else if (!strcmp(tool, "wait_agent") || !strcmp(tool, "spawn_agent") ||
			   !strcmp(tool, "read_agent")) {
			reads = 0;
		} else if (request && !strcmp(tool, "canvas_inspect") &&
			   execution_run_page(step->tool_args)) {
			latest = step->content;
			reads++;
		}
	}

	if (reads < 2 || !execution_still_running(latest, request))
		return NULL;

	return "Stop polling Canvas. Use wait_agent for active workers, dispatch ready "
	       "steps or report completed results and failures. Do not wait with exec.";
}

static const char *execution_retry_blocker(const struct react_step *steps, const char *name,
					   const char *args, bool *stop)
{
	if (!strcmp(name, "exec") || !strcmp(name, "canvas_inspect"))
		return execution_poll_guard(steps, name, args);

	bool memory = !strcmp(name, "memory");
	if (!memory && !execution_request_tool(name))
		return NULL;

	const struct react_step *failure = NULL;
	unsigned blocked = 0;
	for (const struct react_step *step = steps; step; step = step->next) {
		if (step->type != REACT_STEP_OBSERVATION || !step->tool_name)
			continue;

		bool request = execution_request_tool(step->tool_name);
		if (!step->error_code && (request || !strcmp(step->tool_name, "canvas_result"))) {
			failure = NULL;
			blocked = 0;
		} else if (request && step->error_code == NB_ERR_INVAL) {
			failure = step;
		} else if (failure && step->error_code == MORPH_ERR_RETRY_BLOCKED &&
			   (request || !strcmp(step->tool_name, "memory"))) {
			blocked++;
		}
	}

	if (!failure || (!memory && !execution_same_request(failure, name, args)))
		return NULL;

	*stop = blocked >= 2;
	if (*stop)
		return "Stopped repeated attempts after a Canvas parameter error. "
		       "Check the card settings against canvas_inspect view=models. "
		       "No new generation was submitted by this call.";

	return "Resolve the Canvas parameter error first. Correct the rejected fields. "
	       "For saved card settings use canvas_inspect view=models and canvas_apply. "
	       "Changing request_id or searching memory cannot fix the parameters.";
}

static const struct tool_task_adapter execution_adapter = {
	.name = "canvas_run",
	.extend_schema = execution_spawn_schema,
	.prepare = execution_prepare_spawn,
	.begin = execution_begin,
	.end = execution_end,
	.retry_blocker = execution_retry_blocker,
};

static int execution_validate_call(void *data, const char *tool, const char *input,
				   const struct tool_runtime_context *runtime, bool authorized)
{
	struct canvas_execution_tool *context = data;
	return canvas_execution_validate_call(context->store, runtime, tool, input, authorized);
}

/* Keep the dispatch list visible even for batches with large prompts and
 * repeated model catalogs. The durable record still owns the exact inputs. */
static int execution_run_response(struct tool_result *result, cJSON **record)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(*record, "value");
	cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	if (!value || !cJSON_IsArray(steps))
		return NB_ERR_PROTOCOL;

	cJSON_DeleteItemFromObjectCaseSensitive(value, "questions");
	for (cJSON *step = steps->child; step; step = step->next) {
		cJSON_DeleteItemFromObjectCaseSensitive(step, "follow_controls");
		cJSON_DeleteItemFromObjectCaseSensitive(step, "fixed_inputs");
		cJSON_DeleteItemFromObjectCaseSensitive(step, "definition");
	}

	return tool_result_success_take(result, record);
}

static const char *execution_field(const cJSON *object, const char *key)
{
	return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
}

static int execution_start_step(struct canvas_execution_tool *context, struct tool_result *result,
			   const char *id, const char *node)
{
	struct tool_runtime_context bound = *result->runtime;
	cJSON *task NB_CLEANUP(cJSON_DeleteOwner) = execution_assignment(id, node, bound.turn_id);
	if (!task)
		return NB_ERR_NOMEM;

	bound.task = task;
	nb_buf input NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = execution_begin(context, &bound, &input);
	if (rc) {
		if (!input.len)
			return rc;

		const char *code = rc == NB_ERR_IN_PROGRESS ? "canvas_dependency_pending" :
				   rc == NB_ERR_EXISTS ? "duplicate_submission" :
				   "canvas_dispatch_failed";
		int failure = tool_result_error_format(result, code, "%s: %s", context->name,
			rc == NB_ERR_EXISTS ? "This step is already complete. Inspect view=runs."
					    : nb_buf_cstr(&input));
		return failure ? failure : rc;
	}

	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!response || !cJSON_AddStringToObject(response, "run_id", id) ||
	    !cJSON_AddStringToObject(response, "node_id", node) ||
	    !cJSON_AddStringToObject(response, "input", nb_buf_cstr(&input)))
		return NB_ERR_NOMEM;

	return tool_result_success_take(result, &response);
}

/* Use the saved plan, including reused dependencies and variant counts.
 * Only an untouched, single output can start directly in this Chat turn. */
static const char *execution_ready_node(const cJSON *value,
					const struct tool_runtime_context *runtime)
{
	const char *status = execution_field(value, "status");
	const cJSON *questions = cJSON_GetObjectItemCaseSensitive(value, "questions");
	if (!status || strcmp(status, "running") || cJSON_GetArraySize(questions) != 1)
		return NULL;

	const cJSON *question = questions->child;
	const char *node = execution_field(question, "node_id");
	const cJSON *steps = cJSON_GetObjectItemCaseSensitive(value, "steps");
	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(question, "settings");
	const cJSON *count = cJSON_GetObjectItemCaseSensitive(settings, "count");
	if (!node || (count && count->valueint > 1))
		return NULL;

	for (const cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
		const char *id = execution_field(step, "node_id");
		const char *state = execution_field(step, "status");
		if (!id || strcmp(id, node) || !state || strcmp(state, "pending"))
			continue;

		const char *dispatch = execution_field(step, "dispatch");
		if (dispatch && !strcmp(dispatch, "direct"))
			return node;

		const char *type = execution_field(question, "modality");
		const char *key = execution_field(settings, "model_key");
		if (type && !strcmp(type, "text") && !tool_model_check_text(runtime, key ? key : ""))
			return node;
	}

	return NULL;
}

static int execution_start(struct canvas_execution_tool *context, const char *session,
			   const cJSON *request, struct tool_result *result,
			   struct canvas_reference_error *diagnostic)
{
	const struct tool_runtime_context *runtime = result->runtime;
	bool preview = context->operation == EXECUTION_PLAN;
	if (!!execution_field(request, "revision_node") !=
	    !!execution_field(request, "revision_version")) {
		int error = tool_result_error_format(result, "invalid_arguments",
			"%s: supply revision_node and revision_version together or omit both.",
			context->name);
		return error ? error : NB_ERR_INVAL;
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (!preview && runtime->agent_depth) {
		/* A manually dispatched worker may execute one existing step only. */
		const cJSON *ids = cJSON_GetObjectItemCaseSensitive(request, "node_ids");
		if (cJSON_GetArraySize(ids) != 1 || execution_field(request, "retry_of") ||
		    execution_field(request, "revision_node")) {
			int error = tool_result_error_copy(result, "invalid_arguments",
				"canvas_run: workers need the existing request_id, original "
				"revision and exactly one assigned card in node_ids.");
			return error ? error : NB_ERR_INVAL;
		}

		cJSON *step NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!step || !cJSON_AddStringToObject(step, "run_id",
						     execution_field(request, "request_id")) ||
		    !cJSON_AddStringToObject(step, "node_id", cJSON_GetStringValue(ids->child)) ||
		    !cJSON_AddStringToObject(step, "revision", execution_field(request, "revision")))
			return NB_ERR_NOMEM;

		int status = canvas_execution_task(context->bridge, context->store, session,
			runtime, step, false, &json, diagnostic);
		return status ? status : tool_result_success_json_text_copy(result, json);
	}

	int rc = canvas_execution_submit(context->bridge, context->store, session,
		runtime->user_id, request, runtime->turn_id, preview, &json, diagnostic);
	if (rc)
		return rc;

	if (preview)
		return tool_result_success_json_text_copy(result, json);

	const char *id = execution_field(request, "request_id");
	char *bound NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = canvas_execution_bind(context->store, session, runtime->user_id, id,
				   runtime->turn_id, &bound);
	if (rc)
		return rc;

	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(bound);
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const char *node = execution_ready_node(value, runtime);
	if (node)
		return execution_start_step(context, result, id, node);

	return execution_run_response(result, &record);
}

static int execution_perform(struct canvas_execution_tool *context, const char *session,
			     const cJSON *request, struct tool_result *result,
			     struct canvas_reference_error *diagnostic)
{
	const struct tool_runtime_context *runtime = result->runtime;
	if (context->operation != EXECUTION_PLAN) {
		struct permission_policy policy = {0};
		if (!runtime->turn_id || !*runtime->turn_id || !runtime->permission_context ||
		    tool_context_get_permission_policy(runtime->permission_context, &policy) ||
		    policy.access == PERMISSION_READ_ONLY)
			return NB_ERR_NOT_PERMITTED;
	}

	const char *id = execution_field(request, "run_id");
	const char *node = execution_field(request, "node_id");
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc;
	switch (context->operation) {
	case EXECUTION_PLAN:
	case EXECUTION_RUN:
		return execution_start(context, session, request, result, diagnostic);
	case EXECUTION_RESULT:
		if (!!execution_field(request, "text") == !!execution_field(request, "asset_id")) {
			int error = tool_result_error_copy(result, "invalid_arguments",
				"canvas_result: supply exactly one of text or asset_id.");
			return error ? error : NB_ERR_INVAL;
		}

		rc = canvas_execution_task(context->bridge, context->store, session, runtime,
			request, true, &json, diagnostic);
		break;
	case EXECUTION_CANCEL: {
		if (runtime->agent_depth)
			return NB_ERR_NOT_PERMITTED;

		rc = canvas_execution_cancel_step(context->bridge, context->store, session,
			runtime->user_id, id, node, runtime->turn_id, &json);
		if (rc)
			return rc;

		cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
		return execution_run_response(result, &record);
	}
	default:
		return NB_ERR_INVAL;
	}

	return rc ? rc : tool_result_success_json_text_copy(result, json);
}

static int execution_tool_call(const char *input, struct tool_result *result, void *data)
{
	struct canvas_execution_tool *context = data;
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(input);
	struct canvas_reference_error diagnostic = {0};
	char session[64];
	int rc = canvas_tool_session(context->store, result->runtime, session);
	if (!rc && !cJSON_IsObject(request))
		return NB_ERR_INVAL;

	if (!rc)
		rc = execution_perform(context, session, request, result, &diagnostic);

	if (!rc || result->envelope)
		return rc;

	const char *name = context->name;
	const char *code = "canvas_execution_failed";
	const char *hint = nb_status_str(rc);
	if (rc == NB_ERR_BUSY) {
		code = "canvas_run_busy";
		hint = "A step is active. Inspect view=runs and collect existing work.";
	} else if (rc == NB_ERR_EXISTS) {
		code = "duplicate_submission";
		hint = "Inspect view=runs. Reuse the original request to execute an existing card.";
	} else if (rc == NB_ERR_NOT_PERMITTED && context->operation == EXECUTION_CANCEL) {
		code = "canvas_cancel_denied";
		hint = "Only the owning Chat turn may stop a separate branch. "
		       "Keep the last branch and your own turn active. "
		       "Use the page controls to stop the whole run.";
	} else if (rc == NB_ERR_NOT_PERMITTED && *diagnostic.message) {
		code = "canvas_step_not_owned";
	} else if (diagnostic.invalid_settings) {
		code = "invalid_arguments";
	} else if (rc == NB_ERR_IN_PROGRESS) {
		code = "canvas_dependency_pending";
	} else if (*diagnostic.message) {
		code = "reference_limit";
	} else if (rc == NB_ERR_INVAL) {
		code = "invalid_arguments";
		hint = context->operation == EXECUTION_RESULT ?
			"Check run_id, node_id and the assigned text or asset_id." :
			context->operation == EXECUTION_CANCEL
				? "Check the run and step identifiers against view=runs."
				: "Use node_ids from existing generation cards at the current revision.";
	} else if (rc == NB_ERR_AGAIN) {
		code = "canvas_revision_conflict";
		hint = result->runtime->agent_depth && context->operation == EXECUTION_RUN
			? "Use the original revision from the assigned run's request."
			: "The canvas changed. Inspect the current revision before retrying.";
	} else if (rc == NB_ERR_NOT_FOUND) {
		hint = "Canvas binding, run, step or result unavailable. Inspect the canvas.";
	} else if (rc == NB_ERR_STALE) {
		hint = "Run or inputs changed. Inspect the board and retained results.";
	} else if (rc == NB_ERR_UNSUPPORTED && context->operation == EXECUTION_CANCEL) {
		code = "canvas_cancel_denied";
		hint = "This step cannot be stopped independently. Inspect view=runs.";
	} else if (rc == NB_ERR_UNSUPPORTED && context->operation == EXECUTION_RUN) {
		hint = "Saved run lacks a dependency graph. Report the blocker to the user.";
	} else if (rc == NB_ERR_NOT_PERMITTED && context->operation == EXECUTION_RUN) {
		hint = "Check the owning turn and model. Use spawn_agent for separate variants.";
	}

	if (*diagnostic.message)
		hint = diagnostic.message;

	int failure = !strncmp(hint, name, strlen(name)) ?
		tool_result_error_copy(result, code, hint) :
		tool_result_error_format(result, code, "%s: %s", name, hint);
	return failure ? failure : rc;
}

#define EXECUTION_TARGET_FIELDS \
	"\"request_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":96}," \
	"\"revision\":{\"type\":\"string\",\"minLength\":1}," \
	"\"node_ids\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":300," \
	"\"items\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200}}," \
	"\"retry_of\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":96}," \
	"\"revision_node\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200}," \
	"\"revision_version\":{\"type\":\"string\",\"minLength\":1}}," \
	"\"required\":[\"request_id\",\"revision\",\"node_ids\"],\"additionalProperties\":false}"
#define EXECUTION_RUN_FIELD \
	"\"run_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":96}"
#define EXECUTION_STEP_FIELDS \
	EXECUTION_RUN_FIELD ",\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200}"

struct execution_definition {
	enum execution_operation operation;
	const char *name;
	const char *description;
	const char *schema;
};

static const struct execution_definition execution_tools[] = {
	{EXECUTION_PLAN, "canvas_plan",
	 "Preview dependencies and settings for existing cards without starting work. "
	 "Use revision_node and revision_version together for revisions. " CANVAS_BATCH_GUIDANCE,
	 "{\"type\":\"object\",\"properties\":{" EXECUTION_TARGET_FIELDS},
	{EXECUTION_RUN, "canvas_run",
	 "Execute generation cards. Pass request_id, revision and node_ids. For a run "
	 "started from the board copy the original request object unchanged. For a new "
	 "run use a fresh request_id and the inspected revision. One matching output "
	 "starts automatically. Follow the returned input and any media tool retry guidance. "
	 "Chat saves the final result. "
	 "Use retry_of only for an eligible retry, revision_node and revision_version "
	 "together for revisions. " CANVAS_BATCH_GUIDANCE,
	 "{\"type\":\"object\",\"description\":\"Use request_id, revision and node_ids. "
	 "Omit direct. For an existing run copy the original request unchanged.\","
	 "\"properties\":{" EXECUTION_TARGET_FIELDS},
	{EXECUTION_RESULT, "canvas_result",
	 "Record a step started by this turn with exactly one of text or a ready asset_id "
	 "generated by this turn. This saves a version without generating or marking it final.",
	 "{\"type\":\"object\",\"properties\":{" EXECUTION_STEP_FIELDS ","
	 "\"text\":{\"type\":\"string\",\"minLength\":1},"
	 "\"asset_id\":{\"type\":\"string\",\"minLength\":1}},"
	 "\"required\":[\"run_id\",\"node_id\"],\"additionalProperties\":false}"},
	{EXECUTION_CANCEL, "canvas_cancel",
	 "On explicit user request, stop one card and its dependent steps in this run. "
	 "Pass run_id and node_id. Independent branches continue. Never use for recovery. "
	 "Only the page controls can stop the whole run.",
	 "{\"type\":\"object\",\"properties\":{" EXECUTION_STEP_FIELDS "},"
	 "\"required\":[\"run_id\",\"node_id\"],\"additionalProperties\":false}"},
};

int canvas_execution_tools_register(struct tool_registry *tools, struct tool_context *context,
				    struct fcgi_bridge *bridge, struct session_store *store)
{
	if (!tools || !context || !store)
		return NB_ERR_INVAL;

	for (size_t index = 0; index < NB_ARRAY_SIZE(execution_tools); index++) {
		const struct execution_definition *def = &execution_tools[index];
		struct canvas_execution_tool *binding = calloc(1, sizeof(*binding));
		if (!binding)
			return NB_ERR_NOMEM;

		binding->bridge = bridge;
		binding->store = store;
		binding->operation = def->operation;
		binding->name = def->name;
		struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {
			.origin = TOOL_ORIGIN_BUILTIN,
			.name = def->name,
			.description = def->description,
			.flags = def->operation == EXECUTION_PLAN ?
				 TOOL_FLAG_READONLY : TOOL_FLAG_MANAGED_STATE,
			.input_schema = def->schema,
			.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
			.exec = execution_tool_call,
			.validate_call = def->operation == EXECUTION_RUN ?
					 execution_validate_call : NULL,
			.task_adapter = def->operation == EXECUTION_RUN ? &execution_adapter : NULL,
			.user_data = binding,
			.user_data_destroy = free,
		};
		int rc = tool_register_take(tools, &spec);
		if (rc)
			return rc;
	}

	return NB_OK;
}
