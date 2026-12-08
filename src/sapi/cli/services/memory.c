#include "sapi/cli/services/memory.h"

#include "sapi/cli/application.h"
#include "sapi/cli/services/sessions.h"
#include "runtime/services.h"
#include "runtime/client.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/time.h>

#include <stdlib.h>
#include <string.h>

#define CLI_MEMORY_QUERY_TIMEOUT_MS 30000

struct cli_memory_query {
	struct runtime_client *client;
	int64_t deadline;
};

void cli_memory_query_cleanup(struct cli_memory_query **owner)
{
	struct cli_memory_query *query = *owner;
	if (!query)
		return;

	runtime_client_close(query->client);
	free(query);
	*owner = NULL;
}

int cli_memory_query_start(struct cli_application *ctx, const char *text,
	struct cli_memory_query **out)
{
	if (!ctx || !out || *out)
		return NB_ERR_INVAL;

	struct cli_memory_query *query NB_CLEANUP(cli_memory_query_cleanup) =
		calloc(1, sizeof(*query));
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!query || !params)
		return NB_ERR_NOMEM;

	int64_t session_id = cli_sessions_current_id(ctx);
	int rc = session_id > 0 ? NB_OK : runtime_session_current_id(ctx->runtime, &session_id);
	if (rc)
		return rc;

	if (!cJSON_AddNumberToObject(params, "session_id", (double)session_id) ||
	    !cJSON_AddStringToObject(params, "query", text ? text : ""))
		return NB_ERR_NOMEM;

	const struct runtime_client_options options = {
		.capabilities = RUNTIME_CLIENT_READ | RUNTIME_CLIENT_MANAGE,
	};
	rc = runtime_client_open(ctx->runtime, &options, &query->client);
	if (rc)
		return rc;

	const struct runtime_command command = {
		.id = "memory-report", .method = "memory.report", .params = params,
	};
	rc = runtime_client_request_copy(query->client, &command);
	if (rc)
		return rc;

	query->deadline = nb_time_monotonic_ms() + CLI_MEMORY_QUERY_TIMEOUT_MS;
	*out = query;
	query = NULL;
	return NB_OK;
}

int cli_memory_query_poll(struct cli_memory_query *query, cJSON **out)
{
	if (!query || !out || *out)
		return NB_ERR_INVAL;

	struct runtime_message *message NB_CLEANUP(runtime_message_cleanup) = NULL;
	int rc = runtime_client_try_receive(query->client, &message);
	if (rc == NB_ERR_AGAIN || rc == NB_ERR_TIMEOUT)
		return nb_time_monotonic_ms() >= query->deadline ? NB_ERR_TIMEOUT : NB_ERR_AGAIN;

	if (rc)
		return rc;

	if (message->kind != RUNTIME_MESSAGE_RESPONSE ||
	    !message->id || strcmp(message->id, "memory-report"))
		return NB_ERR_PARSE;

	if (message->error_code)
		return message->error_code;

	*out = message->data;
	message->data = NULL;
	return NB_OK;
}

int cli_memory_request(struct cli_application *ctx, const char *method,
	const cJSON *params, cJSON **out)
{
	if (!ctx || !method || !out || *out)
		return NB_ERR_INVAL;

	if (ctx->sessions && cli_sessions_current_id(ctx) > 0)
		return cli_sessions_request_current(ctx, method, params, out);

	const char *query = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "query"));
	if (!strcmp(method, "memory.report"))
		return runtime_memory_report_copy(ctx->runtime, query, out);

	char *text NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = 0;
	if (!strcmp(method, "memory.read"))
		text = runtime_memory_render_current_copy(ctx->runtime, 0);
	else if (!strcmp(method, "memory.jobs"))
		text = runtime_memory_background_render_copy(ctx->runtime);
	else if (!strcmp(method, "preference.read"))
		text = runtime_preferences_render_copy(ctx->runtime,
			cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "history")));
	else if (!strcmp(method, "preference.update"))
		rc = runtime_preference_set(ctx->runtime,
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "scope")),
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "key")),
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "value")));
	else if (!strcmp(method, "memory.retry"))
		rc = runtime_memory_retry_current(ctx->runtime);
	else if (!strcmp(method, "memory.clear"))
		rc = runtime_memory_clear_current(ctx->runtime, (enum memory_clear_scope)
			cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(params, "scope")));
	else
		return NB_ERR_UNSUPPORTED;

	if (rc != 0)
		return rc;

	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!result || (text && !cJSON_AddStringToObject(result, "text", text)))
		return NB_ERR_NOMEM;

	*out = cJSON_StealOwner(&result);
	return 0;
}

char *cli_memory_text_copy(struct cli_application *ctx, const char *method,
	const cJSON *params)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = cli_memory_request(ctx, method, params, &result);
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result, "text"));
	return rc == 0 && text ? strdup(text) : NULL;
}
