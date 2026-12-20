#ifndef LLM_H
#define LLM_H

#include "models/model.h"

#ifdef __cplusplus
extern "C" {
#endif

struct tool_call {
	/* Owned by responses/clones; borrowed views must not be cleaned up. */
	char *id;
	char *tool_call_id;
	char *name;
	char *provider_item_id;
	char *arguments;
	enum tool_input_kind input_kind;
};

struct chat_message {
	/* Clone results own these fields. Model input views borrow them for the call;
	 * only an owned message may be passed to chat_message_cleanup(). */
	char *role;
	char *content;
	char *tool_call_id;
	struct tool_call *tool_calls;
	int tool_call_count;
	char *reasoning_content;
	/* Synthetic context references may need a different wire role per adapter. */
	int is_context_summary;
	/* Optional owned multimodal blocks: text, image and audio. */
	cJSON *content_parts;
};

struct chat_response {
	/* Owns every pointer field, including optional provider-error details. */
	char *content;
	struct tool_call *tool_calls;
	int tool_call_count;
	struct model_usage usage;
	char *reasoning_content;
};

struct model_chat_options {
	int max_tokens;
	long timeout_seconds;
	const char *usage_phase;
	/* Adapter-specific reasoning override, scoped to this request. */
	int disable_thinking;
	struct model_usage *usage;
};

struct model_image_chat_options {
	int max_tokens;
	long timeout_seconds;
	/* Local upload size cap; zero preserves dimensions within image safety limits. */
	int max_dim;
	/* Borrowed API detail hint: auto (default), low, high or original.
	 * Original requires support from the configured vision model. */
	const char *detail;
};

/* Local estimate over the selected adapter's serialized input. This is not
 * provider usage: tokenizer differences and framing require a safety margin. */
typedef int (*model_token_counter)(const char *text, void *user_data);
int model_estimate_input_tokens(const struct model *model, const char *system_prompt,
				const struct chat_message *messages, int msg_count,
				const struct tool_desc *tools, int tool_count,
				model_token_counter count, void *user_data, int *tokens);
/* Adapter-normalized model input, without transport headers or generation options.
 * Caller owns the JSON. Used by local request inspection, not model tools. */
int model_input_snapshot_create(const struct model *model, const char *system_prompt,
				const struct chat_message *messages, int msg_count,
				const struct tool_desc *tools, int tool_count, cJSON **out);

struct model *model_llm_create(struct nb_log *logger, const char *provider, const char *model_id,
			       const char *api_base, const char *api_key);
/* Independent configured LLM; request cancellation, errors and usage are reset. */
struct model *model_llm_clone(const struct model *source, struct nb_log *logger);
int model_llm_set_reasoning_effort(struct model *model, const char *effort);
/* Each clone owns its fields; destination must be zero-initialized. */
int tool_call_clone(const struct tool_call *source, struct tool_call *out);
int chat_message_clone(const struct chat_message *source, struct chat_message *out);
void chat_response_free(struct chat_response *resp);
void chat_message_cleanup(struct chat_message *msg);
void tool_call_cleanup(struct tool_call *tc);

#ifdef __cplusplus
}
#endif

#endif
