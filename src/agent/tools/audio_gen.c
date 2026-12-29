#include "audio_gen.h"

#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_model.h"
#include "models/audio_gen.h"
#include "models/llm.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>

struct audio_gen_context {
	struct model *model;
	struct tool_context *permissions;
};

static void audio_gen_context_destroy(void *context)
{
	free(context);
}

static int audio_gen_error(struct tool_result *result, int status, const char *message)
{
	int rc = tool_result_error_copy(result, "audio_generation_failed", message);
	return rc != 0 ? rc : status;
}

static int audio_gen_optional_string(const cJSON *root, const char *name, const char **out)
{
	const cJSON *field = cJSON_GetObjectItemCaseSensitive(root, name);
	if (!field)
		return 0;

	if (!cJSON_IsString(field) || !field->valuestring[0])
		return NB_ERR_INVAL;

	*out = field->valuestring;
	return 0;
}

static int audio_gen_parse(const cJSON *root, struct audio_request *request)
{
	if (!cJSON_IsObject(root))
		return NB_ERR_INVAL;

	int rc = audio_gen_optional_string(root, "prompt", &request->prompt);
	if (rc == 0)
		rc = audio_gen_optional_string(root, "reference_image", &request->reference_image);

	if (rc == 0)
		rc = audio_gen_optional_string(root, "reference_video", &request->reference_video);

	if (rc == 0)
		rc = audio_gen_optional_string(root, "output_format", &request->output_format);

	if (rc != 0)
		return rc;

	const cJSON *rate = cJSON_GetObjectItemCaseSensitive(root, "sample_rate");
	if (rate) {
		if (!cJSON_IsNumber(rate) || rate->valuedouble < 8000 ||
		    rate->valuedouble > 48000 || (double)rate->valueint != rate->valuedouble)
			return NB_ERR_INVAL;

		request->sample_rate = rate->valueint;
	}

	const cJSON *audios = cJSON_GetObjectItemCaseSensitive(root, "reference_audios");
	if (audios) {
		if (!cJSON_IsArray(audios) || cJSON_GetArraySize(audios) > AUDIO_GEN_MAX_REFERENCES)
			return NB_ERR_INVAL;

		const cJSON *audio;
		cJSON_ArrayForEach (audio, audios) {
			if (!cJSON_IsString(audio) || !audio->valuestring[0])
				return NB_ERR_INVAL;

			request->reference_audios[request->reference_audio_count++] =
				audio->valuestring;
		}
	}

	return audio_gen_validate(request);
}

static int audio_gen_resolve(struct tool_context *context, const char *path, int audio,
			     char *resolved, size_t capacity, const char **out)
{
	*out = path;
	if (!path || !context || !strncmp(path, "https://", 8) || !strncmp(path, "http://", 7) ||
	    (audio && (!strncmp(path, "speaker://", 10) || !strncmp(path, "file://file-v-", 14))))
		return 0;

	int rc = tool_context_authorize_path(context, TOOL_PATH_READ, path, resolved, capacity);
	if (rc == 0)
		*out = resolved;

	return rc;
}

static int audio_gen_exec(const char *arguments, struct tool_result *result, void *opaque)
{
	if (!result || !opaque)
		return NB_ERR_INVAL;

	result->failure.phase = MEDIA_PHASE_PREPARE;
	struct audio_gen_context *context = opaque;
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_ParseWithOpts(arguments, NULL, 1);
	struct audio_request request = {0};
	int rc = audio_gen_parse(root, &request);
	if (rc != 0)
		return audio_gen_error(
			result, rc,
			"Invalid audio request: prompt is required (up to 10000 characters); use "
			"up to six reference audios or one reference image. A reference video "
			"must be an HTTP(S) URL or tos:// URI. Images cannot be combined with "
			"audio/video references. Check output_format and sample_rate.");

	char audio_paths[AUDIO_GEN_MAX_REFERENCES][PATH_MAX];
	char image_path[PATH_MAX];
	for (int i = 0; i < request.reference_audio_count; i++) {
		rc = audio_gen_resolve(context->permissions, request.reference_audios[i], 1,
				       audio_paths[i], sizeof(audio_paths[i]),
				       &request.reference_audios[i]);
		if (rc != 0)
			return audio_gen_error(result, rc,
					       "Cannot read reference audio: access denied "
					       "or file unavailable");

		rc = guardrail_check_reference(result, request.reference_audios[i]);
		if (rc)
			return rc;
	}

	rc = audio_gen_resolve(context->permissions, request.reference_image, 0, image_path,
			       sizeof(image_path), &request.reference_image);
	if (rc != 0)
		return audio_gen_error(result, rc,
				       "Cannot read reference image: access denied "
				       "or file unavailable");

	if (request.reference_image) {
		rc = guardrail_check_reference(result, request.reference_image);
		if (rc)
			return rc;
	}

	if (request.reference_video) {
		rc = guardrail_check_reference(result, request.reference_video);
		if (rc)
			return rc;
	}

	struct tool_model_request selected NB_CLEANUP(tool_model_request_cleanup) = {0};
	rc = tool_model_request_init(&selected, "audio", root, result->runtime, context->model);
	if (rc != NB_OK)
		return audio_gen_error(result, rc, "Unknown or invalid audio model key");

	struct model *model = selected.model;
	struct audio_result generated = {0};
	rc = model_media_options_apply(model, root);
	if (rc)
		return audio_gen_error(result, rc, "Invalid media model selection");

	result->failure.phase = MEDIA_PHASE_NONE;
	rc = audio_gen_create(model, &request, tool_context_output_dir_borrow(context->permissions),
			      &generated);
	if (rc != 0 && model)
		result->failure = model->result.failure;

	if (rc != 0)
		return audio_gen_error(
			result, rc,
			generated.error_msg[0]
				? generated.error_msg
				: nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!data || !cJSON_AddStringToObject(data, "path", generated.path) ||
	    !cJSON_AddStringToObject(data, "output_format", generated.output_format) ||
	    !cJSON_AddNumberToObject(data, "duration_ms", (double)generated.duration_ms))
		return NB_ERR_NOMEM;

	rc = tool_result_success_take(result, &data);
	if (rc == 0)
		rc = tool_result_add_artifact_copy(result, TOOL_ARTIFACT_AUDIO, generated.path);

	if (rc == 0) {
		struct tool_artifact *artifact =
			&result->artifacts.items[result->artifacts.count - 1];
		artifact->duration_seconds = generated.duration_ms > (int64_t)INT_MAX * 1000
						     ? INT_MAX
						     : (int)((generated.duration_ms + 999) / 1000);
		const char *format = generated.output_format;
		const char *mime = !strcmp(format, "mp3")	 ? "audio/mpeg"
				   : !strcmp(format, "ogg_opus") ? "audio/ogg"
				   : !strcmp(format, "pcm")	 ? "audio/pcm"
								 : "audio/wav";
		rc = nb_str_copy_to(nb_str_from_cstr(mime), artifact->mime, sizeof(artifact->mime));
	}

	return rc;
}

int audio_gen_init(struct tool_registry *registry, struct model *model,
		   struct tool_context *permissions)
{
	if (!registry)
		return NB_ERR_INVAL;

	struct audio_gen_context *context = calloc(1, sizeof(*context));
	if (!context)
		return NB_ERR_NOMEM;

	context->model = model;
	context->permissions = permissions;
	struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {
		.origin = TOOL_ORIGIN_BUILTIN,
		.flags = TOOL_FLAG_MEDIA | TOOL_FLAG_MANAGED_STATE,
		.name = "audio_gen",
		.description =
			"Generate instrumental music, songs, voiceovers, dialogue, sound effects "
			"or ambience. A prompt alone uses the configured audio model. Omit model "
			"and model_key unless explicitly specified. Describe style and timing. "
			"Music and effects need no dialogue. For speech, specify voices "
			"and exact lines. "
			"Pass all references in one call, in prompt order. "
			"Images cannot accompany audio/video references. "
			"Returns a saved local audio file. This tool does not transcribe audio.",
		.input_schema =
			"{\"type\":\"object\",\"properties\":{" MODEL_MEDIA_OPTIONS_SCHEMA
			"\"prompt\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":10000},"
			"\"reference_audios\":{\"type\":\"array\",\"maxItems\":6,\"items\":{"
			"\"type\":\"string\"},\"description\":\"Ordered MP3/WAV paths or HTTP(S) "
			"URLs; also speaker:// IDs or file://file-v- IDs. Each audio 2-30s, "
			"up to 15 MiB; total at most 180s\"},"
			"\"reference_image\":{\"type\":\"string\",\"description\":\"One local "
			"image or HTTP(S) URL (up to 10 MiB), without audio/video references\"},"
			"\"reference_video\":{\"type\":\"string\",\"description\":\"HTTP(S) "
			"URL or authorized tos:// URI for an MP4/MOV video (4-360s)\"},"
			"\"output_format\":{\"type\":\"string\",\"enum\":[\"wav\",\"mp3\","
			"\"pcm\",\"ogg_opus\"]},\"sample_rate\":{\"type\":\"integer\",\"enum\":"
			"[8000,16000,24000,32000,44100,48000]}},\"required\":[\"prompt\"],"
			"\"additionalProperties\":false}",
		.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
		.exec = audio_gen_exec,
		.user_data = context,
		.user_data_destroy = audio_gen_context_destroy,
		.timeout_seconds = model && model->timeout_seconds > 0
					   ? (model->timeout_seconds > INT_MAX - 60
						      ? INT_MAX
						      : (int)model->timeout_seconds + 60)
					   : 660,
	};
	return tool_register_take(registry, &spec);
}
