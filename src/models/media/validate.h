#ifndef MORPH_MEDIA_VALIDATE_H
#define MORPH_MEDIA_VALIDATE_H

#include <stddef.h>

int media_validate_image(const unsigned char *bytes, size_t length, const char **extension,
			 int *width, int *height);
int media_validate_stream(int fd, size_t length, const char *extension);

#endif
