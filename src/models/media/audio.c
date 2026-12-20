#include "models/audio_gen.h"

#include "models/audio_provider.h"
#include "models/media_output.h"
#include "models/model.h"
#include "models/adapters/registry.h"
#include "errors.h"
#include <nb/utf8.h>
#include <stdio.h>
#include <string.h>

void audio_gen_capabilities(const struct model *model, struct audio_capabilities *caps)
{
	const struct audio_provider_ops *ops = audio_provider_resolve(model);
	*caps = (struct audio_capabilities){0};
	if (ops)
		ops->capabilities(model, caps);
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

	model->result = (struct model_result){.failure.phase = MEDIA_PHASE_PREPARE};
	int rc = audio_gen_validate(request);
	if (rc != 0)
		return rc;

	const struct audio_provider_ops *ops = audio_provider_resolve(model);
	if (!ops) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "unsupported audio adapter for provider '%s'", model->provider);
		return NB_ERR_UNSUPPORTED;
	}

	struct model_usage usage = {0};
	rc = ops->execute(model, request, result, &usage);
	if (!rc) {
		/* The provider has completed billable work even if saving fails. */
		model_report_usage(model, &usage);
		model->result.failure = (struct tool_failure){
			.kind = TOOL_FAILURE_PENDING, .phase = MEDIA_PHASE_DOWNLOAD};
		const char *format = result->output_format;
		const char *extension = !strcmp(format, "ogg_opus") ? "ogg" : format;
		rc = media_output_download(&model->request.http, result->url, output_dir, "audio",
					    extension, result->path, sizeof(result->path));
		if (rc)
			snprintf(result->error_msg, sizeof(result->error_msg),
				 "audio_gen: audio download failed: %s",
				 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		else
			model->result.failure = (struct tool_failure){0};
	}

	if (rc != 0 && !result->error_msg[0])
		snprintf(result->error_msg, sizeof(result->error_msg), "audio_gen: %s",
			 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

	return rc;
}
