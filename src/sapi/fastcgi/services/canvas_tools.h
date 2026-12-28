#ifndef MORPH_FCGI_CANVAS_TOOLS_H
#define MORPH_FCGI_CANVAS_TOOLS_H
struct tool_registry;
struct tool_context;
struct session_store;
struct tool_runtime_context;
struct fcgi_bridge;
/* Borrowed by the registry for its lifetime. */
struct canvas_tool_binding {
	struct session_store *store;
	struct fcgi_bridge *bridge;
};
int canvas_tool_session(struct session_store *store, const struct tool_runtime_context *runtime,
			char session[64]);
int fcgi_canvas_tools_register(struct tool_registry *tools, struct tool_context *context,
			       struct canvas_tool_binding *binding);
#endif
