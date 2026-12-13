#ifndef MORPH_FCGI_MEDIA_INFO_H
#define MORPH_FCGI_MEDIA_INFO_H

#include "sapi/fastcgi/fcgi_io.h"

/* Reads an already authorized descriptor without exposing paths to ffprobe. */
enum fcgi_media_kind {
	FCGI_MEDIA_IMAGE,
	FCGI_MEDIA_VIDEO,
	FCGI_MEDIA_AUDIO,
};

int fcgi_media_info_copy(request_t *request, int descriptor, enum fcgi_media_kind kind,
	cJSON **out);

#endif
