#define _GNU_SOURCE
#include "models/image_gen.h"
#include "models/image_provider.h"
#include "models/media_output.h"
#include "media/validate.h"
#include "models/model.h"
#include "models/adapters/registry.h"
#include <nb/file.h>
#include <nb/encoding.h>
#include <nb/str.h>
#include "media/image.h"
#include <nb/cleanup.h>
#include "cJSON.h"
#include <nb/buf.h>
#include "errors.h"
#include "http/request.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "stb_image.h"

struct image_request_snapshots {
	struct image_input_snapshot references[IMAGE_GEN_MAX_REFERENCE_IMAGES];
	struct image_input_snapshot mask;
};

static void image_request_snapshots_cleanup(struct image_request_snapshots *snapshots)
{
	for (size_t index = 0; index < IMAGE_GEN_MAX_REFERENCE_IMAGES; index++)
		image_input_snapshot_cleanup(&snapshots->references[index]);

	image_input_snapshot_cleanup(&snapshots->mask);
}

static const char *style_prefix(const char *style)
{
	if (!style || !*style)
		return "";
	if (strcmp(style, "realistic") == 0)
		return "Realistic photography style: ";
	if (strcmp(style, "cartoon") == 0)
		return "Cartoon/anime style: ";
	if (strcmp(style, "oil-painting") == 0)
		return "Oil painting style: ";
	if (strcmp(style, "watercolor") == 0)
		return "Watercolor painting style: ";
	if (strcmp(style, "sketch") == 0)
		return "Pencil sketch style: ";
	if (strcmp(style, "cyberpunk") == 0)
		return "Cyberpunk style: ";
	if (strcmp(style, "vintage") == 0)
		return "Vintage/retro style: ";
	if (strcmp(style, "minimalist") == 0)
		return "Minimalist flat design: ";
	return "";
}

int image_gen_validate_size(const char *size)
{
	const long long min_pixels = 2560LL * 1440LL;
	const long long max_pixels = 4096LL * 4096LL;
	char *end = NULL;
	long width;
	long height;
	long long pixels;

	if (!size || !*size)
		return 0;

	if (strcmp(size, "2k") == 0 || strcmp(size, "4k") == 0)
		return 0;

	errno = 0;
	width = strtol(size, &end, 10);
	if (errno != 0 || end == size || !end || *end != 'x')
		return NB_ERR_INVAL;
	if (width <= 0 || width > INT_MAX)
		return NB_ERR_INVAL;

	size = end + 1;
	errno = 0;
	height = strtol(size, &end, 10);
	if (errno != 0 || end == size || !end || *end != '\0')
		return NB_ERR_INVAL;
	if (height <= 0 || height > INT_MAX)
		return NB_ERR_INVAL;

	pixels = (long long)width * (long long)height;
	if (pixels < min_pixels || pixels > max_pixels)
		return NB_ERR_INVAL;

	return 0;
}

static int64_t image_units_from_dims(int width, int height)
{
	int64_t pixels;

	if (width <= 0 || height <= 0)
		return 1;
	pixels = (int64_t)width * (int64_t)height;
	return (pixels + 999999) / 1000000;
}

static void image_report_usage(struct model *self, const struct image_payload *payload,
			       const struct image_result *result)
{
	struct model_usage usage;

	if (payload && payload->has_usage)
		usage = payload->usage;
	else
		memset(&usage, 0, sizeof(usage));
	snprintf(usage.provider, sizeof(usage.provider), "%s", self->provider);
	snprintf(usage.model, sizeof(usage.model), "%s", self ? self->model_id : "");
	snprintf(usage.kind, sizeof(usage.kind), "model_image");
	if (!usage.usage_source[0])
		snprintf(usage.usage_source, sizeof(usage.usage_source), "estimated");
	usage.image_units = result ? image_units_from_dims(result->width, result->height) : 1;
	model_report_usage(self, &usage);
}

int image_gen_capabilities(const struct model *model, struct image_capabilities *caps)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);
	if (!caps)
		return NB_ERR_INVAL;

	memset(caps, 0, sizeof(*caps));
	int rc = ops ? ops->capabilities(model, caps) : NB_ERR_UNSUPPORTED;
	if (!rc && caps->supports_edit)
		caps->references = model_reference_resolve(model, false, caps->references);

	return rc;
}

int image_gen_supports_seed(const char *provider, const char *adapter, const char *id)
{
	struct model model = {0};
	struct image_capabilities caps = {0};
	if (!provider || !adapter || !id ||
	    nb_str_copy_to(nb_str_from_cstr(provider), model.provider, sizeof(model.provider)) ||
	    nb_str_copy_to(nb_str_from_cstr(adapter), model.adapter, sizeof(model.adapter)) ||
	    nb_str_copy_to(nb_str_from_cstr(id), model.model_id, sizeof(model.model_id)))
		return 0;

	return !image_gen_capabilities(&model, &caps) && caps.supports_seed;
}

int image_gen_validate_size_for_model(const struct model *model, const char *size)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);
	char normalized[64];

	if (!ops)
		return NB_ERR_UNSUPPORTED;
	return ops->normalize_size(model, size, normalized, sizeof(normalized));
}

static int image_materialize(struct model *model,
			     const struct image_payload *payload, const char *output_dir,
			     struct image_result *result)
{
	if (!payload->data)
		return NB_ERR_PROTOCOL;

	if (payload->kind == IMAGE_PAYLOAD_URL) {
		nb_http_timeouts timeouts = image_provider_timeouts(model);
		int rc = media_output_download_timed(&model->request.http, payload->data, output_dir,
			"img", NULL, result->path, sizeof(result->path), &timeouts,
			&result->width, &result->height);
		if (!rc && strlen(payload->data) < sizeof(result->url))
			memcpy(result->url, payload->data, strlen(payload->data) + 1);

		return rc;
	}

	nb_buf decoded NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_str data = nb_str_from_cstr(payload->data);
	if (data.len > (MORPH_MEDIA_MAX_FILE_BYTES + 2) / 3 * 4)
		return NB_ERR_TOO_BIG;

	const char *extension = NULL;
	int rc = nb_base64_decode(data, NB_B64_STD, &decoded, NULL);
	if (!rc)
		rc = media_validate_image((const unsigned char *)decoded.ptr, decoded.len,
					  &extension, &result->width, &result->height);

	return rc ? rc : media_output_write(output_dir, "img", extension, decoded.ptr,
					    decoded.len, result->path, sizeof(result->path));
}

int image_gen_create(struct model *self, const char *prompt, const char *style, const char *size,
		     const char **image_paths, int image_count, const char *output_dir,
		     struct image_result *result)
{
	return image_gen_create_masked(self, prompt, style, size, image_paths, image_count, NULL,
				       output_dir, result);
}

static void image_gen_pixels_cleanup(unsigned char **pixels)
{
	stbi_image_free(*pixels);
	*pixels = NULL;
}

static int image_gen_finish_transparent(struct image_result *result)
{
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels NB_CLEANUP(image_gen_pixels_cleanup) =
		image_load_bounded_copy(result->path, &width, &height, &channels, 4);
	if (!pixels || (channels != 2 && channels != 4))
		return NB_ERR_FORMAT;

	bool transparent = false;
	for (size_t offset = 3; offset < (size_t)width * (size_t)height * 4; offset += 4) {
		if (pixels[offset] != 255) {
			transparent = true;
			break;
		}
	}

	if (!transparent)
		return NB_ERR_FORMAT;

	image_gen_pixels_cleanup(&pixels);
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&output, "%s.transparent.png", result->path) ||
	    nb_buf_len(&output) >= sizeof(result->path))
		return NB_ERR_RANGE;

	struct image_edit_region frame = {0, 0, width, height};
	int rc = image_composite_edit_file(result->path, result->path, &frame, NULL,
					  nb_buf_cstr(&output));
	return rc ? rc : nb_str_copy_to(nb_buf_str(&output), result->path, sizeof(result->path));
}

int image_gen_create_masked(struct model *self, const char *prompt, const char *style,
			    const char *size, const char **image_paths, int image_count,
			    const char *mask_path, const char *output_dir,
			    struct image_result *out)
{
	const struct image_provider_ops *ops;
	struct image_capabilities caps;
	struct image_payload payload NB_CLEANUP(image_payload_cleanup) = {0};
	struct image_request request;
	struct image_request_snapshots snapshots NB_CLEANUP(image_request_snapshots_cleanup) = {0};
	const char *fixed_references[IMAGE_GEN_MAX_REFERENCE_IMAGES] = {0};
	nb_buf prompt_buf NB_CLEANUP(nb_buf_cleanup) = {0};
	char normalized_size[64];
	int rc;

	if (self)
		self->result = (struct model_result){.failure.phase = MEDIA_PHASE_PREPARE};

	if (!out)
		return NB_ERR_INVAL;

	*out = (struct image_result){0};
	struct image_result generated = {0};
	struct image_result *result = &generated;
	if (!prompt || image_count < 0 || image_count > IMAGE_GEN_MAX_REFERENCE_IMAGES ||
	    (image_count > 0 && !image_paths))
		return NB_ERR_INVAL;
	for (int i = 0; i < image_count; i++) {
		if (!image_paths[i] || !image_paths[i][0])
			return NB_ERR_INVAL;
	}

	if (!model_api_key_borrow(self)[0])
		return MORPH_ERR_NOT_CONFIGURED;
	ops = image_provider_resolve(self);
	if (!ops) {
		snprintf(self->result.last_error, sizeof(self->result.last_error),
			 "unsupported image adapter for provider '%s'", self->provider);
		return NB_ERR_UNSUPPORTED;
	}
	rc = ops->normalize_size(self, size, normalized_size, sizeof(normalized_size));
	if (rc != 0)
		return rc;
	rc = image_gen_capabilities(self, &caps);
	if (rc != 0)
		return rc;

	if (mask_path && (!caps.supports_mask || image_count != 1)) {
		snprintf(self->result.last_error, sizeof(self->result.last_error),
			 "Pixel masks require a supported image adapter and exactly one source "
			 "image");
		return NB_ERR_UNSUPPORTED;
	}

	int source_width = 0, source_height = 0;
	if (mask_path) {
		int mask_width = 0, mask_height = 0, mask_channels = 0;
		rc = image_probe_size(image_paths[0], &source_width, &source_height);
		if (!rc)
			rc = image_validate_file(mask_path);

		if (rc || !stbi_info(mask_path, &mask_width, &mask_height, &mask_channels) ||
		    source_width != mask_width || source_height != mask_height ||
		    (mask_channels != 2 && mask_channels != 4)) {
			snprintf(self->result.last_error, sizeof(self->result.last_error),
				 "Edit mask must have an alpha channel and match the source dimensions");
			return rc ? rc : NB_ERR_INVAL;
		}
	}

	if (image_count > 1 && !caps.supports_multi_reference) {
		snprintf(self->result.last_error, sizeof(self->result.last_error),
			 "image adapter '%s' does not support multiple reference "
			 "images for model '%s'",
			 ops->name, self->model_id);
		return NB_ERR_UNSUPPORTED;
	}
	if (image_count > 0 && !caps.supports_edit) {
		snprintf(self->result.last_error, sizeof(self->result.last_error),
			 "image adapter '%s' does not support reference edits "
			 "for model '%s'",
			 ops->name, self->model_id);
		return NB_ERR_UNSUPPORTED;
	}

	rc = reference_counts_check(caps.references, image_count, 0, 0,
		self->result.last_error, sizeof(self->result.last_error));
	if (rc)
		return rc;

	for (int index = 0; index < image_count; index++) {
		rc = image_input_snapshot_create(image_paths[index], output_dir,
						 &snapshots.references[index]);
		if (rc)
			return rc;

		fixed_references[index] = snapshots.references[index].path;
	}

	if (image_count > 0)
		image_paths = fixed_references;

	if (mask_path) {
		rc = image_input_snapshot_create(mask_path, output_dir, &snapshots.mask);
		if (rc)
			return rc;

		if (snapshots.mask.width != snapshots.references[0].width ||
		    snapshots.mask.height != snapshots.references[0].height ||
		    (snapshots.mask.channels != 2 && snapshots.mask.channels != 4))
			return NB_ERR_INVAL;

		if (snapshots.references[0].orientation != 1) {
			snprintf(self->result.last_error, sizeof(self->result.last_error),
				 "Precise edits require normalized image orientation; export a PNG copy first");
			return NB_ERR_UNSUPPORTED;
		}

		source_width = snapshots.references[0].width;
		source_height = snapshots.references[0].height;
		mask_path = snapshots.mask.path;
	}

	if ((nb_buf_init(&prompt_buf),
	     nb_buf_reserve(&prompt_buf, strlen(prompt) + 64) ? 0 : NB_ERR_NOMEM) != 0)
		return NB_ERR_NOMEM;
	const char *prefix = style_prefix(style);
	if (style && *style && !*prefix)
		rc = nb_buf_printf(&prompt_buf, "Style: %s\n", style) ? NB_OK : NB_ERR_NOMEM;
	else
		rc = nb_buf_append_cstr(&prompt_buf, prefix) ? NB_OK : NB_ERR_NOMEM;

	if (rc == 0)
		rc = (nb_buf_append_cstr(&prompt_buf, prompt) ? 0 : NB_ERR_NOMEM);
	if (rc)
		return rc;

	if (mask_path && !nb_buf_append_cstr(&prompt_buf,
		" Return the entire source frame, never a cropped region. Preserve its framing. "
		"The full-frame candidate will be mapped to the source dimensions, and protected "
		"pixels will be restored exactly from the source."))
		return NB_ERR_NOMEM;

	memset(&request, 0, sizeof(request));
	request.prompt = nb_buf_cstr(&prompt_buf);
	request.size = normalized_size;
	request.reference_images = image_paths;
	request.reference_image_count = image_count;
	request.mask_path = mask_path;
	cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) = self->extra_body_json[0] ?
		cJSON_ParseWithOpts(self->extra_body_json, NULL, true) : NULL;
	if (self->extra_body_json[0] && !cJSON_IsObject(extra))
		return MORPH_ERR_CONFIG;

	const char *background =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(extra, "background"));
	if (background && strcmp(background, "auto")) {
		if (!caps.supports_background) {
			snprintf(self->result.last_error, sizeof(self->result.last_error),
				 "Background transparency is unsupported by the selected image "
				 "adapter");
			return NB_ERR_UNSUPPORTED;
		}

		request.background = background;
	}

	const cJSON *seed = cJSON_GetObjectItemCaseSensitive(extra, "seed");
	if (seed) {
		double number = cJSON_GetNumberValue(seed);
		if (!cJSON_IsNumber(seed) || !isfinite(number) || number < 0 || number > INT_MAX ||
		    floor(number) != number)
			return NB_ERR_INVAL;

		if (!caps.supports_seed) {
			snprintf(self->result.last_error, sizeof(self->result.last_error),
				 "Seed is unsupported by the selected image adapter");
			return NB_ERR_UNSUPPORTED;
		}

		request.has_seed = 1;
		request.seed = (int)number;
	}

	rc = ops->execute(self, &request, &payload);
	if (rc) {
		if (!self->result.last_error[0] && self->result.failure.kind == TOOL_FAILURE_PENDING)
			snprintf(self->result.last_error, sizeof(self->result.last_error),
				 "Image request failed (%s). Remote outcome unknown. "
				 "Do not resubmit.", nb_status_str(rc));

		return rc;
	}

	self->result.failure = (struct tool_failure){
		.kind = TOOL_FAILURE_PENDING, .phase = MEDIA_PHASE_DOWNLOAD};
	rc = image_materialize(self, &payload, output_dir, result);
	if (rc) {
		snprintf(self->result.last_error, sizeof(self->result.last_error),
			 "Image generated but download failed (%s). Do not resubmit.",
			 nb_status_str(rc));
		return rc;
	}

	image_report_usage(self, &payload, result);
	struct image_input_snapshot candidate NB_CLEANUP(image_input_snapshot_cleanup) = {0};
	if (mask_path || (background && !strcmp(background, "transparent")))
		memcpy(candidate.path, result->path, sizeof(candidate.path));

	if (image_count > 0) {
		memcpy(result->source_sha256, snapshots.references[0].sha256,
		       sizeof(result->source_sha256));
		result->source_width = snapshots.references[0].width;
		result->source_height = snapshots.references[0].height;
		result->candidate_width = result->width;
		result->candidate_height = result->height;
	}

	if (background && !strcmp(background, "transparent") && !mask_path) {
		rc = image_gen_finish_transparent(result);
		if (rc) {
			snprintf(self->result.last_error, sizeof(self->result.last_error),
				 "The image provider returned no transparent pixels; an opaque "
				 "background is not a valid transparent result");
			return rc;
		}
	}

	if (mask_path) {
		nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
		if (!nb_buf_printf(&output, "%s.edit.png", result->path) ||
		    nb_buf_len(&output) >= sizeof(result->path))
			return NB_ERR_RANGE;

		rc = image_composite_edit_file(image_paths[0], result->path, NULL, mask_path,
					       nb_buf_cstr(&output));
		if (rc) {
			snprintf(self->result.last_error, sizeof(self->result.last_error),
				 "Could not preserve protected source pixels in the edited image");
			return rc;
		}

		result->source_width = source_width;
		result->source_height = source_height;
		result->candidate_width = result->width;
		result->candidate_height = result->height;
		result->width = source_width;
		result->height = source_height;
		result->protected_pixels_preserved = 1;
		memcpy(result->source_sha256, snapshots.references[0].sha256,
		       sizeof(result->source_sha256));
		rc = nb_str_copy_to(nb_buf_str(&output), result->path, sizeof(result->path));
	}

	if (!rc) {
		self->result.failure = (struct tool_failure){0};
		*out = generated;
	}

	return rc;
}
