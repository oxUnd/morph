#include "sapi/fastcgi/session_store.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_store.h"

#include <stdlib.h>
#include <nb/cleanup.h>
#include <nb/log.h>
#include <time.h>
#include <nb/time.h>

static void store_cleanup(struct session_store **owner)
{
	session_store_close(*owner);
	*owner = NULL;
}

struct session_store *session_store_open_options(struct nb_log *logger,
						 const struct db_options *options)
{
	struct session_store *store NB_CLEANUP(store_cleanup) = calloc(1, sizeof(*store));
	if (!store)
		return NULL;

	nb_queue_init(&store->events);
	if (db_open_options(logger, &store->db, options) != NB_OK)
		return NULL;

	int rc = orm_fcgi_schema(&store->db);
	if (rc) {
		nb_log_write(logger, NB_LOG_DEBUG, "Web store schema failed: %d", rc);
		return NULL;
	}

	store->mu = nb_mutex_new(0);
	store->cv = store->mu ? nb_cond_new() : NULL;
	if (!store->cv)
		return NULL;

	store->event_epoch = nb_time_now_ms() * 1000;
	store->event_next = store->event_epoch;
	rc = store_maintenance(store);
	if (rc)
		return NULL;

	struct session_store *result = store;
	store = NULL;
	return result;
}

struct session_store *session_store_open(struct nb_log *logger, const char *db_path)
{
	const struct db_options options = {.path = db_path};

	return session_store_open_options(logger, &options);
}

void session_store_close(struct session_store *s)
{
	if (!s)
		return;
	store_events_cleanup(s);
	(nb_mutex_free(s->mu), s->mu = NULL);
	(nb_cond_free(s->cv), s->cv = NULL);
	db_close(&s->db);
	free(s);
}

int64_t fcgi_store_now(void)
{
	return (int64_t)time(NULL);
}
