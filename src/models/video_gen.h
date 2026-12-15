#ifndef VIDEO_GEN_H
#define VIDEO_GEN_H

#ifdef __cplusplus
extern "C" {
#endif

#include <limits.h>
#include "models/reference_limits.h"

struct model;
struct video_capabilities;


struct video_result {
	char task_id[128];
	int terminal_failure;
	char path[PATH_MAX];
	char url[PATH_MAX];
	char error_msg[1024];
	int duration_seconds;
	int status;
};

int video_gen_resume(struct model *self, const char *id, int duration,
		     const char *output_dir, struct video_result *result);

int video_gen_create(struct model *self, const char *prompt,
		    const char **image_paths, int num_images,
		    const char **video_paths, int num_videos,
		    const char **audio_paths, int num_audios,
		    /* -1 selects the adapter default; 0 disables; 1 enables. */
		    int generate_audio,
		    int duration, const char *output_dir,
		    struct video_result *result);

/* Immutable process-lifetime label; callers never free it. */
const char *video_gen_adapter_name(const struct model *model);
int video_gen_adapter_supported(const char *provider, const char *adapter);
int video_gen_capabilities(const struct model *model,
			   struct video_capabilities *caps);
const char *const *video_gen_ratios(void);
int video_gen_validate_ratio(const struct model *model, const char *ratio);
int video_gen_validate_resolution(const struct model *model, const char *resolution);

#ifdef __cplusplus
}
#endif

#endif
