#ifndef MORPH_FCGI_FILES_H
#define MORPH_FCGI_FILES_H

#include "sapi/fastcgi/fcgi_io.h"

#include <nb/buf.h>
#include <sys/stat.h>
#include <dirent.h>

int fcgi_file_query_string(request_t *request,const char *name,char *out,size_t capacity);
int fcgi_file_snapshot_changed(const struct stat *before, const struct stat *after);
int fcgi_file_identity(nb_buf *out, const struct stat *info);
void fcgi_directory_cleanup(DIR **directory);
int fcgi_directory_next(DIR *directory, struct dirent **out);
struct cJSON *fcgi_file_metadata(const char *root, const char *path, const struct stat *info,
				int64_t created_at);

int fcgi_mention_file(request_t *request, const struct cJSON *reference, struct cJSON **out);

/* Compatibility artifact downloads use the same confined reader. */
void fcgi_file_send(request_t *request, const char *user, const char *root, const char *path);
int fcgi_files_model_input_copy(request_t *request, const struct cJSON *attachments,
				const char *display, char **out);
int fcgi_canvas_files_copy(request_t *request, const char *target, const char *session,
	const struct cJSON *files, char **out);
/* Copies only regular files inside the authenticated owner's mounts. */
int fcgi_files_share_copy(request_t *request, const struct cJSON *references,
			 struct cJSON **out);

#endif
