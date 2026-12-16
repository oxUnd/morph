#ifndef MORPH_FCGI_SESSION_STORE_INTERNAL_H
#define MORPH_FCGI_SESSION_STORE_INTERNAL_H

#include "sapi/fastcgi/session_store.h"
#include "persistence/orm/database.h"
#include <nb/thread.h>
#include <nb/queue.h>
#include <stddef.h>
#include <stdint.h>

/* mu/cv protect replay state and the notification hook. ORM owns database locking. */
struct session_store {
	struct db db;
	nb_mutex *mu;
	nb_cond *cv;
	nb_queue events;
	void (*notify)(void *, const char *);
	void *notify_context;
	size_t event_count;
	size_t event_bytes;
	int64_t event_epoch;
	int64_t event_next;
	int64_t event_evicted;
	int closed;
};

int64_t fcgi_store_now(void);
void store_events_cleanup(struct session_store *store);

#endif
