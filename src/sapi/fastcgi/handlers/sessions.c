#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/security.h"
#include "sapi/fastcgi/presentation/session_title.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "sapi/fastcgi/presentation/response_feedback.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/err.h>
#include <nb/str.h>
#include <nb/url.h>
#include <nb/utf8.h>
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

void handle_skills(request_t *request)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !cJSON_AddStringToObject(params, "scope", "defaults")) {
		reply_500(request, "skill catalog allocation failed");
		return;
	}

	int rc = fcgi_bridge_request(request->bridge, request->user_id, "skill.list", params,
				     &result);
	if (rc)
		reply_runtime_error(request, rc);
	else
		reply_object(request, 200, result);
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

static int session_query(const request_t *request, nb_buf *filter)
{
	nb_url_query_iter iterator;
	nb_url_query_init(&iterator, nb_str_from_cstr(request->query ? request->query : ""));
	nb_str key, value;
	bool seen = false;
	while (nb_url_query_next(&iterator, &key, &value)) {
		if (!nb_str_eq(key, NB_STR_LIT("q")))
			continue;

		nb_buf decoded NB_CLEANUP(nb_buf_cleanup) = {0};
		if (seen || !value.ptr || nb_url_decode(value, true, &decoded, NULL) ||
		    nb_str_find_char(nb_buf_str(&decoded), 0) != SIZE_MAX ||
		    !nb_utf8_valid(nb_buf_str(&decoded)))
			return NB_ERR_INVAL;

		seen = true;
		nb_buf_append_str(filter, nb_utf8_trim(nb_buf_str(&decoded)));
	}

	return nb_buf_status(filter);
}

static int list_owned_sessions(request_t *request, int limit, int offset,
			       cJSON *items, bool *more)
{
	char *mapping_json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = store_session_mappings(request->store, request->user_id, limit + 1, offset,
					&mapping_json);
	cJSON *mapping NB_CLEANUP(cJSON_DeleteOwner) =
		mapping_json ? cJSON_Parse(mapping_json) : NULL;
	if (rc || !mapping)
		return rc ? rc : NB_ERR_NOMEM;

	int count = cJSON_GetArraySize(mapping);
	for (int i = 0; i < count && i < limit; i++) {
		const char *session = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(mapping, i), "id"));
		cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		rc = fcgi_bridge_session_request(request->bridge, request->user_id, session,
						 "session.get", NULL, &metadata);
		if (rc)
			return rc;

		rc = fcgi_session_title_add(request->store, request->user_id,
					    session, metadata);
		if (rc)
			return rc;

		public_session(metadata, session);
		if (!cJSON_AddItemToArray(items, metadata))
			return NB_ERR_NOMEM;

		metadata = NULL;
	}

	*more = count > limit;
	return NB_OK;
}

static int search_sessions(request_t *request, const char *filter, int limit, int skip,
			   cJSON *items, bool *more)
{
	int added = 0;
	int cursor = 0;
	for (;;) {
		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON *page NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		if (!params || !cJSON_AddStringToObject(params, "filter", filter) ||
		    !cJSON_AddNumberToObject(params, "limit", FCGI_SESSION_LOOKUP_MAX) ||
		    !cJSON_AddNumberToObject(params, "offset", cursor))
			return NB_ERR_NOMEM;

		int rc = fcgi_bridge_request(request->bridge, request->user_id, "session.list",
					     params, &page);
		if (rc)
			return rc;

		cJSON *sessions = cJSON_GetObjectItemCaseSensitive(page, "sessions");
		int count = cJSON_GetArraySize(sessions);
		if (!cJSON_IsArray(sessions) || count > FCGI_SESSION_LOOKUP_MAX)
			return NB_ERR_STATE;

		/* Only named sessions mapped to this Web user count toward the page. */
		struct fcgi_session_lookup entries[FCGI_SESSION_LOOKUP_MAX] = {0};
		cJSON *matches[FCGI_SESSION_LOOKUP_MAX];
		size_t named = 0;
		cJSON *session;
		cJSON_ArrayForEach(session, sessions) {
			if (fcgi_session_title_is_automatic(session))
				continue;

			const cJSON *id = cJSON_GetObjectItemCaseSensitive(session, "id");
			if (!cJSON_IsNumber(id))
				return NB_ERR_STATE;

			entries[named].runtime_id = (int64_t)cJSON_GetNumberValue(id);
			matches[named++] = session;
		}

		rc = store_session_web_ids(request->store, request->user_id, entries, named);
		if (rc)
			return rc;

		for (size_t i = 0; i < named; i++) {
			if (!entries[i].web_id[0])
				continue;

			if (skip) {
				skip--;
				continue;
			}

			if (added == limit) {
				*more = true;
				return NB_OK;
			}

			cJSON *item NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_DetachItemViaPointer(sessions, matches[i]);
			public_session(item, entries[i].web_id);
			const char *name = cJSON_GetStringValue(
				cJSON_GetObjectItemCaseSensitive(item, "name"));
			if (!name || !cJSON_AddStringToObject(item, "title", name) ||
			    !cJSON_AddItemToArray(items, item))
				return NB_ERR_NOMEM;

			item = NULL;
			added++;
		}

		if (count < FCGI_SESSION_LOOKUP_MAX)
			return NB_OK;

		if (cursor > INT_MAX - count)
			return NB_ERR_RANGE;

		cursor += count;
	}
}

void handle_list_sessions(request_t *request)
{
	nb_buf filter NB_CLEANUP(nb_buf_cleanup) = {0};
	if (session_query(request, &filter)) {
		reply_400(request, "q must be a single UTF-8 title query");
		return;
	}

	int64_t requested = query_i64(request, "limit", 50);
	int limit = requested > 0 && requested <= 200 ? (int)requested : 50;
	int64_t offset = query_i64(request, "offset", 0);
	if (offset > INT_MAX) {
		reply_400(request, "offset exceeds supported range");
		return;
	}

	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = result ? cJSON_AddArrayToObject(result, "items") : NULL;
	if (!items) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	bool more = false;
	int rc = nb_buf_len(&filter)
		? search_sessions(request, nb_buf_cstr(&filter), limit, (int)offset, items, &more)
		: list_owned_sessions(request, limit, (int)offset, items, &more);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	cJSON_AddNumberToObject(result, "limit", limit);
	cJSON_AddNumberToObject(result, "offset", (double)offset);
	cJSON_AddBoolToObject(result, "has_more", more);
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

	rc = fcgi_session_title_add(request->store, request->user_id,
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

	rc = fcgi_session_title_add(request->store, request->user_id,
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
