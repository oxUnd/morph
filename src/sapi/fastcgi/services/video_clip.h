#ifndef MORPH_FCGI_VIDEO_CLIP_H
#define MORPH_FCGI_VIDEO_CLIP_H

#include "sapi/fastcgi/fcgi_io.h"

struct fcgi_video_clip {
	int enabled;
	double start;
	double end;
	double x;
	double y;
	double width;
	double height;
};

/* Borrows seekable descriptors. Only uploaded bytes reach the media processes;
 * fd-only protocols prevent embedded references from opening files or URLs. */
int fcgi_video_clip_write(request_t *request, const struct fcgi_video_clip *clip,
			  int source, int destination, size_t max_bytes);

struct fcgi_media_edit {
	const char *operation;
	double start;
	double duration;
};

int fcgi_media_edit_write(request_t *request, const struct fcgi_media_edit *edit,
			  int source, int extra, int destination, size_t max_bytes);

#endif
