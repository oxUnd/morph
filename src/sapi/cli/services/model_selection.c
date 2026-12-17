#include "sapi/cli/services/model_selection.h"

#include "sapi/cli/application.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/services/sessions.h"
#include "runtime/runtime.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/str.h>
#include <string.h>

void cli_model_snapshot_cleanup(struct cli_model_snapshot *snapshot)
{
	cJSON_Delete(snapshot->data);
	memset(snapshot, 0, sizeof(*snapshot));
}

static int cli_model_selection_capture(struct cli_application *ctx, void *data)
{
	int64_t *id = data;
	if (ctx->sessions) {
		*id = cli_sessions_current_id(ctx);
		return NB_OK;
	}

	return runtime_session_current_id(ctx->runtime, id);
}

static int cli_model_selection_request(struct cli_application *ctx, const char *method,
	const cJSON *params, cJSON **out)
{
	return ctx->sessions ? cli_sessions_request(ctx, method, params, out)
		: NB_ERR_UNSUPPORTED;
}

static int cli_model_selection_publish(struct cli_application *ctx, void *data)
{
	struct cli_model_snapshot *snapshot = data;
	return ctx->sessions ? cli_sessions_model_update(ctx, snapshot->session_id, snapshot->data,
							 snapshot->raw, snapshot->reset_text)
			     : NB_OK;
}

static int cli_model_selection_notify(struct cli_application *ctx, struct cli_model_snapshot *out)
{
	return ctx->events ? cli_event_queue_call_owner(ctx, cli_model_selection_publish, out)
		: cli_model_selection_publish(ctx, out);
}

static int cli_model_selection_adopt(struct cli_application *ctx, void *data)
{
	if (cli_sessions_current_id(ctx) > 0)
		return NB_ERR_CANCELLED;

	int rc = cli_sessions_select(ctx, *(int64_t *)data);
	if (!rc)
		ctx->session_auto_named = 0;

	return rc;
}

static int cli_model_selection_bind(struct cli_application *ctx, int64_t *id)
{
	int64_t selected = 0;
	int rc = cli_event_queue_call_owner(ctx, cli_model_selection_capture, &selected);
	if (rc || selected > 0)
		return rc ? rc : NB_ERR_CANCELLED;

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params)
		return NB_ERR_NOMEM;

	rc = cli_model_selection_request(ctx, "session.create", params, &created);
	if (rc)
		return rc;

	const cJSON *number = cJSON_GetObjectItemCaseSensitive(created, "id");
	if (!cJSON_IsNumber(number) || number->valuedouble <= 0)
		return NB_ERR_PROTOCOL;

	*id = (int64_t)number->valuedouble;
	rc = cli_event_queue_call_owner(ctx, cli_model_selection_adopt, id);
	if (rc && cJSON_AddNumberToObject(params, "session_id", (double)*id))
		cli_model_selection_request(ctx, "session.delete", params, NULL);

	return rc;
}

int cli_model_selection_read(struct cli_application *ctx, struct cli_model_snapshot *out)
{
	if (!ctx || !out || out->data)
		return NB_ERR_INVAL;

	int rc = ctx->events ? cli_event_queue_call_owner(ctx, cli_model_selection_capture,
		&out->session_id) : cli_model_selection_capture(ctx, &out->session_id);
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (rc)
		return rc;

	if (!params || !(out->session_id > 0
	    ? cJSON_AddNumberToObject(params, "session_id", (double)out->session_id)
	    : cJSON_AddStringToObject(params, "scope", "defaults")))
		return NB_ERR_NOMEM;

	rc = cli_model_selection_request(ctx, "model.get", params, &out->data);
	return rc ? rc : cli_model_selection_notify(ctx, out);
}

int cli_model_selection_apply(struct cli_application *ctx, int64_t session_id,
	const char *type, const char *key, const char *raw, struct cli_model_snapshot *out)
{
	if (!ctx || !out || out->data || session_id < 0 || (!key && !raw) || (key && raw))
		return NB_ERR_INVAL;

	if (!session_id) {
		if (key && key[0]) {
			struct cli_model_snapshot defaults NB_CLEANUP(cli_model_snapshot_cleanup) = {0};
			int read_rc = cli_model_selection_read(ctx, &defaults);
			if (read_rc)
				return read_rc;

			const cJSON *entry = cli_model_selection_entry(defaults.data, type, key);
			if (!entry || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured")))
				return NB_ERR_NOT_FOUND;
		}

		int bind_rc = cli_model_selection_bind(ctx, &session_id);
		if (bind_rc)
			return bind_rc;
	}

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !cJSON_AddNumberToObject(params, "session_id", (double)session_id) ||
	    (raw && !cJSON_AddStringToObject(params, "model", raw)) ||
	    (key && (!cJSON_AddStringToObject(params, "type", type) ||
		!cJSON_AddStringToObject(params, "model_key", key))))
		return NB_ERR_NOMEM;

	out->session_id = session_id;
	int rc = cli_model_selection_request(ctx, "model.update", params, &out->data);
	if (rc)
		return rc;

	if (raw || !strcmp(type, "text")) {
		cJSON *context NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		int context_rc = cli_model_selection_request(ctx, "context.get", params, &context);
		const cJSON *limit = cJSON_GetObjectItemCaseSensitive(context, "limit");
		if (!context_rc && cJSON_IsNumber(limit) &&
		    !cJSON_AddNumberToObject(out->data, "context_limit", limit->valuedouble))
			return NB_ERR_NOMEM;
	}

	out->raw = raw;
	out->reset_text = !raw && !strcmp(type, "text");
	rc = cli_model_selection_notify(ctx, out);
	out->raw = NULL;
	out->reset_text = 0;
	return rc;
}

const cJSON *cli_model_selection_entry(const cJSON *snapshot, const char *type, const char *key)
{
	const cJSON *entries = cJSON_GetObjectItemCaseSensitive(
		cJSON_GetObjectItemCaseSensitive(snapshot, "model_catalog"), type);
	for (const cJSON *entry = entries ? entries->child : NULL; entry; entry = entry->next) {
		const char *candidate = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "key"));
		if (candidate && !strcmp(candidate, key))
			return entry;
	}

	return NULL;
}
