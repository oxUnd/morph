#ifndef MORPH_EXEC_JOBS_H
#define MORPH_EXEC_JOBS_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "event/event.h"
#include "exec/process.h"

struct exec_jobs;

int exec_jobs_active(struct exec_jobs *jobs);
int exec_jobs_create(struct exec_jobs **out);
void exec_jobs_destroy(struct exec_jobs *jobs);
void exec_jobs_bind(struct exec_jobs *jobs, struct process_manager *manager, morph_event_cb cb,
		    void *user_data);
void exec_jobs_update(const char *session_id, void *user_data);
int exec_jobs_monitor_pending(struct exec_jobs *jobs, int64_t owner);
void exec_jobs_complete(const char *session_id, void *user_data);
int exec_jobs_add(struct exec_jobs *jobs, const char *id, const char *command,
		  const char *description, const char *workdir, int64_t owner, const char *turn_id,
		  int service, int notify_only, int host, int network, int monitor);
/* Monitor output is reference data; consuming it never observes target completion. */
int exec_jobs_monitor_collect(struct exec_jobs *jobs, int64_t owner,
			     cJSON **out);
int exec_jobs_wait(struct exec_jobs *jobs, int64_t owner, const char *id,
	const struct process_cursor *cursor, uint64_t wait_ms,
	int (*cancelled)(void *), void *cancel_data, struct process_snapshot *snapshot,
	cJSON **notifications);
int exec_jobs_list(struct exec_jobs *jobs, int64_t owner, cJSON **out);
int exec_jobs_read_retained(struct exec_jobs *jobs, int64_t owner, const char *id, cJSON **out);
int exec_jobs_read(struct exec_jobs *jobs, int64_t owner, const char *id, cJSON **out);

int exec_jobs_stop(struct exec_jobs *jobs, int64_t owner, const char *id);
int exec_jobs_write(struct exec_jobs *jobs, int64_t owner, const char *id,
	const char *text, size_t length);
void exec_jobs_cancel_turn(struct exec_jobs *jobs, int64_t owner, const char *turn_id);
int exec_jobs_authority(struct exec_jobs *jobs, const char *id, int *host, int *network);
int exec_jobs_authorize(struct exec_jobs *jobs, const char *id, int64_t owner);
void exec_jobs_observed(struct exec_jobs *jobs, const char *id);
void exec_jobs_wait_event(struct exec_jobs *jobs, const char *id, int begin);
/* A nonblocking collection reports whether it encountered unfinished jobs. */
int exec_jobs_collect(struct exec_jobs *jobs, int64_t owner, const char *turn_id, bool wait,
		      int (*cancelled)(void *), void *cancel_data, cJSON **out, bool *pending);

#ifdef __cplusplus
}
#endif

#endif
