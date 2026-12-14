#ifndef MORPH_RUNTIME_TOOL_CONCURRENCY_H
#define MORPH_RUNTIME_TOOL_CONCURRENCY_H

#ifdef __cplusplus
extern "C" {
#endif

struct tool_concurrency;
struct tool_runtime_context;
struct tool_concurrency_status;

/* A runtime tree shares one controller. Hosts with independent roots should
 * pass one process owner in runtime_options and stop it before closing roots.
 * Free only after all users (including retired workers) have joined. */
int tool_concurrency_open(struct tool_concurrency **out);
void tool_concurrency_stop(struct tool_concurrency *controller);
void tool_concurrency_free(struct tool_concurrency *controller);
void tool_concurrency_bind(struct tool_runtime_context *context,
			   struct tool_concurrency *controller);

/* Counters are process-local. The group string in out borrows group. */
int tool_concurrency_snapshot(struct tool_concurrency *controller, const char *group,
			      struct tool_concurrency_status *out);

#ifdef __cplusplus
}
#endif
#endif
