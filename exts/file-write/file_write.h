#ifndef MORPH_FILE_WRITE_EXT_H
#define MORPH_FILE_WRITE_EXT_H

#ifdef __cplusplus
extern "C" {
#endif

#include "agent/tool.h"
#include <morph/ext.h>

struct tool_context;

int file_write_tool_init(struct tool_registry *reg, struct tool_context *tctx);
int ext_run_v2(const struct ext_context *context, const char *args_json, char **result_json);

#ifdef __cplusplus
}
#endif

#endif /* MORPH_FILE_WRITE_EXT_H */
