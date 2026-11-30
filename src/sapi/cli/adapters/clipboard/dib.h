#ifndef MORPH_CLI_CLIPBOARD_DIB_H
#define MORPH_CLI_CLIPBOARD_DIB_H

#include <stddef.h>

#define CLI_CLIPBOARD_IMAGE_MAX_BYTES (256u * 1024u * 1024u)

/* Decode packed Windows DIB data to malloc-owned, top-down RGBA pixels. */
int cli_clipboard_dib_decode(const unsigned char *data, size_t size,
			     unsigned char **out_pixels, int *out_width, int *out_height);

#endif
