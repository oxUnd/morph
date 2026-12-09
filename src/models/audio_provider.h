#ifndef MORPH_AUDIO_PROVIDER_H
#define MORPH_AUDIO_PROVIDER_H

#ifdef __cplusplus
extern "C" {
#endif

struct model;
struct audio_request;
struct audio_result;

int audio_volcengine_create(struct model *model, const struct audio_request *request,
			    const char *output_dir, struct audio_result *result);

#ifdef __cplusplus
}
#endif

#endif
