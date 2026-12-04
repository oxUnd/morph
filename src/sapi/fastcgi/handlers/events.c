#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/auth.h"
#include "sapi/fastcgi/event_store.h"
#include "sapi/fastcgi/stream_pool.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_artifacts.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/signal.h>
#include <nb/time.h>
#include <errno.h>
#include <stdlib.h>

#define SSE_HEARTBEAT_SECONDS 15
#define SSE_LIFETIME_NS INT64_C(3600000000000)

static int snapshot_write(request_t *request, const char *session, int64_t *cursor)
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

	if (rc)
		return rc;

	char *artifacts_json NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = store_artifact_list_json(request->store, request->user_id, session, &artifacts_json);
	if (rc)
		return rc;

	cJSON *artifacts = cJSON_Parse(artifacts_json);
	if (!artifacts)
		return NB_ERR_NOMEM;

	cJSON_AddItemToObject(snapshot, "artifacts", artifacts);
	cJSON_AddItemToObject(snapshot, "history", history);
	history = NULL;
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(snapshot);
	if (!json)
		return NB_ERR_NOMEM;

	sse_write_event(request, frontier, "snapshot", json);
	*cursor = frontier;
	return sse_flush(request);
}

static void sse_serve(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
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

	sse_write_headers(request);
	sse_write_event(request, 0, "ready", "{}");
	if (sse_flush(request))
		return;

	if (!cursor && snapshot_write(request, session, &cursor))
		return;

	int64_t deadline = nb_time_deadline_after_ns(SSE_LIFETIME_NS);
	int64_t identity_check = nb_time_monotonic_ms();
	while (nb_time_remaining_ns(deadline)) {
		if (request->shutdown && nb_atomic_int_load(request->shutdown))
			break;

		struct event_record event = {0};
		int rc = events_wait_after(request->store, session, cursor, SSE_HEARTBEAT_SECONDS,
					   &event);
		if (nb_time_monotonic_ms() - identity_check >= 15000) {
			identity_check = nb_time_monotonic_ms();
			if (!auth_check(request)) {
				free(event.payload_json);
				break;
			}
		}

		if (rc == NB_ERR_STALE) {
			sse_write_event(request, 0, "resync_required",
					"{\"reason\":\"replay_gap\"}");
			if (snapshot_write(request, session, &cursor))
				break;

			continue;
		}

		if (rc < 0)
			break;

		if (rc) {
			sse_write_event(request, event.id, event.type, event.payload_json);
			cursor = event.id;
			free(event.payload_json);
		} else {
			sse_write_heartbeat(request);
		}

		if (sse_flush(request))
			break;
	}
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

	int rc = fcgi_stream_pool_submit_take(request->streams, &request, sse_serve);
	if (rc)
		reply_runtime_error(request, rc);
}
