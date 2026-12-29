#ifndef TOOL_RUNTIME_H
#define TOOL_RUNTIME_H

#ifdef __cplusplus
extern "C" {
#endif

#include "config/config.h"
#include "persistence/orm/database.h"
#include "event/event.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include "http/request.h"
#include "agent/tools/ask_user.h"
#include "cJSON.h"
#include <stdint.h>

typedef int (*tool_runtime_session_visible_fn)(const char *display_id, const char *user_id,
					       void *user_data);

struct tool_context;
struct agent_control;
struct model;

struct tool_runtime_models {
	const struct model *text;
	const struct model *vision;
	const struct model *image;
	const struct model *video;
	const struct model *audio;
};

/* Borrowed callbacks and state remain alive through the complete tool call.
 * begin serializes edits until finish, including failed patches. capture runs
 * after authorization and before any mutation. finish seals postimages and
 * releases the edit lock even on failure. request returns an independent JSON
 * owner in an empty output, including optional diagnostics on failure. */
struct tool_checkpoint_context {
	int64_t id;
	void *user_data;
	int (*begin)(void *user_data, int64_t id);
	int (*capture)(void *user_data, int64_t id, const char *path);
	int (*finish)(void *user_data, int64_t id);
	int (*request)(void *user_data, const char *action, int64_t target, cJSON **out);
	/* Optional tracked postimage limit; zero leaves size policy to callbacks. */
	size_t max_file_bytes;
	int (*validate_write)(void *user_data, int64_t id, const char *path,
			      size_t bytes, const char *removed_path);
};

struct tool_concurrency_status {
	const char *group;
	int position, running, limit, queued;
	int64_t wait_ms;
};

struct tool_concurrency_permit {
	void *lease;
	void (*release)(void *lease);
	int (*track_child)(void *lease, int64_t pid);
};

struct tool_image_source {
	char sha256[65];
	int width;
	int height;
};

struct guardrail_recovery;

/* Filled by the trusted task adapter, never by tool arguments. */
struct tool_target {
	char workflow[97];
	char node[201];
	char prompt_hash[65];
	char endpoint[65];
	unsigned limit_retries;
	char account[65];
	size_t requirement;
	struct guardrail_recovery *probe;
};

struct tool_runtime_context {
	struct guardrail_recovery *recovery;
	struct tool_target *target;
	/* Immutable platform data, borrowed from the worker for this turn only. */
	const cJSON *task;
	/* Per-call output of authorized guards. Never shared across workers. */
	struct tool_image_source *image_source;
	void *concurrency;
	const struct tool_concurrency_permit *concurrency_permit;
	int (*concurrency_queue_seconds)(const struct tool_runtime_context *,
					 const char *, const char *, int);
	int (*acquire)(const struct tool_runtime_context *, const char *, const char *, int,
		       struct tool_concurrency_permit *);
	void (*concurrency_event)(void *, const char *, const struct tool_concurrency_status *);
	void *concurrency_event_data;
	/* Receives the active registry, including independently filtered children. */
	int (*append_instructions)(nb_buf *text, void *registry);
	/* Runtime workspace coordination, independent of permission authorization.
	 * Successful acquisition remains owned by the turn through worker drain. */
	int (*mutation_begin)(void *user_data, const char *tool);
	void *mutation_user_data;
	struct agent_control *agents;
	struct tool_context *permission_context;
	int permission_require_user;
	struct http_control http;
	ask_user_callback_fn ask_user_fn;
	void *ask_user_user_data;
	int agent_depth;
	const char *agent_id;
	const char *workdir;
	int (*input_pending_fn)(void *user_data);
	void *input_pending_user_data;
	struct db *db;
	const struct config *config;
	const char *user_id;
	const char *credit_session_id;
	int64_t memory_session_id;
	/* Trusted root conversation for frontend bindings in private child sessions. */
	int64_t root_session_id;
	int restrict_memory_to_user;
	tool_runtime_session_visible_fn memory_visible_fn;
	void *memory_visible_user_data;
	morph_event_cb event_cb;
	void *event_user_data;
	const char *turn_id;
	const char *tool_call_id;
	struct tool_checkpoint_context checkpoint;
	struct tool_runtime_models models;
	/* Absolute monotonic caller cap, never extended by admission.
	 * The worker's separate execution budget may exclude queue wait.
	 * Tool callbacks receive the earlier deadline in deadline_ms. */
	int64_t deadline_ms;
	int64_t worker_deadline_ms;
};

struct tool_runtime_stream_sink {
	const struct tool_runtime_context *runtime;
	const char *tool;
	const char *kind;
	nb_buf *buf;
};

int tool_runtime_emit_stream(const struct tool_runtime_context *ctx, const char *tool,
			     const char *kind, const char *text);
int tool_runtime_stream_to_buf_cb(const char *token, void *user_data);

#ifdef __cplusplus
}
#endif

#endif
