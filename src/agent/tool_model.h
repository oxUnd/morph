#ifndef MORPH_AGENT_TOOL_MODEL_H
#define MORPH_AGENT_TOOL_MODEL_H

#include "models/llm.h"

#define MODEL_KEY_SCHEMA                                                                 \
	"\"model_key\":{\"type\":\"string\",\"maxLength\":63,"                                   \
	"\"description\":\"Configured media alias; empty selects configured default, omitted keeps " \
	"current model\"},"
#define MODEL_MEDIA_OPTIONS_SCHEMA MODEL_KEY_SCHEMA \
	"\"model\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":127,"                        \
	"\"description\":\"Model on the configured provider; does not change defaults\"},"
#define MODEL_IMAGE_OPTIONS_SCHEMA                                                                 \
	MODEL_KEY_SCHEMA \
	"\"seed\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":2147483647,"                     \
	"\"description\":\"Reproducible seed; requires the Volcengine image adapter\"},"           \
	"\"background\":{\"type\":\"string\",\"enum\":[\"auto\",\"opaque\",\"transparent\"],"      \
	"\"description\":\"Background transparency; requires a supported GPT image model\"},"

struct tool_runtime_context;
struct tool_target;

struct tool_model_request {
	struct model view;
	struct model *owned;
	struct model *model;
};

int tool_model_endpoint(const struct tool_runtime_context *runtime, const char *name,
			const cJSON *input, struct tool_target *target);

/* Require both the session choice and the active text client to match. */
int tool_model_check_text(const struct tool_runtime_context *runtime, const char *key);
void tool_model_request_cleanup(struct tool_model_request *request);
int tool_model_request_init(struct tool_model_request *request, const char *type,
	const cJSON *parameters, const struct tool_runtime_context *runtime,
	const struct model *fallback);

#endif
