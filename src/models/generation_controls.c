#include "models/generation_controls.h"
#include "models/llm.h"
#include "models/image_gen.h"
#include "models/image_provider.h"
#include "models/video_gen.h"
#include "models/video_provider.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <string.h>

struct generation_size {
	const char *value;
	const char *label;
};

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

	static const struct generation_size seedream[] = {
		{"2048x2048", "Square (1:1) - 2048 x 2048"},
		{"2816x1584", "Wide screen (16:9) - 2816 x 1584"},
		{"1584x2816", "Mobile portrait (9:16) - 1584 x 2816"},
		{"2496x1664", "Landscape photo (3:2) - 2496 x 1664"},
		{"1664x2496", "Portrait photo (2:3) - 1664 x 2496"},
	};
	static const struct generation_size gpt[] = {
		{"2048x2048", "Square (1:1) - 2048 x 2048"},
		{"1536x1024", "Landscape (3:2) - 1536 x 1024"},
		{"1024x1536", "Portrait (2:3) - 1024 x 1536"},
	};
	static const struct generation_size dalle[] = {
		{"1024x1024", "Square (1:1) - 1024 x 1024"},
		{"1792x1024", "Landscape - 1792 x 1024"},
		{"1024x1792", "Portrait - 1024 x 1792"},
	};
	const char *wire = *adapter ? adapter : provider;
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

		if ((!strcmp(wire, "volcengine") || !strcmp(wire, "volcengine-images")) &&
		    (!strncmp(name, "doubao-seedream-4-", 18) ||
		     !strncmp(name, "doubao-seedream-5-", 18))) {
			rc = generation_sizes(sizes, seedream,
				sizeof(seedream) / sizeof(seedream[0]));
			default_size = "2048x2048";
		} else if ((!strcmp(wire, "openai") || !strcmp(wire, "openai-images")) &&
			   !strncmp(name, "gpt-image-", 10)) {
			rc = generation_sizes(sizes, gpt, sizeof(gpt) / sizeof(gpt[0]));
			default_size = "2048x2048";
		} else if ((!strcmp(wire, "openai") || !strcmp(wire, "openai-images")) &&
			   (!strcmp(name, "dall-e-2") || !strcmp(name, "dall-e-3"))) {
			rc = generation_sizes(sizes, dalle, !strcmp(name, "dall-e-2") ? 1 : 3);
			default_size = "1024x1024";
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
	} else if (!strcmp(type, "audio") &&
		   (!strcmp(wire, "volcengine") || !strcmp(wire, "volcengine-audio")) &&
		   !strncmp(name, "doubao-seed-audio-1-5-", sizeof("doubao-seed-audio-1-5-") - 1)) {
		static const int seconds[] = {10, 30, 60, 120, 180, 360};
		for (size_t i = 0; i < sizeof(seconds) / sizeof(seconds[0]); i++) {
			if (!cJSON_AddItemToArray(durations, cJSON_CreateNumber(seconds[i])))
				return NB_ERR_NOMEM;
		}

		duration_mode = "target";
		duration_min = 1;
		duration_max = 360;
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
