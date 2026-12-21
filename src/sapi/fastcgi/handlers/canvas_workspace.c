#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_canvas_operation.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <string.h>

static void canvas_error(request_t *request, int rc)
{
	if (rc == NB_ERR_AGAIN || rc == NB_ERR_EXISTS)
		reply_json(request, 409, "{\"error\":\"canvas_revision_conflict\"}");
	else if (rc == NB_ERR_NOT_PERMITTED)
		reply_403(request);
	else if (rc == MORPH_ERR_CANVAS_OUTPUT_IN_USE)
		reply_json(request, 400,
			   "{\"error\":\"A generation card still needs this file. "
			   "Keep the file when editing the layout.\"}");
	else if (rc == NB_ERR_STALE)
		reply_json(request, 400,
			   "{\"error\":\"This canvas has version history. Refresh this page "
			   "before editing with an outdated client.\"}");
	else
		reply_runtime_error(request, rc);
}

void handle_canvas_operations(request_t *request)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int64_t after = 0;
	int rc = fcgi_query_i64(request, "after", 0, &after);
	if (!rc)
		rc = canvas_operation_list(request->store, path_param_borrow(request, "id"),
					   request->user_id, request->username, after, &json);

	if (rc)
		canvas_error(request, rc);
	else
		reply_200_json(request, json);
}

void handle_canvas_workspace(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (!strcmp(request->method, "GET")) {
		int rc = canvas_board_snapshot(request->store, session, request->user_id, &json);
		if (rc)
			canvas_error(request, rc);
		else
			reply_200_json(request, json);

		return;
	}

	const char *revision = FCGX_GetParam("HTTP_IF_MATCH", request->fcgx->envp);
	if (!revision || !*revision) {
		reply_json(request, 428, "{\"error\":\"Canvas writes require If-Match.\"}");
		return;
	}

	size_t length = 0;
	int rc = fcgi_read_body(request, &json, &length);
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct canvas_operation_ack ack = {0};
	if (!rc && strlen(json) != length)
		rc = NB_ERR_INVAL;

	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) =
		rc ? NULL : cJSON_ParseWithOpts(json, NULL, true);
	bool journal = cJSON_GetObjectItemCaseSensitive(payload, "operation") != NULL;
	if (!rc && journal)
		rc = canvas_operation_commit(request->store, session, request->user_id, revision,
					     payload, &ack);
	else if (!rc)
		rc = canvas_board_put(request->store, session, request->user_id, revision, json,
				      &board);

	if (rc) {
		canvas_error(request, rc);
		return;
	}

	const cJSON *document =
		journal ? cJSON_GetObjectItemCaseSensitive(payload, "document") : payload;
	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!response || !cJSON_AddStringToObject(response, "id", journal ? ack.id : board.id) ||
	    !cJSON_AddBoolToObject(response, "canvas_has_content",
				   canvas_document_has_content(document)) ||
	    !cJSON_AddStringToObject(response, "revision",
				     journal ? ack.revision : board.revision) ||
	    (journal && (!cJSON_AddNumberToObject(response, "seq", (double)ack.sequence) ||
			 !cJSON_AddBoolToObject(response, "replayed", ack.replayed)))) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	char *body NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(response);
	if (!body) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	if (!ack.replayed)
		events_publish(request->store, session, "canvas.updated", body);

	reply_200_json(request, body);
}

void handle_canvas_members(request_t *request)
{
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (!rc)
		rc = canvas_board_members(
			request->store, path_param_borrow(request, "id"), request->user_id,
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "username")),
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "role")));

	if (rc)
		canvas_error(request, rc);
	else
		reply_204(request);
}

void handle_canvas_comments(request_t *request)
{
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (!rc)
		rc = canvas_board_comment(
			request->store, path_param_borrow(request, "id"), request->user_id,
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "item_id")),
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "text")));

	if (rc)
		canvas_error(request, rc);
	else
		reply_204(request);
}

void handle_shared_canvases(request_t *request)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_board_shared(request->store, request->user_id, &json);
	if (rc)
		canvas_error(request, rc);
	else
		reply_200_json(request, json);
}

void handle_canvas_file(request_t *request)
{
	char owner[64], root[16], workspace[PATH_MAX], output[PATH_MAX];
	char *path NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_board_file(request->store, path_param_borrow(request, "id"),
				   request->user_id, path_param_borrow(request, "item"), owner,
				   root, &path);
	if (!rc)
		rc = fcgi_bridge_file_roots(request->bridge, owner, workspace, output,
					    sizeof(output));

	if (rc) {
		canvas_error(request, rc);
		return;
	}

	fcgi_file_send(request, owner, !strcmp(root, "output") ? output : workspace, path);
}
