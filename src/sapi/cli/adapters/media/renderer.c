#include "sapi/cli/adapters/media/renderer.h"
#include "sapi/cli/application.h"
#include "sapi/cli/pages/chat.h"
#include <nb/cleanup.h>
#include "sapi/cli/presentation/presenter_state.h"
#include "render/image.h"
#include "render/video.h"
#include "runtime/runtime.h"
#include "sapi/cli/services/command_job.h"
#include <nb/file.h>
#include <nb/process.h>
#include "sapi/cli/application_internal.h"
#include "media/image.h"
#include "errors.h"
#include "stb_image.h"
#include <nothing/tui/media.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

static void cli_renderer_pixels_cleanup(unsigned char **owner)
{
	stbi_image_free(*owner);
	*owner = NULL;
}

static void cli_renderer_preview_cleanup(char **owner)
{
	if (*owner)
		unlink(*owner);

	nb_charp_cleanup(owner);
}

int cli_renderer_media_asset_create_copy(const char *type, const char *path,
	struct nt_media_asset **out)
{
	if (!type || !path || !*path || !out || *out)
		return NB_ERR_INVAL;

	char *preview NB_CLEANUP(cli_renderer_preview_cleanup) = NULL;
	if (!strcmp(type, "video")) {
		int rc = video_preview_create_copy(path, &preview);
		if (rc)
			return rc;

		path = preview;
	} else if (strcmp(type, "image"))
		return NB_ERR_UNSUPPORTED;

	int width = 0, height = 0, channels = 0;
	unsigned char *pixels NB_CLEANUP(cli_renderer_pixels_cleanup) =
		image_load_bounded_copy(path, &width, &height, &channels, 4);
	if (!pixels)
		return NB_ERR_FORMAT;

	return nt_media_asset_create_rgba(out, pixels, width, height);
}

void cli_renderer_media(const char *type, const char *path, void *user)
{
	struct cli_application *ctx = (struct cli_application *)user;
	if (cli_chat_active(ctx)) {
		(void)cli_chat_media(ctx, type, path);
		return;
	}

	/*
	 * Markdown invokes this adapter at the media node's document position.
	 * Artifact/observation events only announce paths and never call it.
	 */
	if (ctx && ctx->presenter && path && path[0]) {
		if (nb_map_has_cstr(ctx->presenter->rendered_artifacts, path))
			return;

		(void)nb_map_put_cstr(ctx->presenter->rendered_artifacts, path, (void *)1, NULL);
	}

	if (strcmp(type, "image") == 0) {
		image_render_terminal(ctx ? ctx->logger : NULL, path);
	} else if (strcmp(type, "video") == 0) {
		(void)video_render_terminal_preview(ctx ? ctx->logger : NULL, path);
	}
}

static int cli_renderer_cancelled(void *opaque)
{
	struct cli_application *ctx = opaque;
	return nb_atomic_int_load(&ctx->interrupted) ||
	       (ctx->input_job && nb_cancel_requested(&ctx->input_job->cancel));
}

int cli_renderer_play(struct cli_application *ctx, const char *path)
{
	nb_buf absolute NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = nb_path_canonical(&absolute, path, NULL);
	if (rc)
		return rc;

	const struct config *config = runtime_config_borrow(ctx->runtime);
	char *args NB_CLEANUP(nb_charp_cleanup) = strdup(config->render.mpv_args);
	if (!args)
		return NB_ERR_NOMEM;

	const char *argv[64] = {"mpv"};
	size_t count = 1;
	char *save = NULL;
	for (char *arg = strtok_r(args, " ", &save); arg; arg = strtok_r(NULL, " ", &save)) {
		if (count + 3 >= sizeof(argv) / sizeof(argv[0]))
			return NB_ERR_TOO_BIG;

		argv[count++] = arg;
	}

	argv[count++] = "--";
	argv[count] = nb_buf_cstr(&absolute);
	nb_process_options options = {
		.argv = argv,
		.search_path = true,
		.close_fds = true,
		.new_group = true,
		.stdin_mode = NB_PROCESS_NULL,
		.stdout_mode = NB_PROCESS_NULL,
		.stderr_mode = NB_PROCESS_PIPE,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	rc = nb_process_spawn(&options, &child, NULL);
	if (rc)
		return rc;

	nb_process_exchange_options exchange = {
		.timeout_ms = 24 * 60 * 60 * 1000,
		.max_output = BUFSIZ,
		.cancelled = cli_renderer_cancelled,
		.cancel_ctx = ctx,
	};
	nb_buf output NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf errors NB_CLEANUP(nb_buf_destroy) = {0};
	int status = 0;
	rc = nb_process_exchange(child, "", 0, &exchange, &output, &errors, &status, NULL);
	if (rc)
		return rc;

	return status == 0 ? NB_OK : status == 127 ? NB_ERR_NOT_FOUND : NB_ERR_IO;
}
