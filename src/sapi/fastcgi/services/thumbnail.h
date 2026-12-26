#ifndef MORPH_FCGI_THUMBNAIL_H
#define MORPH_FCGI_THUMBNAIL_H

#include "sapi/fastcgi/fcgi_io.h"
#include <sys/stat.h>

void fcgi_thumbnail(request_t *request, int fd, const struct stat *info, int edge);

#endif
