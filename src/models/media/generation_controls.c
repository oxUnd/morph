#include "models/generation_controls.h"
#include "models/model.h"
#include "models/image_gen.h"
#include "models/image_provider.h"
#include "models/audio_provider.h"
#include "models/video_gen.h"
#include "models/video_provider.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <string.h>

static int generation_sizes(cJSON *array, const struct generation_size *sizes, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!item || !cJSON_AddStringToObject(item, "value", sizes[i].value) ||
		    !cJSON_AddStringToObject(item, "label", sizes[i].label) ||
		    !cJSON_AddItemToArray(array, item))
			return NB_ERR_NOMEM;

		item = NULL;
	}

	return NB_OK;
}

int model_generation_controls_copy(const char *type, const char *provider,
	const char *adapter, const char *name, cJSON **out)
{
	return model_generation_controls_with_options(type, provider, adapter, name, NULL, out);
}

int model_generation_controls_with_options(const char *type, const char *provider,
	const char *adapter, const char *name, const struct reference_options *options, cJSON **out)
{
	if (!type || !provider || !adapter || !name || !out || *out)
		return NB_ERR_INVAL;

	struct model model = {0};
	int rc = nb_str_copy_to(nb_str_from_cstr(provider), model.provider, sizeof(model.provider));
	if (rc == NB_OK)
		rc = nb_str_copy_to(nb_str_from_cstr(adapter),
			model.adapter, sizeof(model.adapter));

	if (rc == NB_OK)
		rc = nb_str_copy_to(nb_str_from_cstr(name), model.model_id, sizeof(model.model_id));

	if (rc != NB_OK)
		return rc;

	cJSON *controls NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *sizes = controls ? cJSON_AddArrayToObject(controls, "sizes") : NULL;
	cJSON *durations = controls ? cJSON_AddArrayToObject(controls, "durations") : NULL;
	if (!sizes || !durations)
		return NB_ERR_NOMEM;

	if (options)
		model.references = *options;

	if (!strcmp(type, "image") || !strcmp(type, "video")) {
		struct reference_limits limits = model_reference_limits(&model,
			!strcmp(type, "video"));
		if (!cJSON_AddNumberToObject(controls, "max_reference_images", limits.images) ||
		    !cJSON_AddNumberToObject(controls, "max_reference_videos", limits.videos) ||
		    !cJSON_AddNumberToObject(controls, "max_reference_audios", limits.audios) ||
		    !cJSON_AddNumberToObject(controls, "max_total_references", limits.total) ||
		    !cJSON_AddNumberToObject(controls, "reference_video_min_seconds",
					     limits.video_min) ||
		    !cJSON_AddNumberToObject(controls, "reference_video_max_seconds",
					     limits.video_max) ||
		    !cJSON_AddNumberToObject(controls, "reference_video_total_seconds",
					     limits.video_total) ||
		    !cJSON_AddNumberToObject(controls, "reference_video_edit_min_seconds",
					     limits.edit_min) ||
		    !cJSON_AddNumberToObject(controls, "reference_audio_min_seconds",
					     limits.audio_min) ||
		    !cJSON_AddNumberToObject(controls, "reference_audio_max_seconds",
					     limits.audio_max) ||
		    !cJSON_AddNumberToObject(controls, "reference_audio_total_seconds",
					     limits.audio_total))
			return NB_ERR_NOMEM;
	}

	const char *default_size = "";
	const char *duration_mode = "none";
	int duration_min = 0, duration_max = 0, default_duration = 0;
	if (!strcmp(type, "image")) {
		struct image_capabilities caps = {0};
		int caps_rc = image_gen_capabilities(&model, &caps);
		if (!cJSON_AddBoolToObject(controls, "supports_edit",
					   caps_rc == NB_OK && caps.supports_edit) ||
		    !cJSON_AddBoolToObject(controls, "supports_mask",
					   caps_rc == NB_OK && caps.supports_mask) ||
		    !cJSON_AddBoolToObject(controls, "supports_background",
					   caps_rc == NB_OK && caps.supports_background))
			return NB_ERR_NOMEM;

		if (caps_rc == NB_OK && caps.size_count) {
			rc = generation_sizes(sizes, caps.sizes, caps.size_count);
			default_size = caps.default_size;
		}
	} else if (!strcmp(type, "video")) {
		struct video_capabilities caps = {0};
		int caps_rc = video_gen_capabilities(&model, &caps);
		static const struct generation_size resolutions[] = {
			{"480p", "480p - smaller file"}, {"720p", "720p - recommended"},
			{"1080p", "1080p - higher detail"}, {"4k", "4K - highest detail"},
		};
		for (size_t i = 0; caps_rc == NB_OK && i < 4; i++) {
			if (caps.resolutions & (1u << i))
				rc = generation_sizes(sizes, &resolutions[i], 1);

			if (rc != NB_OK)
				return rc;
		}

		if (caps_rc == NB_OK && caps.max_duration > 0) {
			cJSON *ratios = cJSON_AddArrayToObject(controls, "ratios");
			if (!ratios)
				return NB_ERR_NOMEM;

			for (const char *const *item = video_gen_ratios(); *item; item++) {
				if (!cJSON_AddItemToArray(ratios, cJSON_CreateString(*item)))
					return NB_ERR_NOMEM;
			}

			for (int i = caps.min_duration; i <= caps.max_duration; i++) {
				if (!cJSON_AddItemToArray(durations, cJSON_CreateNumber(i)))
					return NB_ERR_NOMEM;
			}

			default_size = "720p";
			duration_mode = "exact";
			duration_min = caps.min_duration;
			duration_max = caps.max_duration;
			default_duration = 5;
		}
	} else if (!strcmp(type, "audio")) {
		struct audio_capabilities caps = {0};
		audio_gen_capabilities(&model, &caps);
		for (size_t i = 0; i < caps.count; i++) {
			cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateNumber(
				caps.durations[i]);
			if (!value || !cJSON_AddItemToArray(durations, value))
				return NB_ERR_NOMEM;

			value = NULL;
		}

		if (caps.count) {
			duration_mode = "target";
			duration_min = caps.minimum;
			duration_max = caps.maximum;
		}
	}

	if (rc != NB_OK)
		return rc;

	if (!cJSON_AddStringToObject(controls, "default_size", default_size) ||
	    !cJSON_AddStringToObject(controls, "duration_mode", duration_mode) ||
	    !cJSON_AddNumberToObject(controls, "default_duration", default_duration) ||
	    !cJSON_AddNumberToObject(controls, "min_duration", duration_min) ||
	    !cJSON_AddNumberToObject(controls, "max_duration", duration_max))
		return NB_ERR_NOMEM;

	*out = controls;
	controls = NULL;
	return NB_OK;
}
