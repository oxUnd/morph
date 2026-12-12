#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/security.h"
#include "sapi/fastcgi/presentation/session_title.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "sapi/fastcgi/presentation/response_feedback.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/str.h>
#include <limits.h>
#include <string.h>

static void reply_object(request_t *request, int status, const cJSON *object)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(object);
	if (!json) {
		reply_500(request, "response allocation failed");
		return;
	}

	reply_json(request, status, json);
}

static void public_session(cJSON *session, const char *web_id)
{
	const cJSON *display = cJSON_GetObjectItemCaseSensitive(session, "display_id");
	const char *id = web_id ? web_id : cJSON_GetStringValue(display);
	if (id) {
		cJSON_DeleteItemFromObjectCaseSensitive(session, "id");
		cJSON_AddStringToObject(session, "id", id);
	}

	cJSON_DeleteItemFromObjectCaseSensitive(session, "session_id");
}

void handle_create_session(request_t *request)
{
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	const char *model = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "model"));
	if (model && !strcmp(model, "default"))
		cJSON_DeleteItemFromObjectCaseSensitive(body, "model");

	rc = fcgi_bridge_request(request->bridge, request->user_id, "session.create", body,
				 &result);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	const char *display =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result, "display_id"));
	int64_t runtime_id =
		(int64_t)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(result, "id"));
	char web_id[64];
	rc = display ? fcgi_random_id("ses_", web_id, sizeof(web_id)) : NB_ERR_STATE;
	if (!rc)
		rc = store_session_attach(request->store, request->user_id, web_id, runtime_id);
	if (rc) {
		cJSON *rollback NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (rollback) {
			cJSON_AddNumberToObject(rollback, "session_id", (double)runtime_id);
			fcgi_bridge_request(request->bridge, request->user_id, "session.delete",
					    rollback, NULL);
		}

		reply_runtime_error(request, rc);
		return;
	}

	public_session(result, web_id);
	reply_object(request, 201, result);
}

void handle_list_sessions(request_t *request)
{
	int64_t requested = query_i64(request, "limit", 50);
	int limit = requested > 0 && requested <= 200 ? (int)requested : 50;
	int64_t offset = query_i64(request, "offset", 0);
	if (offset > INT_MAX) {
		reply_400(request, "offset exceeds supported range");
		return;
	}

	char *mapping_json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = store_session_mappings(request->store, request->user_id, limit + 1, (int)offset,
					&mapping_json);
	cJSON *mapping NB_CLEANUP(cJSON_DeleteOwner) =
		mapping_json ? cJSON_Parse(mapping_json) : NULL;
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = result ? cJSON_AddArrayToObject(result, "items") : NULL;
	if (rc || !mapping || !items) {
		reply_runtime_error(request, rc ? rc : NB_ERR_NOMEM);
		return;
	}

	int count = cJSON_GetArraySize(mapping);
	for (int i = 0; i < count && i < limit; i++) {
		const char *session = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(mapping, i), "id"));
		cJSON *metadata = NULL;
		rc = fcgi_bridge_session_request(request->bridge, request->user_id, session,
						 "session.get", NULL, &metadata);
		if (rc) {
			reply_runtime_error(request, rc);
			return;
		}

		rc = fcgi_session_title_add(request->bridge, request->store, request->user_id,
					    session, metadata);
		if (rc) {
			cJSON_Delete(metadata);
			reply_runtime_error(request, rc);
			return;
		}

		public_session(metadata, session);
		cJSON_AddItemToArray(items, metadata);
	}

	cJSON_AddNumberToObject(result, "limit", limit);
	cJSON_AddNumberToObject(result, "offset", (double)offset);
	cJSON_AddBoolToObject(result, "has_more", count > limit);
	reply_object(request, 200, result);
}

void handle_get_session(request_t *request)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_bridge_session_request(request->bridge, request->user_id,
					     path_param_borrow(request, "id"), "session.get", NULL,
					     &result);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	rc = fcgi_session_title_add(request->bridge, request->store, request->user_id,
				    path_param_borrow(request, "id"), result);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	public_session(result, path_param_borrow(request, "id"));
	reply_object(request, 200, result);
}

void handle_update_session(request_t *request)
{
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	rc = fcgi_bridge_session_request(request->bridge, request->user_id,
					 path_param_borrow(request, "id"), "session.update", body,
					 &result);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	rc = fcgi_session_title_add(request->bridge, request->store, request->user_id,
				    path_param_borrow(request, "id"), result);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	public_session(result, path_param_borrow(request, "id"));
	reply_object(request, 200, result);
}

void handle_list_messages(request_t *request)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	int64_t limit = query_i64(request, "limit", 100);
	if (limit < 1 || limit > 500)
		limit = 100;

	int64_t file_refs = 0;
	if (fcgi_query_i64(request, "file_refs", 0, &file_refs) || file_refs > 1) {
		reply_400(request, "invalid file reference mode");
		return;
	}

	cJSON_AddNumberToObject(params, "limit", (double)limit);
	cJSON_AddNumberToObject(params, "before_sequence", (double)query_i64(request, "before", 0));
	int rc = fcgi_bridge_session_request(request->bridge, request->user_id,
					     path_param_borrow(request, "id"), "history.list",
					     params, &result);
	if (!rc && !file_refs)
		rc = fcgi_response_feedback_enrich(request->store, request->user_id,
						   path_param_borrow(request, "id"), result);

	if (!rc && !file_refs)
		rc = fcgi_media_history_enrich(request->bridge, request->store, request->user_id,
					       path_param_borrow(request, "id"), result);

	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	cJSON *item;
	cJSON_ArrayForEach (item, cJSON_GetObjectItemCaseSensitive(result, "items")) {
		cJSON_AddNumberToObject(item, "id",
					cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(
						item, "sequence_no")));
		cJSON_AddNumberToObject(item, "token_count", 0);
		cJSON_AddBoolToObject(
			item, "compressed",
			!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "active")));
	}

	cJSON_AddNumberToObject(result, "limit", (double)limit);
	reply_object(request, 200, result);
}

void handle_delete_session(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	int rc = fcgi_bridge_canvas_clear(request->bridge, request->user_id, session);
	if (rc && rc != NB_ERR_NOT_FOUND) {
		reply_runtime_error(request, rc);
		return;
	}

	rc = fcgi_bridge_session_request(request->bridge, request->user_id, session,
					 "session.delete", NULL, NULL);
	if (rc && rc != NB_ERR_NOT_FOUND) {
		reply_runtime_error(request, rc);
		return;
	}

	rc = store_session_forget(request->store, session, request->user_id);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	fcgi_bridge_session_removed(request->bridge, request->user_id, session);
	reply_204(request);
}
