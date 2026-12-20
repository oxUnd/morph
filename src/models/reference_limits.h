#ifndef MORPH_REFERENCE_LIMITS_H
#define MORPH_REFERENCE_LIMITS_H

#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IMAGE_GEN_MAX_REFERENCE_IMAGES 16
#define VIDEO_GEN_MAX_REFERENCE_IMAGES 30
#define VIDEO_GEN_MAX_REFERENCE_VIDEOS 10
#define VIDEO_GEN_MAX_REFERENCE_AUDIOS 10
#define VIDEO_GEN_MAX_REFERENCES (VIDEO_GEN_MAX_REFERENCE_IMAGES + \
	VIDEO_GEN_MAX_REFERENCE_VIDEOS + VIDEO_GEN_MAX_REFERENCE_AUDIOS)

struct model;
struct reference_limits {
	int images, videos, audios, total;
	int video_min, video_max, video_total;
	int audio_min, audio_max, audio_total;
	int edit_min;
};

/* An absent override is zero. Explicitly disabled counts are stored as -1. */
struct reference_options {
	struct reference_limits limits;
	char instructions[1024];
};

bool model_family_matches(const char *id, const char *family);
struct reference_limits model_reference_resolve(const struct model *model, bool video,
						struct reference_limits defaults);
struct reference_limits model_reference_limits(const struct model *model, int video);
int reference_counts_check(struct reference_limits limits, int images, int videos, int audios,
			   char *error, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
