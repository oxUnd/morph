#include "models/audio_provider.h"

#include "models/audio_gen.h"
#include "models/model.h"
#include "models/adapters/volcengine/adapter_volcengine_failure.h"
#include "models/llm/options.h"
#include "media/image.h"
#include "errors.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/file.h>
#include <nb/str.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* Seed Audio 1.5 synchronous Content Generation API:
 * https://docs.volcengine.com/docs/ark/generate-audio-api?lang=zh
 */
#define AUDIO_REFERENCE_MAX_BYTES (15U * 1024U * 1024U)
#define AUDIO_IMAGE_MAX_BYTES (10U * 1024U * 1024U)
#define AUDIO_REQUEST_MAX_BYTES (128U * 1024U * 1024U)

static int audio_remote_reference(const char *path)
{
	return !strncmp(path, "https://", 8) || !strncmp(path, "http://", 7);
}

static const char *audio_reference_mime(const char *path, int image)
{
	const char *extension = strrchr(path, '.');
	if (!extension)
		return NULL;

	if (!image)
		return !strcasecmp(extension, ".wav")	? "audio/wav"
		       : !strcasecmp(extension, ".mp3") ? "audio/mp3"
							: NULL;

	static const struct {
		const char *extension;
		const char *mime;
	} formats[] = {
		{".jpg", "image/jpeg"},	 {".jpeg", "image/jpeg"}, {".png", "image/png"},
		{".webp", "image/webp"}, {".bmp", "image/bmp"},	  {".tiff", "image/tiff"},
		{".tif", "image/tiff"},	 {".gif", "image/gif"},	  {".heic", "image/heic"},
		{".heif", "image/heif"},
	};
	for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
		if (!strcasecmp(extension, formats[i].extension))
			return formats[i].mime;
	}

	return NULL;
}

static int audio_reference_uri(const char *path, int image, char **out)
{
	if (audio_remote_reference(path) ||
	    (!image && ((!strncmp(path, "speaker://", 10) && path[10]) ||
			(!strncmp(path, "file://file-v-", 14) && path[14])))) {
		*out = strdup(path);
		return *out ? 0 : NB_ERR_NOMEM;
	}

	/* Reject other URI schemes rather than treating them as local paths. */
	if (strstr(path, "://") || !strncmp(path, "data:", 5))
		return NB_ERR_INVAL;

	const char *mime = audio_reference_mime(path, image);
	if (!mime)
		return NB_ERR_FORMAT;

	nb_buf prefix NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&prefix, "data:%s;base64,", mime))
		return NB_ERR_NOMEM;

	return image_file_payload_copy(path, nb_buf_cstr(&prefix),
				       image ? AUDIO_IMAGE_MAX_BYTES : AUDIO_REFERENCE_MAX_BYTES,
				       out);
}

static int audio_add_reference(cJSON *content, const char *type, const char *role, const char *uri)
{
	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *address = item ? cJSON_AddObjectToObject(item, type) : NULL;
	if (!address || !cJSON_AddStringToObject(address, "url", uri) ||
	    !cJSON_AddStringToObject(item, "type", type) ||
	    !cJSON_AddStringToObject(item, "role", role) || !cJSON_AddItemToArray(content, item))
		return NB_ERR_NOMEM;

	item = NULL;
	return 0;
}

static int audio_build_body(struct model *model, const struct audio_request *request,
			    char *format_out, size_t format_capacity, char **out)
{
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) =
		model->extra_body_json[0] ? cJSON_ParseWithOpts(model->extra_body_json, NULL, 1)
					  : cJSON_CreateObject();
	if (!cJSON_IsObject(body))
		return MORPH_ERR_CONFIG;

	const cJSON *field;
	cJSON_ArrayForEach (field, body) {
		if (!field->string || llm_option_key_is_reserved(field->string) ||
		    !strcmp(field->string, "content") || !strcmp(field->string, "include") ||
		    !strcmp(field->string, "dubbing_config"))
			return MORPH_ERR_CONFIG;
	}

	if (!cJSON_AddStringToObject(body, "model", model->model_id))
		return NB_ERR_NOMEM;

	cJSON *content = cJSON_AddArrayToObject(body, "content");
	cJSON *text NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!content || !text || !cJSON_AddStringToObject(text, "type", "text") ||
	    !cJSON_AddStringToObject(text, "text", request->prompt) ||
	    !cJSON_AddItemToArray(content, text))
		return NB_ERR_NOMEM;

	text = NULL;
	for (int i = 0; i < request->reference_audio_count; i++) {
		char *uri NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = audio_reference_uri(request->reference_audios[i], 0, &uri);
		if (rc == 0)
			rc = audio_add_reference(content, "audio_url", "reference_audio", uri);

		if (rc != 0)
			return rc;
	}

	if (request->reference_image) {
		char *uri NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = audio_reference_uri(request->reference_image, 1, &uri);
		if (rc == 0)
			rc = audio_add_reference(content, "image_url", "reference_image", uri);

		if (rc != 0)
			return rc;
	}

	if (request->reference_video) {
		int rc = audio_add_reference(content, "video_url", "reference_video",
					     request->reference_video);
		if (rc != 0)
			return rc;
	}

	if (request->output_format) {
		cJSON_DeleteItemFromObjectCaseSensitive(body, "output_format");
		if (!cJSON_AddStringToObject(body, "output_format", request->output_format))
			return NB_ERR_NOMEM;
	}

	if (request->sample_rate) {
		cJSON *audio = cJSON_GetObjectItemCaseSensitive(body, "audio_config");
		if (!audio)
			audio = cJSON_AddObjectToObject(body, "audio_config");

		if (!cJSON_IsObject(audio))
			return MORPH_ERR_CONFIG;

		cJSON_DeleteItemFromObjectCaseSensitive(audio, "sample_rate");
		if (!cJSON_AddNumberToObject(audio, "sample_rate", request->sample_rate))
			return NB_ERR_NOMEM;
	}

	/* Validate the effective options after configuration and call overrides merge. */
	const cJSON *format = cJSON_GetObjectItemCaseSensitive(body, "output_format");
	const cJSON *audio = cJSON_GetObjectItemCaseSensitive(body, "audio_config");
	const cJSON *rate = cJSON_GetObjectItemCaseSensitive(audio, "sample_rate");
	if ((format && !cJSON_IsString(format)) || (audio && !cJSON_IsObject(audio)) ||
	    (rate && (!cJSON_IsNumber(rate) || rate->valuedouble < 8000 ||
		      rate->valuedouble > 48000 || (double)rate->valueint != rate->valuedouble)))
		return MORPH_ERR_CONFIG;

	struct audio_request effective = {
		.prompt = request->prompt,
		.output_format = cJSON_GetStringValue(format),
		.sample_rate = rate ? rate->valueint : 0,
	};
	if (audio_gen_validate(&effective) != 0)
		return MORPH_ERR_CONFIG;

	int rc = nb_str_copy_to(
		nb_str_from_cstr(effective.output_format ? effective.output_format : "wav"),
		format_out, format_capacity);
	if (rc != 0)
		return rc;

	*out = cJSON_PrintUnformatted(body);
	if (!*out)
		return NB_ERR_NOMEM;

	return strlen(*out) <= AUDIO_REQUEST_MAX_BYTES ? 0 : NB_ERR_TOO_BIG;
}

static int audio_post(struct model *model, const char *body, nb_buf *response, int *status)
{
	nb_buf url NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf authorization NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_vec headers NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_http_client *client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *call NB_CLEANUP(http_call_cleanup) = NULL;
	size_t length = strlen(model->api_base);
	if (!nb_buf_printf(
		    &url, "%.*s/contents/generations",
		    (int)(length && model->api_base[length - 1] == '/' ? length - 1 : length),
		    model->api_base))
		return NB_ERR_NOMEM;

	int rc = model_authorization_header_create(model, &authorization);
	const char *lines[] = {nb_buf_cstr(&authorization), "Content-Type: application/json"};
	nb_vec_init(&headers, sizeof(nb_http_header));
	if (rc == 0)
		rc = http_headers_parse(&headers, lines, 2);

	nb_http_request request;
	http_request_init(&request, "POST", nb_buf_cstr(&url));
	request.body = nb_str_from_cstr(body);
	request.headers = (nb_http_headers){(const nb_http_header *)headers.data, headers.len};
	request.timeouts.total_ms =
		http_timeout_ms(model->timeout_seconds > 0 ? model->timeout_seconds : 600);
	request.max_body_bytes = 1024U * 1024U;
	if (rc == 0)
		rc = http_client_open(&model->request.http, &client);

	if (rc == 0) {
		model->result.failure = (struct tool_failure){
			.kind = TOOL_FAILURE_PENDING, .phase = MEDIA_PHASE_SUBMIT};
		rc = http_request_run(&model->request.http, client, &request, NULL, &call);
	}

	if (rc != 0)
		return rc;

	const nb_http_result *result = nb_http_call_result(call);
	if (!result || !result->response)
		return NB_ERR_PROTOCOL;

	*status = result->response->status_code;
	return nb_http_call_take_body(call, response, NULL);
}

static void audio_parse_usage(struct model *model, const cJSON *response,
			       struct audio_result *result, struct model_usage *usage)
{
	const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "id"));
	const char *actual =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(response, "model"));
	const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(response, "usage");
	const cJSON *duration = cJSON_GetObjectItemCaseSensitive(metrics, "duration_ms");
	const cJSON *final_duration =
		cJSON_GetObjectItemCaseSensitive(metrics, "final_duration_ms");
	if (cJSON_IsNumber(final_duration) && final_duration->valuedouble > 0 &&
	    final_duration->valuedouble < (double)INT64_MAX)
		result->duration_ms = (int64_t)final_duration->valuedouble;

	if (cJSON_IsNumber(duration) && duration->valuedouble > 0 &&
	    duration->valuedouble < (double)INT64_MAX)
		usage->audio_duration_ms = (int64_t)duration->valuedouble;

	if (!result->duration_ms)
		result->duration_ms = usage->audio_duration_ms;

	snprintf(usage->provider, sizeof(usage->provider), "%s", model->provider);
	snprintf(usage->model, sizeof(usage->model), "%s", actual ? actual : model->model_id);
	snprintf(usage->kind, sizeof(usage->kind), "model_audio");
	snprintf(usage->usage_source, sizeof(usage->usage_source), "provider");
	if (id)
		snprintf(usage->response_id, sizeof(usage->response_id), "%s", id);

}

static int audio_protocol_error(struct audio_result *result, const char *message)
{
	snprintf(result->error_msg, sizeof(result->error_msg), "audio_gen: %s", message);
	return NB_ERR_PROTOCOL;
}

static int audio_execute(struct model *model, const struct audio_request *request,
			    struct audio_result *result, struct model_usage *usage)
{
	if (!*model_api_key_borrow(model) || !model->api_base[0]) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "audio_gen: configure [model.audio].api_base and its API key");
		return MORPH_ERR_NOT_CONFIGURED;
	}

	char *body NB_CLEANUP(cJSON_FreeTextOwner) = NULL;
	char requested_format[sizeof(result->output_format)] = {0};
	int rc =
		audio_build_body(model, request, requested_format, sizeof(requested_format), &body);
	if (rc != 0)
		return rc;

	nb_buf response NB_CLEANUP(nb_buf_cleanup) = {0};
	int status = 0;
	rc = audio_post(model, body, &response, &status);
	if (rc != 0) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "audio_gen: generation request failed: %s",
			 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		return rc;
	}

	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_ParseWithOpts(nb_buf_cstr(&response), NULL, 1);
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
	if (status != 200 || (error && !cJSON_IsNull(error))) {
		volcengine_failure(model, status, error ? error : root);
		snprintf(result->error_msg, sizeof(result->error_msg), "audio_gen: HTTP %d (%s)",
			 status, model->result.failure.provider_code[0] ?
			 model->result.failure.provider_code : "audio generation failed");
		return MORPH_ERR_API;
	}

	/* A malformed success can still correspond to a billable generation. */
	model->result.failure.kind = TOOL_FAILURE_PENDING;
	if (!cJSON_IsObject(root))
		return audio_protocol_error(result, "generation response is not a JSON object");

	const cJSON *content = cJSON_GetObjectItemCaseSensitive(root, "content");
	const cJSON *audios = cJSON_GetObjectItemCaseSensitive(content, "audios");
	if (!cJSON_IsArray(audios) || cJSON_GetArraySize(audios) != 1)
		return audio_protocol_error(
			result, "generation response must contain one audio in content.audios");

	const char *url = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(audios, 0), "url"));
	if (!url || !audio_remote_reference(url))
		return audio_protocol_error(result,
					    "generation response is missing an HTTP(S) audio URL");

	/* Ark omits output_format when it was not explicitly supplied. Its absence
	 * retains the effective request format, including the WAV provider default. */
	const cJSON *format_item = cJSON_GetObjectItemCaseSensitive(root, "output_format");
	const char *format = format_item ? cJSON_GetStringValue(format_item) : requested_format;
	struct audio_request format_check = {.prompt = "format", .output_format = format};
	if (!format || audio_gen_validate(&format_check) != 0)
		return audio_protocol_error(
			result, "generation response contains an unsupported output_format");

	rc = nb_str_copy_to(nb_str_from_cstr(url), result->url, sizeof(result->url));
	if (rc == 0)
		rc = nb_str_copy_to(nb_str_from_cstr(format), result->output_format,
				    sizeof(result->output_format));

	if (rc != 0)
		return rc;

	audio_parse_usage(model, root, result, usage);
	return NB_OK;
}

static void audio_capabilities(const struct model *model, struct audio_capabilities *caps)
{
	static const int seconds[] = {10, 30, 60, 120, 180, 360};
	if (model_family_matches(model->model_id, "doubao-seed-audio-1-5"))
		*caps = (struct audio_capabilities){
			.durations = seconds, .count = sizeof(seconds) / sizeof(seconds[0]),
			.minimum = 1, .maximum = 360};
}

const struct audio_provider_ops *audio_volcengine_provider_borrow(void)
{
	static const struct audio_provider_ops ops = {
		.name = "volcengine-audio",
		.capabilities = audio_capabilities,
		.execute = audio_execute,
	};
	return &ops;
}
