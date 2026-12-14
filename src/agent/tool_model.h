#ifndef MORPH_AGENT_TOOL_MODEL_H
#define MORPH_AGENT_TOOL_MODEL_H

#include "models/llm.h"

struct tool_runtime_context;

struct tool_model_request {
	struct model view;
	struct model *owned;
	struct model *model;
};

/* Require both the session choice and the active text client to match. */
int tool_model_check_text(const struct tool_runtime_context *runtime, const char *key);
void tool_model_request_cleanup(struct tool_model_request *request);
int tool_model_request_init(struct tool_model_request *request, const char *type,
	const cJSON *parameters, const struct tool_runtime_context *runtime,
	const struct model *fallback);

#endif
