#include "sapi/fastcgi/event_store.h"
#include "sapi/fastcgi/session_store_internal.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/str.h>
#include <nb/time.h>
#include <stdlib.h>
#include <string.h>

#define EVENT_COUNT_MAX 4096U
#define EVENT_BYTES_MAX (16U * 1024U * 1024U)

struct cached_event {
	nb_queue link;
	char session[64];
	struct event_record event;
	size_t bytes;
};

static void cached_event_free(struct cached_event *event)
{
	free(event->event.payload_json);
	free(event);
}

static void cached_event_cleanup(struct cached_event **owner)
{
	if (*owner) {
		cached_event_free(*owner);
		*owner = NULL;
	}
}

void events_set_notify(struct session_store *store, void (*notify)(void *, const char *),
		       void *context)
{
	if (!store)
		return;

	nb_mutex_lock(store->mu);
	store->notify = notify;
	store->notify_context = context;
	nb_mutex_unlock(store->mu);
}

void events_invalidate(struct session_store *store)
{
	nb_mutex_lock(store->mu);
	store->event_evicted = ++store->event_next;
	if (store->notify)
		store->notify(store->notify_context, NULL);

	nb_cond_broadcast(store->cv);
	nb_mutex_unlock(store->mu);
}

int events_publish(struct session_store *store, const char *session, const char *type,
		   const char *payload)
{
	if (!store || !session || !type || !payload)
		return NB_ERR_INVAL;

	struct cached_event *event NB_CLEANUP(cached_event_cleanup) = calloc(1, sizeof(*event));
	if (!event)
		return NB_ERR_NOMEM;

	int rc = nb_str_copy_to(nb_str_from_cstr(session), event->session, sizeof(event->session));
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(type), event->event.type,
				    sizeof(event->event.type));

	event->event.payload_json = strdup(payload);
	event->bytes = sizeof(*event) + strlen(payload) + 1;
	if (rc || !event->event.payload_json) {
		return rc ? rc : NB_ERR_NOMEM;
	}

	nb_mutex_lock(store->mu);
	if (store->closed) {
		nb_mutex_unlock(store->mu);
		return NB_ERR_CLOSED;
	}

	event->event.id = ++store->event_next;
	event->event.ts = nb_time_now_ms() / 1000;
	/* Oversized records signal a gap; their authoritative state stays in runtime. */
	if (event->bytes > EVENT_BYTES_MAX) {
		store->event_evicted = event->event.id;
		cached_event_cleanup(&event);
	} else {
		nb_queue_insert_tail(&store->events, &event->link);
		store->event_count++;
		store->event_bytes += event->bytes;
		event = NULL;
	}

	while (store->event_count > EVENT_COUNT_MAX || store->event_bytes > EVENT_BYTES_MAX) {
		struct cached_event *old =
			NB_QUEUE_DATA(nb_queue_head(&store->events), struct cached_event, link);
		nb_queue_remove(&old->link);
		store->event_count--;
		store->event_bytes -= old->bytes;
		if (old->event.id > store->event_evicted)
			store->event_evicted = old->event.id;

		cached_event_free(old);
	}

	if (store->notify)
		store->notify(store->notify_context, session);

	nb_cond_broadcast(store->cv);
	nb_mutex_unlock(store->mu);
	return NB_OK;
}

int events_wait_after(struct session_store *store, const char *session, int64_t cursor,
		      int timeout_seconds, struct event_record *out)
{
	if (!store || !session || !out || out->payload_json || timeout_seconds < 0)
		return NB_ERR_INVAL;

	int64_t deadline = nb_time_deadline_after_ns((int64_t)timeout_seconds * 1000000000);
	int rc = NB_OK;
	nb_mutex_lock(store->mu);
	for (;;) {
		if (store->closed) {
			rc = NB_ERR_CLOSED;
			break;
		}

		if (cursor > store->event_next ||
		    (cursor && (cursor < store->event_epoch || cursor < store->event_evicted))) {
			rc = NB_ERR_STALE;
			break;
		}

		if (cursor != store->event_next) {
			nb_queue *entry;
			NB_QUEUE_FOREACH (entry, &store->events) {
				struct cached_event *event =
					NB_QUEUE_DATA(entry, struct cached_event, link);
				if (event->event.id <= cursor || strcmp(event->session, session))
					continue;

				*out = event->event;
				out->payload_json = strdup(event->event.payload_json);
				rc = out->payload_json ? 1 : NB_ERR_NOMEM;
				break;
			}
		}

		if (rc || !nb_time_remaining_ns(deadline))
			break;

		rc = nb_cond_wait_until(store->cv, store->mu, deadline);
		if (rc == NB_ERR_TIMEOUT) {
			rc = NB_OK;
			break;
		}

		if (rc)
			break;
	}

	nb_mutex_unlock(store->mu);
	return rc;
}

int64_t events_frontier(struct session_store *store)
{
	nb_mutex_lock(store->mu);
	int64_t cursor = store->event_next;
	nb_mutex_unlock(store->mu);
	return cursor;
}

void store_wake_all(struct session_store *store)
{
	if (!store || !store->mu)
		return;

	nb_mutex_lock(store->mu);
	store->closed = 1;
	nb_cond_broadcast(store->cv);
	nb_mutex_unlock(store->mu);
}

void store_events_cleanup(struct session_store *store)
{
	store_wake_all(store);
	while (!nb_queue_empty(&store->events)) {
		struct cached_event *event =
			NB_QUEUE_DATA(nb_queue_head(&store->events), struct cached_event, link);
		nb_queue_remove(&event->link);
		cached_event_free(event);
	}
}
