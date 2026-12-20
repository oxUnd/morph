#ifndef MORPH_AUDIO_PROVIDER_H
#define MORPH_AUDIO_PROVIDER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct model;
struct audio_request;
struct audio_result;

struct model_usage;

struct audio_capabilities {
	const int *durations;
	size_t count;
	int minimum;
	int maximum;
};

struct audio_provider_ops {
	const char *name;
	void (*capabilities)(const struct model *, struct audio_capabilities *);
	int (*execute)(struct model *, const struct audio_request *, struct audio_result *,
		       struct model_usage *);
};

const struct audio_provider_ops *audio_volcengine_provider_borrow(void);
void audio_gen_capabilities(const struct model *model, struct audio_capabilities *caps);

#ifdef __cplusplus
}
#endif

#endif
