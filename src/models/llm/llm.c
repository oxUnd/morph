#include "llm.h"
#include "adapter.h"
#include "codec.h"
#include "chat_codec.h"
#include "stream.h"
#include "agent/tool.h"
#include <nb/log.h>
#include <nb/file.h>
#include <nb/str.h>
#include <nb/utf8.h>
#include <nb/cleanup.h>
#include "cJSON.h"
#include <nb/buf.h>
#include <nb/vec.h>
#include "errors.h"
#include "media/image.h"
#include "http/request.h"
#include <nb/sse.h>
#include "cJSON.h"
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <math.h>

const char *model_api_key_borrow(const struct model *model)
{
	return model ? (model->api_key_owned ? model->api_key_owned : model->api_key) : "";
}

int model_authorization_header_create(const struct model *model, nb_buf *header)
{
	nb_buf candidate NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *key = model_api_key_borrow(model);
	int rc;

	if (!model || !header)
		return NB_ERR_INVAL;
	if (header->ptr)
		return NB_ERR_EXISTS;
	if (strpbrk(key, "\r\n"))
		return NB_ERR_INVAL;
	rc = (nb_buf_printf(&candidate, "Authorization: Bearer %s", key) ? 0 : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;
	(nb_buf_destroy(header), nb_buf_move(header, &candidate));
	return 0;
}

struct model *model_request_view_init(const struct model *source,
				      const struct http_control *control, struct model *storage)
{
	if (!source || !storage)
		return NULL;
	*storage = *source;
	storage->failure = (struct tool_failure){0};
	if (control)
		storage->http = *control;
	return storage;
}

int model_media_options_apply(struct model *view, const cJSON *parameters)
{
	const cJSON *model = cJSON_GetObjectItemCaseSensitive(parameters, "model");
	const cJSON *seed = cJSON_GetObjectItemCaseSensitive(parameters, "seed");
	const cJSON *background = cJSON_GetObjectItemCaseSensitive(parameters, "background");
	const cJSON *resolution = cJSON_GetObjectItemCaseSensitive(parameters, "resolution");
	const cJSON *ratio = cJSON_GetObjectItemCaseSensitive(parameters, "ratio");
	if (!model && !seed && !background && !resolution && !ratio)
		return NB_OK;

	if (!view)
		return MORPH_ERR_NOT_CONFIGURED;

	if (model) {
		const char *name = cJSON_GetStringValue(model);
		if (!name || !*name || strlen(name) >= sizeof(view->model_id) ||
		    strpbrk(name, "\r\n\t"))
			return NB_ERR_INVAL;

		if (strcmp(name, view->model_id))
			memset(&view->references, 0, sizeof(view->references));

		int rc = nb_str_copy_to(nb_str_from_cstr(name), view->model_id,
					sizeof(view->model_id));
		if (rc)
			return rc;
	}

	if (seed || background || resolution || ratio) {
		double number = cJSON_GetNumberValue(seed);
		if (seed && (!cJSON_IsNumber(seed) || !isfinite(number) || number < 0 ||
			     number > INT_MAX || floor(number) != number))
			return NB_ERR_INVAL;

		cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) =
			view->extra_body_json[0] ? cJSON_Parse(view->extra_body_json)
						 : cJSON_CreateObject();
		if (!cJSON_IsObject(extra))
			return NB_ERR_INVAL;

		if (seed) {
			cJSON_DeleteItemFromObjectCaseSensitive(extra, "seed");
			if (!cJSON_AddNumberToObject(extra, "seed", number))
				return NB_ERR_NOMEM;
		}

		if (background) {
			const char *name = cJSON_GetStringValue(background);
			if (!name || (strcmp(name, "transparent") && strcmp(name, "opaque") &&
				      strcmp(name, "auto")))
				return NB_ERR_INVAL;

			cJSON_DeleteItemFromObjectCaseSensitive(extra, "background");
			if (!cJSON_AddStringToObject(extra, "background", name))
				return NB_ERR_NOMEM;
		}

		if (ratio) {
			if (!cJSON_IsString(ratio))
				return NB_ERR_INVAL;

			cJSON_DeleteItemFromObjectCaseSensitive(extra, "ratio");
			if (!cJSON_AddStringToObject(extra, "ratio", ratio->valuestring))
				return NB_ERR_NOMEM;
		}

		if (resolution) {
			const char *value = cJSON_GetStringValue(resolution);
			if (!value || (strcmp(value, "480p") && strcmp(value, "720p") &&
			    strcmp(value, "1080p") && strcmp(value, "4k")))
				return NB_ERR_INVAL;

			cJSON_DeleteItemFromObjectCaseSensitive(extra, "resolution");
			if (!cJSON_AddStringToObject(extra, "resolution", value))
				return NB_ERR_NOMEM;
		}

		char *text NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(extra);
		return !text ? NB_ERR_NOMEM
			     : nb_str_copy_to(nb_str_from_cstr(text), view->extra_body_json,
					      sizeof(view->extra_body_json));
	}

	return NB_OK;
}

void model_report_usage(const struct model *model, const struct model_usage *usage)
{
	const struct model_usage_sink *sink = model ? model->usage_sink : NULL;
	if (model && model->budget_sink && model->budget_sink->callback && usage)
		model->budget_sink->callback(usage, model->budget_sink->user_data);

	if (sink && sink->callback && usage) {
		struct model_usage tagged = *usage;

		snprintf(tagged.phase, sizeof(tagged.phase), "%s",
			 usage->phase[0] ? usage->phase : "turn");
		sink->callback(&tagged, sink->user_data);
	}
}

static void model_clear_last_error(struct model *self)
{
	if (self) {
		self->last_error[0] = '\0';
		memset(&self->error_info, 0, sizeof(self->error_info));
	}
}

static void model_set_last_error(struct model *self, const char *fmt, ...)
{
	va_list ap;

	if (!self || !fmt)
		return;
	va_start(ap, fmt);
	vsnprintf(self->last_error, sizeof(self->last_error), fmt, ap);
	va_end(ap);
}

struct llm_retry_scope;
static void llm_retry_resumed(struct llm_retry_scope *scope);

struct llm_http_ctx {
	struct llm_retry_scope *retry;
	nb_sse *parser;
	int callback_error;
	long retry_after_seconds;
	nb_buf error_buf;
};

static void llm_http_cleanup(struct llm_http_ctx *ctx)
{
	nb_sse_free(ctx->parser);
	nb_buf_cleanup(&ctx->error_buf);
}

static void llm_stream_move(struct llm_stream_ctx *destination, struct llm_stream_ctx *source)
{
	*destination = *source;
	memset(source, 0, sizeof(*source));
}

static nb_status llm_http_headers(nb_http_call *call, const nb_http_response *response, void *ud,
				  nb_err *err)
{
	struct llm_http_ctx *ctx = ud;
	nb_str value;
	uint64_t seconds;

	(void)call;
	(void)err;
	if (response->status_code >= 200 && response->status_code < 300)
		llm_retry_resumed(ctx->retry);

	if (nb_http_headers_get(response->headers, NB_STR_LIT("Retry-After"), &value) &&
	    nb_http_retry_after(value, (int64_t)time(NULL), &seconds, NULL) == NB_OK)
		ctx->retry_after_seconds = seconds > 86400 ? 86400 : (long)seconds;

	return NB_OK;
}

static nb_status llm_http_cb(nb_http_call *call, nb_str data, void *ud, nb_err *err)
{
	struct llm_http_ctx *hctx = ud;

	(void)call;
	int rc = nb_sse_feed(hctx->parser, data.ptr, data.len, err);
	if (rc == NB_OK && !nb_buf_append_str(&hctx->error_buf, data))
		rc = NB_ERR_NOMEM;

	hctx->callback_error = rc;
	return rc;
}

static char *llm_extract_error(const char *raw)
{
	if (!raw || !*raw)
		return NULL;
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(raw);
	if (!root)
		return NULL;

	const char *message = llm_codec_error_message_borrow(llm_codec_error_borrow(root));
	return message ? strdup(message) : NULL;
}

static int llm_retryable_status(int status)
{
	return status == 408 || status == 429 || status == 500 || status == 502 || status == 503 ||
	       status == 504;
}

static int llm_stream_started(const struct llm_stream_ctx *ctx)
{
	return ctx->emitted || ctx->accumulated.len > 0 || ctx->reasoning.len > 0 ||
	       ctx->tool_call_count > 0;
}

static int llm_retry_delay_seconds(int retry_index)
{
	int seconds = 1 << (retry_index > 3 ? 3 : retry_index);
	return seconds > 8 ? 8 : seconds;
}

unsigned int model_connection_retry_delay_ms(int retry_index)
{
	if (retry_index >= 4)
		return 60000;

	return 5000u << (retry_index > 0 ? (unsigned int)retry_index : 0u);
}

struct llm_retry_scope {
	struct model *model;
	struct model_retry_event event;
	int active;
};

static void llm_retry_notify(struct llm_retry_scope *scope, enum model_retry_phase phase)
{
	const struct model_retry_observer *observer = scope->model->retry_observer;
	scope->event.phase = phase;
	if (observer && observer->notify)
		observer->notify(&scope->event, observer->data);
}

static void llm_retry_resumed(struct llm_retry_scope *scope)
{
	if (scope && scope->active) {
		llm_retry_notify(scope, MODEL_RETRY_END);
		scope->active = 0;
	}
}

static void llm_retry_scope_cleanup(struct llm_retry_scope *scope)
{
	if (scope->active)
		llm_retry_notify(scope, MODEL_RETRY_END);
}

static void llm_record_error(struct model *self, int status, const char *raw, int started,
			     long retry_after_seconds)
{
	struct model_error_info *info = &self->error_info;
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = raw ? cJSON_Parse(raw) : NULL;
	const cJSON *error = llm_codec_error_borrow(json);
	const char *code = llm_codec_error_code_borrow(error);
	memset(info, 0, sizeof(*info));
	info->http_status = status > 0 ? status : 0;
	info->output_started = started;
	info->retry_after_seconds = retry_after_seconds;
	if (code)
		snprintf(info->provider_code, sizeof(info->provider_code), "%s", code);
	if (status < 0)
		info->kind = started ? MODEL_ERROR_INCOMPLETE : MODEL_ERROR_NETWORK;
	else if (status == 401 || status == 403)
		info->kind = MODEL_ERROR_AUTH;
	else if (status == 429)
		info->kind = MODEL_ERROR_RATE_LIMIT;
	else if (status >= 500)
		info->kind = MODEL_ERROR_SERVER;
	else if (status >= 400)
		info->kind = MODEL_ERROR_API;
	if (status == 400 || status == 413) {
		if (llm_codec_error_kind(error) == MODEL_ERROR_CONTEXT)
			info->kind = MODEL_ERROR_CONTEXT;
	}
	if (info->kind == MODEL_ERROR_CONTEXT && started)
		info->kind = MODEL_ERROR_INCOMPLETE;
	info->retryable =
		!started &&
		(status == MORPH_ERR_NETWORK || status == NB_ERR_NETWORK ||
		 status == NB_ERR_NOT_FOUND || status == NB_ERR_IO || status == NB_ERR_PROTOCOL ||
		 status == NB_ERR_TIMEOUT || status == NB_ERR_CONNECTION_RESET ||
		 status == NB_ERR_CONNECTION_REFUSED || llm_retryable_status(status));
	if (status == NB_ERR_CANCELLED || status == NB_ERR_INTERRUPTED)
		info->retryable = 0;
	info->recoverable = started && (status == MORPH_ERR_NETWORK || status == NB_ERR_NETWORK ||
					status == NB_ERR_NOT_FOUND || status == NB_ERR_IO ||
					status == NB_ERR_PROTOCOL || status == NB_ERR_TIMEOUT ||
					status == NB_ERR_CONNECTION_RESET ||
					status == NB_ERR_CONNECTION_REFUSED);
}

static int llm_post_sse_with_retry(struct model *self, const char *operation,
				   const char *usage_phase, const char *url, const char *body,
				   size_t body_len, const char **headers, long timeout,
				   sse_callback cb, llm_stream_callback stream_cb,
				   nb_sse_callback event_cb, int requires_terminal_event,
				   void *user_data, struct llm_stream_ctx *result,
				   char **error_detail)
{
	struct llm_retry_scope progress NB_CLEANUP(llm_retry_scope_cleanup) = {.model = self};
	int connection_attempt = 0;
	int retries = self->retry_count;
	if (retries < 0)
		retries = 0;
	else if (retries > 10)
		retries = 10;
	if (error_detail)
		*error_detail = NULL;

	nb_http_client *http_client NB_CLEANUP(http_client_cleanup) = NULL;
	int open_rc = http_client_open(&self->http, &http_client);
	if (open_rc != NB_OK) {
		llm_record_error(self, open_rc, NULL, 0, 0);
		return open_rc;
	}

	int attempt = 0;
	for (;;) {
		if (progress.active)
			llm_retry_notify(&progress, MODEL_RETRY_CONNECTING);

		struct llm_stream_ctx ctx NB_CLEANUP(llm_stream_cleanup) = {0};
		if (stream_cb)
			llm_stream_init_typed(&ctx, stream_cb, user_data);
		else
			llm_stream_init(&ctx, cb, user_data);

		ctx.logger = self->http.logger;
		snprintf(ctx.usage.phase, sizeof(ctx.usage.phase), "%s",
			 usage_phase ? usage_phase : "turn");
		struct llm_http_ctx hctx NB_CLEANUP(llm_http_cleanup) = {.retry = &progress};
		nb_sse_options parser_options = {0};
		int status = nb_sse_new(&parser_options, &hctx.parser, NULL);
		if (status == NB_OK)
			status = nb_sse_on(hctx.parser, NB_SSE_MESSAGE,
					   event_cb ? event_cb : llm_chat_decode_event, &ctx, NULL,
					   NULL);

		if (status != NB_OK || !nb_buf_reserve(&hctx.error_buf, 4096) ||
		    nb_buf_status(&ctx.accumulated) || nb_buf_status(&ctx.reasoning))
			return status != NB_OK ? status : NB_ERR_NOMEM;

		nb_vec native_headers NB_CLEANUP(nb_vec_cleanup) = {0};
		nb_vec_init(&native_headers, sizeof(nb_http_header));
		status = http_headers_parse(&native_headers, headers, 1);
		nb_http_header content_type = {NB_STR_LIT("Content-Type"),
					       NB_STR_LIT("application/json")};
		if (status == NB_OK && !nb_vec_push_copy(&native_headers, &content_type))
			status = NB_ERR_NOMEM;

		nb_http_header accept = {NB_STR_LIT("Accept"), NB_STR_LIT("text/event-stream")};
		if (status == NB_OK && !nb_vec_push_copy(&native_headers, &accept))
			status = NB_ERR_NOMEM;

		nb_http_request request;
		http_request_init(&request, "POST", url);
		request.body = nb_str_from_parts(body, body_len);
		request.headers = (nb_http_headers){(const nb_http_header *)native_headers.data,
						    native_headers.len};
		request.timeouts.total_ms = 0;
		request.timeouts.idle_ms = http_timeout_ms(timeout);
		nb_http_handler handler = {
			.ctx = &hctx,
			.on_headers = llm_http_headers,
			.on_data = llm_http_cb,
		};
		nb_http_call *call NB_CLEANUP(http_call_cleanup) = NULL;
		if (status == NB_OK)
			status = http_request_run(&self->http, http_client, &request, &handler,
						  &call);

		const nb_http_result *http_result = nb_http_call_result(call);
		if (status == NB_OK)
			status = nb_sse_finish(hctx.parser, NULL);

		if (status == NB_OK && http_result && http_result->response)
			status = http_result->response->status_code;

		int http_status = http_result && http_result->response
					  ? http_result->response->status_code
					  : 0;
		int missing_terminal = 0;

		char *detail NB_CLEANUP(nb_charp_cleanup) = NULL;
		if (status >= 400 && hctx.error_buf.len > 0)
			detail = llm_extract_error(hctx.error_buf.ptr);

		if (status >= 0 && status < 400 && !ctx.terminal_received &&
		    !hctx.callback_error && hctx.error_buf.len > 0) {
			cJSON *json NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_ParseWithOpts(nb_buf_cstr(&hctx.error_buf), NULL, 1);
			const cJSON *error = cJSON_GetObjectItemCaseSensitive(json, "error");
			if (cJSON_IsObject(error) || cJSON_IsString(error)) {
				int rc = llm_codec_stream_error(&ctx, error,
					llm_codec_error_message_borrow(error));
				if (rc != 0) {
					status = rc;
					hctx.callback_error = rc;
				}
			}
		}

		if (status >= 0 && status < 400 && requires_terminal_event &&
		    !hctx.callback_error) {
			if (!ctx.terminal_received) {
				missing_terminal = 1;
				ctx.terminal_error = NB_ERR_PROTOCOL;
				int rc = llm_stream_string_copy(
					&ctx.terminal_detail,
					"Model stream closed before a terminal response event.");
				if (rc != 0)
					ctx.terminal_error = rc;
			}
			if (ctx.terminal_error) {
				status = ctx.terminal_error;
				free(detail);
				detail = nb_charp_steal(&ctx.terminal_detail);
			}
		}

		llm_record_error(self, status, hctx.error_buf.ptr, llm_stream_started(&ctx),
				 hctx.retry_after_seconds);
		if (hctx.callback_error) {
			self->error_info.retryable = 0;
			self->error_info.recoverable = 0;
		}

		if (requires_terminal_event && ctx.terminal_error && http_status < 400 &&
		    !hctx.callback_error) {
			if (ctx.terminal_error == MORPH_ERR_CONTEXT_LIMIT) {
				self->error_info.kind = llm_stream_started(&ctx)
					? MODEL_ERROR_INCOMPLETE : MODEL_ERROR_CONTEXT;
				if (llm_stream_started(&ctx))
					status = MORPH_ERR_API;
			} else {
				self->error_info.kind = ctx.terminal_error == MORPH_ERR_API
					? ctx.terminal_kind : MODEL_ERROR_INCOMPLETE;
			}

			llm_usage_copy(self->error_info.provider_code,
				      sizeof(self->error_info.provider_code), ctx.terminal_code);
			self->error_info.http_status = http_status > 0 ? http_status : 0;
			int interrupted_stream = missing_terminal && status == NB_ERR_PROTOCOL;
			int transient = self->error_info.kind == MODEL_ERROR_RATE_LIMIT ||
				self->error_info.kind == MODEL_ERROR_SERVER;
			self->error_info.retryable = (interrupted_stream || transient) &&
				!llm_stream_started(&ctx) && !hctx.callback_error;
			self->error_info.recoverable = interrupted_stream && llm_stream_started(&ctx);
		}
		if (self->error_info.kind == MODEL_ERROR_CONTEXT) {
			if (error_detail)
				*error_detail = nb_charp_steal(&detail);
			llm_stream_move(result, &ctx);
			return MORPH_ERR_CONTEXT_LIMIT;
		}
		if (http_status > 0)
			connection_attempt = 0;

		int reconnect = self->retry_observer && self->retry_observer->reconnect && retries > 0 &&
			self->error_info.retryable && status < 0 && http_status == 0;
		if (reconnect || (self->error_info.retryable && attempt < retries)) {
			long delay = llm_retry_delay_seconds(attempt);
			if (reconnect) {
				delay = (long)(model_connection_retry_delay_ms(connection_attempt) / 1000u);
			} else if (self->error_info.retry_after_seconds > 0) {
				delay = self->error_info.retry_after_seconds;
			}

			if (reconnect)
				nb_log_write(self->http.logger, NB_LOG_WARN,
					"%s: connection status=%d, reconnecting in %lds", operation,
					status, delay);
			else
				nb_log_write(self->http.logger, NB_LOG_WARN,
					"%s: HTTP %d, retry %d/%d in %lds", operation, status,
					attempt + 1, retries, delay);

			progress.active = 1;
			progress.event.attempt = reconnect
				? (connection_attempt < INT_MAX ? connection_attempt + 1 : INT_MAX)
				: attempt + 1;

			progress.event.limit = retries;
			progress.event.status = status;
			progress.event.delay_ms = (unsigned int)delay * 1000u;
			progress.event.persistent = reconnect;
			llm_retry_notify(&progress, MODEL_RETRY_WAITING);
			int wait_rc = http_wait_cancelable(&self->http, (unsigned int)delay * 1000);
			if (wait_rc < 0) {
				llm_record_error(self, wait_rc, NULL, 0, 0);
				return wait_rc;
			}

			if (reconnect) {
				if (connection_attempt < INT_MAX)
					connection_attempt++;
			} else {
				attempt++;
			}

			continue;
		}
		if (status < 0 || status >= 400)
			nb_log_write(self->http.logger, NB_LOG_WARN,
				     "%s: request stopped, status=%d, output_started=%d, "
				     "retries=%d/%d, reason=%s", operation, status,
				     self->error_info.output_started, attempt, retries,
				     self->error_info.retryable ? "retry budget exhausted" :
				     self->error_info.recoverable
					     ? "partial output requires recovery"
					     : "non-retryable error");

		if (error_detail)
			*error_detail = nb_charp_steal(&detail);
		if (status >= 0 && status < 400 &&
		    (nb_buf_status(&ctx.accumulated) || nb_buf_status(&ctx.reasoning)))
			status = nb_buf_status(&ctx.accumulated) ? nb_buf_status(&ctx.accumulated)
								 : nb_buf_status(&ctx.reasoning);
		llm_stream_move(result, &ctx);
		return status;
	}
}

static int add_system_message(cJSON *messages, const char *system_prompt)
{
	if (!messages || !system_prompt || !*system_prompt)
		return 0;
	cJSON *msg = cJSON_CreateObject();
	if (!msg)
		return NB_ERR_NOMEM;
	cJSON_AddStringToObject(msg, "role", "system");
	cJSON_AddStringToObject(msg, "content", system_prompt);
	cJSON_AddItemToArray(messages, msg);
	return 0;
}

static int llm_chat_with_image(struct model *self, const char *system_prompt, const char *prompt,
			       const char *image_path, const struct model_image_chat_options *opts,
			       sse_callback cb, void *user_data)
{
	int max_tokens;
	int max_dim;
	long timeout;
	const char *detail = opts && opts->detail ? opts->detail : "auto";

	model_clear_last_error(self);
	if (!model_api_key_borrow(self)[0]) {
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR,
			     "llm_chat_with_image: no API key configured");
		if (self) {
			model_clear_last_error(self);
			self->error_info.kind = MODEL_ERROR_CONFIG;
		}
		return nb_err_trace(self ? self->http.logger : NULL, MORPH_ERR_NOT_CONFIGURED,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (!prompt || !*prompt || !image_path || !*image_path)
		return NB_ERR_INVAL;

	if (strcmp(detail, "auto") && strcmp(detail, "low") && strcmp(detail, "high") &&
	    strcmp(detail, "original"))
		return NB_ERR_INVAL;

	max_tokens = opts && opts->max_tokens > 0
			     ? opts->max_tokens
			     : (self->max_tokens > 0 ? self->max_tokens : 4096);
	max_dim = opts && opts->max_dim > 0 ? opts->max_dim : MORPH_IMAGE_MAX_DIMENSION;
	timeout = opts && opts->timeout_seconds > 0
			  ? opts->timeout_seconds
			  : (self->timeout_seconds > 0 ? self->timeout_seconds : 300L);

	char *data_uri NB_CLEANUP(nb_charp_cleanup) = NULL;
	int encode_rc = image_encode_data_uri_copy(image_path, max_dim, &data_uri);
	if (encode_rc < 0) {
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR,
			     "llm_chat_with_image: failed to encode image: %s", image_path);
		model_set_last_error(self, "failed to read or encode image: %s", image_path);
		return nb_err_trace(self ? self->http.logger : NULL, encode_rc,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}

	cJSON *root = cJSON_CreateObject();
	cJSON *messages = cJSON_CreateArray();
	if (!root || !messages) {
		cJSON_Delete(root);
		cJSON_Delete(messages);
		return NB_ERR_NOMEM;
	}
	cJSON_AddStringToObject(root, "model", self->model_id);
	cJSON_AddItemToObject(root, "messages", messages);
	if (add_system_message(messages, system_prompt) < 0) {
		cJSON_Delete(root);
		return NB_ERR_NOMEM;
	}

	cJSON *user = cJSON_CreateObject();
	cJSON *content = cJSON_CreateArray();
	cJSON *text = cJSON_CreateObject();
	cJSON *image = cJSON_CreateObject();
	cJSON *image_url = cJSON_CreateObject();
	if (!user || !content || !text || !image || !image_url) {
		cJSON_Delete(user);
		cJSON_Delete(content);
		cJSON_Delete(text);
		cJSON_Delete(image);
		cJSON_Delete(image_url);
		cJSON_Delete(root);
		return NB_ERR_NOMEM;
	}
	cJSON_AddStringToObject(user, "role", "user");
	cJSON_AddItemToObject(user, "content", content);
	cJSON_AddStringToObject(text, "type", "text");
	cJSON_AddStringToObject(text, "text", prompt);
	cJSON_AddItemToArray(content, text);

	cJSON_AddStringToObject(image, "type", "image_url");
	cJSON *uri_value = cJSON_CreateString(data_uri);
	if (uri_value)
		nb_charp_cleanup(&data_uri);
	if (!uri_value || !cJSON_AddItemToObject(image_url, "url", uri_value)) {
		cJSON_Delete(uri_value);
		cJSON_Delete(image_url);
		cJSON_Delete(image);
		cJSON_Delete(user);
		cJSON_Delete(root);
		return nb_err_trace(self ? self->http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	cJSON_AddItemToObject(image, "image_url", image_url);
	cJSON_AddItemToArray(content, image);
	cJSON_AddItemToArray(messages, user);
	if (!cJSON_AddStringToObject(image_url, "detail", detail)) {
		cJSON_Delete(root);
		return NB_ERR_NOMEM;
	}

	cJSON_AddBoolToObject(root, "stream", 1);
	{
		cJSON *stream_opts = cJSON_CreateObject();
		if (stream_opts) {
			cJSON_AddBoolToObject(stream_opts, "include_usage", 1);
			cJSON_AddItemToObject(root, "stream_options", stream_opts);
		}
	}
	cJSON_AddNumberToObject(root, "max_tokens", max_tokens);
	int extra_rc =
		llm_codec_add_options(self ? self->http.logger : NULL, root, self->extra_body_json);
	if (extra_rc < 0) {
		cJSON_Delete(root);
		return extra_rc;
	}

	char *body NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(root);
	cJSON_Delete(root);
	if (!body)
		return NB_ERR_NOMEM;

	size_t body_len = strlen(body);
	size_t clean_len = nb_utf8_sanitize_into(body, body, body_len);
	body[clean_len] = '\0';
	body_len = clean_len;

	char url[512];
	snprintf(url, sizeof(url), "%s/chat/completions", self->api_base);

	nb_buf auth_header NB_CLEANUP(nb_buf_cleanup) = {0};
	int auth_rc = model_authorization_header_create(self, &auth_header);
	if (auth_rc != 0)
		return auth_rc;
	const char *extra_headers[] = {nb_buf_cstr(&auth_header)};

	nb_log_write(self ? self->http.logger : NULL, NB_LOG_DEBUG,
		     "llm_chat_with_image: sending SSE request to %s, timeout=%lds, max_tokens=%d, "
		     "max_dim=%d, detail=%s, body=%zu",
		     url, timeout, max_tokens, max_dim, detail, body_len);
	struct llm_stream_ctx ctx NB_CLEANUP(llm_stream_cleanup) = {0};
	char *error_detail NB_CLEANUP(nb_charp_cleanup) = NULL;
	int status = llm_post_sse_with_retry(self, "llm_chat_with_image", NULL, url, body, body_len,
					     extra_headers, timeout, cb, NULL, NULL, 1, user_data,
					     &ctx, &error_detail);
	nb_log_write(self ? self->http.logger : NULL, NB_LOG_DEBUG,
		     "llm_chat_with_image: SSE request done, status=%d", status);

	if (status < 0) {
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR,
			     "llm_chat_with_image: SSE request failed: %d", status);
		model_set_last_error(
			self, "HTTP/SSE request failed: %s",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, status));
		return status;
	}
	if (status >= 400) {
		if (error_detail) {
			nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR,
				     "llm_chat_with_image: API returned HTTP %d: %s", status,
				     error_detail);
			model_set_last_error(self, "HTTP %d: %s", status, error_detail);
		} else {
			nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR,
				     "llm_chat_with_image: API returned HTTP %d", status);
			model_set_last_error(self, "HTTP %d from %s", status, self->api_base);
		}
		return nb_err_trace(self ? self->http.logger : NULL, MORPH_ERR_API,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}

	llm_usage_report(self, &ctx, body_len);
	return status;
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

	if (!out || msg_count < 0 || tool_count < 0 || (msg_count && !messages) ||
	    (tool_count && !tools))
		return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_INVAL,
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
		return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (!cJSON_AddItemToObject(root, codec->input_key, input)) {
		cJSON_Delete(input);
		cJSON_Delete(definitions);
		cJSON_Delete(root);
		return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (!cJSON_AddItemToObject(root, "tools", definitions)) {
		cJSON_Delete(definitions);
		cJSON_Delete(root);
		return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (codec->system_key && system_prompt && *system_prompt &&
	    !cJSON_AddStringToObject(root, codec->system_key, system_prompt)) {
		cJSON_Delete(root);
		return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_NOMEM,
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

	if (!count || !tokens || msg_count < 0 || tool_count < 0 || (msg_count && !messages) ||
	    (tool_count && !tools))
		return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_INVAL,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	input = codec->input(model, system_prompt, messages, msg_count);
	if (!input)
		return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_NOMEM,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	total = 16 + input_text_tokens(input, count, user_data);
	cJSON_Delete(input);
	if (codec->system_key && system_prompt && system_prompt[0])
		total += count(system_prompt, user_data);
	if (tool_count > 0) {
		wire_tools = codec->tools(tools, tool_count);
		if (!wire_tools)
			return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_NOMEM,
					    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
					    __LINE__);
		/* Schema keys and constraints are part of the model-visible definition. */
		json = cJSON_PrintUnformatted(wire_tools);
		cJSON_Delete(wire_tools);
		if (!json)
			return nb_err_trace(model ? model->http.logger : NULL, NB_ERR_NOMEM,
					    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
					    __LINE__);
		total += count(json, user_data);
		cJSON_free(json);
	}
	*tokens = total > INT_MAX ? INT_MAX : (int)total;
	return 0;
}

static int llm_chat_with_tools_impl(struct model *self, const char *system_prompt,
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

	if (!self || !response)
		return NB_ERR_INVAL;
	if (response->content || response->reasoning_content || response->tool_calls ||
	    response->tool_call_count)
		return NB_ERR_EXISTS;
	model_clear_last_error(self);
	if (!model_api_key_borrow(self)[0]) {
		self->error_info.kind = MODEL_ERROR_CONFIG;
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
	struct model configuration = *self;
	if (opts && opts->max_tokens > 0)
		configuration.max_tokens = opts->max_tokens;

	codec->configure(&configuration, root, tool_count);
	rc = llm_codec_add_options(self->http.logger, root, self->extra_body_json);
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

static int llm_chat(struct model *self, const char *system_prompt, const char **messages, int n,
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
		self->error_info.kind = MODEL_ERROR_INCOMPLETE;
		model_set_last_error(self,
				     "Text-only model request returned unexpected tool calls.");
		return NB_ERR_PROTOCOL;
	}

	return rc;
}

static int llm_chat_with_tools(struct model *self, const char *system_prompt,
			       struct chat_message *messages, int msg_count,
			       struct tool_desc *tools, int tool_count,
			       struct chat_response *response, sse_callback thought_cb,
			       void *thought_ud)
{
	return llm_chat_with_tools_impl(self, system_prompt, messages, msg_count, tools, tool_count,
					response, thought_cb, NULL, thought_ud, NULL);
}

static int llm_chat_with_tools_stream(struct model *self, const char *system_prompt,
				      struct chat_message *messages, int msg_count,
				      struct tool_desc *tools, int tool_count,
				      struct chat_response *response, llm_stream_callback stream_cb,
				      void *stream_ud)
{
	return llm_chat_with_tools_impl(self, system_prompt, messages, msg_count, tools, tool_count,
					response, NULL, stream_cb, stream_ud, NULL);
}

static int llm_generate(struct model *self, const char *prompt, const char *out_path)
{
	if (!self || !prompt)
		return NB_ERR_INVAL;

	const char *messages[] = {prompt};
	char *body NB_CLEANUP(cJSON_FreeTextOwner) = NULL;
	size_t body_len = 0;
	int rc = llm_chat_body_create(self ? self->http.logger : NULL, self->model_id, NULL,
				      messages, 1, self->max_tokens, 0, self->extra_body_json, NULL,
				      0, &body, &body_len);
	if (rc < 0) {
		return rc;
	}

	nb_buf resp_body NB_CLEANUP(nb_buf_cleanup) = {0};
	char url[512];
	snprintf(url, sizeof(url), "%s/chat/completions", self->api_base);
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
	http_request.body = nb_str_from_parts(body, body_len);
	http_request.headers =
		(nb_http_headers){(const nb_http_header *)native_headers.data, native_headers.len};
	if (rc == NB_OK)
		rc = http_client_open(&self->http, &http_client);

	if (rc == NB_OK)
		rc = http_request_run(&self->http, http_client, &http_request, NULL, &http_call);

	const nb_http_result *http_result = nb_http_call_result(http_call);
	const nb_http_response *resp = http_result ? http_result->response : NULL;
	if (rc == NB_OK)
		rc = nb_http_call_take_body(http_call, &resp_body, NULL);

	if (rc < 0) {
		return rc;
	}

	if (resp->status_code != 200) {
		nb_log_write(self ? self->http.logger : NULL, NB_LOG_ERROR,
			     "llm_generate: API returned %d", resp->status_code);
		return nb_err_trace(self ? self->http.logger : NULL, MORPH_ERR_API,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}

	rc = 0;
	if (out_path)
		rc = nb_file_write_all(out_path, nb_buf_cstr(&resp_body), resp_body.len, NULL);
	return rc;
}

static void llm_destroy(struct model *self)
{
	if (self) {
		free(self->api_key_owned);
		free(self);
	}
}

static void llm_owner_cleanup(struct model **owner)
{
	if (!owner)
		return;
	llm_destroy(*owner);
	*owner = NULL;
}

static struct model *llm_owner_steal(struct model **owner)
{
	struct model *model = *owner;

	*owner = NULL;
	return model;
}

struct model *model_llm_create(struct nb_log *logger, const char *provider, const char *model_id,
			       const char *api_base, const char *api_key)
{
	struct model *m NB_CLEANUP(llm_owner_cleanup) = calloc(1, sizeof(*m));
	if (!m)
		return NULL;
	m->http.logger = logger;
	strncpy(m->provider, provider ? provider : "openai", sizeof(m->provider) - 1);
	strncpy(m->adapter, llm_adapter_infer(provider), sizeof(m->adapter) - 1);
	strncpy(m->model_id, model_id ? model_id : "gpt-4o", sizeof(m->model_id) - 1);
	if (api_base)
		strncpy(m->api_base, api_base, sizeof(m->api_base) - 1);
	else
		strncpy(m->api_base, "https://api.openai.com/v1", sizeof(m->api_base) - 1);
	if (api_key && strlen(api_key) >= sizeof(m->api_key)) {
		m->api_key_owned = strdup(api_key);
		if (!m->api_key_owned)
			return NULL;
	} else if (api_key) {
		memcpy(m->api_key, api_key, strlen(api_key) + 1);
	}
	m->context_limit = 128000;
	m->max_tokens = 4096;
	m->timeout_seconds = 0;
	m->retry_count = 3;
	m->chat = llm_chat;
	m->chat_with_tools = llm_chat_with_tools;
	m->chat_with_tools_stream = llm_chat_with_tools_stream;
	m->chat_with_image = llm_chat_with_image;
	m->generate = llm_generate;
	m->destroy = llm_destroy;
	return llm_owner_steal(&m);
}

struct model *model_llm_clone(const struct model *source, struct nb_log *logger)
{
	struct model *copy;

	if (!source)
		return NULL;
	copy = model_llm_create(logger, source->provider, source->model_id, source->api_base,
				model_api_key_borrow(source));
	if (!copy)
		return NULL;
	memcpy(copy->name, source->name, sizeof(copy->name));
	memcpy(copy->adapter, source->adapter, sizeof(copy->adapter));
	memcpy(copy->extra_body_json, source->extra_body_json, sizeof(copy->extra_body_json));
	copy->context_limit = source->context_limit;
	copy->max_tokens = source->max_tokens;
	copy->timeout_seconds = source->timeout_seconds;
	copy->retry_count = source->retry_count;
	copy->connect_timeout_seconds = source->connect_timeout_seconds;
	copy->references = source->references;
	copy->idle_timeout_seconds = source->idle_timeout_seconds;
	copy->poll_interval_seconds = source->poll_interval_seconds;
	copy->poll_idle_timeout_seconds = source->poll_idle_timeout_seconds;
	copy->poll_timeout_seconds = source->poll_timeout_seconds;
	return copy;
}

int model_llm_set_reasoning_effort(struct model *model, const char *effort)
{
	if (!model || !effort || !*effort)
		return NB_ERR_INVAL;
	cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) = model->extra_body_json[0]
							     ? cJSON_Parse(model->extra_body_json)
							     : cJSON_CreateObject();
	if (!cJSON_IsObject(extra))
		return MORPH_ERR_CONFIG;
	cJSON_DeleteItemFromObjectCaseSensitive(extra, "reasoning_effort");
	const struct llm_adapter *adapter = llm_adapter_borrow(model);
	if (adapter->responses_api) {
		cJSON *reasoning = cJSON_GetObjectItemCaseSensitive(extra, "reasoning");
		if (!reasoning)
			reasoning = cJSON_AddObjectToObject(extra, "reasoning");
		if (!cJSON_IsObject(reasoning))
			return MORPH_ERR_CONFIG;
		cJSON_DeleteItemFromObjectCaseSensitive(reasoning, "effort");
		if (!cJSON_AddStringToObject(reasoning, "effort", effort))
			return NB_ERR_NOMEM;
	} else if (!cJSON_AddStringToObject(extra, "reasoning_effort", effort)) {
		return NB_ERR_NOMEM;
	}
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(extra);
	if (!json)
		return NB_ERR_NOMEM;
	if (strlen(json) >= sizeof(model->extra_body_json))
		return NB_ERR_TOO_BIG;
	strcpy(model->extra_body_json, json);
	return 0;
}

void model_destroy(struct model *m)
{
	if (m && m->destroy)
		m->destroy(m);
}

void chat_response_free(struct chat_response *resp)
{
	if (!resp)
		return;
	free(resp->content);
	resp->content = NULL;
	free(resp->reasoning_content);
	resp->reasoning_content = NULL;
	for (int i = 0; i < resp->tool_call_count; i++)
		tool_call_cleanup(&resp->tool_calls[i]);
	free(resp->tool_calls);
	resp->tool_calls = NULL;
	resp->tool_call_count = 0;
}

void chat_message_cleanup(struct chat_message *msg)
{
	if (!msg)
		return;
	free(msg->role);
	free(msg->content);
	free(msg->tool_call_id);
	free(msg->reasoning_content);
	cJSON_Delete(msg->content_parts);
	for (int i = 0; i < msg->tool_call_count; i++)
		tool_call_cleanup(&msg->tool_calls[i]);
	free(msg->tool_calls);
	memset(msg, 0, sizeof(*msg));
}

void tool_call_cleanup(struct tool_call *tc)
{
	if (!tc)
		return;
	free(tc->id);
	free(tc->tool_call_id);
	free(tc->name);
	free(tc->provider_item_id);
	free(tc->arguments);
	memset(tc, 0, sizeof(*tc));
}

int tool_call_clone(const struct tool_call *source, struct tool_call *out)
{
	if (!source || !out || source == out)
		return NB_ERR_INVAL;
	if (out->id || out->tool_call_id || out->name || out->provider_item_id || out->arguments)
		return NB_ERR_EXISTS;
	struct tool_call copy NB_CLEANUP(tool_call_cleanup) = {0};
	const char *values[] = {source->id, source->tool_call_id, source->name,
				 source->provider_item_id, source->arguments};
	char **slots[] = {&copy.id, &copy.tool_call_id, &copy.name,
			  &copy.provider_item_id, &copy.arguments};

	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		if (values[i]) {
			*slots[i] = strdup(values[i]);
			if (!*slots[i])
				return NB_ERR_NOMEM;
		}
	}
	copy.input_kind = source->input_kind;
	*out = copy;
	memset(&copy, 0, sizeof(copy));
	return 0;
}

int chat_message_clone(const struct chat_message *source, struct chat_message *out)
{
	if (!source || !out || source == out || source->tool_call_count < 0 ||
	    (source->tool_call_count && !source->tool_calls))
		return NB_ERR_INVAL;
	if (out->role || out->content || out->tool_call_id || out->tool_calls ||
	    out->reasoning_content || out->tool_call_count || out->content_parts)
		return NB_ERR_EXISTS;
	struct chat_message copy NB_CLEANUP(chat_message_cleanup) = {0};
	const char *values[] = {source->role, source->content, source->tool_call_id,
				source->reasoning_content};
	char **slots[] = {&copy.role, &copy.content, &copy.tool_call_id, &copy.reasoning_content};
	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		if (values[i]) {
			*slots[i] = strdup(values[i]);
			if (!*slots[i])
				return NB_ERR_NOMEM;
		}
	}
	if ((size_t)source->tool_call_count > SIZE_MAX / sizeof(*copy.tool_calls))
		return NB_ERR_RANGE;
	if (source->tool_call_count) {
		copy.tool_calls = calloc((size_t)source->tool_call_count, sizeof(*copy.tool_calls));
		if (!copy.tool_calls)
			return NB_ERR_NOMEM;
		copy.tool_call_count = source->tool_call_count;
		for (int i = 0; i < copy.tool_call_count; i++) {
			int rc = tool_call_clone(&source->tool_calls[i], &copy.tool_calls[i]);
			if (rc != 0)
				return rc;
		}
	}
	copy.is_context_summary = source->is_context_summary;
	if (source->content_parts) {
		copy.content_parts = cJSON_Duplicate(source->content_parts, 1);
		if (!copy.content_parts)
			return NB_ERR_NOMEM;
	}

	*out = copy;
	memset(&copy, 0, sizeof(copy));
	return 0;
}
