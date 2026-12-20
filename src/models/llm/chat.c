#include "internal.h"
#include "codec.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/log.h>
#include <nb/utf8.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <nb/file.h>
#include <limits.h>

void model_clear_last_error(struct model *self)
{
	if (self)
		self->result = (struct model_result){0};
}

void model_set_last_error(struct model *self, const char *fmt, ...)
{
	va_list ap;

	if (!self || !fmt)
		return;
	va_start(ap, fmt);
	vsnprintf(self->result.last_error, sizeof(self->result.last_error), fmt, ap);
	va_end(ap);
}

/* Count transmitted text, not JSON escaping around message contents. Framing
 * remains an estimate; the caller reserves a separate protocol safety margin. */
static int64_t input_text_tokens(const cJSON *value, model_token_counter count, void *user_data)
{
	int64_t total = 0;
	const cJSON *child;

	if (cJSON_IsString(value))
		return count(value->valuestring, user_data);
	if (cJSON_IsObject(value))
		total = 12;
	cJSON_ArrayForEach (child, value)
		total += input_text_tokens(child, count, user_data);
	return total;
}

int model_input_snapshot_create(const struct model *model, const char *system_prompt,
				const struct chat_message *messages, int msg_count,
				const struct tool_desc *tools, int tool_count, cJSON **out)
{
	const struct llm_codec *codec = llm_codec_borrow(model);
	cJSON *root;
	cJSON *input;
	cJSON *definitions;

	if (!codec)
		return NB_ERR_UNSUPPORTED;

	if (!out || msg_count < 0 || tool_count < 0 || (msg_count && !messages) ||
	    (tool_count && !tools))
		return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_INVAL,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	if (*out)
		return NB_ERR_EXISTS;
	root = cJSON_CreateObject();
	input = codec->input(model, system_prompt, messages, msg_count);
	definitions = codec->tools(tools, tool_count);
	if (!root || !input || !definitions) {
		cJSON_Delete(root);
		cJSON_Delete(input);
		cJSON_Delete(definitions);
		return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (!cJSON_AddItemToObject(root, codec->input_key, input)) {
		cJSON_Delete(input);
		cJSON_Delete(definitions);
		cJSON_Delete(root);
		return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (!cJSON_AddItemToObject(root, "tools", definitions)) {
		cJSON_Delete(definitions);
		cJSON_Delete(root);
		return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (codec->system_key && system_prompt && *system_prompt &&
	    !cJSON_AddStringToObject(root, codec->system_key, system_prompt)) {
		cJSON_Delete(root);
		return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	*out = root;
	return 0;
}

int model_estimate_input_tokens(const struct model *model, const char *system_prompt,
				const struct chat_message *messages, int msg_count,
				const struct tool_desc *tools, int tool_count,
				model_token_counter count, void *user_data, int *tokens)
{
	const struct llm_codec *codec = llm_codec_borrow(model);
	cJSON *input;
	cJSON *wire_tools;
	char *json;
	int64_t total;

	if (!codec)
		return NB_ERR_UNSUPPORTED;

	if (!count || !tokens || msg_count < 0 || tool_count < 0 || (msg_count && !messages) ||
	    (tool_count && !tools))
		return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_INVAL,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	input = codec->input(model, system_prompt, messages, msg_count);
	if (!input)
		return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	total = 16 + input_text_tokens(input, count, user_data);
	cJSON_Delete(input);
	if (codec->system_key && system_prompt && system_prompt[0])
		total += count(system_prompt, user_data);
	if (tool_count > 0) {
		wire_tools = codec->tools(tools, tool_count);
		if (!wire_tools)
			return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_NOMEM,
					    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
					    __LINE__);
		/* Schema keys and constraints are part of the model-visible definition. */
		json = cJSON_PrintUnformatted(wire_tools);
		cJSON_Delete(wire_tools);
		if (!json)
			return nb_err_trace(model ? model->request.http.logger : NULL, NB_ERR_NOMEM,
					    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
					    __LINE__);
		total += count(json, user_data);
		cJSON_free(json);
	}
	*tokens = total > INT_MAX ? INT_MAX : (int)total;
	return 0;
}

int llm_chat_with_tools_impl(struct model *self, const char *system_prompt,
				    struct chat_message *messages, int msg_count,
				    struct tool_desc *tools, int tool_count,
				    struct chat_response *response, sse_callback thought_cb,
				    llm_stream_callback stream_cb, void *stream_ud,
				    const struct model_chat_options *opts)
{
	const struct llm_codec *codec = llm_codec_borrow(self);
	const struct llm_adapter *adapter = llm_adapter_borrow(self);
	struct llm_stream_ctx ctx NB_CLEANUP(llm_stream_cleanup) = {0};
	cJSON *root = NULL;
	char *body NB_CLEANUP(cJSON_FreeTextOwner) = NULL;
	char url[512];
	nb_buf authorization NB_CLEANUP(nb_buf_cleanup) = {0};
	char *detail NB_CLEANUP(nb_charp_cleanup) = NULL;
	long timeout;
	int rc;
	int status;

	if (!codec)
		return NB_ERR_UNSUPPORTED;

	if (!self || !response)
		return NB_ERR_INVAL;
	if (response->content || response->reasoning_content || response->tool_calls ||
	    response->tool_call_count)
		return NB_ERR_EXISTS;
	model_clear_last_error(self);
	if (!model_api_key_borrow(self)[0]) {
		self->result.error_info.kind = MODEL_ERROR_CONFIG;
		model_set_last_error(self, "no API key configured");
		return MORPH_ERR_NOT_CONFIGURED;
	}
	memset(response, 0, sizeof(*response));
	rc = model_input_snapshot_create(self, system_prompt, messages, msg_count, tools,
					 tool_count, &root);
	if (rc != 0)
		return rc;
	cJSON_AddStringToObject(root, "model", self->model_id);
	cJSON_AddBoolToObject(root, "stream", 1);
	struct model configuration = {0};
	model_request_view_init(self, NULL, &configuration);
	if (opts && opts->max_tokens > 0)
		configuration.max_tokens = opts->max_tokens;

	codec->configure(&configuration, root, tool_count);
	rc = llm_codec_add_options(self->request.http.logger, root, self->extra_body_json);
	if (rc == 0 && opts && opts->disable_thinking && adapter->disable_thinking)
		rc = adapter->disable_thinking(root);

	if (rc != 0) {
		cJSON_Delete(root);
		return rc;
	}
	body = cJSON_PrintUnformatted(root);
	cJSON_Delete(root);
	if (!body)
		return NB_ERR_NOMEM;
	body[nb_utf8_sanitize_into(body, body, strlen(body))] = '\0';
	snprintf(url, sizeof(url), "%s%s", self->api_base, codec->endpoint);
	rc = model_authorization_header_create(self, &authorization);
	if (rc != 0)
		return rc;
	const char *headers[] = {nb_buf_cstr(&authorization)};
	timeout = opts && opts->timeout_seconds > 0
		? opts->timeout_seconds
		: (self->timeout_seconds > 0 ? self->timeout_seconds : 300L);
	status = llm_post_sse_with_retry(self, "llm_chat_with_tools",
					 opts ? opts->usage_phase : NULL,
					 url, body, strlen(body),
					 headers, timeout, thought_cb, stream_cb, codec->event,
					 codec->requires_terminal_event, stream_ud, &ctx, &detail);
	llm_usage_finalize(self, &ctx, strlen(body));
	if (ctx.accumulated.len > 0) {
		response->content = strdup(nb_buf_cstr(&ctx.accumulated));
		if (!response->content)
			return NB_ERR_NOMEM;
	}
	if (adapter->capture_reasoning && ctx.reasoning.len > 0) {
		response->reasoning_content = strdup(nb_buf_cstr(&ctx.reasoning));
		if (!response->reasoning_content)
			return NB_ERR_NOMEM;
	}
	int call_rc = llm_stream_tool_calls_move(&ctx, response);
	if (call_rc)
		return call_rc;
	response->usage = ctx.usage;
	if ((status >= 0 && status < 400) || !strcmp(response->usage.usage_source, "provider"))
		model_report_usage(self, &response->usage);
	if (status < 0) {
		model_set_last_error(
			self, "%s",
			detail ? detail
			       : nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, status));
		return status;
	}
	if (status >= 400) {
		model_set_last_error(self, "HTTP %d: %s", status,
				     detail ? detail : "model request failed");
		if (!response->content)
			response->content = nb_charp_steal(&detail);
		return MORPH_ERR_API;
	}
	return status;
}

int llm_chat(struct model *self, const char *system_prompt, const char **messages, int n,
		    const struct model_chat_options *opts, sse_callback cb, void *user_data)
{
	nb_vec input NB_CLEANUP(nb_vec_cleanup) = {0};
	struct chat_response response NB_CLEANUP(chat_response_free) = {0};
	struct chat_message sample = {0};

	if (!self || n < 0)
		return NB_ERR_INVAL;

	nb_vec_init(&input, sizeof(sample));
	for (int i = 0; i < n; i++) {
		sample.role = i % 2 == 0 ? "user" : "assistant";
		sample.content = (char *)(messages && messages[i] ? messages[i] : "");
		if (!nb_vec_push_copy(&input, &sample))
			return NB_ERR_NOMEM;
	}

	int rc = llm_chat_with_tools_impl(self, system_prompt, (void *)input.data, n,
					  NULL, 0, &response,
					  cb, NULL, user_data, opts);
	if (opts && opts->usage)
		*opts->usage = response.usage;

	if (rc >= 0 && response.tool_call_count > 0) {
		self->result.error_info.kind = MODEL_ERROR_INCOMPLETE;
		model_set_last_error(self,
				     "Text-only model request returned unexpected tool calls.");
		return NB_ERR_PROTOCOL;
	}

	return rc;
}

int llm_chat_with_tools(struct model *self, const char *system_prompt,
			       struct chat_message *messages, int msg_count,
			       struct tool_desc *tools, int tool_count,
			       struct chat_response *response, sse_callback thought_cb,
			       void *thought_ud)
{
	return llm_chat_with_tools_impl(self, system_prompt, messages, msg_count, tools, tool_count,
					response, thought_cb, NULL, thought_ud, NULL);
}

int llm_chat_with_tools_stream(struct model *self, const char *system_prompt,
				      struct chat_message *messages, int msg_count,
				      struct tool_desc *tools, int tool_count,
				      struct chat_response *response, llm_stream_callback stream_cb,
				      void *stream_ud)
{
	return llm_chat_with_tools_impl(self, system_prompt, messages, msg_count, tools, tool_count,
					response, NULL, stream_cb, stream_ud, NULL);
}

int llm_generate(struct model *self, const char *prompt, const char *out_path)
{
	if (!self || !prompt)
		return NB_ERR_INVAL;

	const struct llm_codec *codec = llm_codec_borrow(self);
	if (!codec)
		return NB_ERR_UNSUPPORTED;

	struct chat_message user = {.role = "user", .content = (char *)prompt};
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = model_input_snapshot_create(self, NULL, &user, 1, NULL, 0, &root);
	if (rc)
		return rc;

	if (!cJSON_AddStringToObject(root, "model", self->model_id) ||
	    !cJSON_AddBoolToObject(root, "stream", 0))
		return NB_ERR_NOMEM;

	codec->configure(self, root, 0);
	cJSON_DeleteItemFromObjectCaseSensitive(root, "stream_options");
	rc = llm_codec_add_options(self->request.http.logger, root, self->extra_body_json);
	if (rc)
		return rc;

	char *body NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(root);
	if (!body)
		return NB_ERR_NOMEM;

	nb_buf resp_body NB_CLEANUP(nb_buf_cleanup) = {0};
	char url[512];
	snprintf(url, sizeof(url), "%s%s", self->api_base, codec->endpoint);
	nb_buf auth_header NB_CLEANUP(nb_buf_cleanup) = {0};
	rc = model_authorization_header_create(self, &auth_header);
	if (rc != 0)
		return rc;
	const char *extra_headers[] = {nb_buf_cstr(&auth_header)};
	nb_http_client *http_client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *http_call NB_CLEANUP(http_call_cleanup) = NULL;
	nb_vec native_headers NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_http_request http_request;

	nb_vec_init(&native_headers, sizeof(nb_http_header));
	rc = http_headers_parse(&native_headers, extra_headers, 1);
	if (rc == NB_OK) {
		nb_http_header content_type = {NB_STR_LIT("Content-Type"),
					       NB_STR_LIT("application/json")};
		if (!nb_vec_push_copy(&native_headers, &content_type))
			rc = NB_ERR_NOMEM;
	}

	http_request_init(&http_request, "POST", url);
	http_request.body = nb_str_from_cstr(body);
	http_request.max_body_bytes = 64U * 1024U * 1024U;
	http_request.headers =
		(nb_http_headers){(const nb_http_header *)native_headers.data, native_headers.len};
	if (rc == NB_OK)
		rc = http_client_open(&self->request.http, &http_client);

	if (rc == NB_OK)
		rc = http_request_run(&self->request.http, http_client, &http_request, NULL, &http_call);

	const nb_http_result *http_result = nb_http_call_result(http_call);
	const nb_http_response *resp = http_result ? http_result->response : NULL;
	if (rc == NB_OK)
		rc = nb_http_call_take_body(http_call, &resp_body, NULL);

	if (rc < 0) {
		return rc;
	}

	if (resp->status_code != 200) {
		nb_log_write(self ? self->request.http.logger : NULL, NB_LOG_ERROR,
			     "llm_generate: API returned %d", resp->status_code);
		return nb_err_trace(self ? self->request.http.logger : NULL, MORPH_ERR_API,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}

	rc = 0;
	if (out_path)
		rc = nb_file_write_all(out_path, nb_buf_cstr(&resp_body), resp_body.len, NULL);
	return rc;
}
