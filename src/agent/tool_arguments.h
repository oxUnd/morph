#ifndef MORPH_TOOL_ARGUMENTS_H
#define MORPH_TOOL_ARGUMENTS_H

#include "tool_registry.h"

int tool_arguments_check(const struct tool_handle *handle, const char *name, const char *args,
			 struct tool_result *result);

#endif
