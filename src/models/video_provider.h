#ifndef VIDEO_PROVIDER_H
#define VIDEO_PROVIDER_H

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

struct video_provider_ops {
	const char *name;
	int (*capabilities)(const struct model *model, struct video_capabilities *caps);
	int (*execute)(struct model *self, const char *prompt, const char **image_paths,
		       int num_images, const char **video_paths, int num_videos,
		       const char **audio_paths, int num_audios, int generate_audio,
		       const struct video_capabilities *caps, int duration, const char *output_dir,
		       struct video_result *result);
};

/* Immutable process-lifetime provider view; never free the returned table. */
const struct video_provider_ops *video_volcengine_provider_borrow(void);

#ifdef __cplusplus
}
#endif

#endif
