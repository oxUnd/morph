#ifndef MORPH_MODEL_H
#define MORPH_MODEL_H

struct nb_log;
#ifdef __cplusplus
extern "C" {
#endif

#include "tool_failure.h"
#include "http/request.h"
#include "tool_descriptor.h"
#include "cJSON.h"
#include "models/reference_limits.h"
#include <stdint.h>

#ifndef MORPH_MODEL_EXTRA_BODY_MAX
#define MORPH_MODEL_EXTRA_BODY_MAX 8192
#endif

typedef int (*sse_callback)(const char *token, void *user_data);

enum llm_stream_kind {
	LLM_STREAM_CONTENT,
	LLM_STREAM_REASONING,
};

typedef int (*llm_stream_callback)(enum llm_stream_kind kind, const char *token, void *user_data);

struct model_usage {
	char provider[64];
	char model[128];
	char kind[32];
	char phase[32];
	char response_id[128];
	char system_fingerprint[128];
	char finish_reason[64];
	char usage_source[32];
	int64_t created;
	int64_t input_tokens;
	int64_t output_tokens;
	int64_t total_tokens;
	int64_t cached_tokens;
	int64_t reasoning_tokens;
	int64_t audio_tokens;
	int64_t image_tokens;
	int64_t image_units;
	int64_t video_seconds;
	/* Provider-reported generation duration; retained in usage metadata. */
	int64_t audio_duration_ms;
};

typedef void (*model_usage_callback)(const struct model_usage *usage, void *user_data);

struct model_usage_sink {
	model_usage_callback callback;
	void *user_data;
};

enum model_error_kind {
	MODEL_ERROR_NONE,
	MODEL_ERROR_NETWORK,
	MODEL_ERROR_CONTEXT,
	MODEL_ERROR_RATE_LIMIT,
	MODEL_ERROR_AUTH,
	MODEL_ERROR_CONFIG,
	MODEL_ERROR_SERVER,
	MODEL_ERROR_INCOMPLETE,
	MODEL_ERROR_API,
};

struct model_error_info {
	enum model_error_kind kind;
	int http_status;
	char provider_code[96];
	long retry_after_seconds;
	int output_started;
	int retryable;
	/* A partial transport response may be continued by the agent. */
	int recoverable;
};

enum model_retry_phase {
	MODEL_RETRY_WAITING,
	MODEL_RETRY_CONNECTING,
	MODEL_RETRY_END,
};

struct model_retry_event {
	enum model_retry_phase phase;
	int attempt;
	int limit;
	int status;
	unsigned int delay_ms;
	int persistent;
};

/* Request-scoped observer; clones do not inherit callbacks or reconnect authority. */
struct model_retry_observer {
	void (*notify)(const struct model_retry_event *, void *data);
	void *data;
	int reconnect;
};

unsigned int model_connection_retry_delay_ms(int retry_index);

struct model_chat_options;
struct model_image_chat_options;
struct chat_message;
struct chat_response;

/* One invocation borrows its transport controls and observers. None of
 * these pointers are owned or copied into a cloned configuration. */
struct model_request_context {
	const struct model_retry_observer *retry_observer;
	struct http_control http;
	/* Borrowed for the model lifetime; shared only within its owning runtime. */
	struct model_usage_sink *usage_sink;
	/* Independent runtime budget observer; never replaces billing. */
	struct model_usage_sink *budget_sink;
};

struct model_result {
	struct tool_failure failure;
	char last_error[512];
	struct model_error_info error_info;
};

/* Configuration and dispatch live on the client. Each request view owns
 * its overrides and outcome while borrowing the client's credentials. */
struct model {
	struct model_request_context request;
	struct model_result result;
	char name[64];
	char provider[64];
	char adapter[64];
	char api_base[256];
	char api_key[256];
	/* Full credentials that exceed inline storage. Request views borrow this owner. */
	char *api_key_owned;
	const char *api_key_borrowed;
	char model_id[128];
	char extra_body_json[MORPH_MODEL_EXTRA_BODY_MAX];
	int context_limit;
	int max_tokens;
	long timeout_seconds;
	int retry_count;
	int connect_timeout_seconds;
	int idle_timeout_seconds;
	struct reference_options references;
	int poll_interval_seconds;
	int poll_idle_timeout_seconds;
	int poll_timeout_seconds;
	void *handle;
	int (*chat)(struct model *self, const char *system_prompt, const char **messages, int n,
		    const struct model_chat_options *opts, sse_callback cb, void *user_data);
	int (*chat_with_tools)(struct model *self, const char *system_prompt,
			       struct chat_message *messages, int msg_count,
			       struct tool_desc *tools, int tool_count,
			       struct chat_response *response, sse_callback thought_cb,
			       void *thought_ud);
	int (*chat_with_tools_stream)(struct model *self, const char *system_prompt,
				      struct chat_message *messages, int msg_count,
				      struct tool_desc *tools, int tool_count,
				      struct chat_response *response, llm_stream_callback stream_cb,
				      void *stream_ud);
	int (*chat_with_image)(struct model *self, const char *system_prompt, const char *prompt,
			       const char *image_path, const struct model_image_chat_options *opts,
			       sse_callback cb, void *user_data);
	int (*generate)(struct model *self, const char *prompt, const char *out_path);
	void (*destroy)(struct model *self);
};

void model_destroy(struct model *m);
/* Initialize a request view in caller storage. Resources and callback state are
 * borrowed from source/control and must survive the request. The returned
 * pointer aliases storage; never pass this view to model_destroy(). */
struct model *model_request_view_init(const struct model *source,
				      const struct http_control *control, struct model *storage);
int model_media_id_borrow(const cJSON *value, const char **out);
int model_media_id_set(struct model *view, const char *id);
/* Applies bounded public media overrides to a request view, never its source. */
int model_media_options_apply(struct model *view, const cJSON *parameters);
void model_report_usage(const struct model *model, const struct model_usage *usage);
const char *model_api_key_borrow(const struct model *model);
/* Empty output required; creates an independently owned complete HTTP header. */
int model_authorization_header_create(const struct model *model, nb_buf *header);


#ifdef __cplusplus
}
#endif

#endif
