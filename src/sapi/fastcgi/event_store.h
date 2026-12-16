#ifndef MORPH_FCGI_EVENT_STORE_H
#define MORPH_FCGI_EVENT_STORE_H
#include <stdint.h>
struct session_store;
struct event_record {
	int64_t id;
	char type[64];
	char *payload_json;
	int64_t ts;
};
/* Memory-only transport. Gaps return NB_ERR_STALE; callers recover a snapshot. */
int events_publish(struct session_store *store, const char *session, const char *type,
		   const char *payload);
int events_wait_after(struct session_store *store, const char *session, int64_t cursor,
		      int timeout_seconds, struct event_record *out);
/* Runs under the replay mutex. Unregister before releasing context. */
void events_set_notify(struct session_store *store, void (*notify)(void *, const char *),
		       void *context);
void events_invalidate(struct session_store *store);
int64_t events_frontier(struct session_store *store);
void store_wake_all(struct session_store *store);
#endif
