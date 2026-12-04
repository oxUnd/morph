#ifndef MORPH_FCGI_FILES_H
#define MORPH_FCGI_FILES_H

#include "sapi/fastcgi/fcgi_io.h"

/* Compatibility artifact downloads use the same confined reader. */
void fcgi_file_send(request_t *request, const char *root, const char *path);

#endif
