#ifndef MORPH_FCGI_CANVAS_RESOURCES_H
#define MORPH_FCGI_CANVAS_RESOURCES_H

#include "cJSON.h"
#include <stdint.h>
#include <stddef.h>

struct session_store;

/* Resource revisions are opaque compare-and-swap tokens. All public access is
 * authorized against the board; runtime-only run access stays in this module. */
int canvas_active_runs(struct session_store *store, const char *session, const char *actor,
		       char **out);
int canvas_resource_list(struct session_store *store, const char *session, const char *actor,
			 const char *kind, char **out);
int canvas_resource_get(struct session_store *store, const char *session, const char *actor,
			const char *kind, const char *id, char **out);
int canvas_resource_put(struct session_store *store, const char *session, const char *actor,
			const char *kind, const char *id, const char *expected, const cJSON *value,
			char **out);
int canvas_resource_remove(struct session_store *store, const char *session, const char *actor,
			   const char *kind, const char *id, const char *expected);
/* Atomically publishes a prepared result and its claimed run progress. A changed
 * run revision (including cancellation) leaves both values unchanged. */
int canvas_run_commit_result(struct session_store *store, const char *session, const char *actor,
	const char *id, const char *run_revision, const cJSON *run_value,
	const char *board_revision, const char *document, char **out);
int canvas_history_record(struct session_store *store, const char *session, const char *actor,
			  const char *revision, const char *document);
int canvas_runs_pending(struct session_store *store, char **out);

int canvas_lane_get(struct session_store *store, const char *session, const char *actor, int slot,
		    int64_t *runtime_id);
int canvas_lane_attach(struct session_store *store, const char *session, const char *actor,
		       int slot, int64_t runtime_id);
int canvas_lane_root(struct session_store *store, const char *actor, int64_t runtime_id, char *out,
		     size_t capacity);

#endif
