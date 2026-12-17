#include "sapi/cli/services/composer.h"
#include "sapi/cli/adapters/media/image_probe.h"
#include "sapi/cli/models/composer.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include "errors.h"
#include <nb/file.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

int cli_composer_media_path(nb_buf *out, const char *workdir, const char *path)
{
	nb_buf expanded NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = nb_path_expand(&expanded, path, NULL);
	if (rc)
		return rc;

	nb_buf_clear(out);
	if (workdir && *workdir && !nb_path_is_absolute(nb_buf_cstr(&expanded)))
		return nb_path_join(out, workdir, nb_buf_cstr(&expanded));

	nb_buf_move(out, &expanded);
	return NB_OK;
}

const char *cli_composer_clip_type(const char *path)
{
	const char *extension = path ? strrchr(path, '.') : NULL;
	if (!extension)
		return NULL;

	static const char *const audio[] = {
		"mp3", "wav", "pcm", "flac", "aac", "m4a", "ogg", "opus", "aiff", "aif", "weba",
	};
	static const char *const video[] = {
		"mp4", "mov", "avi", "mkv", "webm", "flv", "m4v", "mpeg", "mpg",
	};
	for (size_t i = 0; i < sizeof(audio) / sizeof(audio[0]); i++)
		if (!strcasecmp(extension + 1, audio[i]))
			return "Audio";

	for (size_t i = 0; i < sizeof(video) / sizeof(video[0]); i++)
		if (!strcasecmp(extension + 1, video[i]))
			return "Video";

	return NULL;
}

static int cli_composer_add_path(struct cli_composer_model *composer, const char *path,
				 const char **label)
{
	struct stat st;
	if (stat(path, &st) || !S_ISREG(st.st_mode) || access(path, R_OK))
		return NB_ERR_INVAL;

	const char *type = cli_composer_clip_type(path);
	if (!type)
		return cli_composer_service_add_image(composer, path, label);

	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = nb_path_canonical(&canonical, path, NULL);
	return rc ? rc
		  : cli_composer_model_add_media(composer, type, nb_buf_cstr(&canonical), 0, 0,
						 label);
}

int cli_composer_service_add_image(struct cli_composer_model *composer, const char *path,
				   const char **label)
{
	nb_buf expanded_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int expanded_path_status = NB_OK;

	char *expanded;
	char *absolute;
	int width;
	int height;
	int rc;

	if (!composer || !path || !label)
		return NB_ERR_INVAL;

	expanded =
		((expanded_path_status = nb_path_expand(&expanded_path_buffer, path, NULL)) == NB_OK
			 ? strdup(nb_buf_cstr(&expanded_path_buffer))
			 : NULL);
	if (!expanded)
		return expanded_path_status != NB_OK ? expanded_path_status : NB_ERR_NOMEM;

	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
	rc = nb_path_canonical(&canonical, expanded, NULL);
	absolute = rc == NB_OK ? strdup(nb_buf_cstr(&canonical)) : NULL;
	free(expanded);
	if (!absolute)
		return rc != NB_OK ? rc : NB_ERR_NOMEM;

	rc = cli_media_image_probe_info(absolute, &width, &height);
	if (rc != 0) {
		free(absolute);
		return rc;
	}

	rc = cli_composer_model_add_image_resolved(composer, absolute, width, height, label);
	free(absolute);
	return rc;
}

int cli_composer_service_convert_paths_copy(struct cli_composer_model *composer,
					    const char *workdir, const char *input, char **output)
{
	nb_buf expanded_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf result NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *cursor = input;
	const char *consumed = input;
	int converted = 0;
	int rc;

	if (!composer || !input || !output)
		return NB_ERR_INVAL;

	if (*output)
		return NB_ERR_EXISTS;

	rc = (nb_buf_init(&path), nb_buf_reserve(&path, BUFSIZ) ? 0 : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;

	rc = (nb_buf_init(&result), nb_buf_reserve(&result, strlen(input) + 1) ? 0 : NB_ERR_NOMEM);
	if (rc != 0) {
		nb_buf_cleanup(&path);
		return rc;
	}

	while (*cursor) {
		const char *start;
		const char *label;
		char quote = 0;
		char *expanded;

		while (isspace((unsigned char)*cursor))
			cursor++;

		if (!*cursor)
			break;

		start = cursor;
		nb_buf_clear(&path);
		while (*cursor && (quote || !isspace((unsigned char)*cursor))) {
			char ch = *cursor++;

			if (ch == '\\' && quote != '\'' && *cursor) {
				(void)nb_buf_append_char(&path, *cursor++);
			} else if (ch == quote) {
				quote = 0;
			} else if (!quote && (ch == '\'' || ch == '"')) {
				quote = ch;
			} else {
				(void)nb_buf_append_char(&path, ch);
			}
		}

		if (quote || nb_buf_status(&path))
			break;

		expanded = (cli_composer_media_path(&expanded_path_buffer, workdir,
						    nb_buf_cstr(&path)) == NB_OK
				    ? strdup(nb_buf_cstr(&expanded_path_buffer))
				    : NULL);
		if (!expanded)
			break;

		if (!nb_file_exists(expanded)) {
			free(expanded);
			continue;
		}

		rc = cli_composer_add_path(composer, expanded, &label);
		free(expanded);
		if (rc != 0)
			continue;

		(void)nb_buf_append(&result, consumed, (size_t)(start - consumed));
		(void)nb_buf_append_cstr(&result, label);
		consumed = cursor;
		converted++;
	}

	(void)nb_buf_append_cstr(&result, consumed);
	if (nb_buf_status(&result) || nb_buf_status(&path))
		rc = NB_ERR_NOMEM;
	else {
		*output = (nb_buf_ok(&result) ? strdup(nb_buf_cstr(&result)) : NULL);
		rc = *output ? converted : NB_ERR_NOMEM;
	}

	nb_buf_cleanup(&result);
	nb_buf_cleanup(&path);
	return rc;
}
