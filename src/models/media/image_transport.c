#include "models/image_gen.h"
#include "models/image_provider.h"
#include "models/adapters/registry.h"
#include "media/image.h"
#include "errors.h"
#include "http/request.h"
#include <nb/cleanup.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int image_provider_build_request_meta(const struct model *model, const char *path, nb_buf *url,
				      nb_buf *auth)
{
	if (!model || !path || !url || !auth || url == auth)
		return NB_ERR_INVAL;
	if (url->ptr || auth->ptr)
		return NB_ERR_EXISTS;
	nb_buf url_owner NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf auth_owner NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = (nb_buf_init(&url_owner),
		  nb_buf_reserve(&url_owner, strlen(model->api_base) + strlen(path) + 1)
			  ? 0
			  : NB_ERR_NOMEM);
	if (rc == 0)
		rc = (nb_buf_printf(&url_owner, "%s%s", model->api_base, path) ? 0 : NB_ERR_NOMEM);
	if (rc == 0)
		rc = model_authorization_header_create(model, &auth_owner);
	if (rc != 0)
		return rc;
	nb_buf_move(url, &url_owner);
	nb_buf_move(auth, &auth_owner);
	return 0;
}

nb_http_timeouts image_provider_timeouts(const struct model *model)
{
	return (nb_http_timeouts){
		.connect_ms = http_timeout_ms(model->connect_timeout_seconds > 0 ?
			model->connect_timeout_seconds : 30),
		.idle_ms = http_timeout_ms(model->idle_timeout_seconds > 0 ?
			model->idle_timeout_seconds : 300),
		.total_ms = http_timeout_ms(model->timeout_seconds),
	};
}

static media_failure_classifier image_classifier(const struct model *model)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);
	return ops ? ops->classify_failure : NULL;
}

int image_provider_post_json(struct model *model, const char *path, const char *label,
			     const char *body, struct image_payload *payload)
{
	nb_buf response_body NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf url NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf auth NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *headers[1];
	int rc;

	if (!label || !body || !payload)
		return NB_ERR_INVAL;
	if (payload->data)
		return NB_ERR_EXISTS;
	rc = image_provider_build_request_meta(model, path, &url, &auth);
	if (rc != 0)
		return rc;
	headers[0] = nb_buf_cstr(&auth);
	nb_http_client *http_client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *http_call NB_CLEANUP(http_call_cleanup) = NULL;
	nb_vec native_headers NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_http_request http_request;

	nb_vec_init(&native_headers, sizeof(nb_http_header));
	rc = http_headers_parse(&native_headers, headers, 1);
	if (rc == NB_OK) {
		nb_http_header content_type = {NB_STR_LIT("Content-Type"),
					       NB_STR_LIT("application/json")};
		if (!nb_vec_push_copy(&native_headers, &content_type))
			rc = NB_ERR_NOMEM;
	}

	http_request_init(&http_request, "POST", nb_buf_cstr(&url));
	http_request.body = nb_str_from_cstr(body);
	http_request.headers =
		(nb_http_headers){(const nb_http_header *)native_headers.data, native_headers.len};
	http_request.timeouts = image_provider_timeouts(model);
	if (rc == NB_OK)
		rc = http_client_open(&model->request.http, &http_client);

	if (rc == NB_OK) {
		model->result.failure = (struct tool_failure){
			.kind = TOOL_FAILURE_PENDING, .phase = MEDIA_PHASE_SUBMIT};
		http_request.max_body_bytes = 96U * 1024U * 1024U;
		rc = http_request_run(&model->request.http, http_client, &http_request, NULL, &http_call);
	}

	const nb_http_result *http_result = nb_http_call_result(http_call);
	const nb_http_response *response = http_result ? http_result->response : NULL;
	if (rc == NB_OK)
		rc = nb_http_call_take_body(http_call, &response_body, NULL);

	nb_buf_cleanup(&auth);
	nb_buf_cleanup(&url);
	if (rc == 0) {
		if (response->status_code != 200) {
			media_failure_parse_body(model, response->status_code, response_body.ptr,
						 image_classifier(model));
			snprintf(model->result.last_error, sizeof(model->result.last_error),
				 "%s returned HTTP %d (%s)", label, response->status_code,
				 model->result.failure.provider_code);
			rc = MORPH_ERR_API;
		} else {
			rc = image_provider_parse_response(model, nb_buf_cstr(&response_body),
							   payload);
		}
	}
	return rc;
}

const char *image_gen_ext_from_headers(nb_http_headers headers)
{
	nb_str type = NB_STR_NULL;
	if (!nb_http_headers_get(headers, NB_STR_LIT("Content-Type"), &type))
		return NULL;

	return image_format_extension(image_format_from_mime(type));
}

const char *image_gen_ext_from_magic(const unsigned char *data, size_t len)
{
	const char *extension = image_format_extension(image_format_detect(data, len));
	return extension ? extension : "png";
}

void image_payload_cleanup(struct image_payload *payload)
{
	if (!payload)
		return;
	free(payload->data);
	memset(payload, 0, sizeof(*payload));
}

int image_provider_parse_response(struct model *model, const char *response_json,
				  struct image_payload *payload)
{
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *data;
	cJSON *first;
	cJSON *value;
	cJSON *usage;

	if (!response_json || !payload)
		return NB_ERR_INVAL;
	if (payload->data)
		return NB_ERR_EXISTS;
	struct image_payload parsed NB_CLEANUP(image_payload_cleanup) = {0};
	root = cJSON_Parse(response_json);
	if (!root)
		return NB_ERR_PARSE;
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
	if (cJSON_IsObject(error)) {
		media_failure_parse(model, 200, error, image_classifier(model));
		return MORPH_ERR_API;
	}

	data = cJSON_GetObjectItem(root, "data");
	if (!cJSON_IsArray(data) || cJSON_GetArraySize(data) == 0) {
		return NB_ERR_PROTOCOL;
	}
	first = cJSON_GetArrayItem(data, 0);
	error = cJSON_GetObjectItemCaseSensitive(first, "error");
	if (cJSON_IsObject(error)) {
		media_failure_parse(model, 200, error, image_classifier(model));
		return MORPH_ERR_API;
	}

	value = cJSON_GetObjectItem(first, "b64_json");
	if (cJSON_IsString(value) && value->valuestring) {
		parsed.kind = IMAGE_PAYLOAD_BASE64;
		parsed.data = strdup(value->valuestring);
		if (!parsed.data) {
			return NB_ERR_NOMEM;
		}
	} else {
		value = cJSON_GetObjectItem(first, "url");
		if (cJSON_IsString(value) && value->valuestring) {
			parsed.kind = IMAGE_PAYLOAD_URL;
			parsed.data = strdup(value->valuestring);
			if (!parsed.data) {
				return NB_ERR_NOMEM;
			}
		}
	}
	if (!parsed.data) {
		return NB_ERR_PROTOCOL;
	}
	value = cJSON_GetObjectItem(root, "output_format");
	snprintf(parsed.output_format, sizeof(parsed.output_format), "%s",
		 cJSON_IsString(value) && value->valuestring ? value->valuestring : "png");
	value = cJSON_GetObjectItem(root, "created");
	if (cJSON_IsNumber(value) && value->valuedouble >= 0 &&
	    value->valuedouble < (double)INT64_MAX)
		parsed.usage.created = (int64_t)value->valuedouble;
	usage = cJSON_GetObjectItem(root, "usage");
	if (cJSON_IsObject(usage)) {
		value = cJSON_GetObjectItem(usage, "input_tokens");
		if (cJSON_IsNumber(value) && value->valuedouble >= 0 &&
		    value->valuedouble < (double)INT64_MAX)
			parsed.usage.input_tokens = (int64_t)value->valuedouble;
		value = cJSON_GetObjectItem(usage, "output_tokens");
		if (cJSON_IsNumber(value) && value->valuedouble >= 0 &&
		    value->valuedouble < (double)INT64_MAX)
			parsed.usage.output_tokens = (int64_t)value->valuedouble;
		value = cJSON_GetObjectItem(usage, "total_tokens");
		if (cJSON_IsNumber(value) && value->valuedouble >= 0 &&
		    value->valuedouble < (double)INT64_MAX)
			parsed.usage.total_tokens = (int64_t)value->valuedouble;
		snprintf(parsed.usage.usage_source, sizeof(parsed.usage.usage_source), "api");
		parsed.has_usage = 1;
	}

	*payload = parsed;
	memset(&parsed, 0, sizeof(parsed));
	return 0;
}
