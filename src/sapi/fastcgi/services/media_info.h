#ifndef MORPH_FCGI_MEDIA_INFO_H
#define MORPH_FCGI_MEDIA_INFO_H

#include "cJSON.h"
#include <nb/thread.h>
#include <sys/stat.h>

/* Caller owns *fd even on failure. */
int fcgi_open_under(int *fd, struct stat *info, const char *root, const char *path);

/* Reads an already authorized descriptor without exposing paths to ffprobe. */
enum fcgi_media_kind {
	FCGI_MEDIA_IMAGE,
	FCGI_MEDIA_VIDEO,
	FCGI_MEDIA_AUDIO,
};

int fcgi_media_info_copy(nb_atomic_int *shutdown, int descriptor, enum fcgi_media_kind kind,
	cJSON **out);

#endif
