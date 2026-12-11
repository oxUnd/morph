#ifndef MORPH_FCGI_CANVAS_TOOLS_H
#define MORPH_FCGI_CANVAS_TOOLS_H
struct tool_registry;
struct tool_context;
struct session_store;
int fcgi_canvas_tools_register(struct tool_registry *tools, struct tool_context *context,
			       struct session_store *store);
#endif
