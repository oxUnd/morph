#include "sapi/fastcgi/services/canvas_execution.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "agent/tool.h"
#include "agent/react.h"
#include "errors.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include <nb/cleanup.h>
#include <stdlib.h>
#include <string.h>

struct canvas_execution_tool {
	struct fcgi_bridge *bridge;
	struct session_store *store;
	bool preview;
	bool result;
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
	       !strcmp(name, "canvas_apply");
}

static bool execution_same_request(const struct react_step *failure, const char *name,
				   const char *args)
{
	if (!failure->tool_args || !args ||
	    (!strcmp(name, "canvas_apply") != !strcmp(failure->tool_name, "canvas_apply")))
		return false;

	cJSON *previous NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(failure->tool_args);
	cJSON *current NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(args);
	if (!previous || !current)
		return false;

	const char *id = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(previous, "request_id"));
	if (id && *id && strlen(id) <= 96) {
		cJSON_DeleteItemFromObjectCaseSensitive(previous, "request_id");
		cJSON_DeleteItemFromObjectCaseSensitive(current, "request_id");
	}

	if (!strcmp(name, "canvas_apply"))
		return cJSON_Compare(previous, current, true);

	/* Plan and submit validate the same persisted inputs. */
	if (!cJSON_HasObjectItem(previous, "node_ids") ||
	    !cJSON_HasObjectItem(current, "node_ids"))
		return !strcmp(name, failure->tool_name) && cJSON_Compare(previous, current, true);

	if (cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(previous, "direct")))
		cJSON_DeleteItemFromObjectCaseSensitive(previous, "direct");

	if (cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(current, "direct")))
		cJSON_DeleteItemFromObjectCaseSensitive(current, "direct");

	return cJSON_Compare(previous, current, true);
}

static const char *execution_retry_blocker(const struct react_step *steps, const char *name,
					   const char *args, bool *stop)
{
	bool memory = !strcmp(name, "memory");
	if (!memory && !execution_request_tool(name))
		return NULL;

	const struct react_step *failure = NULL;
	unsigned blocked = 0;
	for (const struct react_step *step = steps; step; step = step->next) {
		if (step->type != REACT_STEP_OBSERVATION || !step->tool_name)
			continue;

		bool request = execution_request_tool(step->tool_name);
		if (request && !step->error_code) {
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

	return "Resolve the Canvas parameter error first. Use canvas_inspect view=models "
	       "and correct the named fields with canvas_apply, or report the blocker. "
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

static int execution_tool_call(const char *input, struct tool_result *result, void *data)
{
	struct canvas_execution_tool *context = data;
	const struct tool_runtime_context *runtime = result->runtime;
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(input);
	struct canvas_reference_error diagnostic = {0};
	char session[64];
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_tool_session(context->store, runtime, session);
	if (!rc && !cJSON_IsObject(request))
		rc = NB_ERR_INVAL;

	if (!rc && !context->preview) {
		struct permission_policy policy = {0};
		rc = !runtime->permission_context ? NB_ERR_NOT_PERMITTED
						  : tool_context_get_permission_policy(
							    runtime->permission_context, &policy);
		if (!rc && policy.access == PERMISSION_READ_ONLY)
			rc = NB_ERR_NOT_PERMITTED;
	}

	const char *run_id =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(request, "run_id"));
	bool direct = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(request, "direct"));
	const cJSON *targets = cJSON_GetObjectItemCaseSensitive(request, "node_ids");
	const char *node = cJSON_GetStringValue(run_id ?
		cJSON_GetObjectItemCaseSensitive(request, "node_id") : cJSON_GetArrayItem(targets, 0));
	if (!rc && direct && (context->preview || !runtime->turn_id || runtime->agent_depth ||
	    !node || !*node || strlen(node) > 200 ||
	    (run_id && (!*run_id || targets)) ||
	    (!run_id && cJSON_GetArraySize(targets) != 1) ||
	    cJSON_GetObjectItemCaseSensitive(request, "cancel_run"))) {
		int failure = tool_result_error_copy(result, "invalid_arguments",
			"canvas_run: direct requires one target in the owning Chat turn. "
			"For multiple targets omit direct and submit all node_ids together.");
		return failure ? failure : NB_ERR_INVAL;
	}

	if (!rc && !direct && (context->result || (run_id && !context->preview))) {
		rc = canvas_execution_task(context->bridge, context->store, session, runtime,
					   request, context->result, &json, &diagnostic);
	} else if (!rc && !(direct && run_id)) {
		const char *cancel = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(request, "cancel_run"));
		if (cancel && !context->preview)
			rc = canvas_execution_cancel(context->bridge, context->store, session,
						     runtime->user_id, cancel, &json);
		else {
			if (!context->preview && (runtime->agent_depth > 0 || !runtime->turn_id))
				return NB_ERR_NOT_PERMITTED;

			rc = canvas_execution_submit(context->bridge, context->store, session,
				runtime->user_id, request, runtime->turn_id, context->preview,
				&json, &diagnostic);
			if (!rc && !context->preview) {
				const char *id = cJSON_GetStringValue(
					cJSON_GetObjectItemCaseSensitive(request, "request_id"));
				char *bound NB_CLEANUP(nb_charp_cleanup) = NULL;
				rc = canvas_execution_bind(context->store, session,
							   runtime->user_id, id, runtime->turn_id,
							   &bound);
				if (!rc) {
					cJSON *record NB_CLEANUP(cJSON_DeleteOwner) =
						cJSON_Parse(bound);
					const cJSON *value =
						cJSON_GetObjectItemCaseSensitive(record, "value");
					const char *status = cJSON_GetStringValue(
						cJSON_GetObjectItemCaseSensitive(value, "status"));
					if (!status)
						return NB_ERR_PROTOCOL;

					if (!direct || !strcmp(status, "completed"))
						return execution_run_response(result, &record);
				}
			}
		}
	}

	if (!rc && direct) {
		struct tool_runtime_context bound = *runtime;
		const char *id = run_id ? run_id :
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(request, "request_id"));
		cJSON *task NB_CLEANUP(cJSON_DeleteOwner) =
			execution_assignment(id, node, runtime->turn_id);
		if (!task)
			return NB_ERR_NOMEM;

		bound.task = task;
		nb_buf input_text NB_CLEANUP(nb_buf_destroy) = {0};
		rc = execution_begin(context, &bound, &input_text);
		if (rc && input_text.len)
			return tool_result_error_copy(result,
				rc == NB_ERR_IN_PROGRESS ? "canvas_dependency_pending" :
				"canvas_dispatch_failed", nb_buf_cstr(&input_text));

		if (!rc) {
			cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (!response || !cJSON_AddStringToObject(response, "run_id", id) ||
			    !cJSON_AddStringToObject(response, "node_id", node) ||
			    !cJSON_AddStringToObject(response, "input", nb_buf_cstr(&input_text)))
				return NB_ERR_NOMEM;

			return tool_result_success_take(result, &response);
		}
	}

	if (!rc)
		return tool_result_success_json_text_copy(result, json);

	const char *name = context->preview ? "canvas_plan" :
		context->result ? "canvas_result" : "canvas_run";
	if (rc == NB_ERR_BUSY || (rc == NB_ERR_EXISTS && *diagnostic.message)) {
		int failure = tool_result_error_copy(result,
			rc == NB_ERR_BUSY ? "canvas_run_busy" : "duplicate_submission",
			*diagnostic.message ? diagnostic.message :
			"canvas_run: another step is active. Inspect view=runs and collect "
			"existing work before retrying. Do not resubmit media.");
		return failure ? failure : rc;
	}

	if (diagnostic.invalid_dispatch) {
		int failure = tool_result_error_format(result, "invalid_arguments",
			"%s: %s", name, diagnostic.message);
		return failure ? failure : NB_ERR_INVAL;
	}

	if (diagnostic.invalid_settings) {
		int failure = tool_result_error_format(result, "invalid_arguments",
			"%s: %s Inspect view=models for options. Do not search memory "
			"or retry unchanged settings.", name, diagnostic.message);
		return failure ? failure : NB_ERR_INVAL;
	}

	if (*diagnostic.message) {
		const char *code = rc == NB_ERR_IN_PROGRESS ? "canvas_dependency_pending"
							   : "reference_limit";
		int failure = tool_result_error_copy(result, code, diagnostic.message);
		return failure ? failure : rc;
	}

	if (rc == NB_ERR_INVAL) {
		int failure = tool_result_error_format(result, "invalid_arguments",
			"%s: %s", name, context->result ?
			"Check run_id, node_id and the assigned text or asset_id." :
			run_id ? "Check run_id and node_id against the active run." :
			"Supply request_id, current revision and node_ids with 1 to 300 "
			"existing generation IDs. Inspect the board, not memory.");
		return failure ? failure : rc;
	}

	int response = tool_result_error_copy(
		result, rc == NB_ERR_AGAIN ? "canvas_revision_conflict" : "canvas_execution_failed",
		rc == NB_ERR_NOT_FOUND ? "Canvas binding, run, step or result is unavailable. "
					 "Inspect the canvas before retrying."
		: rc == NB_ERR_NOT_PERMITTED && run_id && !context->result &&
		  runtime->agent_depth <= 0
			? "Use direct=true only for a single ready output with a matching model. "
			  "Otherwise use spawn_agent with canvas_run_id and canvas_node_id."
		: rc == NB_ERR_UNSUPPORTED && run_id && !context->result
			? "This saved run has no authoritative dependency graph. "
			  "Stop its workflow and start a new run before claiming more steps."
		: rc == NB_ERR_STALE && run_id && !context->result
			? "Run or inputs changed. Inspect the canvas and start a fresh run."
		: rc == NB_ERR_AGAIN
			? "The canvas changed. Inspect its current revision before retrying."
			: nb_status_str(rc));
	return response ? response : rc;
}

int canvas_execution_tools_register(struct tool_registry *tools, struct tool_context *context,
				    struct fcgi_bridge *bridge, struct session_store *store)
{
	if (!tools || !context || !store)
		return NB_ERR_INVAL;

	const char *const names[] = {"canvas_plan", "canvas_run", "canvas_result"};
	const char *const descriptions[] = {
		"Preview a durable creative workflow without running models. Inspect first and "
		"pass the board revision. Returns dependency order; actual provider cost remains "
		"unknown until usage is reported. " CANVAS_BATCH_GUIDANCE,
		"Prepare a Canvas run owned by this Chat turn with request_id, revision and "
		"node_ids. " CANVAS_BATCH_GUIDANCE " "
		"Use direct=true for a single ready output in the owning Chat turn. "
		"Never delegate a step marked dispatch=direct. "
		"Otherwise pass canvas_run_id and canvas_node_id to spawn_agent for each "
		"ready pending step. Chat binds inputs and saves output automatically. "
		"Skip reused steps. Each variant needs a fresh worker. cancel_run stops the owning "
		"Chat turn.",
		"Record a claimed Canvas step's chosen output with run_id, node_id and text or "
		"asset_id. Only the claiming Chat agent turn can record its own output. Assets "
		"must "
		"be ready and generated by that turn. This persists a version without executing a "
		"model "
		"or marking it final. Inspect the returned run for remaining "
		"variants/dependencies.",
	};
	const char *schema =
		"{\"type\":\"object\",\"properties\":{"
		"\"request_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":96},"
		"\"revision\":{\"type\":\"string\",\"minLength\":1},"
		"\"node_ids\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":300,"
		"\"items\":{\"type\":\"string\"}},"
		"\"revision_node\":{\"type\":\"string\"},\"revision_version\":{\"type\":\"string\"}"
		","
		"\"run_id\":{\"type\":\"string\"},\"node_id\":{\"type\":\"string\"},"
		"\"direct\":{\"type\":\"boolean\"},"
		"\"cancel_run\":{\"type\":\"string\"}},\"additionalProperties\":false}";
	for (size_t index = 0; index < NB_ARRAY_SIZE(names); index++) {
		struct canvas_execution_tool *binding = calloc(1, sizeof(*binding));
		if (!binding)
			return NB_ERR_NOMEM;

		binding->bridge = bridge;
		binding->store = store;
		binding->preview = index == 0;
		binding->result = index == 2;
		struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {
			.origin = TOOL_ORIGIN_BUILTIN,
			.name = names[index],
			.description = descriptions[index],
			.flags = index == 0 ? TOOL_FLAG_READONLY : TOOL_FLAG_MANAGED_STATE,
			.input_schema = index == 2 ? "{\"type\":\"object\",\"properties\":{"
						     "\"run_id\":{\"type\":\"string\"},"
						     "\"node_id\":{\"type\":\"string\"},"
						     "\"text\":{\"type\":\"string\"},"
						     "\"asset_id\":{\"type\":\"string\"}},"
						     "\"required\":[\"run_id\",\"node_id\"],"
						     "\"additionalProperties\":false}"
						   : schema,
			.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
			.exec = execution_tool_call,
			.validate_call = index == 1 ? execution_validate_call : NULL,
			.task_adapter = index == 1 ? &execution_adapter : NULL,
			.user_data = binding,
			.user_data_destroy = free,
		};
		int rc = tool_register_take(tools, &spec);
		if (rc)
			return rc;
	}

	return NB_OK;
}
