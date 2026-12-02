#ifndef MORPH_CLI_SERVICES_FILE_PREVIEW_H
#define MORPH_CLI_SERVICES_FILE_PREVIEW_H

#include <nb/buf.h>

struct cli_file_preview {
	char *path;
	nb_buf content;
	char *highlighted;
	int status, image, markdown, truncated;
	int external_open, external_status;
};

struct cli_file_preview_job;

struct cli_file_preview_options {
	/* Hand files the built-in preview cannot render to the platform's
	 * default application. */
	int open_unsupported;
};

/* True when the built-in preview cannot render a file with this status, so
 * the operating system should choose an application for it. */
int cli_file_preview_needs_external(int status);

/* Async local file reads; workers never access views or the Application. */
int cli_file_preview_start(const char *path, const struct cli_file_preview_options *options,
	struct cli_file_preview_job **out);
/* NB_ERR_AGAIN while running; success consumes the job and transfers the result. */
int cli_file_preview_collect(struct cli_file_preview_job **job, struct cli_file_preview **out);
void cli_file_preview_stop(struct cli_file_preview_job **job);
void cli_file_preview_free(struct cli_file_preview *preview);
void cli_file_preview_cleanup(struct cli_file_preview **preview);

#endif
