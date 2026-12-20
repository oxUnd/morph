#include "models/reference_limits.h"
#include "models/model.h"
#include "models/image_gen.h"
#include "models/video_gen.h"
#include <nb/err.h>
#include <stdio.h>
#include <string.h>

#include "models/image_provider.h"
#include "models/video_provider.h"

bool model_family_matches(const char *id, const char *family)
{
	size_t length = strlen(family);
	return !strncmp(id, family, length) && (!id[length] || id[length] == '-');
}

static int effective(int value, int fallback)
{
	return value < 0 ? 0 : value ? value : fallback;
}

struct reference_limits model_reference_limits(const struct model *model, int video)
{
	if (model && model->model_id[0]) {
		if (video) {
			struct video_capabilities caps = {0};
			if (!video_gen_capabilities(model, &caps))
				return caps.references;
		} else {
			struct image_capabilities caps = {0};
			if (!image_gen_capabilities(model, &caps))
				return caps.references;
		}
	}

	return (struct reference_limits){0};
}

struct reference_limits model_reference_resolve(const struct model *model, bool video,
						struct reference_limits result)
{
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

	int max_images = video ? VIDEO_GEN_MAX_REFERENCE_IMAGES : IMAGE_GEN_MAX_REFERENCE_IMAGES;
	if (result.images > max_images)
		result.images = max_images;

	if (result.videos > VIDEO_GEN_MAX_REFERENCE_VIDEOS)
		result.videos = VIDEO_GEN_MAX_REFERENCE_VIDEOS;

	if (result.audios > VIDEO_GEN_MAX_REFERENCE_AUDIOS)
		result.audios = VIDEO_GEN_MAX_REFERENCE_AUDIOS;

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
