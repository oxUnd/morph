#ifndef MORPH_RUNTIME_EXTENSION_HOST_H
#define MORPH_RUNTIME_EXTENSION_HOST_H

#include <stdbool.h>

struct tool_result;
struct tool_runtime_context;
int runtime_video_validate(void *data, const char *name, const char *input,
			   const struct tool_runtime_context *runtime, bool authorized);

/* Registry callback. user_data is the borrowed loaded extension. */
int runtime_extension_exec(const char *args_json, struct tool_result *result,
			   void *user_data);

#endif
