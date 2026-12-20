#include "internal.h"
#include "codec.h"
#include "chat_codec.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/log.h>
#include <nb/utf8.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <limits.h>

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
	/* Keep a bounded diagnostic prefix, including JSON errors on HTTP 200. */
	const size_t maximum = 64U * 1024U;
	size_t room = maximum - hctx->error_buf.len;
	if (rc == NB_OK && room && !nb_buf_append(&hctx->error_buf, data.ptr,
						   data.len < room ? data.len : room))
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
	const struct model_retry_observer *observer = scope->model->request.retry_observer;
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
	struct model_error_info *info = &self->result.error_info;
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

int llm_post_sse_with_retry(struct model *self, const char *operation,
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
	int open_rc = http_client_open(&self->request.http, &http_client);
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

		ctx.logger = self->request.http.logger;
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
			status = http_request_run(&self->request.http, http_client, &request, &handler,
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
			self->result.error_info.retryable = 0;
			self->result.error_info.recoverable = 0;
		}

		if (requires_terminal_event && ctx.terminal_error && http_status < 400 &&
		    !hctx.callback_error) {
			if (ctx.terminal_error == MORPH_ERR_CONTEXT_LIMIT) {
				self->result.error_info.kind = llm_stream_started(&ctx)
					? MODEL_ERROR_INCOMPLETE : MODEL_ERROR_CONTEXT;
				if (llm_stream_started(&ctx))
					status = MORPH_ERR_API;
			} else {
				self->result.error_info.kind = ctx.terminal_error == MORPH_ERR_API
					? ctx.terminal_kind : MODEL_ERROR_INCOMPLETE;
			}

			llm_usage_copy(self->result.error_info.provider_code,
				      sizeof(self->result.error_info.provider_code), ctx.terminal_code);
			self->result.error_info.http_status = http_status > 0 ? http_status : 0;
			int interrupted_stream = missing_terminal && status == NB_ERR_PROTOCOL;
			int transient = self->result.error_info.kind == MODEL_ERROR_RATE_LIMIT ||
				self->result.error_info.kind == MODEL_ERROR_SERVER;
			self->result.error_info.retryable = (interrupted_stream || transient) &&
				!llm_stream_started(&ctx) && !hctx.callback_error;
			self->result.error_info.recoverable = interrupted_stream && llm_stream_started(&ctx);
		}
		if (self->result.error_info.kind == MODEL_ERROR_CONTEXT) {
			if (error_detail)
				*error_detail = nb_charp_steal(&detail);
			llm_stream_move(result, &ctx);
			return MORPH_ERR_CONTEXT_LIMIT;
		}
		if (http_status > 0)
			connection_attempt = 0;

		const struct model_retry_observer *observer = self->request.retry_observer;
		int reconnect = observer && observer->reconnect && retries > 0 &&
			self->result.error_info.retryable && status < 0 && http_status == 0;
		if (reconnect || (self->result.error_info.retryable && attempt < retries)) {
			long delay = llm_retry_delay_seconds(attempt);
			if (reconnect) {
				delay = (long)(model_connection_retry_delay_ms(connection_attempt) / 1000u);
			} else if (self->result.error_info.retry_after_seconds > 0) {
				delay = self->result.error_info.retry_after_seconds;
			}

			if (reconnect)
				nb_log_write(self->request.http.logger, NB_LOG_WARN,
					"%s: connection status=%d, reconnecting in %lds", operation,
					status, delay);
			else
				nb_log_write(self->request.http.logger, NB_LOG_WARN,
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
			int wait_rc = http_wait_cancelable(&self->request.http, (unsigned int)delay * 1000);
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
			nb_log_write(self->request.http.logger, NB_LOG_WARN,
				     "%s: request stopped, status=%d, output_started=%d, "
				     "retries=%d/%d, reason=%s", operation, status,
				     self->result.error_info.output_started, attempt, retries,
				     self->result.error_info.retryable ? "retry budget exhausted" :
				     self->result.error_info.recoverable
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
