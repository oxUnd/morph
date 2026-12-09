#ifndef MORPH_TOOL_AUDIO_GEN_H
#define MORPH_TOOL_AUDIO_GEN_H

#include "agent/tool.h"

#ifdef __cplusplus
extern "C" {
#endif

struct model;
struct tool_context;

int audio_gen_init(struct tool_registry *registry, struct model *model,
		   struct tool_context *context);

#ifdef __cplusplus
}
#endif

#endif
