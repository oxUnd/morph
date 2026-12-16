/* The libuv loop owns all sockets and timers. Workers borrow only the request
 * and replay state while building one batch. No database or runtime calls on
 * the loop, no I/O or store calls under the pool lock. */
#include "stream_pool.h"
#include "stream_transport.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/map.h>
#include <nb/queue.h>
#include <nb/thread.h>
#include <nb/time.h>
#include <stdlib.h>
#include <unistd.h>

#define STREAM_DISPATCH_LIMIT 256
#define STREAM_RETAIN_BYTES (64 * 1024)

struct stream_job {
	struct fcgi_stream_pool *pool;
	request_t request;
	const char *session;
	fcgi_stream_fn fn;
	struct fcgi_stream_state state;
	enum fcgi_stream_result result;

	/* Protected by pool->lock. An event and a worker completion can share
	 * an inbox entry. Never lose a publication racing the last replay read. */
	nb_queue subscription;
	nb_queue inbox;
	nb_queue work;
	bool notified;
	bool completed;

	/* Loop only. */
	struct stream_transport io;
	bool opened;
	bool busy;
	bool writing;
	bool again;
	bool canceled;
};

struct fcgi_stream_pool {
	uv_loop_t loop;
	uv_async_t wake;
	nb_thread *owner;
	nb_mutex *lock;
	nb_cond *changed;
	nb_thread **threads;
	int thread_count;
	nb_map *sessions;
	nb_queue inbox;
	nb_queue work;
	int queued;
	int capacity;
	int active;
	bool stopping;
	bool workers_done;
};

static void stream_post(struct stream_job *job)
{
	if (!job->inbox.next)
		nb_queue_insert_tail(&job->pool->inbox, &job->inbox);
}

static void notify_subscribers(nb_queue *subscribers)
{
	nb_queue *link;
	NB_QUEUE_FOREACH (link, subscribers) {
		struct stream_job *job = NB_QUEUE_DATA(link, struct stream_job, subscription);
		job->notified = true;
		stream_post(job);
	}
}

static void notify_all(struct fcgi_stream_pool *pool)
{
	nb_map_iter iter;
	void *value = NULL;
	nb_map_iter_init(pool->sessions, &iter);
	while (nb_map_iter_next(&iter, NULL, &value))
		notify_subscribers(value);
}

/* Called with the replay mutex held. NULL denotes global replay invalidation. */
void fcgi_stream_pool_notify(void *context, const char *session)
{
	struct fcgi_stream_pool *pool = context;
	nb_mutex_lock(pool->lock);
	if (session) {
		nb_queue *subscribers = nb_map_get_cstr(pool->sessions, session);
		if (subscribers)
			notify_subscribers(subscribers);
	} else {
		notify_all(pool);
	}

	if (!nb_queue_empty(&pool->inbox))
		uv_async_send(&pool->wake);

	nb_mutex_unlock(pool->lock);
}

static void stream_release(struct stream_job *job)
{
	/* uv_close owns the fd after a successful open. FCGX_Finish_r would
	 * write to it again and could close an unrelated reused descriptor. */
	if (!job->opened)
		close(job->request.fcgx->ipcFd);

	FCGX_Free(job->request.fcgx, 0);
	free(job->request.fcgx);
	nb_buf_destroy(&job->state.output);
	free(job);
}

static void stream_cancel(struct stream_job *job)
{
	job->canceled = true;
	struct fcgi_stream_pool *pool = job->pool;
	nb_mutex_lock(pool->lock);
	if (job->work.next) {
		nb_queue_remove(&job->work);
		pool->queued--;
		job->busy = false;
	}

	/* A running worker still borrows the request until its completion. */
	if (job->busy) {
		nb_mutex_unlock(pool->lock);
		return;
	}

	nb_queue *subscribers = nb_map_get_cstr(pool->sessions, job->session);
	nb_queue_remove(&job->subscription);
	if (nb_queue_empty(subscribers))
		free(nb_map_del_cstr(pool->sessions, job->session));

	if (job->inbox.next)
		nb_queue_remove(&job->inbox);

	pool->active--;
	nb_mutex_unlock(pool->lock);
	if (job->io.event)
		stream_transport_close(&job->io);
	else
		stream_release(job);
}

static void stream_schedule(struct stream_job *job)
{
	if (job->busy || job->writing || job->canceled)
		return;

	uv_timer_stop(&job->io.timer);
	job->busy = true;
	job->again = false;
	struct fcgi_stream_pool *pool = job->pool;
	nb_mutex_lock(pool->lock);
	nb_queue_insert_tail(&pool->work, &job->work);
	pool->queued++;
	nb_cond_signal(pool->changed);
	nb_mutex_unlock(pool->lock);
}

static void stream_resume(struct stream_job *job)
{
	if (job->again || job->result == FCGI_STREAM_MORE) {
		stream_schedule(job);
		return;
	}

	int64_t next = job->state.identity_check;
	if (job->state.last_write < next)
		next = job->state.last_write;

	int64_t delay = next + SSE_HEARTBEAT_MS - nb_time_monotonic_ms();
	int64_t lifetime = nb_time_remaining_ns(job->state.deadline) / 1000000;
	if (lifetime < delay)
		delay = lifetime;

	stream_transport_wait(&job->io, delay > 0 ? (uint64_t)delay : 0);
}

static void stream_event(void *context, enum stream_event event)
{
	struct stream_job *job = context;
	switch (event) {
	case STREAM_DUE:
		stream_schedule(job);
		break;
	case STREAM_SENT:
		job->writing = false;
		if (job->state.output.cap > STREAM_RETAIN_BYTES) {
			nb_buf_destroy(&job->state.output);
			nb_buf_init(&job->state.output);
		} else {
			nb_buf_clear(&job->state.output);
		}

		stream_resume(job);
		break;
	case STREAM_DISCONNECTED:
		stream_cancel(job);
		break;
	case STREAM_RELEASED:
		stream_release(job);
		break;
	}
}

static void stream_start(struct stream_job *job)
{
	FCGX_Request *req = job->request.fcgx;
	int rc = stream_transport_open(&job->io, &job->pool->loop, req->ipcFd, req->requestId, job,
				       stream_event);
	job->opened = rc == NB_OK;
	if (rc || stream_transport_watch(&job->io)) {
		stream_cancel(job);
		return;
	}

	stream_schedule(job);
}

static void stream_dispatch(struct stream_job *job, bool notified, bool completed, bool stopping)
{
	if (completed)
		job->busy = false;

	if (stopping || job->canceled) {
		stream_cancel(job);
		return;
	}

	if (!job->opened) {
		stream_start(job);
		return;
	}

	if (notified)
		job->again = true;

	if (job->busy || job->writing)
		return;

	if (!completed) {
		stream_schedule(job);
		return;
	}

	bool ending = job->result == FCGI_STREAM_CLOSE;
	if (ending)
		nb_buf_clear(&job->state.output);

	if (ending || !nb_buf_empty(&job->state.output)) {
		job->writing = true;
		stream_transport_send(&job->io, &job->state.output, ending);
		return;
	}

	stream_resume(job);
}

/* Bound one dispatch so a hot producer cannot starve I/O or deadlines. */
static void stream_wake(uv_async_t *wake)
{
	struct fcgi_stream_pool *pool = wake->data;
	nb_mutex_lock(pool->lock);
	for (int count = 0; count < STREAM_DISPATCH_LIMIT && !nb_queue_empty(&pool->inbox);
	     count++) {
		struct stream_job *job =
			NB_QUEUE_DATA(nb_queue_head(&pool->inbox), struct stream_job, inbox);
		nb_queue_remove(&job->inbox);
		bool notified = job->notified;
		bool completed = job->completed;
		bool stopping = pool->stopping;
		job->notified = false;
		job->completed = false;
		nb_mutex_unlock(pool->lock);
		stream_dispatch(job, notified, completed, stopping);
		nb_mutex_lock(pool->lock);
	}

	if (pool->stopping && !pool->active)
		uv_close((uv_handle_t *)wake, NULL);
	else if (!nb_queue_empty(&pool->inbox))
		uv_async_send(wake);

	nb_mutex_unlock(pool->lock);
}

static void *stream_loop_main(void *arg)
{
	struct fcgi_stream_pool *pool = arg;
	uv_run(&pool->loop, UV_RUN_DEFAULT);
	return NULL;
}

static void *stream_worker_main(void *arg)
{
	struct fcgi_stream_pool *pool = arg;
	nb_mutex_lock(pool->lock);
	while (!pool->workers_done) {
		if (nb_queue_empty(&pool->work)) {
			nb_cond_wait(pool->changed, pool->lock);
			continue;
		}

		struct stream_job *job =
			NB_QUEUE_DATA(nb_queue_head(&pool->work), struct stream_job, work);
		nb_queue_remove(&job->work);
		pool->queued--;
		bool stopping = pool->stopping;
		nb_mutex_unlock(pool->lock);
		job->result = stopping ? FCGI_STREAM_CLOSE : job->fn(&job->request, &job->state);
		nb_mutex_lock(pool->lock);
		job->completed = true;
		stream_post(job);
		uv_async_send(&pool->wake);
	}

	nb_mutex_unlock(pool->lock);
	return NULL;
}

static void stream_pool_cleanup(struct fcgi_stream_pool **owner)
{
	struct fcgi_stream_pool *pool = *owner;
	if (!pool)
		return;

	*owner = NULL;
	free(pool->threads);
	nb_map_free(pool->sessions);
	if (pool->changed)
		nb_cond_free(pool->changed);

	if (pool->lock)
		nb_mutex_free(pool->lock);

	free(pool);
}

void fcgi_stream_pool_destroy(struct fcgi_stream_pool *pool)
{
	if (!pool)
		return;

	nb_mutex_lock(pool->lock);
	pool->stopping = true;
	notify_all(pool);
	uv_async_send(&pool->wake);
	nb_mutex_unlock(pool->lock);
	if (pool->owner)
		nb_thread_join_take(&pool->owner, NULL);
	else
		uv_run(&pool->loop, UV_RUN_DEFAULT);

	uv_loop_close(&pool->loop);
	nb_mutex_lock(pool->lock);
	pool->workers_done = true;
	nb_cond_broadcast(pool->changed);
	nb_mutex_unlock(pool->lock);
	for (int i = 0; i < pool->thread_count; i++)
		nb_thread_join_take(&pool->threads[i], NULL);

	stream_pool_cleanup(&pool);
}

struct fcgi_stream_pool *fcgi_stream_pool_create(int threads, int queue_max, struct nb_log *logger)
{
	if (threads < 1 || queue_max < 1)
		return NULL;

	struct fcgi_stream_pool *pool NB_CLEANUP(stream_pool_cleanup) = calloc(1, sizeof(*pool));
	if (!pool)
		return NULL;

	pool->lock = nb_mutex_new(0);
	pool->changed = nb_cond_new();
	pool->sessions = nb_map_new();
	pool->threads = calloc((size_t)threads, sizeof(*pool->threads));
	if (!pool->lock || !pool->changed || !pool->sessions || !pool->threads ||
	    uv_loop_init(&pool->loop))
		return NULL;

	if (uv_async_init(&pool->loop, &pool->wake, stream_wake)) {
		uv_loop_close(&pool->loop);
		return NULL;
	}

	pool->wake.data = pool;
	nb_queue_init(&pool->work);
	nb_queue_init(&pool->inbox);
	for (int i = 0; i < threads; i++) {
		if (nb_thread_create(&pool->threads[i], stream_worker_main, pool, NULL))
			break;

		pool->thread_count++;
	}

	pool->capacity = pool->thread_count + queue_max;
	if (!pool->thread_count || nb_thread_create(&pool->owner, stream_loop_main, pool, NULL)) {
		fcgi_stream_pool_destroy(pool);
		pool = NULL;
		return NULL;
	}

	struct fcgi_stream_pool *result = pool;
	pool = NULL;
	return result;
}

static int stream_subscribe(struct fcgi_stream_pool *pool, struct stream_job *job)
{
	if (pool->stopping)
		return NB_ERR_CLOSED;

	if (pool->active >= pool->capacity)
		return NB_ERR_AGAIN;

	nb_queue *subscribers = nb_map_get_cstr(pool->sessions, job->session);
	if (!subscribers) {
		subscribers = malloc(sizeof(*subscribers));
		if (!subscribers)
			return NB_ERR_NOMEM;

		nb_queue_init(subscribers);
		if (!nb_map_put_cstr(pool->sessions, job->session, subscribers, NULL)) {
			free(subscribers);
			return NB_ERR_NOMEM;
		}
	}

	nb_queue_insert_tail(subscribers, &job->subscription);
	pool->active++;
	stream_post(job);
	uv_async_send(&pool->wake);
	return NB_OK;
}

static void unsubmitted_job_cleanup(struct stream_job **owner)
{
	if (*owner) {
		nb_buf_destroy(&(*owner)->state.output);
		free(*owner);
		*owner = NULL;
	}
}

int fcgi_stream_pool_submit_take(struct fcgi_stream_pool *pool, request_t **owner, int64_t cursor,
				 fcgi_stream_fn fn)
{
	if (!pool || !owner || !*owner || !(*owner)->fcgx || !fn)
		return NB_ERR_INVAL;

	request_t *request = *owner;
	struct stream_job *job NB_CLEANUP(unsubmitted_job_cleanup) = calloc(1, sizeof(*job));
	if (!job)
		return NB_ERR_NOMEM;

	job->pool = pool;
	job->request = *request;
	job->fn = fn;
	job->state.cursor = cursor;
	nb_buf_init(&job->state.output);
	job->session = path_param_borrow(&job->request, "id");
	nb_mutex_lock(pool->lock);
	int rc = job->session ? stream_subscribe(pool, job) : NB_ERR_INVAL;
	if (!rc) {
		request->fcgx = NULL;
		request->method = NULL;
		request->path = NULL;
		request->query = NULL;
		request->auth_hdr = NULL;
		request->cookie_hdr = NULL;
		request->trust_user = NULL;
		request->last_event_id = NULL;
		request->content_type = NULL;
		request->handed_off = 1;
		*owner = NULL;
		job = NULL;
	}

	nb_mutex_unlock(pool->lock);
	return rc;
}

void fcgi_stream_pool_status(struct fcgi_stream_pool *pool, int *active, int *queued, int *capacity)
{
	if (!pool)
		return;

	nb_mutex_lock(pool->lock);
	if (active)
		*active = pool->active;

	if (queued)
		*queued = pool->queued;

	if (capacity)
		*capacity = pool->capacity;

	nb_mutex_unlock(pool->lock);
}
