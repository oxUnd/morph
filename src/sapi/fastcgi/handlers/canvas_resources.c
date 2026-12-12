#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <math.h>
#include <string.h>

static void resource_reply(request_t *request, int rc, const char *body)
{
	if (!rc)
		reply_200_json(request, body ? body : "{}");
	else if (rc == NB_ERR_AGAIN || rc == NB_ERR_EXISTS)
		reply_json(request, 409, "{\"error\":\"resource_revision_conflict\"}");
	else
		reply_runtime_error(request, rc);
}

static int presence_validate(cJSON *value, request_t *request)
{
	const cJSON *selected = cJSON_GetObjectItemCaseSensitive(value, "selected");
	if (selected && (!cJSON_IsArray(selected) || cJSON_GetArraySize(selected) > 100))
		return NB_ERR_INVAL;

	for (const cJSON *item = selected ? selected->child : NULL; item; item = item->next) {
		const char *id = cJSON_GetStringValue(item);
		if (!id || strlen(id) > 200)
			return NB_ERR_INVAL;
	}

	const cJSON *cursor = cJSON_GetObjectItemCaseSensitive(value, "cursor");
	if (cursor) {
		const char *const coordinates[] = {"x", "y"};
		for (size_t index = 0; index < NB_ARRAY_SIZE(coordinates); index++) {
			double number = cJSON_GetNumberValue(
				cJSON_GetObjectItemCaseSensitive(cursor, coordinates[index]));
			if (!isfinite(number) || fabs(number) > 100000)
				return NB_ERR_INVAL;
		}
	}

	cJSON_DeleteItemFromObjectCaseSensitive(value, "username");
	return cJSON_AddStringToObject(value, "username", request->username) ? NB_OK : NB_ERR_NOMEM;
}

void handle_canvas_resources(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	const char *kind = path_param_borrow(request, "kind");
	const char *id = path_param_borrow(request, "resource");
	char *result NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (!kind ||
	    (strcmp(kind, "template") && strcmp(kind, "history") && strcmp(kind, "presence"))) {
		reply_404(request);
		return;
	}

	int rc;
	if (!strcmp(request->method, "GET")) {
		rc = id ? canvas_resource_get(request->store, session, request->user_id, kind, id,
					      &result)
			: canvas_resource_list(request->store, session, request->user_id, kind,
					       &result);
		resource_reply(request, rc, result);
		return;
	}

	if (!strcmp(kind, "history") || !id) {
		reply_403(request);
		return;
	}

	const char *revision = FCGX_GetParam("HTTP_IF_MATCH", request->fcgx->envp);
	if (!revision || !*revision) {
		reply_json(request, 428, "{\"error\":\"Resource writes require If-Match.\"}");
		return;
	}

	if (!strcmp(request->method, "DELETE")) {
		rc = canvas_resource_remove(request->store, session, request->user_id, kind, id,
					    revision);
		resource_reply(request, rc, NULL);
		return;
	}

	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = fcgi_request_object(request, &value);
	if (!rc && !strcmp(kind, "template")) {
		const char *name =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, "name"));
		const char *visibility =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, "visibility"));
		rc = !name || !*name || strlen(name) > 200
			     ? NB_ERR_INVAL
			     : canvas_document_validate(
				       cJSON_GetObjectItemCaseSensitive(value, "document"));
		if (!visibility || (strcmp(visibility, "personal") && strcmp(visibility, "board")))
			rc = NB_ERR_INVAL;

		struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
		if (!rc)
			rc = canvas_board_get(request->store, session, request->user_id, &board);

		if (!rc && strcmp(board.owner, request->user_id)) {
			cJSON *original NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
			if (!canvas_document_references_retained(
				    original, cJSON_GetObjectItemCaseSensitive(value, "document")))
				rc = NB_ERR_NOT_PERMITTED;
		}

		cJSON_DeleteItemFromObjectCaseSensitive(value, "file_owner");
		if (!rc && !cJSON_AddStringToObject(value, "file_owner", board.owner))
			rc = NB_ERR_NOMEM;

	} else if (!rc) {
		char *text NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(value);
		rc = !text		   ? NB_ERR_NOMEM
		     : strlen(text) > 4096 ? NB_ERR_RANGE
					   : presence_validate(value, request);
	}

	if (!rc)
		rc = canvas_resource_put(request->store, session, request->user_id, kind, id,
					 revision, value, &result);

	if (!rc)
		events_publish(request->store, session, "canvas.resources.updated", "{}");

	resource_reply(request, rc, result);
}
