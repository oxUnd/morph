#include "img_inpaint.h"
#include <nb/str.h>
#include <nb/utf8.h>
#include "cJSON.h"
#include <nb/cleanup.h>
#include "annotation.h"
#include "agent/tool_runtime.h"
#include "agent/tool_model.h"
#include "models/llm.h"
#include "agent/tool_context.h"
#include "models/image_gen.h"
#include <nb/log.h>
#include "errors.h"
#include <nb/buf.h>
#include <nb/vec.h>
#include "media/image.h"
#include "cJSON.h"
#include "stb_image.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>
#include <math.h>

struct img_inpaint_context {
	struct model *image_llm;
	struct tool_context *tctx;
};

static void img_inpaint_context_destroy(void *user_data)
{
	free(user_data);
}

/* Per-source-image running state while bboxes are applied serially. */
struct inpaint_img {
	int image_index;
	int W;
	int H;
	int applied;
	int candidate_width;
	int candidate_height;
	int normalized;
	struct image_input_snapshot source;
	char current_ref[PATH_MAX];
	char final_path[PATH_MAX];
};

static void inpaint_images_cleanup(nb_vec *images)
{
	for (size_t index = 0; index < nb_vec_len(images); index++) {
		struct inpaint_img *image = nb_vec_at(images, index);
		image_input_snapshot_cleanup(&image->source);
	}

	nb_vec_cleanup(images);
}

/* Find existing per-image state by index, or append a fresh zeroed entry. */
static struct inpaint_img *img_state_for(nb_vec *arr, int idx)
{
	struct inpaint_img *it;
	for (size_t _i_ = 0;
	     _i_ < nb_vec_len(arr) && (it = (struct inpaint_img *)nb_vec_at(arr, _i_)); _i_++) {
		if (it->image_index == idx)
			return it;
	}
	it = nb_vec_push(arr);
	if (!it)
		return NULL;
	memset(it, 0, sizeof(*it));
	it->image_index = idx;
	return it;
}

static int img_inpaint_batch_error(struct tool_result *result, const char *message, int status)
{
	int rc = tool_result_error_copy(result, "invalid_batch_edit", message);
	return rc ? rc : status;
}

static int img_inpaint_batch_region(const struct annotation_bbox *bbox,
				    const char *coordinate_space, int width, int height,
				    struct image_edit_region *out)
{
	struct annotation_rect rect = bbox->rect;
	if (!strcmp(coordinate_space, "pixels")) {
		rect.x /= width;
		rect.y /= height;
		rect.width /= width;
		rect.height /= height;
	}

	if (!isfinite(rect.x) || !isfinite(rect.y) || !isfinite(rect.width) ||
	    !isfinite(rect.height) || rect.x < 0 || rect.y < 0 || rect.width <= 0 ||
	    rect.height <= 0 || rect.x > 1 || rect.y > 1 ||
	    rect.width > 1 - rect.x + 1e-9 || rect.height > 1 - rect.y + 1e-9)
		return NB_ERR_INVAL;

	struct image_edit_region region = {
		.x = (int)floor(rect.x * width + 1e-9),
		.y = (int)floor(rect.y * height + 1e-9),
	};
	region.width = (int)ceil(fmin(1.0, rect.x + rect.width) * width - 1e-9) - region.x;
	region.height = (int)ceil(fmin(1.0, rect.y + rect.height) * height - 1e-9) - region.y;
	if (region.width <= 0 || region.height <= 0)
		return NB_ERR_INVAL;

	*out = region;
	return NB_OK;
}

static int img_inpaint_batch(struct img_inpaint_context *ctx,
			     const struct annotation *annotation, const char *coordinate_space,
			     const char *expected_hash, const char *user_prompt,
			     const char *style, const char *size, struct tool_result *result)
{
	size_t count = nb_vec_len(&annotation->bboxes);
	if (nb_vec_len(&annotation->images) != 1 || !count ||
	    count > MORPH_IMAGE_EDIT_MAX_REGIONS || nb_vec_len(&annotation->arrows) ||
	    !coordinate_space || !expected_hash)
		return img_inpaint_batch_error(result,
			"Batch edits require one source, 1..8 labeled rectangles, "
			"explicit coordinates and source_sha256; arrows are not supported",
			NB_ERR_INVAL);

	const struct annotation_image *image = annotation_image_borrow(annotation, 0);
	if (!image || image->width <= 0 || image->height <= 0)
		return img_inpaint_batch_error(result,
			"Batch edits require the frozen source width and height", NB_ERR_INVAL);

	struct image_edit_region regions[MORPH_IMAGE_EDIT_MAX_REGIONS] = {0};
	for (size_t index = 0; index < count; index++) {
		const struct annotation_bbox *bbox = nb_vec_at(&annotation->bboxes, index);
		if (bbox->image_index || nb_str_trim(nb_str_from_cstr(bbox->label)).len == 0 ||
		    img_inpaint_batch_region(bbox, coordinate_space, image->width, image->height,
					    &regions[index]))
			return img_inpaint_batch_error(result,
				"Every batch rectangle needs a label and positive area "
				"within the source",
				NB_ERR_INVAL);
	}

	const char *output_dir = ctx->tctx ? tool_context_output_dir_borrow(ctx->tctx) : NULL;
	char resolved_source[PATH_MAX];
	int rc = ctx->tctx
		? tool_context_authorize_path(ctx->tctx, TOOL_PATH_READ, image->path,
					      resolved_source, sizeof(resolved_source))
		: nb_str_copy_to(nb_str_from_cstr(image->path), resolved_source,
				 sizeof(resolved_source));
	if (rc)
		return img_inpaint_batch_error(result, "Cannot read the selected source image", rc);

	struct image_input_snapshot source NB_CLEANUP(image_input_snapshot_cleanup) = {0};
	rc = image_input_snapshot_create(resolved_source, output_dir, &source);
	if (rc)
		return img_inpaint_batch_error(result,
			"Could not capture the selected source image", rc);

	if (source.width != image->width || source.height != image->height ||
	    strcmp(source.sha256, expected_hash))
		return img_inpaint_batch_error(result,
			"Source image changed since selection; reopen the editor", NB_ERR_INVAL);

	if (source.orientation != 1)
		return img_inpaint_batch_error(result,
			"Precise edits require normalized image orientation; "
			"export a PNG copy first",
			NB_ERR_UNSUPPORTED);

	nb_buf prompt NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&prompt,
		"Edit the single reference image in one unified generation. The source frame is "
		"%dx%d pixels. Apply all numbered region directions together. Coordinates use "
		"the top-left image origin. Regions may overlap or nest; consider all their "
		"directions together without assigning an implicit priority.\n",
		source.width, source.height))
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < count; index++) {
		const struct annotation_bbox *bbox = nb_vec_at(&annotation->bboxes, index);
		const struct image_edit_region *region = &regions[index];
		if (!nb_buf_printf(&prompt,
			"Region %zu: x=%d, y=%d, width=%d, height=%d pixels. Direction: %s\n",
			index + 1, region->x, region->y, region->width, region->height,
			bbox->label))
			return NB_ERR_NOMEM;
	}

	if (user_prompt && *user_prompt &&
	    !nb_buf_printf(&prompt, "Common direction for all regions: %s\n", user_prompt))
		return NB_ERR_NOMEM;

	if (!nb_buf_append_cstr(&prompt,
		"Keep the surrounding lighting, perspective, color and style consistent. Return "
		"the entire source frame, never only a crop, and do not draw region numbers or "
		"annotation borders. The full-frame candidate will be mapped to the original "
		"dimensions once. Only pixels in the union of the listed rectangles will be "
		"used; every source RGBA pixel outside that union will be restored exactly."))
		return NB_ERR_NOMEM;

	struct image_result candidate = {0};
	const char *references[] = {source.path};
	rc = image_gen_create(ctx->image_llm, nb_buf_cstr(&prompt), style, size, references, 1,
			      output_dir, &candidate);
	if (rc)
		return img_inpaint_batch_error(result,
			ctx->image_llm->last_error[0] ? ctx->image_llm->last_error
						      : "Batch image generation failed", rc);

	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&output, "%s.edit.png", candidate.path) ||
	    nb_buf_len(&output) >= sizeof(candidate.path))
		return NB_ERR_RANGE;

	rc = image_composite_edit_regions_file(source.path, candidate.path, regions, count,
					      nb_buf_cstr(&output));
	if (rc)
		return img_inpaint_batch_error(result,
			"Could not preserve pixels outside the selected rectangle union", rc);

	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *entries = response ? cJSON_AddArrayToObject(response, "results") : NULL;
	cJSON *entry NB_CLEANUP(cJSON_DeleteOwner) = entries ? cJSON_CreateObject() : NULL;
	if (!entry)
		return NB_ERR_NOMEM;

	if (!cJSON_AddNumberToObject(entry, "image_index", 0) ||
	    !cJSON_AddStringToObject(entry, "output_path", nb_buf_cstr(&output)) ||
	    !cJSON_AddNumberToObject(entry, "edits_applied", (double)count) ||
	    !cJSON_AddBoolToObject(entry, "batch_regions", true) ||
	    !cJSON_AddNumberToObject(entry, "provider_requests", 1) ||
	    !cJSON_AddNumberToObject(entry, "source_width", source.width) ||
	    !cJSON_AddNumberToObject(entry, "source_height", source.height) ||
	    !cJSON_AddNumberToObject(entry, "candidate_width", candidate.width) ||
	    !cJSON_AddNumberToObject(entry, "candidate_height", candidate.height) ||
	    !cJSON_AddBoolToObject(entry, "normalized_full_frame",
		candidate.width != source.width || candidate.height != source.height) ||
	    !cJSON_AddBoolToObject(entry, "protected_pixels_preserved", true) ||
	    !cJSON_AddStringToObject(entry, "source_sha256", source.sha256))
		return NB_ERR_NOMEM;

	if (!cJSON_AddItemToArray(entries, entry))
		return NB_ERR_NOMEM;

	entry = NULL;
	char *text NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(response);
	if (!text)
		return NB_ERR_NOMEM;

	rc = tool_result_success_json_text_copy(result, text);
	return rc ? rc : tool_result_add_image_copy(result, nb_buf_cstr(&output), source.width,
						    source.height);
}

static int img_inpaint_exec(const char *args_json, struct tool_result *result, void *user_data)
{
	struct img_inpaint_context local = {0};
	struct tool_model_request model_request NB_CLEANUP(tool_model_request_cleanup) = {0};

	if (user_data)
		local = *(struct img_inpaint_context *)user_data;
	struct img_inpaint_context *ctx = user_data ? &local : NULL;
	struct tool_context *tctx = ctx ? ctx->tctx : NULL;

	if (!result)
		return NB_ERR_INVAL;

	cJSON *root = cJSON_Parse(args_json);
	int selection_rc = tool_model_request_init(&model_request, "image", root,
		result->runtime, local.image_llm);
	if (selection_rc != NB_OK) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_model_key",
			"Unknown or invalid image model key");
		return selection_rc;
	}

	local.image_llm = model_request.model;
	if (!root) {
		(void)tool_result_success_json_text_copy(result, "{\"error\":\"invalid JSON\"}");
		return NB_ERR_INVAL;
	}

	if (!ctx || !ctx->image_llm || !model_api_key_borrow(ctx->image_llm)[0]) {
		cJSON_Delete(root);
		(void)tool_result_success_json_text_copy(
			result, "{\"error\":\"no image model configured\"}");
		return MORPH_ERR_NOT_CONFIGURED;
	}

	struct annotation annotation NB_CLEANUP(annotation_cleanup) = {0};
	int options_rc = model_media_options_apply(ctx->image_llm, root);
	if (options_rc) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_media_settings", nb_status_str(options_rc));
		return options_rc;
	}

	int parse_rc = annotation_parse_copy(root, &annotation);

	if (parse_rc != 0) {
		cJSON_Delete(root);
		(void)tool_result_success_json_text_copy(
			result, "{\"error\":\"missing or invalid annotation\"}");
		return parse_rc;
	}

	const cJSON *annotation_input = annotation.owned;
	const cJSON *hash_value = cJSON_GetObjectItemCaseSensitive(root, "source_sha256");
	const char *expected_hash = cJSON_GetStringValue(hash_value);
	if (hash_value && (nb_vec_len(&annotation.images) != 1 ||
			   image_source_sha256_validate(expected_hash))) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_source_hash",
			"source_sha256 requires one source and a lowercase SHA-256 hash");
		return NB_ERR_INVAL;
	}

	if (!annotation_input)
		annotation_input = root;

	const cJSON *batch_value =
		cJSON_GetObjectItemCaseSensitive(annotation_input, "batch_regions");
	if (batch_value && !cJSON_IsBool(batch_value)) {
		cJSON_Delete(root);
		return img_inpaint_batch_error(result,
			"batch_regions must be a boolean", NB_ERR_INVAL);
	}

	const char *coordinate_space = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(annotation_input, "coordinate_space"));
	if (coordinate_space && strcmp(coordinate_space, "pixels") &&
	    strcmp(coordinate_space, "normalized")) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_coordinates",
			"Unknown annotation coordinate space");
		return NB_ERR_INVAL;
	}

	const char *user_prompt = NULL, *style = NULL, *size = NULL;
	cJSON *up = cJSON_GetObjectItem(root, "prompt");
	if (cJSON_IsString(up))
		user_prompt = up->valuestring;
	cJSON *st = cJSON_GetObjectItem(root, "style");
	if (cJSON_IsString(st))
		style = st->valuestring;
	cJSON *sz = cJSON_GetObjectItem(root, "size");
	if (cJSON_IsString(sz))
		size = sz->valuestring;

	if (image_gen_validate_size_for_model(ctx->image_llm, size) < 0) {
		annotation_cleanup(&annotation);
		cJSON_Delete(root);
		(void)tool_result_success_json_text_copy(
			result, "{\"error\":\"invalid size for the configured image model\"}");
		return NB_ERR_INVAL;
	}

	if (annotation.bboxes.len == 0) {
		annotation_cleanup(&annotation);
		cJSON_Delete(root);
		(void)tool_result_success_json_text_copy(
			result, "{\"error\":\"img_inpaint needs at least one bbox with a "
				"label. For arrow-based cross-image fusion use img_compose.\"}");
		return NB_ERR_INVAL;
	}

	const char *output_dir = tctx ? tool_context_output_dir_borrow(tctx) : NULL;
	if (cJSON_IsTrue(batch_value)) {
		int rc = img_inpaint_batch(ctx, &annotation, coordinate_space, expected_hash,
					   user_prompt, style, size, result);
		cJSON_Delete(root);
		return rc;
	}

	nb_vec imgs NB_CLEANUP(inpaint_images_cleanup) = {0};
	struct inpaint_img *it;
	if ((nb_vec_init(&imgs, sizeof(*it)), nb_vec_reserve(&imgs, 16) ? 0 : NB_ERR_NOMEM) != 0) {
		annotation_cleanup(&annotation);
		cJSON_Delete(root);
		(void)tool_result_success_json_text_copy(result, "{\"error\":\"oom\"}");
		return NB_ERR_NOMEM;
	}

	int hard_error = 0;
	char err_msg[256] = {0};

	const struct annotation_bbox *bbox;
	for (size_t _i_ = 0;
	     _i_ < nb_vec_len(&annotation.bboxes) &&
	     (bbox = (const struct annotation_bbox *)nb_vec_at(&annotation.bboxes, _i_));
	     _i_++) {
		int idx = bbox->image_index;
		const char *label = bbox->label;

		if (!label[0])
			continue;

		struct inpaint_img *st_img = img_state_for(&imgs, idx);
		if (!st_img) {
			snprintf(err_msg, sizeof(err_msg), "oom");
			hard_error = 1;
			break;
		}

		if (st_img->current_ref[0] == '\0') {
			const struct annotation_image *image =
				annotation_image_borrow(&annotation, idx);
			const char *p = image ? image->path : NULL;
			if (!p) {
				snprintf(err_msg, sizeof(err_msg),
					 "no image path for image_index %d", idx);
				hard_error = 1;
				break;
			}
			char resolved_in[PATH_MAX];
			if (tctx) {
				int rc = tool_context_authorize_path(
					tctx, TOOL_PATH_READ, p, resolved_in, sizeof(resolved_in));
				if (rc < 0) {
					snprintf(err_msg, sizeof(err_msg),
						 "cannot read image %s "
						 "(outside workspace?)",
						 p);
					hard_error = 1;
					break;
				}
			} else {
				(void)nb_str_copy_to(
					nb_str_from_parts(
						p, nb_utf8_clamp_bytes(p, sizeof(resolved_in) - 1)),
					resolved_in, (sizeof(resolved_in) - 1) + 1);
				resolved_in[sizeof(resolved_in) - 1] = '\0';
			}
			(void)nb_str_copy_to(
				nb_str_from_parts(
					resolved_in,
					nb_utf8_clamp_bytes(resolved_in,
							    sizeof(st_img->current_ref) - 1)),
				st_img->current_ref, (sizeof(st_img->current_ref) - 1) + 1);
			st_img->current_ref[sizeof(st_img->current_ref) - 1] = '\0';
			int probe_rc = image_input_snapshot_create(resolved_in, output_dir,
							   &st_img->source);
			st_img->W = st_img->source.width;
			st_img->H = st_img->source.height;
			if (!probe_rc && st_img->source.orientation != 1) {
				snprintf(err_msg, sizeof(err_msg),
					 "Precise edits require normalized image orientation; "
					 "export a PNG copy first");
				hard_error = 1;
				break;
			}

			if (probe_rc || (image->width > 0 && image->width != st_img->W) ||
			    (image->height > 0 && image->height != st_img->H)) {
				snprintf(err_msg, sizeof(err_msg),
					 "Source dimensions changed; reopen the image selection");
				hard_error = 1;
				break;
			}

			if (expected_hash && strcmp(expected_hash, st_img->source.sha256)) {
				snprintf(err_msg, sizeof(err_msg),
					 "Source image changed since selection; reopen the editor");
				hard_error = 1;
				break;
			}

			int copy_rc = nb_str_copy_to(
				nb_str_from_cstr(st_img->source.path), st_img->current_ref,
				sizeof(st_img->current_ref));
			if (copy_rc) {
				snprintf(err_msg, sizeof(err_msg),
					 "Source snapshot path is too long");
				hard_error = 1;
				break;
			}
		}

		struct annotation_rect rect;
		double x0, y0, wp, hp;

		int region_rc = annotation_rect_normalize(&bbox->rect, st_img->W, st_img->H, &rect);
		if (coordinate_space && !strcmp(coordinate_space, "pixels")) {
			rect = bbox->rect;
			rect.x /= st_img->W;
			rect.y /= st_img->H;
			rect.width /= st_img->W;
			rect.height /= st_img->H;
		} else if (coordinate_space && !strcmp(coordinate_space, "normalized")) {
			rect = bbox->rect;
		}

		if (region_rc != NB_OK) {
			snprintf(err_msg, sizeof(err_msg), "invalid image coordinates");
			hard_error = 1;
			break;
		}

		if (rect.x > 1 || rect.y > 1 || rect.width > 1 - rect.x + 1e-9 ||
		    rect.height > 1 - rect.y + 1e-9) {
			snprintf(err_msg, sizeof(err_msg),
				 "Selected rectangle exceeds the source image");
			hard_error = 1;
			break;
		}

		struct image_edit_region selection = {
			.x = (int)floor(rect.x * st_img->W + 1e-9),
			.y = (int)floor(rect.y * st_img->H + 1e-9),
		};
		selection.width =
			(int)ceil((rect.x + rect.width) * st_img->W - 1e-9) - selection.x;
		selection.height =
			(int)ceil((rect.y + rect.height) * st_img->H - 1e-9) - selection.y;
		if (selection.width <= 0 || selection.height <= 0) {
			snprintf(err_msg, sizeof(err_msg),
				 "Selected rectangle contains no source pixels");
			hard_error = 1;
			break;
		}

		x0 = rect.x * 100.0;
		y0 = rect.y * 100.0;
		wp = rect.width * 100.0;
		hp = rect.height * 100.0;
		double x1 = x0 + wp, y1 = y0 + hp;
		double cx = x0 + wp / 2.0, cy = y0 + hp / 2.0;

		nb_buf pb NB_CLEANUP(nb_buf_cleanup) = {0};
		if ((nb_buf_init(&pb), nb_buf_reserve(&pb, 512) ? 0 : NB_ERR_NOMEM) != 0) {
			snprintf(err_msg, sizeof(err_msg), "oom");
			hard_error = 1;
			break;
		}
		nb_buf_printf(&pb,
			      "Edit the provided reference image. Within the "
			      "rectangular region spanning horizontally from %.1f%% "
			      "to %.1f%% and vertically from %.1f%% to %.1f%% of the "
			      "image (region center at %.1f%%, %.1f%%; region size "
			      "%.1f%% wide by %.1f%% tall), generate: %s. Keep "
			      "everything outside this region unchanged, and match "
			      "the surrounding lighting, perspective, color, and "
				      "style so the result looks natural and seamless. Return the "
				      "entire source frame, never only a crop. The full-frame "
				      "candidate will be mapped to the source dimensions, then "
				      "pixels outside the selected rectangle will be restored "
				      "exactly from the source.",
			      x0, x1, y0, y1, cx, cy, wp, hp, label);
		if (user_prompt && user_prompt[0])
			nb_buf_printf(&pb, " Additional direction: %s", user_prompt);

		struct image_result r = {0};
		const char *references[] = {st_img->current_ref};
		int rc = image_gen_create(ctx->image_llm, nb_buf_cstr(&pb), style, size, references,
					  1, output_dir, &r);
		nb_buf_cleanup(&pb);
		if (rc < 0) {
			snprintf(err_msg, sizeof(err_msg), "image edit failed for label '%s'",
				 label);
			hard_error = 1;
			break;
		}

		nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
		if (!nb_buf_printf(&output, "%s.edit.png", r.path) ||
		    nb_buf_len(&output) >= sizeof(r.path)) {
			snprintf(err_msg, sizeof(err_msg), "Edited image path is too long");
			hard_error = 1;
			break;
		}

		rc = image_composite_edit_file(st_img->current_ref, r.path, &selection, NULL,
					       nb_buf_cstr(&output));
		if (rc) {
			snprintf(err_msg, sizeof(err_msg),
				 "Could not preserve pixels outside the selected rectangle");
			hard_error = 1;
			break;
		}

		st_img->candidate_width = r.width;
		st_img->candidate_height = r.height;
		st_img->normalized |= r.width != st_img->W || r.height != st_img->H;
		if (nb_str_copy_to(nb_buf_str(&output), r.path, sizeof(r.path)) != NB_OK) {
			snprintf(err_msg, sizeof(err_msg), "Edited image path is too long");
			hard_error = 1;
			break;
		}

		(void)nb_str_copy_to(
			nb_str_from_parts(r.path, nb_utf8_clamp_bytes(
							  r.path, sizeof(st_img->current_ref) - 1)),
			st_img->current_ref, (sizeof(st_img->current_ref) - 1) + 1);
		st_img->current_ref[sizeof(st_img->current_ref) - 1] = '\0';
		(void)nb_str_copy_to(
			nb_str_from_parts(r.path, nb_utf8_clamp_bytes(
							  r.path, sizeof(st_img->final_path) - 1)),
			st_img->final_path, (sizeof(st_img->final_path) - 1) + 1);
		st_img->final_path[sizeof(st_img->final_path) - 1] = '\0';
		st_img->applied++;
	}

	cJSON *results = cJSON_CreateArray();
	for (size_t _i_ = 0;
	     _i_ < nb_vec_len(&imgs) && (it = (struct inpaint_img *)nb_vec_at(&imgs, _i_)); _i_++) {
		if (it->applied == 0)
			continue;
		cJSON *one = cJSON_CreateObject();
		cJSON_AddNumberToObject(one, "image_index", it->image_index);
		cJSON_AddStringToObject(one, "output_path", it->final_path);
		cJSON_AddNumberToObject(one, "edits_applied", it->applied);
		cJSON_AddNumberToObject(one, "source_width", it->W);
		cJSON_AddNumberToObject(one, "source_height", it->H);
		cJSON_AddNumberToObject(one, "candidate_width", it->candidate_width);
		cJSON_AddNumberToObject(one, "candidate_height", it->candidate_height);
		cJSON_AddBoolToObject(one, "normalized_full_frame", it->normalized);
		cJSON_AddBoolToObject(one, "protected_pixels_preserved", true);
		cJSON_AddStringToObject(one, "source_sha256", it->source.sha256);
		cJSON_AddItemToArray(results, one);
	}

	cJSON *out = cJSON_CreateObject();
	cJSON_AddItemToObject(out, "results", results);
	if (hard_error)
		cJSON_AddStringToObject(out, "error", err_msg);

	int produced = cJSON_GetArraySize(results);
	cJSON *it_json = NULL;
	cJSON_ArrayForEach (it_json, results) {
		cJSON *path = cJSON_GetObjectItem(it_json, "output_path");
		if (cJSON_IsString(path) && path->valuestring)
			(void)tool_result_add_image_copy(result, path->valuestring, 0, 0);
	}
	char *out_str NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(out);
	cJSON_Delete(out);
	inpaint_images_cleanup(&imgs);
	annotation_cleanup(&annotation);
	cJSON_Delete(root);

	(void)tool_result_success_json_text_copy(result, out_str ? out_str : "{\"error\":\"oom\"}");
	return hard_error && produced == 0 ? NB_ERR_IO : 0;
}

int img_inpaint_init(struct tool_registry *reg, struct model *image_llm, struct tool_context *tctx)
{
	if (!reg)
		return NB_ERR_INVAL;

	struct img_inpaint_context *ctx = malloc(sizeof(*ctx));
	if (!ctx)
		return NB_ERR_NOMEM;
	ctx->image_llm = image_llm;
	ctx->tctx = tctx;

	struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {
		.origin = TOOL_ORIGIN_BUILTIN,
		.flags = TOOL_FLAG_MEDIA | TOOL_FLAG_MANAGED_STATE,
		.name = "img_inpaint",
		.description = "Regenerate labeled regions of an image. A bbox + label means "
			       "\"generate this content inside this box\". Pass the img_annotate "
			       "output (images[] + bboxes[]) verbatim; for each box the tool "
			       "deterministically builds a precise percentage-coordinate "
			       "instruction and edits the image via the image model, keeping "
			       "the rest unchanged. The full-frame candidate is explicitly mapped "
			       "to the original dimensions and composited into each rectangle; "
			       "outside RGBA pixels are restored exactly in a lossless PNG. "
			       "Set annotation.batch_regions=true with one source, source_sha256, "
			       "explicit coordinate_space and 1..8 labeled boxes to apply them in "
			       "one provider request and composite only their union. Overlap is "
			       "allowed without a priority guarantee. Without this flag boxes "
			       "retain their sequential editing behavior. "
			       "Use img_compose instead when the annotation "
			       "has arrows (cross-image fusion).",
		.input_schema = "{\"type\":\"object\",\"properties\":{" MODEL_IMAGE_OPTIONS_SCHEMA
				"\"annotation\":{\"type\":\"object\",\"description\":\"The full "
				"JSON returned by img_annotate, containing images[] (with path, "
				"width, height) and bboxes[] (with image_index, x, y, w, h, "
				"label). Pass it through verbatim.\"},"
				"\"prompt\":{\"type\":\"string\",\"description\":\"Optional extra "
				"creative direction applied to every region\"},"
				"\"style\":{\"type\":\"string\",\"description\":\"Optional "
				"style\"},"
				"\"size\":{\"type\":\"string\",\"description\":\"Optional output "
				"size: auto, 2k, 4k, or WIDTHxHEIGHT supported by the "
				"configured image model. If omitted, the adapter selects it.\"}},"
				"\"required\":[\"annotation\"]}",
		.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
		.exec = img_inpaint_exec,
		.user_data = ctx,
		.user_data_destroy = img_inpaint_context_destroy};
	int rc = tool_register_take(reg, &spec);
	return rc;
}
