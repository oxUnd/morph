#include "sapi/cli/services/processes.h"

#include "sapi/cli/application.h"
#include "sapi/cli/models/jobs.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/services/sessions.h"
#include "runtime/runtime.h"
#include <nb/cleanup.h>
#include <string.h>

static int cli_processes_capture(struct cli_application *ctx, void *data)
{
	*(int64_t *)data = cli_sessions_current_id(ctx);
	return NB_OK;
}

int cli_process_session(struct cli_application *ctx, int64_t *id)
{
	if (!ctx || !id)
		return NB_ERR_INVAL;

	return ctx->events ? cli_event_queue_call_owner(ctx, cli_processes_capture, id)
			   : cli_processes_capture(ctx, id);
}

static int cli_processes_request(struct cli_application *ctx, const char *method,
	const char *id, cJSON **out)
{
	int64_t session = 0;
	int rc = cli_process_session(ctx, &session);
	if (rc)
		return rc;

	if (session <= 0) {
		if (!strcmp(method, "process.stop"))
			return runtime_process_stop(ctx->runtime, id);

		return id ? runtime_process_read(ctx->runtime, id, out)
			  : runtime_process_list(ctx->runtime, out);
	}

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !cJSON_AddNumberToObject(params, "session_id", (double)session) ||
	    (id && !cJSON_AddStringToObject(params, "process_id", id)))
		return NB_ERR_NOMEM;

	return cli_sessions_request(ctx, method, params, out);
}

static int cli_processes_annotate(struct cli_application *ctx, void *opaque)
{
	cJSON *data = opaque;
	if (!cJSON_IsArray(data))
		return cli_jobs_model_annotate(ctx->jobs, data);

	cJSON *job;
	cJSON_ArrayForEach (job, data) {
		int rc = cli_jobs_model_annotate(ctx->jobs, job);
		if (rc)
			return rc;
	}

	return NB_OK;
}

static int cli_processes_report(struct cli_application *ctx, int rc, cJSON **out)
{
	if (rc)
		return rc;

	return ctx->events ? cli_event_queue_call_owner(ctx, cli_processes_annotate, *out)
			   : cli_processes_annotate(ctx, *out);
}

int cli_process_list(struct cli_application *ctx, cJSON **out)
{
	int rc = cli_processes_request(ctx, "process.list", NULL, out);
	return cli_processes_report(ctx, rc, out);
}

int cli_process_read(struct cli_application *ctx, const char *id, cJSON **out)
{
	if (!id)
		return NB_ERR_INVAL;

	int rc = cli_processes_request(ctx, "process.read", id, out);
	return cli_processes_report(ctx, rc, out);
}

int cli_process_stop(struct cli_application *ctx, const char *id)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	return cli_processes_request(ctx, "process.stop", id, &result);
}
