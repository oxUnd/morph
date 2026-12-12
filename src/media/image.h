#ifndef IMAGE_UTIL_H
#define IMAGE_UTIL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <nb/str.h>

enum image_format {
	MORPH_IMAGE_UNKNOWN,
	MORPH_IMAGE_PNG,
	MORPH_IMAGE_JPEG,
	MORPH_IMAGE_WEBP,
	MORPH_IMAGE_GIF,
	MORPH_IMAGE_BMP,
};

enum image_format image_format_detect(const unsigned char *data, size_t len);
enum image_format image_format_from_mime(nb_str mime);
/* Immutable extension without a dot; NULL for unknown formats. */
const char *image_format_extension(enum image_format format);

#define MORPH_MEDIA_MAX_FILE_BYTES (64U * 1024U * 1024U)

/* Streams a bounded regular file into an encoded media payload. */
int image_file_payload_copy(const char *path, const char *prefix, size_t max_bytes, char **out);

#define MORPH_IMAGE_MAX_DIMENSION 32768
#define MORPH_IMAGE_MAX_PIXELS (32U * 1024U * 1024U)

int image_pixel_bytes(int width, int height, int channels, size_t *bytes);
int image_validate_file(const char *path);
/* Independent decoded pixels; release with stbi_image_free(). */
unsigned char *image_load_bounded_copy(const char *path, int *width, int *height, int *channels,
				       int desired_channels);

struct image_encoded {
	char *base64;
	const char *mime_type;
};

/* Independent encoded data. Output owners must be empty. Release with
 * image_encoded_cleanup() or free(*uri), respectively. */
int image_encode_base64_copy(const char *path, int max_dim, struct image_encoded *encoded);
int image_encode_data_uri_copy(const char *path, int max_dim, char **uri);
void image_encoded_cleanup(struct image_encoded *encoded);
int image_probe_size(const char *path, int *width, int *height);
/* Replaces a regular image atomically, preserving mode; rejects symlinks. */
int image_resize_file_exact(const char *path, int width, int height);
struct image_edit_region {
	int x;
	int y;
	int width;
	int height;
};

#define MORPH_IMAGE_EDIT_MAX_REGIONS 8

/* Writes a lossless full-frame PNG, preserving decoded source pixels outside
 * region or opaque mask pixels exactly. A full-frame candidate is mapped to
 * source dimensions explicitly; mask dimensions must match the source.
 * Exactly one of region/mask_path is required. Inputs are never changed. */
int image_composite_edit_file(const char *source_path, const char *candidate_path,
			      const struct image_edit_region *region, const char *mask_path,
			      const char *output_path);
/* One full-frame candidate, normalized once, supplies the union of 1..8
 * rectangles. Overlap is allowed; all decoded source RGBA outside the union
 * is preserved exactly. Inputs are never changed. */
int image_composite_edit_regions_file(const char *source_path, const char *candidate_path,
				      const struct image_edit_region *regions, size_t region_count,
				      const char *output_path);
int image_gen_normalize_reference_size(int src_w, int src_h,
				       int *out_w, int *out_h);

#ifdef __cplusplus
}
#endif

#endif
