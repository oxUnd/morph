#include "models/adapters/volcengine/adapter_volcengine_files.h"

#include "models/model.h"
#include "models/adapters/volcengine/adapter_volcengine_failure.h"
#include "media/image.h"
#include "errors.h"
#include "cJSON.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/file.h>
#include <nb/str.h>
#include <nb/time.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static const char *ark_files_text(const cJSON *object, const char *name)
{
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, name));
	return value ? value : "";
}

static int ark_files_id_valid(const char *id)
{
	if (!id || !*id || strlen(id) > 127)
		return 0;

	for (const unsigned char *character = (const unsigned char *)id; *character; character++) {
		if (!((*character >= 'a' && *character <= 'z') ||
		      (*character >= 'A' && *character <= 'Z') ||
		      (*character >= '0' && *character <= '9') || *character == '-' ||
		      *character == '_'))
			return 0;
	}

	return 1;
}

static int ark_files_request(struct model *model, const char *method, const char *id,
	const nb_http_part *parts, size_t count, int64_t deadline, cJSON **out)
{
	int64_t remaining = deadline - nb_time_monotonic_ms();
	if (remaining <= 0)
		return NB_ERR_TIMEOUT;

	nb_buf url NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf auth NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&url, "%s/files%s%s", model->api_base, id ? "/" : "", id ? id : ""))
		return NB_ERR_NOMEM;

	int rc = model_authorization_header_create(model, &auth);
	nb_vec headers NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_vec_init(&headers, sizeof(nb_http_header));
	const char *lines[] = {nb_buf_cstr(&auth)};
	if (!rc)
		rc = http_headers_parse(&headers, lines, NB_ARRAY_SIZE(lines));

	if (rc)
		return rc;

	nb_http_request request;
	http_request_init(&request, method, nb_buf_cstr(&url));
	request.parts = parts;
	request.part_count = count;
	request.headers = (nb_http_headers){(const nb_http_header *)headers.data, headers.len};
	request.max_body_bytes = 1024U * 1024U;
	request.timeouts.total_ms = remaining > INT_MAX ? INT_MAX : (int)remaining;
	nb_http_client *client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *call NB_CLEANUP(http_call_cleanup) = NULL;
	rc = http_client_open(&model->request.http, &client);
	if (!rc)
		rc = http_request_run(&model->request.http, client, &request, NULL, &call);

	if (rc)
		return rc;

	const nb_http_result *result = nb_http_call_result(call);
	const nb_http_response *response = result ? result->response : NULL;
	if (!response || (response->status_code != 200 && response->status_code != 201 &&
	    !(response->status_code == 204 && !strcmp(method, "DELETE")))) {
		if (response && strcmp(method, "DELETE")) {
			nb_buf detail NB_CLEANUP(nb_buf_destroy) = {0};
			if (!nb_http_call_take_body(call, &detail, NULL)) {
				volcengine_failure_body(model, response->status_code,
							 nb_buf_cstr(&detail));
			}
		}

		nb_log_write(model->request.http.logger, NB_LOG_DEBUG, "Ark Files %s returned HTTP %d",
			method, response ? response->status_code : 0);
		return MORPH_ERR_API;
	}

	if (!out)
		return NB_OK;

	nb_buf body NB_CLEANUP(nb_buf_destroy) = {0};
	rc = nb_http_call_take_body(call, &body, NULL);
	if (rc)
		return rc;

	cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(nb_buf_cstr(&body));
	if (!cJSON_IsObject(parsed))
		return NB_ERR_PROTOCOL;

	*out = parsed;
	parsed = NULL;
	return NB_OK;
}

static int ark_file_prepare(struct ark_file_uploads *uploads, const char *path, char **out)
{
	if (!uploads || !uploads->model || !path || !out || *out ||
	    uploads->count >= NB_ARRAY_SIZE(uploads->ids))
		return NB_ERR_INVAL;

	nb_file_info info = {0};
	int rc = nb_file_stat(path, true, &info, NULL);
	if (rc)
		return rc;

	if (!info.is_regular || !info.size)
		return NB_ERR_INVAL;

	if (info.size > MORPH_MEDIA_MAX_FILE_BYTES)
		return NB_ERR_TOO_BIG;

	const char *extension = strrchr(path, '.');
	if (!extension || (strcasecmp(extension, ".mp4") && strcasecmp(extension, ".mov")))
		return NB_ERR_UNSUPPORTED;

	if (!uploads->deadline) {
		int timeout = uploads->model->timeout_seconds > 0
			? http_timeout_ms(uploads->model->timeout_seconds) : 120000;
		uploads->deadline = nb_time_monotonic_ms() + timeout;
	}

	char expires[32];
	snprintf(expires, sizeof(expires), "%lld", (long long)time(NULL) + 86460);
	const nb_http_part parts[] = {
		{.name = "purpose", .data = NB_STR_LIT("agent")},
		{.name = "expire_at", .data = nb_str_from_cstr(expires)},
		{.name = "file", .file_path = path,
		 .content_type = !strcasecmp(extension, ".mov") ? "video/quicktime" : "video/mp4"},
	};
	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = ark_files_request(uploads->model, "POST", NULL, parts, NB_ARRAY_SIZE(parts),
		uploads->deadline, &metadata);
	if (rc)
		return rc;

	const char *id = ark_files_text(metadata, "id");
	if (!ark_files_id_valid(id))
		return NB_ERR_PROTOCOL;

	char *copy = strdup(id);
	if (!copy)
		return NB_ERR_NOMEM;

	uploads->ids[uploads->count++] = copy;
	int queried = 0;
	for (;;) {
		const char *state = ark_files_text(metadata, "status");
		const char *url = ark_files_text(metadata, "download_url");
		if (!strcmp(state, "active") && *url) {
			if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))
				return NB_ERR_PROTOCOL;

			*out = strdup(url);
			return *out ? NB_OK : NB_ERR_NOMEM;
		}

		if (!strcmp(state, "failed")) {
			volcengine_failure(uploads->model, 200,
				cJSON_GetObjectItemCaseSensitive(metadata, "error"));
			return MORPH_ERR_API;
		}

		if (!strcmp(state, "active") && queried)
			return NB_ERR_PROTOCOL;

		if (strcmp(state, "active") && strcmp(state, "processing"))
			return NB_ERR_PROTOCOL;

		if (nb_time_monotonic_ms() >= uploads->deadline)
			return NB_ERR_TIMEOUT;

		rc = http_wait_cancelable(&uploads->model->request.http, 100);
		if (rc)
			return rc;

		cJSON_Delete(metadata);
		metadata = NULL;
		queried = 1;
		rc = ark_files_request(uploads->model, "GET", copy, NULL, 0,
			uploads->deadline, &metadata);
		if (rc)
			return rc;
	}
}

int ark_file_video_url_copy(struct ark_file_uploads *uploads, const char *path, char **out)
{
	int rc = ark_file_prepare(uploads, path, out);
	if (rc && uploads && uploads->model) {
		struct tool_failure *failure = &uploads->model->result.failure;
		failure->phase = MEDIA_PHASE_PREPARE;
		if ((failure->kind == TOOL_FAILURE_NONE && rc != NB_ERR_CANCELLED) ||
		    failure->kind == TOOL_FAILURE_PENDING ||
		    failure->kind == TOOL_FAILURE_ENDPOINT_CLOSED)
			failure->kind = TOOL_FAILURE_PREPARATION;
	}

	return rc;
}

void ark_file_uploads_cleanup(struct ark_file_uploads *uploads)
{
	int64_t deadline = nb_time_monotonic_ms() + 1000;
	for (size_t index = 0; index < uploads->count; index++) {
		if (!uploads->remote_in_use && uploads->model)
			ark_files_request(uploads->model, "DELETE", uploads->ids[index], NULL, 0,
				deadline, NULL);

		free(uploads->ids[index]);
	}

	memset(uploads, 0, sizeof(*uploads));
}
