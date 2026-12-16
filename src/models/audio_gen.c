#include "audio_gen.h"

#include "audio_provider.h"
#include "models/llm.h"
#include "errors.h"
#include <nb/utf8.h>
#include <stdio.h>
#include <string.h>

int audio_gen_adapter_supported(const char *provider, const char *adapter)
{
	if (adapter && *adapter)
		return !strcmp(adapter, "volcengine-audio");

	return provider && !strcmp(provider, "volcengine");
}

const char *audio_gen_adapter_name(const struct model *model)
{
	return model && audio_gen_adapter_supported(model->provider, model->adapter)
		       ? "volcengine-audio"
		       : NULL;
}

int audio_gen_validate(const struct audio_request *request)
{
	if (!request || !request->prompt || !*request->prompt ||
	    request->reference_audio_count < 0 ||
	    request->reference_audio_count > AUDIO_GEN_MAX_REFERENCES)
		return NB_ERR_INVAL;

	size_t characters = nb_utf8_count(nb_str_from_cstr(request->prompt));
	if (characters == SIZE_MAX || characters > 10000)
		return NB_ERR_INVAL;

	for (int i = 0; i < request->reference_audio_count; i++) {
		if (!request->reference_audios[i] || !*request->reference_audios[i])
			return NB_ERR_INVAL;
	}

	if (request->reference_image &&
	    (request->reference_audio_count || request->reference_video))
		return NB_ERR_INVAL;

	if (request->reference_video && strncmp(request->reference_video, "https://", 8) &&
	    strncmp(request->reference_video, "http://", 7) &&
	    strncmp(request->reference_video, "tos://", 6))
		return NB_ERR_INVAL;

	const char *format = request->output_format;
	if (format && strcmp(format, "wav") && strcmp(format, "mp3") && strcmp(format, "pcm") &&
	    strcmp(format, "ogg_opus"))
		return NB_ERR_INVAL;

	int rate = request->sample_rate;
	if (rate && rate != 8000 && rate != 16000 && rate != 24000 && rate != 32000 &&
	    rate != 44100 && rate != 48000)
		return NB_ERR_INVAL;

	if (format && !strcmp(format, "ogg_opus") && rate && rate != 48000)
		return NB_ERR_INVAL;

	return 0;
}

int audio_gen_create(struct model *model, const struct audio_request *request,
		     const char *output_dir, struct audio_result *result)
{
	if (!result)
		return NB_ERR_INVAL;

	memset(result, 0, sizeof(*result));
	if (!model || !model->model_id[0]) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "audio_gen: [model.audio] is not configured");
		return MORPH_ERR_NOT_CONFIGURED;
	}

	model->failure = (struct tool_failure){0};
	int rc = audio_gen_validate(request);
	if (rc != 0)
		return rc;

	if (!audio_gen_adapter_name(model)) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "unsupported audio adapter for provider '%s'", model->provider);
		return NB_ERR_UNSUPPORTED;
	}

	model->last_error[0] = '\0';
	memset(&model->error_info, 0, sizeof(model->error_info));
	rc = audio_volcengine_create(model, request, output_dir, result);
	if (rc != 0 && !result->error_msg[0])
		snprintf(result->error_msg, sizeof(result->error_msg), "audio_gen: %s",
			 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

	return rc;
}
