#ifndef MORPH_LLM_INTERNAL_H
#define MORPH_LLM_INTERNAL_H

#include "models/llm.h"
#include "stream.h"
#include <nb/sse.h>

int llm_post_sse_with_retry(struct model *self, const char *operation,
				   const char *usage_phase, const char *url, const char *body,
				   size_t body_len, const char **headers, long timeout,
				   sse_callback cb, llm_stream_callback stream_cb,
				   nb_sse_callback event_cb, int requires_terminal_event,
				   void *user_data, struct llm_stream_ctx *result,
				   char **error_detail);
int llm_chat_with_tools_impl(struct model *self, const char *system_prompt,
				    struct chat_message *messages, int msg_count,
				    struct tool_desc *tools, int tool_count,
				    struct chat_response *response, sse_callback thought_cb,
				    llm_stream_callback stream_cb, void *stream_ud,
				    const struct model_chat_options *opts);
int llm_chat(struct model *self, const char *system_prompt, const char **messages, int n,
		    const struct model_chat_options *opts, sse_callback cb, void *user_data);
int llm_chat_with_tools(struct model *self, const char *system_prompt,
			       struct chat_message *messages, int msg_count,
			       struct tool_desc *tools, int tool_count,
			       struct chat_response *response, sse_callback thought_cb,
			       void *thought_ud);
int llm_chat_with_tools_stream(struct model *self, const char *system_prompt,
				      struct chat_message *messages, int msg_count,
				      struct tool_desc *tools, int tool_count,
				      struct chat_response *response, llm_stream_callback stream_cb,
				      void *stream_ud);
int llm_chat_with_image(struct model *self, const char *system_prompt, const char *prompt,
			       const char *image_path, const struct model_image_chat_options *opts,
			       sse_callback cb, void *user_data);
int llm_generate(struct model *self, const char *prompt, const char *out_path);
void model_clear_last_error(struct model *self);
void model_set_last_error(struct model *self, const char *fmt, ...);

#endif
