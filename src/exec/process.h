#ifndef MORPH_PROCESS_H
#define MORPH_PROCESS_H

struct nb_log;
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <limits.h>

struct sandbox_config;

#define PROCESS_SESSION_ID_MAX 64
#define PROCESS_COMMAND_MAX 8192
#define PROCESS_SPOOL_MAX_BYTES (64u * 1024u * 1024u)

enum process_state {
	PROCESS_STARTING = 0,
	PROCESS_RUNNING,
	PROCESS_EXITED,
	PROCESS_SIGNALED,
	PROCESS_TIMED_OUT,
	PROCESS_KILLED,
};

typedef void (*process_completion_fn)(const char *session_id, void *user_data);

struct process_manager_config {
	size_t max_session_output;
	size_t max_inline_output;
	uint64_t kill_grace_ms;
	const char *shell;
	/* Called outside the manager lock; joined before destroy returns. */
	process_completion_fn completed;
	void *completed_user_data;
	/* Output/terminal-state notification, outside the manager lock. */
	process_completion_fn updated;
	void *updated_user_data;
};

struct process_manager;

struct process_spawn_options {
	const struct permission_environment *environment;
	int full_environment;
	struct nb_log *logger;
	const char *command;
	const char *workdir;
	/* Optional private scratch, borrowed until spawn returns. */
	const char *temp_dir;
	uint64_t timeout_ms;
	uint64_t yield_time_ms;
	int pty;
	int background;
	/* Explicit host execution still closes inherited file descriptors. */
	int host_execution;
	/* Terminate same-group descendants before publishing shell completion. */
	int kill_descendants_on_exit;
	/* Optional regular-file stdin; ignored unless use_stdin_fd is set. */
	int hook_mode;
	int use_stdin_fd;
	int stdin_fd;
	struct sandbox_config *sandbox;
	/* Borrowed for spawn/yield only. Cancellation during the initial yield
	 * leaves session_id available for caller-owned process cleanup. */
	int (*cancelled)(void *);
	void *cancel_data;
};

struct process_cursor {
	/* Absolute byte offsets in the redacted stream, also used by its spool.
	 * next_cursor advances past inline omissions; read the spool for those. */
	size_t stdout_offset;
	size_t stderr_offset;
};

struct process_snapshot {
	struct process_cursor next_cursor;
	char stdout_path[PATH_MAX];
	char stderr_path[PATH_MAX];
	enum process_state state;
	int exit_code;
	int signal_number;
	uint64_t duration_ms;
	char *stdout_text;
	char *stderr_text;
	size_t stdout_omitted_bytes;
	size_t stderr_omitted_bytes;
	int stdout_truncated;
	int stderr_truncated;
	size_t stdout_total_bytes;
	size_t stderr_total_bytes;
	size_t stdout_path_bytes;
	size_t stderr_path_bytes;
	size_t stdout_retained_from;
	size_t stderr_retained_from;
	size_t stdout_unrecoverable_bytes;
	size_t stderr_unrecoverable_bytes;
	int stdout_path_truncated;
	int stderr_path_truncated;
	int stdout_capture_error;
	int stderr_capture_error;
};

/* out must be NULL; failure preserves it. Destroy joins all workers. */
int process_manager_create(const struct process_manager_config *config,
			   struct process_manager **out);
void process_manager_destroy(struct process_manager *manager);
const char *process_manager_shell_borrow(const struct process_manager *manager);

/* Snapshot outputs must have no owned text (initialize with {0}). Success
 * returns independent text released by process_snapshot_cleanup(); failure
 * preserves the snapshot. Empty status snapshots contain metadata only. */
int process_spawn(struct process_manager *manager,
		  const struct process_spawn_options *options,
		  char session_id[PROCESS_SESSION_ID_MAX],
		  struct process_snapshot *snapshot);
int process_session_poll(struct process_manager *manager, const char *session_id,
			 const struct process_cursor *cursor, uint64_t wait_ms,
			 int (*cancelled)(void *), void *cancel_data,
			 struct process_snapshot *snapshot);
int process_session_wait(struct process_manager *manager, const char *session_id,
			 const struct process_cursor *cursor, uint64_t wait_ms,
			 int (*cancelled)(void *), void *cancel_data,
			 struct process_snapshot *snapshot);
/* A notification wakes a wait without stopping the process. ready runs outside
 * the manager lock; positive means ready, negative propagates an error. */
int process_session_wait_notified(struct process_manager *manager, const char *session_id,
	const struct process_cursor *cursor, uint64_t wait_ms,
	int (*cancelled)(void *), void *cancel_data, int (*ready)(void *), void *ready_data,
	struct process_snapshot *snapshot);
char *process_redact_text_copy(const struct process_manager *manager, const char *text);
int process_session_inspect(struct process_manager *manager, const char *session_id,
			    int full_output, struct process_snapshot *snapshot);
int process_session_status(struct process_manager *manager, const char *session_id,
			   struct process_snapshot *snapshot);
int process_session_snapshot(struct process_manager *manager,
			     const char *session_id,
			     struct process_snapshot *snapshot);
int process_session_write(struct process_manager *manager,
			  const char *session_id, const char *input,
			  size_t input_len);
int process_session_interrupt(struct process_manager *manager,
			      const char *session_id);
int process_session_kill(struct process_manager *manager,
			  const char *session_id);
void process_snapshot_cleanup(struct process_snapshot *snapshot);
const char *process_state_name(enum process_state state);

#ifdef __cplusplus
}
#endif

#endif
