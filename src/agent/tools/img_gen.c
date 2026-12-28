#include "img_gen.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include "agent/tool_runtime.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_model.h"
#include "models/llm.h"
#include "agent/tool_context.h"
#include "models/image_gen.h"
#include "render/image.h"
#include <nb/log.h>
#include <nb/file.h>
#include <nb/str.h>
#include "errors.h"
#include "media/image.h"
#include <math.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>

#define VOLCENGINE_IMAGE_SIZE_HINT \
	"Volcengine requires 3686400 to 16777216 total pixels, e.g. 2048x2048 or 2816x1584."
#define IMAGE_SIZE_HINT \
	"Use 2k (default), 4k, WIDTHxHEIGHT or auto when supported. " VOLCENGINE_IMAGE_SIZE_HINT

struct img_gen_context {
	struct model *image_llm;
	struct tool_context *tctx;
};

static void img_gen_context_destroy(void *user_data)
{
	free(user_data);
}

static int img_gen_validate_public_size(const struct model *image_llm,
					const char *size)
{
	if (!size || !*size)
		return NB_ERR_INVAL;
	return image_llm
		? image_gen_validate_size_for_model(image_llm, size)
		: image_gen_validate_size(size);
}

static int img_gen_size_error(struct tool_result *result, const struct model *model,
			      const char *size)
{
	const char *adapter = image_gen_adapter_name(model);
	const char *hint = !model || (adapter && !strcmp(adapter, "volcengine-images"))
		? VOLCENGINE_IMAGE_SIZE_HINT " Or omit size to use 2k."
		: "Use a size supported by the selected model or omit size to use 2k.";
	size_t length = strlen(size);
	bool show = length <= 21 && strchr(size, 'x') && strspn(size, "0123456789x") == length;
	int rc = tool_result_error_format(result, "invalid_arguments",
		"img_gen: invalid size%s%s. %s No image request was submitted.",
		show ? " " : "", show ? size : "", hint);
	if (rc)
		return rc;

	rc = nb_str_copy_to(NB_STR_LIT("size"), result->failure.field,
			    sizeof(result->failure.field));
	return rc ? rc : NB_ERR_INVAL;
}

struct img_regions {
	struct image_edit_region boxes[MORPH_IMAGE_EDIT_MAX_REGIONS];
	size_t count;
	nb_buf prompt;
};

static void img_regions_cleanup(struct img_regions *edit)
{
	nb_buf_cleanup(&edit->prompt);
}

static int img_region_parse(const cJSON *item, const struct image_input_snapshot *source,
			    struct image_edit_region *out)
{
	const cJSON *bbox = cJSON_GetObjectItemCaseSensitive(item, "bbox");
	if (!cJSON_IsObject(item) || cJSON_GetArraySize(item) != 2 ||
	    !cJSON_IsArray(bbox) || cJSON_GetArraySize(bbox) != 4)
		return NB_ERR_INVAL;

	double x = cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 0));
	double y = cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 1));
	double width = cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 2));
	double height = cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 3));
	if (!(x >= 0 && y >= 0 && width > 0 && height > 0 &&
	      x + width <= source->width + 1e-9 && y + height <= source->height + 1e-9))
		return NB_ERR_INVAL;

	out->x = (int)floor(x + 1e-9);
	out->y = (int)floor(y + 1e-9);
	out->width = (int)ceil(x + width - 1e-9) - out->x;
	out->height = (int)ceil(y + height - 1e-9) - out->y;
	return out->width > 0 && out->height > 0 ? NB_OK : NB_ERR_INVAL;
}

static int img_regions_prepare(struct img_regions *edit, const cJSON *items,
	const struct image_input_snapshot *source, const char *common, struct tool_result *result)
{
	if (source->orientation != 1) {
		tool_result_error_copy(result, "unsupported_orientation",
			"Precise edits require normalized image orientation. Export a PNG first.");
		return NB_ERR_UNSUPPORTED;
	}

	if (!nb_buf_printf(&edit->prompt, "Edit image#1 (%dx%d pixels) in one "
		"generation. Use any other images as references only. Coordinates start "
		"at the top left of image#1. Apply all region directions "
		"together, including overlaps.\n", source->width, source->height))
		return NB_ERR_NOMEM;

	const cJSON *item;
	cJSON_ArrayForEach(item, items) {
		const char *direction = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(item, "prompt"));
		struct image_edit_region *region = &edit->boxes[edit->count];
		if (!direction || !nb_str_trim(nb_str_from_cstr(direction)).len ||
		    img_region_parse(item, source, region)) {
			tool_result_error_copy(result, "invalid_region",
				"Each region needs a prompt and a positive in-bounds "
				"bbox [x,y,width,height] in source pixels.");
			return NB_ERR_INVAL;
		}

		edit->count++;
		if (!nb_buf_printf(&edit->prompt,
			"Region %zu: x=%d, y=%d, width=%d, height=%d pixels. Direction: %s\n",
			edit->count, region->x, region->y, region->width, region->height,
			direction))
			return NB_ERR_NOMEM;
	}

	if (!nb_buf_printf(&edit->prompt, "Common direction for all regions: %s\n"
		"Return the entire source frame. Keep lighting, perspective and style "
		"consistent. Do not draw numbers or borders. Only pixels inside the "
		"listed rectangles will be used.", common))
		return NB_ERR_NOMEM;

	return NB_OK;
}

static int img_regions_apply(const struct img_regions *edit,
	const struct image_input_snapshot *source, struct image_result *image)
{
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = NB_ERR_RANGE;
	if (nb_buf_printf(&output, "%s.edit.png", image->path) &&
	    nb_buf_len(&output) < sizeof(image->path))
		rc = image_composite_edit_regions_file(source->path, image->path, edit->boxes,
			edit->count, nb_buf_cstr(&output));

	/* The provider candidate is private to this request, even on composite failure. */
	nb_file_remove(image->path, NULL);
	if (rc != NB_OK)
		return rc;

	image->width = source->width;
	image->height = source->height;
	image->protected_pixels_preserved = 1;
	return nb_str_copy_to(nb_buf_str(&output), image->path, sizeof(image->path));
}

static int img_gen_exec(const char *args_json, struct tool_result *result, void *user_data)
{
	struct img_gen_context local = {0};
	struct tool_model_request model_request NB_CLEANUP(tool_model_request_cleanup) = {0};

	if (user_data)
		local = *(struct img_gen_context *)user_data;
	struct img_gen_context *ctx = user_data ? &local : NULL;
	struct tool_context *tctx = ctx ? ctx->tctx : NULL;

	if (!result)
		return NB_ERR_INVAL;

	result->failure.phase = MEDIA_PHASE_PREPARE;
	cJSON *root = cJSON_Parse(args_json);
	const char *const keys[] = {"prompt", "model_key", "size", "seed", "background",
				    "mask", "reference_images", "regions"};
	const cJSON *field;
	cJSON_ArrayForEach(field, root) {
		bool known = false;
		for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			if (cJSON_GetObjectItemCaseSensitive(root, keys[i]) == field) {
				known = true;
				break;
			}
		}

		if (!known) {
			cJSON_Delete(root);
			tool_result_error_copy(result, "invalid_arguments",
				"Unknown or duplicate image field. Use reference_images, "
				"model_key and describe style in prompt.");
			return NB_ERR_INVAL;
		}
	}

	int selection_rc = tool_model_request_init(&model_request, "image", root,
		result->runtime, local.image_llm);
	if (selection_rc != NB_OK) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_model_key", "Unknown or invalid image model key");
		return selection_rc;
	}

	local.image_llm = model_request.model;
	int options_rc = model_media_options_apply(ctx ? ctx->image_llm : NULL, root);
	if (options_rc) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_media_settings", nb_status_str(options_rc));
		return options_rc;
	}

	const char *prompt = NULL;
	const char *size = "2k";
	const char *reference_paths[IMAGE_GEN_MAX_REFERENCE_IMAGES] = {0};
	const char *references_to_send[IMAGE_GEN_MAX_REFERENCE_IMAGES] = {0};
	const char *reference_error = NULL;
	int reference_count = 0;
	if (root) {
		cJSON *p = cJSON_GetObjectItem(root, "prompt");
		if (cJSON_IsString(p)) prompt = p->valuestring;
		cJSON *sz = cJSON_GetObjectItem(root, "size");
		if (cJSON_IsString(sz) && sz->valuestring[0])
			size = sz->valuestring;
		cJSON *ris = cJSON_GetObjectItem(root, "reference_images");
		if (ris) {
			if (!cJSON_IsArray(ris)) {
				reference_error = "'reference_images' must be an array";
			} else if (cJSON_GetArraySize(ris) > IMAGE_GEN_MAX_REFERENCE_IMAGES) {
				reference_count = cJSON_GetArraySize(ris);
			} else {
				reference_count = cJSON_GetArraySize(ris);
				for (int i = 0; i < reference_count; i++) {
					cJSON *item = cJSON_GetArrayItem(ris, i);

					if (!cJSON_IsString(item) ||
					    !item->valuestring[0]) {
						reference_error = "every item in "
							"'reference_images' must be a "
							"non-empty file path";
						break;
					}
					reference_paths[i] = item->valuestring;
				}
			}
		}
	}
	if (!prompt) {
		cJSON_Delete(root);
		tool_result_success_json_text_copy(
			result, "{\"error\":\"missing 'prompt' parameter. "
				"Usage: img_gen({\\\"prompt\\\": \\\"a cat\\\"})\"}");
		return NB_ERR_INVAL;
	}
	if (reference_error) {
		tool_result_success_format(result, "invalid reference images: %s",
						 reference_error);
		cJSON_Delete(root);
		return NB_ERR_INVAL;
	}

	if (img_gen_validate_public_size(local.image_llm, size) < 0) {
		int rc = img_gen_size_error(result, local.image_llm, size);
		cJSON_Delete(root);
		return rc;
	}

	char diagnostic[192];
	struct reference_limits limits = {
		.images = IMAGE_GEN_MAX_REFERENCE_IMAGES, .total = IMAGE_GEN_MAX_REFERENCE_IMAGES,
	};
	if (local.image_llm)
		limits = model_reference_limits(local.image_llm, 0);

	if (reference_counts_check(limits, reference_count, 0, 0, diagnostic, sizeof(diagnostic))) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "reference_limit", diagnostic);
		return NB_ERR_INVAL;
	}

	const char *output_dir = tctx ? tool_context_output_dir_borrow(tctx) : NULL;
	char resolved_references[IMAGE_GEN_MAX_REFERENCE_IMAGES][PATH_MAX];
	for (int i = 0; i < reference_count; i++) {
		references_to_send[i] = reference_paths[i];
		if (tctx) {
			int rc = tool_context_authorize_path(
				tctx, TOOL_PATH_READ, reference_paths[i],
				resolved_references[i],
				sizeof(resolved_references[i]));

			if (rc < 0) {
				cJSON_Delete(root);
				if (rc == NB_ERR_NOT_FOUND)
					tool_result_success_format(
						result, "reference image#%d not found", i + 1);
				else
					tool_result_success_json_text_copy(
						result, "{\"error\":\"read path outside "
							"workspace: permission denied\"}");
				return rc;
			}
			references_to_send[i] = resolved_references[i];
		}
	}

	struct image_result img_res = {0};
	struct image_input_snapshot pinned_source NB_CLEANUP(image_input_snapshot_cleanup) = {0};
	const struct tool_image_source *source =
		result->runtime ? result->runtime->image_source : NULL;
	const char *expected_hash = source && *source->sha256 ? source->sha256 : NULL;
	const cJSON *regions = cJSON_GetObjectItemCaseSensitive(root, "regions");
	struct img_regions edit NB_CLEANUP(img_regions_cleanup) = {0};
	if (regions && (!cJSON_IsArray(regions) || cJSON_GetArraySize(regions) < 1 ||
	    cJSON_GetArraySize(regions) > MORPH_IMAGE_EDIT_MAX_REGIONS || !reference_count ||
	    cJSON_GetObjectItem(root, "mask") || cJSON_GetObjectItem(root, "background"))) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_regions",
			"Use 1..8 regions with image#1 as source and no mask or background override.");
		return NB_ERR_INVAL;
	}

	if (expected_hash || regions || (source && source->width)) {
		if (!reference_count ||
		    (expected_hash && image_source_sha256_validate(expected_hash))) {
			cJSON_Delete(root);
			tool_result_error_copy(result, "invalid_source", "Invalid bound source");
			return NB_ERR_INVAL;
		}

		int snapshot_rc = image_input_snapshot_create(references_to_send[0], output_dir,
							     &pinned_source);
		if (snapshot_rc || (expected_hash && strcmp(expected_hash, pinned_source.sha256)) ||
		    (source && source->width && (source->width != pinned_source.width ||
						source->height != pinned_source.height))) {
			cJSON_Delete(root);
			tool_result_error_copy(result, "source_changed",
				"Source image changed since selection or could not be captured; reopen the editor");
			return snapshot_rc ? snapshot_rc : NB_ERR_INVAL;
		}

		references_to_send[0] = pinned_source.path;
	}

	if (regions) {
		int prepared = img_regions_prepare(&edit, regions, &pinned_source, prompt, result);
		if (prepared) {
			cJSON_Delete(root);
			return prepared;
		}

		prompt = nb_buf_cstr(&edit.prompt);
	}

	const cJSON *mask_value = cJSON_GetObjectItemCaseSensitive(root, "mask");
	const char *mask = cJSON_GetStringValue(mask_value);
	char mask_path[PATH_MAX];
	if (mask_value && (!mask || !*mask)) {
		cJSON_Delete(root);
		return NB_ERR_INVAL;
	}

	if (mask && tctx) {
		int rc = tool_context_authorize_path(tctx, TOOL_PATH_READ, mask, mask_path,
						     sizeof(mask_path));
		if (rc) {
			cJSON_Delete(root);
			return rc;
		}

		mask = mask_path;
	}

	for (int i = 0; i < reference_count; i++) {
		int checked = guardrail_check_reference(result, references_to_send[i]);
		if (checked) {
			cJSON_Delete(root);
			return checked;
		}
	}

	/* The adapter owns delivery evidence from here on. */
	result->failure.phase = MEDIA_PHASE_NONE;
	int rc = image_gen_create_masked(ctx ? ctx->image_llm : NULL, prompt, NULL, size,
					 reference_count > 0 ? references_to_send : NULL,
					 reference_count, mask, output_dir, &img_res);
	cJSON_Delete(root);

	if (rc < 0) {
		if (local.image_llm)
			result->failure = local.image_llm->result.failure;

		if (ctx && ctx->image_llm &&
		    ctx->image_llm->result.last_error[0])
			tool_result_success_format(result, "image generation failed: %s",
							 ctx->image_llm->result.last_error);
		else
			tool_result_success_json_text_copy(
				result, "{\"error\":\"image generation failed\"}");
		return rc;
	}

	if (edit.count) {
		rc = img_regions_apply(&edit, &pinned_source, &img_res);
		if (rc != NB_OK) {
			result->failure.kind = TOOL_FAILURE_FATAL;
			tool_result_error_copy(result, "region_composite_failed",
				"Could not preserve pixels outside the selected regions.");
			return rc;
		}
	}

	size_t msg_len = strlen(img_res.path) + 64;
	char *msg NB_CLEANUP(nb_charp_cleanup) = malloc(msg_len);
	if (!msg)
		return NB_ERR_NOMEM;
	snprintf(msg, msg_len, "image generated: %s (%dx%d)",
		 img_res.path, img_res.width, img_res.height);
	if (img_res.protected_pixels_preserved) {
		tool_result_success_format(result,
			"image generated: %s (%dx%d); protected source pixels preserved exactly; "
			"full-frame candidate %dx%d normalized to source %dx%d as lossless PNG",
			img_res.path, img_res.width, img_res.height, img_res.candidate_width,
			img_res.candidate_height, img_res.source_width, img_res.source_height);
	} else {
		tool_result_success_json_text_copy(result, msg);
	}

	if (img_res.source_sha256[0]) {
		cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!meta ||
		    !cJSON_AddStringToObject(meta, "source_sha256", img_res.source_sha256) ||
		    !cJSON_AddBoolToObject(meta, "protected_pixels_preserved",
					    img_res.protected_pixels_preserved) ||
		    !cJSON_AddBoolToObject(meta, "normalized_full_frame",
			img_res.protected_pixels_preserved &&
			(img_res.candidate_width != img_res.source_width ||
			 img_res.candidate_height != img_res.source_height)) ||
		    !cJSON_AddNumberToObject(meta, "source_width", img_res.source_width) ||
		    !cJSON_AddNumberToObject(meta, "source_height", img_res.source_height) ||
		    !cJSON_AddNumberToObject(meta, "candidate_width", img_res.candidate_width) ||
		    !cJSON_AddNumberToObject(meta, "candidate_height", img_res.candidate_height))
			return NB_ERR_NOMEM;

		if (edit.count &&
		    (!cJSON_AddNumberToObject(meta, "edits_applied", (double)edit.count) ||
		     !cJSON_AddNumberToObject(meta, "provider_requests", 1)))
			return NB_ERR_NOMEM;

		int meta_rc = tool_result_set_meta_copy(result, meta);
		if (meta_rc)
			return meta_rc;
	}

	rc = tool_result_add_image_copy(result, img_res.path, img_res.width, img_res.height);
	if (rc)
		return rc;

	nb_log_write(result && result->runtime ? result->runtime->http.logger : NULL, NB_LOG_DEBUG,
		     "img_gen: %s", msg);

	return 0;
}

int img_gen_init(struct tool_registry *reg, struct model *image_llm,
		 struct tool_context *tctx)
{
	struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {
		.origin = TOOL_ORIGIN_BUILTIN,
		.flags = TOOL_FLAG_MEDIA | TOOL_FLAG_MANAGED_STATE | TOOL_FLAG_OWNS_TIMEOUT,
		.name = "img_gen",
		.description = "Generate an image from a text prompt, with optional "
			       "reference_images for editing or composition. Pass all "
			       "references in one call, in the intended order; the prompt "
			       "can refer to them as image#1, image#2, and so on. Check "
			       "the selected model reference limits. The configured adapter "
			       "handles provider-specific generation, editing, output, and "
			       "size rules. Include style in prompt. Size is optional. "
			       IMAGE_SIZE_HINT " Correct invalid sizes before retrying. "
			       "For precise local edits use regions on "
			       "image#1. Use image#2 onward as guides. For cross-image fusion "
			       "pass the original references together and describe placement. "
			       "If a request times out or a download fails, "
			       "do not resubmit automatically. Check the provider first.",
		.input_schema =
			"{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{"
			MODEL_IMAGE_OPTIONS_SCHEMA
			"\"regions\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":8,"
			"\"description\":\"Edit image#1 only. Additional images guide the edit. "
			"No mask or background. Pixels outside the union are preserved.\","
			"\"items\":{\"type\":\"object\",\"additionalProperties\":false,"
			"\"properties\":{\"bbox\":{\"type\":\"array\",\"minItems\":4,\"maxItems\":4,"
			"\"items\":{\"type\":\"number\"},\"description\":\"[x,y,width,height] in "
			"source pixels from top left\"},\"prompt\":{\"type\":\"string\"}},"
			"\"required\":[\"bbox\",\"prompt\"]}},"
			"\"mask\":{\"type\":\"string\",\"description\":\"PNG alpha mask: "
			"transparent pixels are edited, opaque pixels retained. Requires one "
			"reference image and an adapter supporting masks.\"},"
			"\"prompt\":{\"type\":\"string\",\"description\":"
			"\"Text description of the image to generate\"},"
			"\"size\":{\"type\":\"string\",\"minLength\":1,\"description\":"
			"\"" IMAGE_SIZE_HINT "\",\"default\":\"2k\"},"
			"\"reference_images\":{\"type\":\"array\","
			"\"items\":{\"type\":\"string\",\"minLength\":1,"
			"\"description\":\"Use a non-empty file path.\"},\"maxItems\":16,"
			"\"description\":\"Ordered reference image paths for "
			"editing or composition. Pass all references in one call; "
			"the prompt may identify them as image#1, image#2, etc.\"}},"
			"\"required\":[\"prompt\"]}",
		.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
		.exec = img_gen_exec,
		.user_data_destroy = img_gen_context_destroy,
	};
	struct img_gen_context *ctx;
	int rc;

	if (!reg)
		return NB_ERR_INVAL;

	ctx = malloc(sizeof(*ctx));
	if (!ctx)
		return NB_ERR_NOMEM;
	ctx->image_llm = image_llm;
	ctx->tctx = tctx;
	spec.user_data = ctx;

	rc = tool_register_take(reg, &spec);
	return rc;
}
