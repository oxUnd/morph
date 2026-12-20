#include "video_provider.h"
#include "tool_liveness.h"
#include <nb/str.h>
#include <nb/utf8.h>
#include "video_gen.h"
#include "models/adapter_volcengine_files.h"
#include "media_output.h"
#include "models/llm.h"
#include "models/adapter_volcengine_failure.h"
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

static int seedance_version(const char *model_id, int *major, int *minor)
{
	const char *prefix = "doubao-seedance-";
	const char *version;
	int consumed = 0;

	if (!model_id || !major || !minor || strncmp(model_id, prefix, strlen(prefix)) != 0)
		return 0;
	version = model_id + strlen(prefix);
	if (sscanf(version, "%d-%d%n", major, minor, &consumed) != 2 || consumed <= 0)
		return 0;
	if (*major < 0 || *minor < 0 || (version[consumed] != '\0' && version[consumed] != '-'))
		return 0;
	return 1;
}

static int volcengine_video_capabilities(const struct model *model, struct video_capabilities *caps)
{
	const char *model_id;
	int major = 0;
	int minor = 0;

	if (!model || !caps)
		return NB_ERR_INVAL;
	memset(caps, 0, sizeof(*caps));
	caps->supports_generate = 1;
	struct reference_limits limits = model_reference_limits(model, 1);
	caps->supports_reference_images = limits.images > 0;
	caps->supports_multi_reference_images = limits.images > 1;
	caps->supports_reference_videos = limits.videos > 0;
	caps->supports_reference_audios = limits.audios > 0;
	caps->supports_generate_audio = limits.audios > 0;
	if (!model->model_id[0])
		return MORPH_ERR_NOT_CONFIGURED;
	model_id = model->model_id;
	if (!seedance_version(model_id, &major, &minor))
		return 0;
	if (major > 1 || (major == 1 && minor >= 5))
		caps->supports_generate_audio = 1;
	if (major == 2 && (minor == 0 || minor == 5)) {
		caps->min_duration = 4;
		caps->max_duration = minor == 0 ? 15 : 30;
		caps->resolutions = VIDEO_RESOLUTION_480P | VIDEO_RESOLUTION_720P;
		if (!strstr(model_id, "-fast-") && !strstr(model_id, "-mini-") &&
		    !strstr(model_id, "-flash-"))
			caps->resolutions |= VIDEO_RESOLUTION_1080P | VIDEO_RESOLUTION_4K;
	}

	return 0;
}

static void video_report_usage(struct model *self, const char *model_id, const char *task_id,
			       const struct video_result *result)
{
	struct model_usage usage;

	memset(&usage, 0, sizeof(usage));
	snprintf(usage.provider, sizeof(usage.provider), "%s",
		 self ? self->provider : "volcengine");
	snprintf(usage.model, sizeof(usage.model), "%s", model_id);
	snprintf(usage.kind, sizeof(usage.kind), "model_video");
	snprintf(usage.usage_source, sizeof(usage.usage_source), "estimated");
	if (task_id && task_id[0])
		snprintf(usage.response_id, sizeof(usage.response_id), "%s", task_id);
	usage.video_seconds = result && result->duration_seconds > 0 ? result->duration_seconds : 1;
	model_report_usage(self, &usage);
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

static int volcengine_video_poll(struct model *self, const char *query_url, const char **hdrs,
				 struct video_result *result, int *remote_in_use)
{
	int idle = self->poll_idle_timeout_seconds > 0 ? self->poll_idle_timeout_seconds : 180;
	int64_t interval = self->poll_interval_seconds > 0 ? self->poll_interval_seconds : 5;
	int64_t now = nb_time_monotonic_ms();
	struct tool_liveness timer = tool_liveness_start(now, idle, self->poll_timeout_seconds);
	int64_t delay = interval * 1000;
	const char *task_id = result->task_id;

	if (now <= 0)
		return NB_ERR_IO;

	for (;;) {
		int64_t remaining = tool_liveness_remaining(&timer, nb_time_monotonic_ms());
		if (remaining <= 0)
			break;

		int64_t wait = delay < remaining ? delay : remaining;
		if (wait > timer.idle_ms / 2)
			wait = timer.idle_ms / 2;

		if (wait > UINT_MAX)
			wait = UINT_MAX;

		int rc = http_wait_cancelable(&self->http, (unsigned int)wait);
		if (rc != NB_OK)
			return rc;

		remaining = tool_liveness_remaining(&timer, nb_time_monotonic_ms());
		if (remaining <= 0)
			break;

		nb_buf qresp_body NB_CLEANUP(nb_buf_cleanup) = {0};
		int qrc;
		nb_http_client *http_client NB_CLEANUP(http_client_cleanup) = NULL;
		nb_http_call *http_call NB_CLEANUP(http_call_cleanup) = NULL;
		nb_vec native_headers NB_CLEANUP(nb_vec_cleanup) = {0};
		nb_http_request http_request;

		nb_vec_init(&native_headers, sizeof(nb_http_header));
		qrc = http_headers_parse(&native_headers, hdrs, 1);
		http_request_init(&http_request, "GET", query_url);
		http_request.body = NB_STR_NULL;
		http_request.headers = (nb_http_headers){
			(const nb_http_header *)native_headers.data, native_headers.len};
		if (remaining < http_request.timeouts.total_ms)
			http_request.timeouts.total_ms = (int)remaining;

		if (qrc == NB_OK)
			qrc = http_client_open(&self->http, &http_client);

		if (qrc == NB_OK)
			qrc = http_request_run(&self->http, http_client, &http_request, NULL,
					       &http_call);

		const nb_http_result *http_result = nb_http_call_result(http_call);
		const nb_http_response *qresp = http_result ? http_result->response : NULL;
		if (qrc == NB_OK)
			qrc = nb_http_call_take_body(http_call, &qresp_body, NULL);

		if (qrc == NB_ERR_CANCELLED)
			return qrc;

		now = nb_time_monotonic_ms();
		if (tool_liveness_remaining(&timer, now) <= 0)
			break;

		delay = delay < 15000 ? delay * 2 : 30000;
		if (qrc != NB_OK || !qresp || !qresp_body.ptr)
			continue;

		cJSON *root NB_CLEANUP(cJSON_DeleteOwner) =
			cJSON_ParseWithOpts(nb_buf_cstr(&qresp_body), NULL, true);
		cJSON *id = cJSON_GetObjectItemCaseSensitive(root, "id");
		const char *status = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
			root, "status"));
		if (id && (!cJSON_IsString(id) || strcmp(id->valuestring, task_id)))
			continue;

		if (qresp->status_code != 200 || !status) {
			const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
			if (error) {
				volcengine_failure(self, qresp->status_code, error);
				if (tool_failure_is_review(self->failure.kind)) {
					result->terminal_failure = 1;
					*remote_in_use = 0;
					return MORPH_ERR_API;
				}

				self->failure = (struct tool_failure){0};
			}

			continue;
		}

		if (!strcmp(status, "running") || !strcmp(status, "queued")) {
			tool_liveness_renew(&timer, now);
			delay = interval * 1000;
			nb_log_write(self->http.logger, NB_LOG_INFO,
				"video_gen: task %s status=%s", task_id, status);
			continue;
		}

		if (!strcmp(status, "succeeded") || !strcmp(status, "completed")) {
			*remote_in_use = 0;
			cJSON *content = cJSON_GetObjectItem(root, "content");
			const char *url = cJSON_GetStringValue(cJSON_GetObjectItem(
				content, "video_url"));
			if (url && *url && nb_str_copy_to(nb_str_from_cstr(url), result->url,
							 sizeof(result->url)) == NB_OK)
				return NB_OK;

			snprintf(result->error_msg, sizeof(result->error_msg),
				"video_gen: invalid result URL for task %s", task_id);
			return NB_ERR_PROTOCOL;
		}

		if (video_terminal_failure(status)) {
			*remote_in_use = 0;
			result->terminal_failure = 1;
			cJSON *error = cJSON_GetObjectItem(root, "error");
			volcengine_failure(self, 200, error);
			const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(error, "code"));
			const char *msg = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
			snprintf(result->error_msg, sizeof(result->error_msg),
				"video_gen: task %s %s: %s %s", task_id, status,
				code ? code : "", msg ? msg : "");
			return MORPH_ERR_API;
		}
	}

	snprintf(result->error_msg, sizeof(result->error_msg),
		"video_gen: timed out for task %s (%s)", task_id,
		timer.limit <= timer.expires ? "configured total limit" : "no valid status");
	return NB_ERR_TIMEOUT;
}

static int video_finish(struct model *self, const char **hdrs, int duration,
	const char *output_dir, struct video_result *result, int *remote_in_use)
{
	int rc = NB_OK;
	if (!result->url[0]) {
		char query_url[sizeof(self->api_base) + sizeof(result->task_id) + 64];
		snprintf(query_url, sizeof(query_url), "%s/contents/generations/tasks/%s",
			 self->api_base, result->task_id);
		rc = volcengine_video_poll(self, query_url, hdrs, result, remote_in_use);
		if (rc != NB_OK)
			return rc;
	}

	*remote_in_use = 0;
	rc = media_output_download(&self->http, result->url, output_dir, "vid", "mp4",
		result->path, sizeof(result->path));
	if (rc != NB_OK)
		return rc;

	result->duration_seconds = duration > 0 ? duration : 5;
	result->status = 1;
	/* Concurrent collectors share a single remote generation. */
	if (!self->video_collected ||
	    self->video_collected(self->video_context, result->task_id) != NB_ERR_NO_DATA)
		video_report_usage(self, self->model_id, result->task_id, result);

	return NB_OK;
}

int video_gen_resume(struct model *self, const char *id, int duration,
		     const char *output_dir, struct video_result *result)
{
	if (!self || !result || !video_task_valid(id) || !self->api_base[0] ||
	    !model_api_key_borrow(self)[0] || !video_gen_adapter_name(self) ||
	    strcmp(video_gen_adapter_name(self), VIDEO_VOLCENGINE_ADAPTER))
		return NB_ERR_INVAL;

	self->failure = (struct tool_failure){0};
	memset(result, 0, sizeof(*result));
	if (nb_str_copy_to(nb_str_from_cstr(id), result->task_id, sizeof(result->task_id)))
		return NB_ERR_RANGE;

	nb_buf auth NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = model_authorization_header_create(self, &auth);
	if (rc != NB_OK)
		return rc;

	int remote_in_use = 1;
	const char *headers[] = {nb_buf_cstr(&auth)};
	return video_finish(self, headers, duration, output_dir, result, &remote_in_use);
}

static int volcengine_video_execute(struct model *self, const char *prompt,
				    const char **image_paths, int num_images,
				    const char **video_paths, int num_videos,
				    const char **audio_paths, int num_audios, int generate_audio,
				    const struct video_capabilities *caps, int duration,
				    const char *output_dir, struct video_result *result)
{
	memset(result, 0, sizeof(*result));
	struct ark_file_uploads uploads NB_CLEANUP(ark_file_uploads_cleanup) = {.model = self};

	const char *api_base = self ? self->api_base : "";
	const char *api_key = model_api_key_borrow(self);
	const char *model_id = self ? self->model_id : "";
	if (!api_key[0]) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: no api_key configured");
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);

		return MORPH_ERR_NOT_CONFIGURED;
	}

	if (!api_base[0]) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: no api_base configured");
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);

		return MORPH_ERR_NOT_CONFIGURED;
	}

	char submit_url[512];
	snprintf(submit_url, sizeof(submit_url), "%s/contents/generations/tasks", api_base);

	cJSON *body_json = cJSON_CreateObject();
	cJSON_AddStringToObject(body_json, "model", model_id);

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
		cJSON_Delete(body_json);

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
						      caps->supports_multi_reference_images
							      ? "reference_image"
							      : "first_frame",
						      &uri, &reference_budget);
		if (rc != 0) {
			cJSON_Delete(body_json);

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
			rc = video_reference_uri(&uploads, paths[i], audio, reference_budget, &uri);
			if (rc == 0)
				rc = video_add_reference_take(
					content_arr, audio ? "audio_url" : "video_url",
					audio ? "reference_audio" : "reference_video", &uri,
					&reference_budget);
			if (rc != 0) {
				cJSON_Delete(body_json);

				snprintf(result->error_msg, sizeof(result->error_msg),
					 "video_gen: media reference: %s",
					 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT,
						    rc));
				return rc;
			}
		}
	}

	if (duration > 0)
		cJSON_AddNumberToObject(body_json, "duration", duration);
	cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) =
		self->extra_body_json[0] ? cJSON_Parse(self->extra_body_json) : NULL;
	const cJSON *ratio = cJSON_GetObjectItemCaseSensitive(extra, "ratio");
	if (ratio) {
		const char *value = cJSON_GetStringValue(ratio);
		int rc_ratio = video_gen_validate_ratio(self, value);
		if (rc_ratio || !cJSON_AddStringToObject(body_json, "ratio", value)) {
			cJSON_Delete(body_json);
			return rc_ratio ? rc_ratio : NB_ERR_NOMEM;
		}
	}

	const cJSON *resolution = cJSON_GetObjectItemCaseSensitive(extra, "resolution");
	if (resolution) {
		const char *value = cJSON_GetStringValue(resolution);
		int resolution_rc = value ? video_gen_validate_resolution(self, value) :
			NB_ERR_INVAL;
		if (resolution_rc != NB_OK ||
		    !cJSON_AddStringToObject(body_json, "resolution", value)) {
			cJSON_Delete(body_json);
			return resolution_rc != NB_OK ? resolution_rc : NB_ERR_NOMEM;
		}
	}

	if (generate_audio >= 0)
		cJSON_AddBoolToObject(body_json, "generate_audio", generate_audio != 0);

	char *body_str NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(body_json);
	cJSON_Delete(body_json);

	if (!body_str) {

		return NB_ERR_NOMEM;
	}

	nb_log_write(self ? self->http.logger : NULL, NB_LOG_INFO,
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
	http_request.headers =
		(nb_http_headers){(const nb_http_header *)native_headers.data, native_headers.len};
	if (rc == NB_OK)
		rc = http_client_open(&self->http, &http_client);

	if (rc == NB_OK)
		uploads.remote_in_use = 1;

	if (rc == NB_OK)
		rc = http_request_run(&self->http, http_client, &http_request, NULL, &http_call);

	const nb_http_result *http_result = nb_http_call_result(http_call);
	const nb_http_response *resp = http_result ? http_result->response : NULL;
	if (resp && resp->status_code >= 400 && resp->status_code < 500)
		uploads.remote_in_use = 0;

	if (rc == NB_OK)
		rc = nb_http_call_take_body(http_call, &resp_body, NULL);

	if (rc < 0) {
		volcengine_failure(self, 0, NULL);
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: submit request failed: %s",
			 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);

		return rc;
	}

	char *task_id = result->task_id;
	char task_status[32] = {0};


	if (resp->status_code == 200 && resp_body.ptr) {
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_DEBUG,
			     "video_gen: submit response (%d):\n%s", resp->status_code,
			     resp_body.ptr);
		cJSON *root = cJSON_Parse(resp_body.ptr);
		if (root) {
			const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
			if (cJSON_IsObject(error))
				volcengine_failure(self, 200, error);

			cJSON *id_item = cJSON_GetObjectItem(root, "id");
			if (cJSON_IsString(id_item) && video_task_valid(id_item->valuestring) &&
			    nb_str_copy_to(nb_str_from_cstr(id_item->valuestring), task_id,
					   sizeof(result->task_id)) != NB_OK)
				task_id[0] = 0;

			cJSON *status_item = cJSON_GetObjectItem(root, "status");
			if (cJSON_IsString(status_item) && status_item->valuestring)
				(void)nb_str_copy_to(
					nb_str_from_parts(
						status_item->valuestring,
						nb_utf8_clamp_bytes(status_item->valuestring,
								    sizeof(task_status) - 1)),
					task_status, (sizeof(task_status) - 1) + 1);
			cJSON *content = cJSON_GetObjectItem(root, "content");
			if (cJSON_IsObject(content)) {
				cJSON *vurl = cJSON_GetObjectItem(content, "video_url");
				if (cJSON_IsString(vurl) &&
				    nb_str_copy_to(nb_str_from_cstr(vurl->valuestring),
						   result->url, sizeof(result->url)) != NB_OK)
					result->url[0] = 0;
			}

			cJSON_Delete(root);
		} else {
			nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR,
				     "video_gen: failed to parse submit response: %s",
				     resp_body.ptr);
		}
	} else {
		volcengine_failure_body(self, resp->status_code, resp_body.ptr);
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: submit HTTP %d, body: %s", resp->status_code,
			 resp_body.ptr ? resp_body.ptr : "(empty)");
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);
	}

	if (!task_id[0]) {
		if (!self->failure.kind)
			volcengine_failure(self, 0, NULL);

		if (!result->error_msg[0])
			snprintf(result->error_msg, sizeof(result->error_msg),
				 "video_gen: no task id in submit response");
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR, "%s",
			     result->error_msg);

		return NB_ERR_PROTOCOL;
	}
	if (task_status[0])
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_INFO,
			     "video_gen: task submitted: %s (status=%s)", task_id, task_status);
	else
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_INFO,
			     "video_gen: task submitted: %s", task_id);

	if (video_terminal_failure(task_status) || tool_failure_is_review(self->failure.kind)) {
		uploads.remote_in_use = 0;
		result->terminal_failure = 1;
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: task %s %s", task_id, task_status);
		return MORPH_ERR_API;
	}

	if (self->video_accepted) {
		rc = self->video_accepted(self->video_context, task_id, duration);
		if (rc != NB_OK)
			nb_log_write(self->http.logger, NB_LOG_ERROR,
				"video_gen: cannot persist task %s", task_id);
	}

	return video_finish(self, hdrs, duration, output_dir, result, &uploads.remote_in_use);
}

static const struct video_provider_ops volcengine_video_provider = {
	.name = VIDEO_VOLCENGINE_ADAPTER,
	.capabilities = volcengine_video_capabilities,
	.execute = volcengine_video_execute,
};

const struct video_provider_ops *video_volcengine_provider_borrow(void)
{
	return &volcengine_video_provider;
}
