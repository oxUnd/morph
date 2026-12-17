#include "sapi/cli/commands/media.h"
#include <string.h>
#include <limits.h>
#include <stdlib.h>
#include <nb/cleanup.h>
#include <nb/err.h>
#include "runtime/runtime.h"
#include "sapi/cli/application.h"
#include "sapi/cli/pages/chat.h"
#include "sapi/cli/services/turn.h"
#include "sapi/cli/application_internal.h"
#include "ext/ext.h"
#include "credits.h"
#include "config/config.h"
#include "render/image.h"
#include "sapi/cli/adapters/media/renderer.h"
#include "sapi/cli/services/composer.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/models/composer.h"
#include <nb/str.h>
#include <nb/utf8.h>
#include <sys/stat.h>
#include <unistd.h>
#include "stb_image.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/presentation/markdown.h"
#include "sapi/cli/commands/registry.h"

static int cli_media_workspace(struct cli_application *ctx, void *out)
{
	return nb_str_copy_to(nb_str_from_cstr(ctx->workdir), out, PATH_MAX);
}

static int cli_media_path(struct cli_application *ctx, nb_buf *out, const char *path)
{
	char workdir[PATH_MAX] = {0};
	if (ctx->sessions) {
		int rc = ctx->events ? cli_event_queue_call_owner(ctx, cli_media_workspace, workdir)
				     : cli_media_workspace(ctx, workdir);
		if (rc)
			return rc;
	}

	return cli_composer_media_path(out, workdir, path);
}

struct cli_media_attachment {
	const char *type;
	const char *path;
	int width, height;
	char label[64];
};

static int cli_media_enqueue(struct cli_application *ctx, void *opaque)
{
	struct cli_media_attachment *item = opaque;
	struct cli_composer_model *composer = &ctx->composer;
	if (!item) {
		nb_buf_clear(&composer->attachments);
		ctx->image_path[0] = '\0';
		return NB_OK;
	}

	if (!ctx->sessions && !strcmp(item->type, "Image"))
		return nb_str_copy_to(nb_str_from_cstr(item->path), ctx->image_path,
				      sizeof(ctx->image_path));

	const char *label = NULL;
	int rc = cli_composer_model_add_media(composer, item->type, item->path, item->width,
					      item->height, &label);
	if (rc)
		return rc;

	rc = nb_str_copy_to(nb_str_from_cstr(label), item->label, sizeof(item->label));
	if (rc)
		return rc;

	if (!nb_buf_printf(&composer->attachments, "%s [%s: %s]\n", label, item->type, item->path))
		return nb_buf_status(&composer->attachments);

	return NB_OK;
}

static int cli_media_attach(struct cli_application *ctx, const char *path, const char *expected)
{
	if (!ctx || !path || !*path)
		return NB_ERR_INVAL;

	nb_buf expanded NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf absolute NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = cli_media_path(ctx, &expanded, path);
	if (!rc)
		rc = nb_path_canonical(&absolute, nb_buf_cstr(&expanded), NULL);

	struct stat st;
	if (rc || stat(nb_buf_cstr(&absolute), &st) || !S_ISREG(st.st_mode) ||
	    access(nb_buf_cstr(&absolute), R_OK)) {
		CMD_ERROR(ctx, "file not found or unreadable: %s", path);
		return rc ? rc : NB_ERR_INVAL;
	}

	struct cli_media_attachment item = {
		.path = ctx->sessions ? nb_buf_cstr(&absolute) : nb_buf_cstr(&expanded),
		.type = cli_composer_clip_type(path),
	};
	if (!item.type) {
		int channels;
		if (!stbi_info(item.path, &item.width, &item.height, &channels)) {
			CMD_ERROR(ctx, "not a valid image file: %s", path);
			return NB_ERR_FORMAT;
		}

		item.type = "Image";
	}

	if (expected && strcmp(expected, item.type)) {
		CMD_ERROR(ctx, "expected a %s file", expected);
		return NB_ERR_FORMAT;
	}

	rc = ctx->events ? cli_event_queue_call_owner(ctx, cli_media_enqueue, &item)
			 : cli_media_enqueue(ctx, &item);
	if (rc)
		return rc;

	if (item.width > 0) {
		const struct config *config = runtime_config_borrow(ctx->runtime);
		cli_turn_record_media_credits(
			ctx, "image_input", credit_image_units_from_size(item.width, item.height),
			0, config->models.image.provider, config->models.image.model, NULL);
	}

	CMD_OK(ctx, "%s", item.label[0] ? item.label : "[IMAGE#1]");
	return NB_OK;
}

int cli_media_attach_image(struct cli_application *ctx, const char *path)
{
	return cli_media_attach(ctx, path, "Image");
}

static int cli_media_command_attach(struct cli_application *ctx, int argc, char **argv)
{
	if (argc != 2) {
		CMD_ERROR(ctx, "usage: %s <file_path>", argv[0]);
		return NB_ERR_INVAL;
	}

	if (!strcmp(argv[0], "/attach") && !strcmp(argv[1], "--clear")) {
		int rc = ctx->events ? cli_event_queue_call_owner(ctx, cli_media_enqueue, NULL)
				     : cli_media_enqueue(ctx, NULL);
		if (!rc)
			CMD_OK(ctx, "Pending attachments cleared");

		return rc;
	}

	const char *expected = !strcmp(argv[0], "/image") ? "Image" : NULL;
	return cli_media_attach(ctx, argv[1], expected);
}

int cli_media_handle_path(struct cli_application *ctx, const char *input, int *handled)
{
	if (!ctx || !input || !handled)
		return NB_ERR_INVAL;

	*handled = 0;
	char *copy NB_CLEANUP(nb_charp_cleanup) = strdup(input);
	if (!copy)
		return NB_ERR_NOMEM;

	char *argv[3];
	if (cli_argv_split(copy, argv, 3) != 1)
		return NB_OK;

	nb_buf resolved NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = cli_media_path(ctx, &resolved, argv[0]);
	if (rc)
		return rc;

	const char *path = nb_buf_cstr(&resolved);
	struct stat st;
	if (stat(path, &st) || !S_ISREG(st.st_mode))
		return NB_OK;

	int width, height, channels;
	if (!cli_composer_clip_type(path) && !stbi_info(path, &width, &height, &channels))
		return NB_OK;

	*handled = 1;
	return cli_media_attach(ctx, path, NULL);
}

static int cli_media_command_render(struct cli_application *ctx, int argc, char **argv)
{
	nb_buf expanded_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf file_contents_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	const char *path = cli_cmd_arg_borrow(argc, argv, 1);
	if (!path) {
		CMD_ERROR(ctx, "usage: /render <file_path>");
		return NB_ERR_INVAL;
	}

	int rc = cli_media_path(ctx, &expanded_path_buffer, path);
	if (rc)
		return rc;

	const char *expanded = nb_buf_cstr(&expanded_path_buffer);
	struct stat st;
	if (stat(expanded, &st) || !S_ISREG(st.st_mode)) {
		CMD_ERROR(ctx, "file not found: %s", expanded);
		return NB_ERR_NOT_FOUND;
	}

	const char *ext = strrchr(expanded, '.');
	if (ext)
		ext++;

	const char *type = cli_composer_clip_type(expanded);
	if (type) {
		const char *kind = !strcmp(type, "Audio") ? "audio" : "video";
		if (ctx->presentation_mode != CLI_PRESENT_EVENTS_JSON) {
			rc = cli_renderer_play(ctx, expanded);
			if (rc) {
				CMD_ERROR(ctx, "failed to play %s with mpv: %s", kind,
					  nb_status_str(rc));
				return rc;
			}
		}

		CMD_OK(ctx, "%s: %s", kind, path);
	} else if (ext && (strcasecmp(ext, "png") == 0 || strcasecmp(ext, "jpg") == 0 ||
			   strcasecmp(ext, "jpeg") == 0 || strcasecmp(ext, "gif") == 0 ||
			   strcasecmp(ext, "webp") == 0 || strcasecmp(ext, "bmp") == 0 ||
			   strcasecmp(ext, "tga") == 0 || strcasecmp(ext, "hdr") == 0)) {
		int w = 0, h = 0, ch = 0;
		if (!stbi_info(expanded, &w, &h, &ch)) {
			CMD_ERROR(ctx, "not a valid image file: %s", expanded);
			return NB_ERR_FORMAT;
		}

		if (cli_chat_active(ctx)) {
			rc = cli_chat_media(ctx, "image", expanded);
			if (rc)
				return rc;
		} else if (ctx->presentation_mode != CLI_PRESENT_EVENTS_JSON) {
			(void)cli_output_result_begin(ctx);
			image_render_terminal(ctx ? ctx->logger : NULL, expanded);
		}

		CMD_OK(ctx, "image: %s (%dx%d)", expanded, w, h);
	} else {
		rc = nb_file_read_all(expanded, &file_contents_buffer, 0, NULL);
		if (rc) {
			CMD_ERROR(ctx, "failed to read file: %s", expanded);
			return rc;
		}

		const char *text = nb_buf_cstr(&file_contents_buffer);
		if (strlen(text) != file_contents_buffer.len ||
		    nb_utf8_validate(nb_str_from_cstr(text), NULL) != NB_UTF8_OK) {
			CMD_ERROR(ctx, "unsupported binary file");
			return NB_ERR_FORMAT;
		}

		if (ctx->presentation_mode == CLI_PRESENT_EVENTS_JSON)
			cli_output_printf(ctx, "%s", text);
		else
			cli_markdown_render_ansi(ctx, text);
	}

	return NB_OK;
}

static const struct cli_command cli_media_entries[] = {
	{"/attach", cli_media_command_attach, "Attach media to the next message",
	 "/attach <file_path|--clear>", NULL},
	{"/image", cli_media_command_attach, "Attach an image", "/image <file_path>", NULL},
	{"/render", cli_media_command_render, "Render a file (image/video/audio/markdown)",
	 "/render <file_path>", NULL},
	{"/r", cli_media_command_render, "Alias for /render", "/r <file_path>", NULL},
};

struct cli_command_group cli_media_commands(void)
{
	return (struct cli_command_group){
		.entries = cli_media_entries,
		.count = (int)(sizeof(cli_media_entries) / sizeof(cli_media_entries[0])),
		.category = "Media",
	};
}
