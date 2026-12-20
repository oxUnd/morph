#ifndef MORPH_MODELS_ADAPTER_VOLCENGINE_FILES_H
#define MORPH_MODELS_ADAPTER_VOLCENGINE_FILES_H

#include "models/video_gen.h"
#include <stddef.h>
#include <stdint.h>

struct model;

struct ark_file_uploads {
	struct model *model;
	char *ids[VIDEO_GEN_MAX_REFERENCE_VIDEOS];
	size_t count;
	int remote_in_use;
	int64_t deadline;
};

/* Original local bytes are uploaded under the selected model's Ark connection.
 * Successful URL copies belong to the caller; IDs belong to uploads. */
int ark_file_video_url_copy(struct ark_file_uploads *uploads, const char *path, char **out);
/* Bounded best-effort deletion when no remote task may still need the files.
 * Uncollected uploads expire after one day, including cancellation/uncertain submission. */
void ark_file_uploads_cleanup(struct ark_file_uploads *uploads);

#endif
