#include "sapi/fastcgi/services/canvas_execution.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "agent/tool.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>

struct canvas_execution_tool {
	struct fcgi_bridge *bridge;
	struct session_store *store;
	bool preview;
	bool result;
};

static int execution_validate_call(void *data, const char *tool, const char *input,
				   const struct tool_runtime_context *runtime, bool authorized)
{
	struct canvas_execution_tool *context = data;
	return canvas_execution_validate_call(context->store, runtime, tool, input, authorized);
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
	if (!rc && (context->result || (run_id && !context->preview))) {
		rc = canvas_execution_task(context->bridge, context->store, session, runtime,
					   request, context->result, &json, &diagnostic);
	} else if (!rc) {
		const char *cancel = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(request, "cancel_run"));
		if (cancel && !context->preview)
			rc = canvas_execution_cancel(context->bridge, context->store, session,
						     runtime->user_id, cancel, &json);
		else {
			if (!context->preview && (runtime->agent_depth > 0 || !runtime->turn_id))
				return NB_ERR_NOT_PERMITTED;

			rc = canvas_execution_submit(context->bridge, context->store, session,
						     runtime->user_id, request, context->preview,
						     &json, &diagnostic);
			if (!rc && !context->preview) {
				const char *id = cJSON_GetStringValue(
					cJSON_GetObjectItemCaseSensitive(request, "request_id"));
				char *bound NB_CLEANUP(nb_charp_cleanup) = NULL;
				rc = canvas_execution_bind(context->store, session,
							   runtime->user_id, id, runtime->turn_id,
							   &bound);
				if (!rc) {
					free(json);
					json = bound;
					bound = NULL;
				}
			}
		}
	}

	if (!rc)
		return tool_result_success_json_text_copy(result, json);

	if (*diagnostic.message) {
		const char *code = rc == NB_ERR_IN_PROGRESS ? "canvas_dependency_pending"
							   : "reference_limit";
		int failure = tool_result_error_copy(result, code, diagnostic.message);
		return failure ? failure : rc;
	}

	int response = tool_result_error_copy(
		result, rc == NB_ERR_AGAIN ? "canvas_revision_conflict" : "canvas_execution_failed",
		rc == NB_ERR_NOT_FOUND ? "Canvas binding, run, step or result is unavailable. "
					 "Inspect the canvas before retrying."
		: rc == NB_ERR_NOT_PERMITTED && run_id && !context->result &&
		  runtime->agent_depth <= 0
			? "The root Chat agent coordinates only. "
			  "Spawn a child or follow up an idle "
			  "worker, then let that child claim and execute this step in its own turn."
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
		"unknown until usage is reported.",
		"Prepare a Canvas run owned by this Chat turn with request_id, revision and "
		"node_ids. "
		"Then claim a step using run_id and node_id; returns exact input and settings. "
		"This tool never executes models. Chat executes generation tools or delegates "
		"every generation step to a Chat child through spawn_agent/followup_task, "
		"including default text/media. Skip steps already marked reused. "
		"Workers claim their own steps after "
		"dependencies "
		"finish. Each variant needs a fresh Chat agent turn. cancel_run stops the owning "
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
			.user_data = binding,
			.user_data_destroy = free,
		};
		int rc = tool_register_take(tools, &spec);
		if (rc)
			return rc;
	}

	return NB_OK;
}
