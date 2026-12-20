#ifndef VIDEO_PROVIDER_H
#define VIDEO_PROVIDER_H

#include "video_gen.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct model;
struct video_result;

#define VIDEO_RESOLUTION_480P (1u << 0)
#define VIDEO_RESOLUTION_720P (1u << 1)
#define VIDEO_RESOLUTION_1080P (1u << 2)
#define VIDEO_RESOLUTION_4K (1u << 3)

struct video_capabilities {
	struct reference_limits references;
	int supports_generate;
	int supports_reference_images;
	int supports_multi_reference_images;
	int supports_generate_audio;
	int supports_reference_videos;
	int supports_reference_audios;
	int min_duration;
	int max_duration;
	unsigned resolutions;
};

/* Provider resources survive until the remote generation is known to have
 * finished, or the local waiter stops. Never delete inputs still in use. */
struct video_submission {
	void *resources;
	void (*release)(void *resources, bool remote_in_use);
	bool remote_in_use;
};

struct video_options {
	const char *ratio;
	const char *resolution;
	bool multi_reference;
};

struct video_provider_ops {
	const char *name;
	int (*capabilities)(const struct model *model, struct video_capabilities *caps);
	int (*submit)(struct model *, const struct video_request *, const struct video_options *,
		      struct video_submission *, struct video_result *);
	/* NB_OK with no URL renews idle. NB_ERR_AGAIN backs off without renewal. */
	int (*query)(struct model *, struct video_result *, int64_t remaining_ms);
	int (*valid_id)(const char *id);
};

int video_task_run(struct model *model, const struct video_provider_ops *ops,
		   const struct video_request *request, const struct video_options *options,
		   const char *output_dir, const struct video_task_observer *observer,
		   struct video_result *result);

/* Immutable process-lifetime provider view; never free the returned table. */
const struct video_provider_ops *video_volcengine_provider_borrow(void);

#ifdef __cplusplus
}
#endif

#endif
