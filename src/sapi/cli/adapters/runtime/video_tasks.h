#ifndef MORPH_CLI_ADAPTERS_RUNTIME_VIDEO_TASKS_H
#define MORPH_CLI_ADAPTERS_RUNTIME_VIDEO_TASKS_H

struct tool_registry;
struct tool_context;

int cli_video_tasks_register(struct tool_registry *tools, struct tool_context *context, void *data);

#endif
