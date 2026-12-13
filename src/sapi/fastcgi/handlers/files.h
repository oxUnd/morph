#ifndef MORPH_FCGI_FILES_H
#define MORPH_FCGI_FILES_H

#include "sapi/fastcgi/fcgi_io.h"

/* Compatibility artifact downloads use the same confined reader. */
void fcgi_file_send(request_t *request, const char *root, const char *path);
int fcgi_files_model_input_copy(request_t *request, const struct cJSON *attachments,
				const char *display, char **out);
int fcgi_canvas_files_copy(request_t *request, const char *target, const char *session,
	const struct cJSON *files, char **out);
/* Copies only regular files inside the authenticated owner's mounts. */
int fcgi_files_share_copy(request_t *request, const struct cJSON *references,
			 struct cJSON **out);

#endif
