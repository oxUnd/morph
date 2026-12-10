#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/presentation/response_feedback.h"
#include "persistence/orm/fcgi_shares.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/err.h>
#include <stdio.h>
#include <string.h>

struct share_guard {
	struct fcgi_bridge *bridge;
};

static void share_guard_cleanup(struct share_guard *guard)
{
	if (guard->bridge)
		fcgi_bridge_share_release(guard->bridge);
}

static void share_busy(request_t *request)
{
	fcgi_record_status(request, 429);
	FCGX_FPrintF(request->fcgx->out,
		     "Status: 429 Too Many Requests\r\nContent-Type: application/json\r\n"
		     "Cache-Control: no-store\r\nRetry-After: 1\r\n\r\n"
		     "{\"error\":\"Sharing is busy. Please try again.\"}");
}

static void share_reply(request_t *request, const struct fcgi_share *share)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!result || !cJSON_AddStringToObject(result, "id", share->id) ||
	    !cJSON_AddNumberToObject(result, "created_at", (double)share->created_at)) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(result);
	if (!json)
		reply_runtime_error(request, NB_ERR_NOMEM);
	else
		reply_200_json(request, json);
}

static int share_response_copy(request_t *request, const char *response, int64_t sequence,
			       cJSON **out)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params || !cJSON_AddNumberToObject(params, "limit", 1) ||
	    !cJSON_AddNumberToObject(params, "before_sequence", (double)(sequence + 1)))
		return NB_ERR_NOMEM;

	int rc = fcgi_bridge_session_request(request->bridge, request->user_id,
					     path_param_borrow(request, "id"), "history.list",
					     params, &history);
	if (rc)
		return rc;

	const cJSON *message =
		cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(history, "items"), 0);
	if (cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(message, "sequence_no")) !=
	    (double)sequence)
		return NB_ERR_NOT_FOUND;

	char identity[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY];
	rc = fcgi_response_feedback_id(message, identity);
	if (rc)
		return rc;

	if (strcmp(identity, response))
		return NB_ERR_AGAIN;

	*out = cJSON_Duplicate(message, 1);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

static int share_create(request_t *request, const char *response, int64_t sequence,
			struct fcgi_share *out)
{
	struct share_guard guard NB_CLEANUP(share_guard_cleanup) = {0};
	int admission = fcgi_bridge_share_acquire(request->bridge);
	if (admission)
		return admission;

	guard.bridge = request->bridge;
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *message NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *files NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!document)
		return NB_ERR_NOMEM;

	int rc = fcgi_request_object(request, &body);
	if (!rc)
		rc = share_response_copy(request, response, sequence, &message);

	if (rc)
		return rc;

	const char *content =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "content"));
	if (!content || !*content)
		return NB_ERR_NO_DATA;

	if (strlen(content) > 1024U * 1024U)
		return NB_ERR_TOO_BIG;

	rc = fcgi_files_share_copy(request, cJSON_GetObjectItemCaseSensitive(body, "files"),
				   &files);
	if (rc)
		return rc;

	if (!cJSON_AddStringToObject(document, "content", content) ||
	    !cJSON_AddItemToObject(document, "files", files))
		return NB_ERR_NOMEM;

	files = NULL;
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(document);
	return json ? store_share_create(request->store, request->user_id,
					 path_param_borrow(request, "id"), response, json, out)
		    : NB_ERR_NOMEM;
}

void handle_response_share(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	const char *response = path_param_borrow(request, "response");
	int64_t sequence = 0;
	if (fcgi_response_feedback_sequence(response, &sequence)) {
		reply_400(request, "invalid response ID");
		return;
	}

	if (!strcmp(request->method, "DELETE")) {
		int rc = store_share_revoke(request->store, request->user_id, session, response);
		if (rc)
			reply_runtime_error(request, rc);
		else
			reply_204(request);

		return;
	}

	struct fcgi_share share NB_CLEANUP(fcgi_share_cleanup) = {0};
	int rc = store_share_get_owned(request->store, request->user_id, session, response, &share);
	if (rc == NB_ERR_NOT_FOUND && !strcmp(request->method, "GET")) {
		if (!store_session_owned_by(request->store, session, request->user_id))
			reply_404(request);
		else
			reply_200_json(request, "null");

		return;
	}

	if (rc == NB_ERR_NOT_FOUND && !strcmp(request->method, "POST"))
		rc = share_create(request, response, sequence, &share);

	if (rc == NB_ERR_RESOURCE)
		share_busy(request);
	else if (rc == NB_ERR_TOO_BIG)
		reply_json(request, 413,
			   "{\"error\":\"Sharing supports up to 16 files, 8 MiB each and 16 MiB "
			   "total.\"}");
	else if (rc == NB_ERR_NO_SPACE)
		reply_json(request, 403,
			   "{\"error\":\"Storage quota exceeded. Revoke an existing link or share "
			   "without files.\"}");
	else if (rc == NB_ERR_AGAIN)
		reply_json(request, 409,
			   "{\"error\":\"The response or a referenced file changed. Refresh and "
			   "try again.\"}");
	else if (rc)
		reply_runtime_error(request, rc);
	else
		share_reply(request, &share);
}

void handle_public_share(request_t *request)
{
	static const char prefix[] = "Share ";
	const char *authorization = request->auth_hdr;
	if (!authorization || strncmp(authorization, prefix, sizeof(prefix) - 1)) {
		reply_404(request);
		return;
	}

	struct share_guard guard NB_CLEANUP(share_guard_cleanup) = {0};
	int admission = fcgi_bridge_share_acquire(request->bridge);
	if (admission) {
		share_busy(request);
		return;
	}

	guard.bridge = request->bridge;
	struct fcgi_share share NB_CLEANUP(fcgi_share_cleanup) = {0};
	int rc = store_share_get_public(request->store, authorization + sizeof(prefix) - 1, &share);
	if (rc) {
		reply_404(request);
		return;
	}

	size_t length = strlen(share.document);
	if (length < 2 || share.document[0] != '{' || share.document[length - 1] != '}') {
		reply_runtime_error(request, NB_ERR_PARSE);
		return;
	}

	nb_buf suffix NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&suffix, ",\"created_at\":%lld}", (long long)share.created_at)) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	size_t response_length = length - 1 + nb_buf_len(&suffix);
	fcgi_record_status(request, 200);
	FCGX_FPrintF(request->fcgx->out,
		     "Status: 200 OK\r\nContent-Type: application/json; charset=utf-8\r\n"
		     "Content-Length: %lu\r\nCache-Control: no-store\r\n"
		     "Referrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n"
		     "X-Robots-Tag: noindex, nofollow, noarchive\r\n\r\n",
		     (unsigned long)response_length);
	if (FCGX_PutStr(share.document, (int)(length - 1), request->fcgx->out) >= 0)
		FCGX_PutStr(nb_buf_cstr(&suffix), (int)nb_buf_len(&suffix), request->fcgx->out);
}
