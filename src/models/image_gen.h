#ifndef IMAGE_GEN_H
#define IMAGE_GEN_H

#ifdef __cplusplus
extern "C" {
#endif

#include <nb/http.h>

#include <limits.h>
#include "models/reference_limits.h"
#include <stddef.h>

struct model;
struct image_capabilities;


struct image_result {
	char path[PATH_MAX];
	char url[PATH_MAX];
	int width;
	int height;
	int source_width;
	int source_height;
	int candidate_width;
	int candidate_height;
	int protected_pixels_preserved;
	char source_sha256[65];
};

struct image_input_snapshot {
	char path[PATH_MAX];
	char sha256[65];
	int width;
	int height;
	int channels;
	int orientation;
};

/* EXIF orientation from borrowed encoded bytes; zero means malformed metadata. */
int image_source_orientation(const unsigned char *bytes, size_t length);

/* Private byte-identical input retained under the output root for one request.
 * Cleanup removes the snapshot. Occupied output is rejected. */
int image_input_snapshot_create(const char *source, const char *output_dir,
				struct image_input_snapshot *out);
void image_input_snapshot_cleanup(struct image_input_snapshot *snapshot);
int image_source_sha256_validate(const char *hash);

/* Classifiers and adapter-name queries return immutable process-lifetime labels. */
const char *image_gen_ext_from_headers(nb_http_headers headers);
const char *image_gen_ext_from_magic(const unsigned char *data, size_t len);
int image_gen_validate_size(const char *size);
int image_gen_validate_size_for_model(const struct model *model,
				      const char *size);
const char *image_gen_adapter_name(const struct model *model);
int image_gen_adapter_supported(const char *provider, const char *adapter);
int image_gen_supports_seed(const char *provider, const char *adapter, const char *id);
int image_gen_capabilities(const struct model *model, struct image_capabilities *caps);

int image_gen_create(struct model *self, const char *prompt, const char *style,
		    const char *size, const char **image_paths,
		    int image_count,
		    const char *output_dir,
		    struct image_result *result);
int image_gen_create_masked(struct model *self, const char *prompt, const char *style,
			    const char *size, const char **image_paths, int image_count,
			    const char *mask_path, const char *output_dir,
			    struct image_result *result);

#ifdef __cplusplus
}
#endif

#endif
