#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/auth.h"
#include "sapi/fastcgi/event_store.h"
#include "sapi/fastcgi/stream_pool.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/signal.h>
#include <nb/time.h>
#include <errno.h>
#include <stdlib.h>
#include <time.h>

#define SSE_BATCH_BYTES (256 * 1024)
#define SSE_BATCH_MAX 32
#define SSE_LIFETIME_NS INT64_C(3600000000000)

static bool sse_write_event(nb_buf *output, int64_t id, const char *type, const char *json)
{
	return nb_buf_printf(output, "id: %lld\nevent: %s\ndata: %s\n\n", (long long)id, type,
			     json);
}

static int snapshot_write(request_t *request, const char *session, struct fcgi_stream_state *state)
{
	cJSON *snapshot NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	/* Capture before queries; later events remain readable and are deduplicated
	 * against the runtime snapshot sequence by the browser. */
	int64_t frontier = events_frontier(request->store);
	int rc = fcgi_bridge_session_request(request->bridge, request->user_id, session,
					     "history.list", NULL, &history);
	if (!rc)
		rc = fcgi_bridge_snapshot(request->bridge, request->user_id, session, &snapshot);
	if (!rc)
		rc = fcgi_media_history_enrich(request->bridge, request->store, request->user_id,
					       session, history);

	if (rc)
		return rc;

	bool has_content = false;
	if (!canvas_board_has_content(request->store, session, &has_content) &&
	    !cJSON_AddBoolToObject(snapshot, "canvas_has_content", has_content))
		return NB_ERR_NOMEM;

	if (!cJSON_AddItemToObject(snapshot, "history", history))
		return NB_ERR_NOMEM;

	history = NULL;
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(snapshot);
	if (!json)
		return NB_ERR_NOMEM;

	state->cursor = frontier;
	return sse_write_event(&state->output, frontier, "snapshot", json) ? NB_OK : NB_ERR_NOMEM;
}

static enum fcgi_stream_result sse_start(request_t *request, struct fcgi_stream_state *state)
{
	fcgi_record_status(request, 200);
	if (!nb_buf_printf(&state->output,
			   "Status: 200 OK\r\n"
			   "Content-Type: text/event-stream; charset=utf-8\r\n"
			   "Cache-Control: no-cache, no-transform\r\n"
			   "Connection: keep-alive\r\n"
			   "X-Accel-Buffering: no\r\n"
			   "X-Request-Id: %s\r\n\r\n",
			   request->request_id) ||
	    !sse_write_event(&state->output, 0, "ready", "{}"))
		return FCGI_STREAM_CLOSE;

	state->deadline = nb_time_deadline_after_ns(SSE_LIFETIME_NS);
	state->identity_check = nb_time_monotonic_ms();
	state->last_write = state->identity_check;
	state->started = true;
	state->snapshot_pending = !state->cursor;
	return FCGI_STREAM_MORE;
}

static enum fcgi_stream_result sse_serve(request_t *request, struct fcgi_stream_state *state)
{
	if (request->shutdown && nb_atomic_int_load(request->shutdown))
		return FCGI_STREAM_CLOSE;

	if (!state->started)
		return sse_start(request, state);

	const char *session = path_param_borrow(request, "id");
	if (!nb_time_remaining_ns(state->deadline))
		return FCGI_STREAM_CLOSE;

	int64_t now = nb_time_monotonic_ms();
	if (now - state->identity_check >= SSE_HEARTBEAT_MS) {
		if (!auth_check(request))
			return FCGI_STREAM_CLOSE;

		state->identity_check = now;
	}

	if (state->snapshot_pending) {
		state->snapshot_pending = false;
		if (snapshot_write(request, session, state))
			return FCGI_STREAM_CLOSE;

		state->last_write = nb_time_monotonic_ms();
		return FCGI_STREAM_MORE;
	}

	int64_t frontier = events_frontier(request->store);
	for (int index = 0; index < SSE_BATCH_MAX; index++) {
		struct event_record event = {0};
		int rc = events_wait_after(request->store, session, state->cursor, 0, &event);
		if (rc == NB_ERR_STALE) {
			if (!sse_write_event(&state->output, 0, "resync_required",
					     "{\"reason\":\"replay_gap\"}") ||
			    snapshot_write(request, session, state))
				return FCGI_STREAM_CLOSE;

			state->last_write = nb_time_monotonic_ms();
			return FCGI_STREAM_MORE;
		}

		if (rc < 0)
			return FCGI_STREAM_CLOSE;

		if (!rc) {
			/* Skip unrelated events only up to the pre-read frontier. */
			if (state->cursor < frontier)
				state->cursor = frontier;

			if (now - state->last_write >= SSE_HEARTBEAT_MS) {
				if (!nb_buf_printf(&state->output, ": hb %lld\n\n",
						   (long long)time(NULL)))
					return FCGI_STREAM_CLOSE;

				state->last_write = now;
			}

			return FCGI_STREAM_IDLE;
		}

		sse_write_event(&state->output, event.id, event.type, event.payload_json);
		state->cursor = event.id;
		free(event.payload_json);
		if (!nb_buf_ok(&state->output))
			return FCGI_STREAM_CLOSE;

		state->last_write = nb_time_monotonic_ms();
		if (nb_buf_len(&state->output) >= SSE_BATCH_BYTES)
			return FCGI_STREAM_MORE;
	}

	return FCGI_STREAM_MORE;
}

void handle_sse(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	if (!session || !store_session_owned_by(request->store, session, request->user_id)) {
		reply_403(request);
		return;
	}

	if (!request->streams) {
		reply_500(request, "stream pool unavailable");
		return;
	}

	int64_t cursor = 0;
	if (request->last_event_id && *request->last_event_id) {
		char *end = NULL;
		errno = 0;
		long long parsed = strtoll(request->last_event_id, &end, 10);
		if (errno || !end || *end || parsed < 0) {
			reply_400(request, "invalid Last-Event-ID");
			return;
		}

		cursor = (int64_t)parsed;
	}

	int rc = fcgi_stream_pool_submit_take(request->streams, &request, cursor, sse_serve);
	if (rc)
		reply_runtime_error(request, rc);
}
