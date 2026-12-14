#include "models/reference_limits.h"
#include "models/llm.h"
#include "models/image_gen.h"
#include "models/video_gen.h"
#include <nb/err.h>
#include <stdio.h>
#include <string.h>

struct reference_profile {
	const char *adapter;
	const char *family;
	struct reference_limits limits;
};

/* Most specific family first. Match only complete hyphen-delimited IDs.
 * Counts: image, video, audio, combined. Durations: min, max, total per kind.
 * Source: Ark create-video-generation-task and image-generation tutorials,
 * OpenAI Images Edits API. Unknown IDs retain conservative adapter defaults. */
static const struct reference_profile profiles[] = {
	{"volcengine-videos", "doubao-seedance-2-5-flash",
	 {10, 5, 5, 20, 2, 30, 30, 2, 30, 30, 4}},
	{"volcengine-videos", "doubao-seedance-2-5",
	 {30, 10, 10, 50, 2, 30, 30, 2, 30, 30, 4}},
	{"volcengine-videos", "doubao-seedance-2-0",
	 {9, 3, 3, 15, 2, 15, 15, 2, 15, 15, 0}},
	{"volcengine-videos", "doubao-seedance-2",
	 {.images = 9, .videos = 3, .audios = 3}},
	{"volcengine-videos", "", {.images = 1}},
	{"volcengine-images", "doubao-seedream-4", {.images = 14}},
	{"volcengine-images", "", {.images = 10}},
	{"openai-images", "gpt-image", {.images = 16}},
};

static int effective(int value, int fallback)
{
	return value < 0 ? 0 : value ? value : fallback;
}

struct reference_limits model_reference_limits(const struct model *model, int video)
{
	struct reference_limits result = {0};
	if (!model)
		return result;

	const char *adapter = video ? video_gen_adapter_name(model) : image_gen_adapter_name(model);
	if (!adapter || !model->model_id[0] ||
	    (!video && !strcmp(adapter, "openai-images") &&
	     strncmp(model->model_id, "gpt-image-", 10)))
		return result;

	for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
		const struct reference_profile *profile = &profiles[i];
		size_t len = strlen(profile->family);
		if (strcmp(profile->adapter, adapter) ||
		    strncmp(model->model_id, profile->family, len) ||
		    (len && model->model_id[len] && model->model_id[len] != '-'))
			continue;

		result = profile->limits;
		break;
	}

	const struct reference_limits *override = &model->references.limits;
	result.images = effective(override->images, result.images);
	if (video) {
		result.videos = effective(override->videos, result.videos);
		result.audios = effective(override->audios, result.audios);
		result.video_min = effective(override->video_min, result.video_min);
		result.video_max = effective(override->video_max, result.video_max);
		result.video_total = effective(override->video_total, result.video_total);
		result.audio_min = effective(override->audio_min, result.audio_min);
		result.audio_max = effective(override->audio_max, result.audio_max);
		result.audio_total = effective(override->audio_total, result.audio_total);
	}

	int sum = result.images + result.videos + result.audios;
	result.total = effective(override->total, result.total ? result.total : sum);
	if (result.total > sum)
		result.total = sum;

	return result;
}

int reference_counts_check(struct reference_limits limits, int images, int videos, int audios,
			   char *error, size_t capacity)
{
	const int64_t counts[] = {images, videos, audios, (int64_t)images + videos + audios};
	const int maximum[] = {limits.images, limits.videos, limits.audios, limits.total};
	const char *const kinds[] = {"reference images", "reference videos", "reference audios",
				     "combined references"};
	for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
		if (counts[i] <= maximum[i])
			continue;

		if (error && capacity)
			snprintf(error, capacity,
				 "Too many %s: received %lld, maximum %d. "
				 "Remove %lld or change model.", kinds[i], (long long)counts[i],
				 maximum[i], (long long)(counts[i] - maximum[i]));

		return NB_ERR_INVAL;
	}

	return NB_OK;
}
