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

static int execution_tool_call(const char *input, struct tool_result *result, void *data)
{
	struct canvas_execution_tool *context = data;
	const struct tool_runtime_context *runtime = result->runtime;
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(input);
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

	if (!rc && context->result) {
		const char *asset =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(request, "asset_id"));
		rc = asset && runtime->turn_id
			     ? canvas_execution_result(context->store, session, runtime->user_id,
						       runtime->turn_id, asset)
			     : NB_ERR_INVAL;
		if (!rc)
			return tool_result_success_json_text_copy(result, "{\"recorded\":true}");
	} else if (!rc) {
		const char *cancel = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(request, "cancel_run"));
		if (cancel && !context->preview)
			rc = canvas_execution_cancel(context->bridge, context->store, session,
						     runtime->user_id, cancel, &json);
		else
			rc = canvas_execution_submit(context->bridge, context->store,
				session, runtime->user_id,
						     request, context->preview, &json);
	}

	if (!rc)
		return tool_result_success_json_text_copy(result, json);

	int response = tool_result_error_copy(
		result, rc == NB_ERR_AGAIN ? "canvas_revision_conflict" : "canvas_execution_failed",
		rc == NB_ERR_NOT_FOUND ? "Canvas binding, run, step or result is unavailable. "
					 "Inspect the canvas before retrying."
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
		"Start a durable canvas workflow. Pass node_ids, the inspected revision and a "
		"unique request_id; identical retries replay the same run. Normal tool permissions "
		"and quotas apply. Runs continue after the browser closes. Use cancel_run to stop "
		"a specific run; completed effects remain.",
		"Choose the ready asset produced by this workflow turn as its current result. "
		"Inspect assets to obtain asset_id. This explicit choice prevents intermediate "
		"attempts from becoming downstream inputs. Does not mark the result final.",
	};
	const char *schema =
		"{\"type\":\"object\",\"properties\":{"
		"\"request_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":96},"
		"\"revision\":{\"type\":\"string\",\"minLength\":1},"
		"\"node_ids\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":300,"
		"\"items\":{\"type\":\"string\"}},"
		"\"revision_node\":{\"type\":\"string\"},\"revision_version\":{\"type\":\"string\"}"
		","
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
			.flags = index == 0 ? TOOL_FLAG_READONLY : 0,
			.input_schema =
				index == 2 ? "{\"type\":\"object\",\"properties\":{"
					     "\"asset_id\":{\"type\":\"string\",\"minLength\":1}},"
					     "\"required\":[\"asset_id\"],\"additionalProperties\":"
					     "false}"
					   : schema,
			.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
			.exec = execution_tool_call,
			.user_data = binding,
			.user_data_destroy = free,
		};
		int rc = tool_register_take(tools, &spec);
		if (rc)
			return rc;
	}

	return NB_OK;
}
