/* stream_pool.h — bounded worker pool for long-lived FastCGI streams */
#ifndef MORPH_FCGI_STREAM_POOL_H
#define MORPH_FCGI_STREAM_POOL_H

#include "fcgi_io.h"
#include <stdbool.h>
#include <nb/buf.h>

#define SSE_HEARTBEAT_MS 15000

struct nb_log;
struct fcgi_stream_pool;

enum fcgi_stream_result { FCGI_STREAM_CLOSE, FCGI_STREAM_IDLE, FCGI_STREAM_MORE };

struct fcgi_stream_state {
	nb_buf output;
	bool started;
	bool snapshot_pending;
	int64_t cursor;
	int64_t deadline;
	int64_t identity_check;
	int64_t last_write;
};

typedef enum fcgi_stream_result (*fcgi_stream_fn)(request_t *, struct fcgi_stream_state *);
void fcgi_stream_pool_notify(void *context, const char *session);

struct fcgi_stream_pool *fcgi_stream_pool_create(int threads, int queue_max, struct nb_log *logger);
void fcgi_stream_pool_destroy(struct fcgi_stream_pool *pool);

/* Success takes the wrapper's FCGX_Request, clears wrapper->fcgx, marks it
 * handed_off, and clears *owner. The wrapper storage itself remains borrowed.
 * Failure preserves the wrapper and its request. */
int fcgi_stream_pool_submit_take(struct fcgi_stream_pool *pool, request_t **owner, int64_t cursor,
				 fcgi_stream_fn fn);

void fcgi_stream_pool_status(struct fcgi_stream_pool *pool, int *active, int *queued,
			     int *capacity);

#endif
