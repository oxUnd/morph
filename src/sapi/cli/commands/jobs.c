#include "sapi/cli/commands/jobs.h"
#include <nb/err.h>
#include "runtime/runtime.h"
#include "sapi/cli/application.h"
#include "cJSON.h"
#include "sapi/cli/application_internal.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/commands/registry.h"
#include "sapi/cli/pages/jobs.h"
#include "sapi/cli/services/processes.h"
#include "sapi/cli/services/sessions.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/services/model_selection.h"
#include "sapi/cli/pages/chat.h"
#include "config/models.h"
#include "models/video_gen.h"
#include <nb/cleanup.h>
#include <nb/buf.h>
#include <string.h>

static int cli_jobs_command_jobs(struct cli_application *ctx, int argc, char **argv)
{
	const char *id = cli_cmd_arg_borrow(argc, argv, 1);
	if (id && !strcmp(id, "stop")) {
		id = cli_cmd_arg_borrow(argc, argv, 2);
		if (!id) {
			CMD_ERROR(ctx, "usage: /jobs stop <id>");
			return NB_ERR_INVAL;
		}

		int rc = cli_process_stop(ctx, id);
		if (!rc)
			CMD_OK(ctx, "stop requested: %s", id);
		else
			CMD_ERROR(ctx, "%s",
				  nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

		return rc;
	}

	if (ctx->presentation_mode == CLI_PRESENT_INTERACTIVE && isatty(STDIN_FILENO)) {
		int rc = cli_jobs_view(ctx, id);
		if (rc)
			CMD_ERROR(ctx, "%s",
				  nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

		return rc;
	}

	cJSON *data = NULL;
	int rc = id ? cli_process_read(ctx, id, &data) : cli_process_list(ctx, &data);
	if (!rc) {
		char *json = cJSON_Print(data);
		if (!json)
			rc = NB_ERR_NOMEM;
		else {
			cli_output_printf(ctx, "%s\n", json);
			free(json);
		}
	}

	cJSON_Delete(data);
	if (rc)
		CMD_ERROR(ctx, "%s", nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

	return rc;
}

struct cli_jobs_video_request {
	int64_t session_id;
	const char *input;
	int interactive;
};

static int cli_jobs_video_submit(struct cli_application *ctx, void *opaque)
{
	struct cli_jobs_video_request *request = opaque;
	if (cli_sessions_current_id(ctx) != request->session_id)
		return NB_ERR_STALE;

	if (cli_sessions_active(ctx))
		return NB_ERR_BUSY;

	if (ctx->composer.attachments.len || ctx->image_path[0]) {
		CMD_ERROR(ctx, "Send pending attachments first or use /attach --clear");
		return NB_ERR_BUSY;
	}

	request->interactive = cli_chat_active(ctx);
	return request->interactive ? cli_sessions_submit(ctx, request->input, NULL) : NB_OK;
}

/* Video task ownership and authorization are private to vid_gen. Route this
 * request through the current conversation just like a typed prompt. */
static int cli_jobs_video(struct cli_application *ctx, int argc, char **argv)
{
	int resume = argc > 1 && !strcmp(argv[1], "resume");
	const char *id = resume ? cli_cmd_arg_borrow(argc, argv, 2) : NULL;
	const char *key = cli_cmd_arg_borrow(argc, argv, resume ? 3 : 2);
	if (key && !strcmp(key, "--default"))
		key = "";

	if (argc < 2 || argc > (resume ? 4 : 3) || (!resume && strcmp(argv[1], "list")) ||
	    (resume &&
	     (!id || !*id || strlen(id) >= sizeof(((struct video_result *)0)->task_id) ||
	      id[strspn(id,
			"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")])) ||
	    (key && *key && !config_model_key_valid(key))) {
		CMD_ERROR(ctx,
			  "usage: /video-jobs list [key] or /video-jobs resume <task_id> [key]");
		return NB_ERR_INVAL;
	}

	struct cli_model_snapshot snapshot NB_CLEANUP(cli_model_snapshot_cleanup) = {0};
	int rc = cli_model_selection_read(ctx, &snapshot);
	if (rc)
		return rc;

	if (snapshot.session_id <= 0) {
		CMD_ERROR(ctx, "Switch to the conversation that submitted the video first");
		return NB_ERR_NO_DATA;
	}

	const cJSON *keys = cJSON_GetObjectItemCaseSensitive(snapshot.data, "model_keys");
	const char *active = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(keys, "video"));
	const cJSON *entry = cli_model_selection_entry(snapshot.data, "video",
						       key	? key
						       : active ? active
								: "");
	if (!entry || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured"))) {
		CMD_ERROR(ctx, "Video model unavailable. See /model list video");
		return NB_ERR_NOT_FOUND;
	}

	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!args || (resume && !cJSON_AddStringToObject(args, "action", "resume")) ||
	    (id && !cJSON_AddStringToObject(args, "task_id", id)) ||
	    (key && !cJSON_AddStringToObject(args, "model_key", key)))
		return NB_ERR_NOMEM;

	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(args);
	nb_buf input NB_CLEANUP(nb_buf_destroy) = {0};
	if (!json ||
	    !nb_buf_printf(&input,
			   "Check saved video tasks for this conversation. Call only %s with %s. "
			   "Report its result. Do not generate, resubmit or switch connections.",
			   resume ? "vid_gen" : "list_video_tasks", json))
		return NB_ERR_NOMEM;

	struct cli_jobs_video_request request = {
		.session_id = snapshot.session_id,
		.input = nb_buf_cstr(&input),
	};
	rc = cli_event_queue_call_owner(ctx, cli_jobs_video_submit, &request);
	if (!rc && !request.interactive)
		rc = cli_sessions_execute(ctx, request.input, NULL);

	return rc;
}

struct cli_command_group cli_job_commands(void)
{
	static const struct cli_command commands[] = {
		{"/video-jobs", cli_jobs_video, "Ask Chat to list or resume saved video tasks",
		 "/video-jobs list [key] | /video-jobs resume <task_id> [key]", NULL},
		{"/jobs", cli_jobs_command_jobs, "Inspect background commands",
		 "/jobs [id|stop id]", NULL},
	};
	return (struct cli_command_group){commands, (int)(sizeof(commands) / sizeof(commands[0])),
					  "Runtime"};
}
