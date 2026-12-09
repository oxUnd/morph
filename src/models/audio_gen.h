#ifndef MORPH_AUDIO_GEN_H
#define MORPH_AUDIO_GEN_H

#include <limits.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct model;

#define AUDIO_GEN_MAX_REFERENCES 6

struct audio_request {
	const char *prompt;
	const char *reference_audios[AUDIO_GEN_MAX_REFERENCES];
	int reference_audio_count;
	const char *reference_image;
	/* Ark accepts HTTP(S) URLs or authorized tos:// URIs, not local videos. */
	const char *reference_video;
	/* NULL / zero leave the provider or extra_body_json default in effect. */
	const char *output_format;
	int sample_rate;
};

struct audio_result {
	char path[PATH_MAX];
	char url[PATH_MAX];
	char output_format[16];
	char error_msg[1024];
	int64_t duration_ms;
};

int audio_gen_adapter_supported(const char *provider, const char *adapter);
const char *audio_gen_adapter_name(const struct model *model);
/* Performs validation without reading files or contacting the service. */
int audio_gen_validate(const struct audio_request *request);
int audio_gen_create(struct model *model, const struct audio_request *request,
		     const char *output_dir, struct audio_result *result);

#ifdef __cplusplus
}
#endif

#endif
