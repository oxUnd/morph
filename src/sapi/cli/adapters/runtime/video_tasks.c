#include "sapi/cli/adapters/runtime/video_tasks.h"

#include "agent/tool.h"
#include "agent/tool_runtime.h"
#include "config/models.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <string.h>

/* A status query returns text, never a generated artifact. Keep it distinct
 * in the transcript while dispatching the actual query through vid_gen with
 * its normal permission checks, model binding and conversation ownership. */
static int cli_video_tasks_list(const char *input, struct tool_result *result, void *registry)
{
	if (!result || !result->runtime || result->runtime->agent_depth ||
	    (result->runtime->agent_id && *result->runtime->agent_id &&
	     strcmp(result->runtime->agent_id, "/root")))
		return NB_ERR_NOT_PERMITTED;

	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(input);
	const cJSON *key = cJSON_GetObjectItemCaseSensitive(args, "model_key");
	const char *value = cJSON_GetStringValue(key);
	if (!cJSON_IsObject(args) || cJSON_GetArraySize(args) != (key ? 1 : 0) ||
	    (key && (!value || (*value && !config_model_key_valid(value))))) {
		tool_result_error_copy(
			result, "invalid_arguments",
			"list_video_tasks: supply only model_key with a configured video "
			"alias, or omit it for the current video model.");
		return NB_ERR_INVAL;
	}

	if (!cJSON_AddStringToObject(args, "action", "list"))
		return NB_ERR_NOMEM;

	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(args);
	return json ? tool_exec(registry, "vid_gen", json, result) : NB_ERR_NOMEM;
}

int cli_video_tasks_register(struct tool_registry *tools, struct tool_context *context, void *data)
{
	(void)context;
	(void)data;
	if (!tool_borrow(tools, "vid_gen"))
		return NB_OK;

	struct tool_spec spec = {
		.origin = TOOL_ORIGIN_BUILTIN,
		.name = "list_video_tasks",
		.description =
			"List saved video tasks for the current conversation without "
			"generating media. Primary agent only. Use the original video model_key "
			"if needed. To resume an existing ID use vid_gen with action=resume.",
		.flags = TOOL_FLAG_READONLY,
		.input_schema = "{\"type\":\"object\",\"additionalProperties\":false,"
				"\"properties\":{\"model_key\":{\"type\":\"string\"}}}",
		.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
		.exec = cli_video_tasks_list,
		.user_data = tools,
	};
	return tool_register_borrow(tools, &spec);
}
