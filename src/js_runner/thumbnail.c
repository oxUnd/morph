#include "runner_api.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <vips/vips.h>

static void thumbnail_image_cleanup(VipsImage **image)
{
	if (*image)
		g_object_unref(*image);
}

static void thumbnail_bytes_cleanup(void **bytes)
{
	g_free(*bytes);
}

static bool thumbnail_signature(const char *data, size_t length)
{
	return length >= 12 && (!memcmp(data, "\x89PNG\r\n\x1a\n", 8) ||
		!memcmp(data, "\xff\xd8\xff", 3) || !memcmp(data, "GIF87a", 6) ||
		!memcmp(data, "GIF89a", 6) ||
		(!memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4)));
}

static int thumbnail_encode(int edge)
{
	nb_buf input NB_CLEANUP(nb_buf_destroy) = {0};
	char block[BUFSIZ];
	size_t count;
	while ((count = fread(block, 1, sizeof(block), stdin))) {
		if (nb_buf_len(&input) + count > 64U * 1024 * 1024 ||
		    !nb_buf_append(&input, block, count))
			return 1;
	}

	if (ferror(stdin) || !nb_buf_len(&input))
		return 1;

	const char *data = nb_buf_cstr(&input);
	size_t length = nb_buf_len(&input);
	if (!thumbnail_signature(data, length))
		return 1;

	const char *loader = vips_foreign_find_load_buffer(data, length);
	if (!loader || (strcmp(loader, "VipsForeignLoadPngBuffer") &&
			strcmp(loader, "VipsForeignLoadJpegBuffer") &&
			strcmp(loader, "VipsForeignLoadWebpBuffer") &&
			strcmp(loader, "VipsForeignLoadNsgifBuffer") &&
			strcmp(loader, "VipsForeignLoadGifBuffer")))
		return 1;

	VipsImage *header NB_CLEANUP(thumbnail_image_cleanup) = NULL;
	header = vips_image_new_from_buffer(data, length, "", NULL);
	if (!header || (int64_t)header->Xsize * header->Ysize > 64000000)
		return 1;

	VipsImage *image NB_CLEANUP(thumbnail_image_cleanup) = NULL;
	if (vips_thumbnail_buffer((void *)data, length, &image, edge,
				  "size", VIPS_SIZE_DOWN, "height", edge, NULL))
		return 1;

	void *encoded NB_CLEANUP(thumbnail_bytes_cleanup) = NULL;
	size_t size = 0;
	if (vips_webpsave_buffer(image, &encoded, &size, "Q", 80, "strip", TRUE, NULL))
		return 1;

	return fwrite(encoded, 1, size, stdout) == size && !fflush(stdout) ? 0 : 1;
}

int runner_thumbnail(const char *edge)
{
	if (strcmp(edge, "128") && strcmp(edge, "256") &&
	    strcmp(edge, "512") && strcmp(edge, "1024"))
		return 2;

	struct rlimit cpu = {8, 8};
#ifdef __linux__
	struct rlimit memory = {768U * 1024 * 1024, 768U * 1024 * 1024};
	if (setrlimit(RLIMIT_AS, &memory))
		return 1;

#endif
	if (setrlimit(RLIMIT_CPU, &cpu) || js_media_init())
		return 1;

	vips_concurrency_set(1);
	vips_cache_set_max(0);
	int result = thumbnail_encode(atoi(edge));
	js_media_shutdown();
	return result;
}
