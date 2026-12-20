#include "models/video_provider.h"
#include <nb/str.h>
#include <nb/utf8.h>
#include "models/video_gen.h"
#include "models/adapters/volcengine/adapter_volcengine_files.h"
#include "models/model.h"
#include "models/adapters/volcengine/adapter_volcengine_failure.h"
#include <nb/log.h>
#include <nb/time.h>
#include <nb/file.h>
#include <nb/encoding.h>
#include "media/image.h"
#include <nb/cleanup.h>
#include "cJSON.h"
#include <nb/buf.h>
#include "errors.h"
#include "http/request.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#define VIDEO_VOLCENGINE_ADAPTER "volcengine-videos"

#define VIDEO_REFERENCE_MAX_ENCODED_BYTES (128U * 1024U * 1024U)

static const char *video_reference_audio_mime(const char *path)
{
	const char *ext = strrchr(path, '.');

	return ext && !strcasecmp(ext, ".wav") ? "audio/wav" : "audio/mpeg";
}

/* Success transfers uri into content; failure leaves the source unchanged. */
static int video_add_reference_take(cJSON *content, const char *type, const char *role, char **uri,
				    size_t *budget)
{
	if (!content || !uri || !*uri || !budget)
		return NB_ERR_INVAL;
	size_t len = strlen(*uri);
	if (len > *budget)
		return NB_ERR_TOO_BIG;
	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *url = item ? cJSON_AddObjectToObject(item, type) : NULL;
	if (!url)
		return NB_ERR_NOMEM;
	cJSON *value = cJSON_CreateStringReference(*uri);
	if (!value)
		return NB_ERR_NOMEM;
	if (!cJSON_AddItemToObject(url, "url", value)) {
		cJSON_Delete(value);
		return NB_ERR_NOMEM;
	}
	if (!cJSON_AddStringToObject(item, "type", type) ||
	    !cJSON_AddStringToObject(item, "role", role) || !cJSON_AddItemToArray(content, item))
		return NB_ERR_NOMEM;
	value->type &= ~cJSON_IsReference;
	*uri = NULL;
	item = NULL;
	*budget -= len;
	return 0;
}

static int video_reference_uri(struct ark_file_uploads *uploads, const char *path,
	int audio, size_t budget, char **uri)
{
	nb_buf prefix NB_CLEANUP(nb_buf_cleanup) = {0};
	size_t max_bytes = budget / 4 * 3;
	int rc;

	if (strncmp(path, "http://", 7) == 0 || strncmp(path, "https://", 8) == 0) {
		*uri = strdup(path);
		if (!*uri)
			return NB_ERR_NOMEM;
		return 0;
	}
	if (!audio)
		return ark_file_video_url_copy(uploads, path, uri);

	if (max_bytes > MORPH_MEDIA_MAX_FILE_BYTES)
		max_bytes = MORPH_MEDIA_MAX_FILE_BYTES;
	rc = (nb_buf_init(&prefix), nb_buf_reserve(&prefix, 64) ? 0 : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;
	rc = (nb_buf_printf(&prefix, "data:%s;base64,", video_reference_audio_mime(path))
		      ? 0
		      : NB_ERR_NOMEM);
	if (rc == 0)
		rc = image_file_payload_copy(path, nb_buf_cstr(&prefix), max_bytes, uri);
	nb_buf_cleanup(&prefix);
	return rc;
}

/* The same profile supplies both the reference limits and output options.
 * Counts are followed by per-video and per-audio duration bounds. */
static int volcengine_video_capabilities(const struct model *model, struct video_capabilities *caps)
{
	if (!model || !caps)
		return NB_ERR_INVAL;

	const char *id = model->model_id;
	if (!*id)
		return MORPH_ERR_NOT_CONFIGURED;

	*caps = (struct video_capabilities){.supports_generate = 1, .references.images = 1};
	bool v25 = model_family_matches(id, "doubao-seedance-2-5");
	bool v20 = model_family_matches(id, "doubao-seedance-2-0");
	if (model_family_matches(id, "doubao-seedance-2")) {
		caps->supports_generate_audio = 1;
		caps->references = (struct reference_limits){.images = 9, .videos = 3, .audios = 3};
	} else if (model_family_matches(id, "doubao-seedance-1-5")) {
		caps->supports_generate_audio = 1;
	}

	if (!v25 && !v20)
		return NB_OK;

	const char *variant = id + strlen("doubao-seedance-2-5");
	bool flash = model_family_matches(variant, "-flash");
	if (v20)
		caps->references = (struct reference_limits){9, 3, 3, 15, 2, 15, 15, 2, 15, 15, 0};
	else if (flash)
		caps->references = (struct reference_limits){10, 5, 5, 20, 2, 30, 30, 2, 30, 30, 4};
	else
		caps->references = (struct reference_limits){30, 10, 10, 50, 2, 30, 30, 2, 30, 30, 4};

	caps->min_duration = 4;
	caps->max_duration = v20 ? 15 : 30;
	caps->resolutions = VIDEO_RESOLUTION_480P | VIDEO_RESOLUTION_720P;
	if (!flash && !model_family_matches(variant, "-fast") &&
	    !model_family_matches(variant, "-mini"))
		caps->resolutions |= VIDEO_RESOLUTION_1080P | VIDEO_RESOLUTION_4K;

	return NB_OK;
}

static int video_task_valid(const char *id)
{
	const char *valid = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
	return id && *id && id[strspn(id, valid)] == 0;
}

static int video_terminal_failure(const char *status)
{
	return !strcmp(status, "failed") || !strcmp(status, "expired") ||
		!strcmp(status, "cancelled") || !strcmp(status, "canceled");
}

static int volcengine_video_query(struct model *self, struct video_result *result,
				  int64_t remaining)
{
	const char *task_id = result->task_id;
	char url[sizeof(self->api_base) + sizeof(result->task_id) + 64];
	snprintf(url, sizeof(url), "%s/contents/generations/tasks/%s", self->api_base, task_id);
	nb_buf auth NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = model_authorization_header_create(self, &auth);
	if (rc)
		return rc;

	const char *lines[] = {nb_buf_cstr(&auth)};
	nb_vec headers NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_vec_init(&headers, sizeof(nb_http_header));
	rc = http_headers_parse(&headers, lines, 1);
	if (rc)
		return rc;

	nb_http_request request;
	http_request_init(&request, "GET", url);
	request.headers = (nb_http_headers){(const nb_http_header *)headers.data, headers.len};
	request.max_body_bytes = 1024U * 1024U;
	if (remaining < request.timeouts.total_ms)
		request.timeouts.total_ms = (int)remaining;

	nb_http_client *client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *call NB_CLEANUP(http_call_cleanup) = NULL;
	nb_buf body NB_CLEANUP(nb_buf_cleanup) = {0};
	rc = http_client_open(&self->request.http, &client);
	if (!rc)
		rc = http_request_run(&self->request.http, client, &request, NULL, &call);

	if (!rc)
		rc = nb_http_call_take_body(call, &body, NULL);

	if (rc)
		return rc == NB_ERR_CANCELLED || rc == NB_ERR_NOMEM ? rc : NB_ERR_AGAIN;

	const nb_http_result *response = nb_http_call_result(call);
	if (!response || !response->response)
		return NB_ERR_AGAIN;

	int http_status = response->response->status_code;
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_ParseWithOpts(nb_buf_cstr(&body), NULL, true);
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
	const char *status = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "status"));
	const cJSON *id = cJSON_GetObjectItemCaseSensitive(root, "id");
	if (id && (!cJSON_IsString(id) || strcmp(id->valuestring, task_id)))
		return NB_ERR_AGAIN;

	if (http_status != 200 || !status) {
		volcengine_failure(self, http_status, error ? error : root);
		if (tool_failure_is_review(self->result.failure.kind)) {
			result->terminal_failure = 1;
			return MORPH_ERR_API;
		}

		if (self->result.failure.kind == TOOL_FAILURE_NEEDS_USER) {
			snprintf(result->error_msg, sizeof(result->error_msg),
				 "Video query denied (HTTP %d). Check credentials and quota",
				 http_status);
			return MORPH_ERR_API;
		}

		/* A query rejection says nothing about the already accepted POST. */
		self->result.failure = (struct tool_failure){0};
		return NB_ERR_AGAIN;
	}

	if (!strcmp(status, "running") || !strcmp(status, "queued"))
		return NB_OK;

	if (!strcmp(status, "succeeded") || !strcmp(status, "completed")) {
		const cJSON *content = cJSON_GetObjectItemCaseSensitive(root, "content");
		const char *output = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(content, "video_url"));
		if (output && *output &&
		    !nb_str_copy_to(nb_str_from_cstr(output), result->url, sizeof(result->url)))
			return NB_OK;

		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: invalid result URL for task %s", task_id);
		return NB_ERR_PROTOCOL;
	}

	if (!video_terminal_failure(status))
		return NB_ERR_AGAIN;

	result->terminal_failure = 1;
	volcengine_failure(self, 200, error);
	snprintf(result->error_msg, sizeof(result->error_msg),
		 "video_gen: task %s %s (%s)", task_id, status,
		 self->result.failure.provider_code);
	return MORPH_ERR_API;
}

static void video_uploads_release(void *context, bool remote_in_use)
{
	struct ark_file_uploads *uploads = context;
	uploads->remote_in_use = remote_in_use;
	ark_file_uploads_cleanup(uploads);
	free(uploads);
}

static int volcengine_video_submit(struct model *self, const struct video_request *request,
				   const struct video_options *options,
				   struct video_submission *submission, struct video_result *result)
{
	const char *prompt = request->prompt;
	const char **image_paths = request->image_paths;
	const char **video_paths = request->video_paths;
	const char **audio_paths = request->audio_paths;
	int num_images = request->num_images, num_videos = request->num_videos;
	int num_audios = request->num_audios, generate_audio = request->generate_audio;
	int duration = request->duration;
	struct ark_file_uploads *uploads = NULL;
	if (num_videos) {
		uploads = calloc(1, sizeof(*uploads));
		if (!uploads)
			return NB_ERR_NOMEM;

		uploads->model = self;
		submission->resources = uploads;
		submission->release = video_uploads_release;
	}

	const char *api_base = self ? self->api_base : "";
	const char *api_key = model_api_key_borrow(self);
	const char *model_id = self ? self->model_id : "";
	if (!api_key[0]) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: no api_key configured");
		nb_log_write(self ? self->request.http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);

		return MORPH_ERR_NOT_CONFIGURED;
	}

	if (!api_base[0]) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: no api_base configured");
		nb_log_write(self ? self->request.http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);

		return MORPH_ERR_NOT_CONFIGURED;
	}

	char submit_url[512];
	snprintf(submit_url, sizeof(submit_url), "%s/contents/generations/tasks", api_base);

	cJSON *body_json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!body_json || !cJSON_AddStringToObject(body_json, "model", model_id))
		return NB_ERR_NOMEM;

	cJSON *content_arr = cJSON_AddArrayToObject(body_json, "content");

	nb_buf prompt_buf NB_CLEANUP(nb_buf_cleanup) = {0};
	int prompt_rc =
		(nb_buf_init(&prompt_buf), nb_buf_reserve(&prompt_buf, 256) ? 0 : NB_ERR_NOMEM);
	const int counts[] = {num_images > 1 ? num_images : 0, num_videos, num_audios};
	const char *labels[] = {"image", "video", "audio"};
	if (prompt_rc == 0)
		prompt_rc = (nb_buf_append_cstr(&prompt_buf, prompt) ? 0 : NB_ERR_NOMEM);
	for (size_t kind = 0; prompt_rc == 0 && kind < 3; kind++) {
		if (counts[kind] <= 0)
			continue;
		prompt_rc =
			(nb_buf_printf(&prompt_buf, "\n[Ref %ss: ", labels[kind]) ? 0
										  : NB_ERR_NOMEM);
		for (int i = 0; prompt_rc == 0 && i < counts[kind]; i++)
			prompt_rc = (nb_buf_printf(&prompt_buf, "%s%s#%d", i ? ", " : "",
						   labels[kind], i + 1)
					     ? 0
					     : NB_ERR_NOMEM);
		if (prompt_rc == 0)
			prompt_rc = (nb_buf_append_char(&prompt_buf, ']') ? 0 : NB_ERR_NOMEM);
	}
	cJSON *item = cJSON_CreateObject();
	if (prompt_rc != 0 || !content_arr || !item ||
	    !cJSON_AddStringToObject(item, "type", "text") ||
	    !cJSON_AddStringToObject(item, "text", nb_buf_cstr(&prompt_buf)) ||
	    !cJSON_AddItemToArray(content_arr, item)) {
		cJSON_Delete(item);

		return prompt_rc != 0 ? prompt_rc : NB_ERR_NOMEM;
	}

	size_t reference_budget = VIDEO_REFERENCE_MAX_ENCODED_BYTES;
	for (int i = 0; i < num_images; i++) {
		char *uri NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc;

		if (!image_paths || !image_paths[i] || !image_paths[i][0])
			continue;

		/* Keep Seedream PNG/JPEG originals and their trusted-origin metadata.
		 * Resizing or recompression can invalidate Ark's model-output trust. */
		rc = image_encode_data_uri_copy(image_paths[i], MORPH_IMAGE_MAX_DIMENSION, &uri);
		if (rc == 0)
			rc = video_add_reference_take(content_arr, "image_url",
						      options->multi_reference
							      ? "reference_image"
							      : "first_frame",
						      &uri, &reference_budget);
		if (rc != 0) {

			snprintf(result->error_msg, sizeof(result->error_msg),
				 "video_gen: image reference: %s",
				 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
			return rc;
		}
	}

	for (int audio = 0; audio <= 1; audio++) {
		const char **paths = audio ? audio_paths : video_paths;
		int count = audio ? num_audios : num_videos;

		for (int i = 0; i < count; i++) {
			char *uri NB_CLEANUP(nb_charp_cleanup) = NULL;
			int rc;

			if (!paths || !paths[i] || !paths[i][0])
				continue;
			rc = video_reference_uri(uploads, paths[i], audio, reference_budget, &uri);
			if (rc == 0)
				rc = video_add_reference_take(
					content_arr, audio ? "audio_url" : "video_url",
					audio ? "reference_audio" : "reference_video", &uri,
					&reference_budget);
			if (rc != 0) {

				snprintf(result->error_msg, sizeof(result->error_msg),
					 "video_gen: media reference: %s",
					 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT,
						    rc));
				return rc;
			}
		}
	}

	if ((duration > 0 && !cJSON_AddNumberToObject(body_json, "duration", duration)) ||
	    (options->ratio && !cJSON_AddStringToObject(body_json, "ratio", options->ratio)) ||
	    (options->resolution &&
	     !cJSON_AddStringToObject(body_json, "resolution", options->resolution)) ||
	    (generate_audio >= 0 &&
	     !cJSON_AddBoolToObject(body_json, "generate_audio", generate_audio != 0)))
		return NB_ERR_NOMEM;

	char *body_str NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(body_json);

	if (!body_str)
		return NB_ERR_NOMEM;

	cJSON_DeleteOwner(&body_json);

	nb_log_write(self ? self->request.http.logger : NULL, NB_LOG_INFO,
		     "video_gen: request body (%zu bytes)", strlen(body_str));

	nb_buf auth_header NB_CLEANUP(nb_buf_cleanup) = {0};
	int auth_rc = model_authorization_header_create(self, &auth_header);
	if (auth_rc != 0)
		return auth_rc;
	const char *hdrs[] = {nb_buf_cstr(&auth_header)};

	nb_buf resp_body NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc;
	nb_http_client *http_client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *http_call NB_CLEANUP(http_call_cleanup) = NULL;
	nb_vec native_headers NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_http_request http_request;

	nb_vec_init(&native_headers, sizeof(nb_http_header));
	rc = http_headers_parse(&native_headers, hdrs, 1);
	if (rc == NB_OK) {
		nb_http_header content_type = {NB_STR_LIT("Content-Type"),
					       NB_STR_LIT("application/json")};
		if (!nb_vec_push_copy(&native_headers, &content_type))
			rc = NB_ERR_NOMEM;
	}

	http_request_init(&http_request, "POST", submit_url);
	http_request.body = nb_str_from_cstr(body_str);
	http_request.max_body_bytes = 1024U * 1024U;
	http_request.headers =
		(nb_http_headers){(const nb_http_header *)native_headers.data, native_headers.len};
	if (rc == NB_OK)
		rc = http_client_open(&self->request.http, &http_client);

	if (rc == NB_OK) {
		submission->remote_in_use = true;
		self->result.failure.phase = MEDIA_PHASE_SUBMIT;
		rc = http_request_run(&self->request.http, http_client, &http_request,
				      NULL, &http_call);
	}

	const nb_http_result *http_result = nb_http_call_result(http_call);
	const nb_http_response *resp = http_result ? http_result->response : NULL;
	if (resp && resp->status_code >= 400 && resp->status_code < 500 &&
	    resp->status_code != 408)
		submission->remote_in_use = 0;

	if (rc == NB_OK)
		rc = nb_http_call_take_body(http_call, &resp_body, NULL);

	if (rc < 0) {
		if (submission->remote_in_use)
			volcengine_failure(self, 0, NULL);

		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: submit request failed: %s",
			 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		nb_log_write(self ? self->request.http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);

		return rc;
	}

	if (!resp || resp->status_code != 200) {
		int status = resp ? resp->status_code : 0;
		volcengine_failure_body(self, status, resp_body.ptr);
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: submit HTTP %d (%s)", status, self->result.failure.provider_code);
		return MORPH_ERR_API;
	}

	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_ParseWithOpts(nb_buf_cstr(&resp_body), NULL, true);
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
	if (cJSON_IsObject(error)) {
		volcengine_failure(self, 200, error);
		if (tool_failure_is_review(self->result.failure.kind))
			submission->remote_in_use = false;
	}

	const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "id"));
	if (!video_task_valid(id) ||
	    nb_str_copy_to(nb_str_from_cstr(id), result->task_id, sizeof(result->task_id))) {
		if (!self->result.failure.kind)
			volcengine_failure(self, 0, NULL);

		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: no valid task id in submit response");
		return NB_ERR_PROTOCOL;
	}

	const char *status = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "status"));
	if ((status && video_terminal_failure(status)) ||
	    tool_failure_is_review(self->result.failure.kind)) {
		submission->remote_in_use = false;
		result->terminal_failure = 1;
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: task %s failed (%s)", id, self->result.failure.provider_code);
		return MORPH_ERR_API;
	}

	const cJSON *content = cJSON_GetObjectItemCaseSensitive(root, "content");
	const char *url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(content, "video_url"));
	if (url && nb_str_copy_to(nb_str_from_cstr(url), result->url, sizeof(result->url)))
		result->url[0] = 0;

	return NB_OK;
}

static const struct video_provider_ops volcengine_video_provider = {
	.name = VIDEO_VOLCENGINE_ADAPTER,
	.capabilities = volcengine_video_capabilities,
	.submit = volcengine_video_submit,
	.query = volcengine_video_query,
	.valid_id = video_task_valid,
};

const struct video_provider_ops *video_volcengine_provider_borrow(void)
{
	return &volcengine_video_provider;
}
