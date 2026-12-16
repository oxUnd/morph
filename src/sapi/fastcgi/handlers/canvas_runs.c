#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/services/canvas_execution.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include <nb/cleanup.h>
#include <string.h>
#include <stdlib.h>

void handle_canvas_runs(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	const char *id = path_param_borrow(request, "run");
	char *result NB_CLEANUP(nb_charp_cleanup) = NULL;
	struct canvas_reference_error diagnostic = {0};
	int rc;
	if (strstr(request->path, "/models")) {
		cJSON *models NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		rc = fcgi_bridge_session_request(request->bridge, request->user_id, session,
						 "model.get", NULL, &models);
		if (!rc) {
			result = cJSON_PrintUnformatted(models);
			if (!result)
				rc = NB_ERR_NOMEM;
		}
	} else if (!strcmp(request->method, "GET")) {
		rc = id ? canvas_resource_get(request->store, session, request->user_id, "run", id,
					      &result)
			: canvas_resource_list(request->store, session, request->user_id, "run",
					       &result);
	} else if (id) {
		cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		rc = request->content_length > 0 ? fcgi_request_object(request, &value) : NB_OK;
		const cJSON *selector = value ? value->child : NULL;
		const char *node = cJSON_GetStringValue(selector);
		if (!rc && selector &&
		    (selector->next || !selector->string || strcmp(selector->string, "node_id") ||
		     !node || !*node))
			rc = NB_ERR_INVAL;

		if (!rc)
			rc = node ? canvas_execution_cancel_step(request->bridge, request->store,
				session,
				request->user_id, id, node, &result)
				: canvas_execution_cancel(request->bridge, request->store, session,
					request->user_id, id, &result);
	} else {
		cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		rc = fcgi_request_object(request, &value);
		if (!rc)
			rc = canvas_execution_submit(request->bridge, request->store,
				session, request->user_id,
						     value, strstr(request->path, "/plan") != NULL,
						     &result, &diagnostic);

		if (!rc && !strstr(request->path, "/plan")) {
			const char *run_id = cJSON_GetStringValue(
				cJSON_GetObjectItemCaseSensitive(value, "request_id"));
			char *started NB_CLEANUP(nb_charp_cleanup) = NULL;
			rc = canvas_execution_chat_start(request->bridge, request->store, session,
							 request->user_id, run_id, &started);
			if (!rc) {
				free(result);
				result = started;
				started = NULL;
			}
		}
	}

	if (!rc && !strcmp(request->method, "GET") && !id && !strstr(request->path, "/models")) {
		cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(result);
		cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
		for (cJSON *item = items ? items->child : NULL; item; item = item->next) {
			cJSON *steps = cJSON_GetObjectItemCaseSensitive(
				cJSON_GetObjectItemCaseSensitive(item, "value"), "steps");
			for (cJSON *step = steps ? steps->child : NULL; step; step = step->next) {
				const char *const fields[] = {
					"input", "prompt", "settings", "contract",
					"follow_controls", "tool_call_ids"};
				for (size_t index = 0; index < NB_ARRAY_SIZE(fields); index++)
					cJSON_DeleteItemFromObjectCaseSensitive(step,
										fields[index]);
			}
		}

		char *compact NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(list);
		if (compact) {
			free(result);
			result = compact;
			compact = NULL;
		} else {
			rc = NB_ERR_NOMEM;
		}
	}

	if (!rc)
		reply_200_json(request, result);
	else if (*diagnostic.message) {
		cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		char *json NB_CLEANUP(nb_charp_cleanup) =
			cJSON_AddStringToObject(body, "error", diagnostic.message)
				? cJSON_PrintUnformatted(body) : NULL;
		if (json)
			reply_json(request, rc == NB_ERR_NOT_FOUND ? 404 : 400, json);
		else
			reply_runtime_error(request, NB_ERR_NOMEM);
	} else if (rc == NB_ERR_INVAL || rc == NB_ERR_NOT_FOUND)
		reply_json(request, rc == NB_ERR_NOT_FOUND ? 404 : 400,
			"{\"error\":\"Canvas input, model choice or generation settings "
			"are unavailable. Choose a configured model and supported settings "
			"before running.\"}");
	else if (rc == NB_ERR_BUSY || rc == NB_ERR_EXISTS || rc == NB_ERR_AGAIN)
		reply_json(request, 409,
			   "{\"error\":\"Canvas changed, a workflow is already running, "
			   "or request_id was reused with different arguments. Refresh before "
			   "retrying.\"}");
	else if (rc == NB_ERR_UNSUPPORTED)
		reply_json(request, 409,
			"{\"error\":\"This branch cannot be stopped independently. "
			"Use Stop workflow "
			"to interrupt the owning Chat turn; no unrelated branch was stopped.\"}");
	else
		reply_runtime_error(request, rc);
}
