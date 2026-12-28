#ifndef MORPH_FCGI_CANVAS_ACTIONS_H
#define MORPH_FCGI_CANVAS_ACTIONS_H
#include "cJSON.h"
#include <stdbool.h>
struct canvas_tool_binding;
struct tool_runtime_context;
int canvas_actions_invalidate(cJSON *document, const char *id, bool self);
int canvas_actions_schema_copy(bool create, char **out);
int canvas_actions_prepare(const struct canvas_tool_binding *binding, const char *session,
			   const char *actor, const char *before, const cJSON *operations,
			   const struct tool_runtime_context *runtime, char **document,
			   cJSON **changes, int *failed_operation);
#endif
