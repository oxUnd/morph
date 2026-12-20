#ifndef MORPH_FCGI_CANVAS_EXECUTION_H
#define MORPH_FCGI_CANVAS_EXECUTION_H

#include "cJSON.h"
#include <stdbool.h>
#include <nb/buf.h>

struct fcgi_bridge;
struct session_store;
struct canvas_execution;
struct tool_context;
struct react_step;
struct tool_registry;
struct tool_runtime_context;

#define CANVAS_BATCH_GUIDANCE \
	"For multiple outputs, submit all target node_ids together in one canvas_run. " \
	"Use spawn_agent for ready steps within capacity, then wait_agent. " \
	"Never use exec to wait or investigate Canvas state. On endpoint_closed, " \
	"switch models with canvas_apply and rerun only failed cards with a fresh ID. " \
	"Use Canvas tools to resolve workflow errors. Do not search source or memory."

int canvas_execution_open(struct fcgi_bridge *bridge, struct session_store *store,
			  struct canvas_execution **out);
void canvas_execution_stop(struct canvas_execution *service);
void canvas_execution_close(struct canvas_execution *service);
struct canvas_reference_error {
	char message[1024];
	bool invalid_settings;
	int operation_index;
};

int canvas_validate_changes(const struct tool_runtime_context *runtime, const char *json,
			    const cJSON *changes, struct canvas_reference_error *error);
int canvas_execution_submit(struct fcgi_bridge *bridge, struct session_store *store,
			    const char *session, const char *actor, const cJSON *request,
			    const char *turn, bool preview, char **out,
			    struct canvas_reference_error *error);
int canvas_execution_cancel(struct fcgi_bridge *bridge, struct session_store *store,
			    const char *session, const char *actor, const char *id, char **out);
int canvas_execution_cancel_step(struct fcgi_bridge *bridge, struct session_store *store,
				 const char *session, const char *actor, const char *id,
				 const char *node_id, const char *caller_turn, char **out);
int canvas_execution_check_spawn(struct session_store *store,
				 const struct tool_runtime_context *parent, const char *id,
				 const char *target, const char **diagnostic);
int canvas_execution_dispatch(struct fcgi_bridge *bridge, struct session_store *store,
			      const struct tool_runtime_context *runtime, nb_buf *input);
int canvas_execution_finish(struct fcgi_bridge *bridge, struct session_store *store,
			    const struct tool_runtime_context *runtime, const char *answer,
			    const struct react_step *observations);
void canvas_approval_source(struct session_store *store, const char *session,
			    const char *user, cJSON *request);
int canvas_execution_reconcile(struct fcgi_bridge *bridge, struct session_store *store,
			       cJSON *record);
int canvas_execution_validate_call(struct session_store *store,
				   const struct tool_runtime_context *runtime,
				   const char *tool, const char *input, bool authorized);
int canvas_execution_chat_start(struct fcgi_bridge *bridge, struct session_store *store,
				const char *session, const char *actor, const char *id, char **out);
int canvas_execution_bind(struct session_store *store, const char *session, const char *actor,
			  const char *id, const char *turn, char **out);
int canvas_execution_task(struct fcgi_bridge *bridge, struct session_store *store,
			  const char *session, const struct tool_runtime_context *runtime,
			  const cJSON *request, bool complete, char **out,
			  struct canvas_reference_error *diagnostic);
int canvas_execution_tools_register(struct tool_registry *tools, struct tool_context *context,
				    struct fcgi_bridge *bridge, struct session_store *store);

#endif
