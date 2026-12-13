#ifndef MORPH_FCGI_MEDIA_INFO_H
#define MORPH_FCGI_MEDIA_INFO_H

#include "sapi/fastcgi/fcgi_io.h"

/* Reads an already authorized descriptor without exposing paths to ffprobe. */
int fcgi_media_info_copy(request_t *request, int descriptor, int video, cJSON **out);

#endif
