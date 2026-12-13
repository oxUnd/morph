#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/services/input_resources.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <string.h>

void handle_post_action(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	if (!session || !store_session_owned_by(request->store, session, request->user_id)) {
		reply_403(request);
		return;
	}

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "type"));
	cJSON *payload = cJSON_GetObjectItemCaseSensitive(body, "payload");
	if (!type || !*type || !cJSON_IsObject(payload)) {
		reply_400(request, "type and object payload are required");
		return;
	}

	const cJSON *attachments = cJSON_GetObjectItemCaseSensitive(payload, "attachments");
	const cJSON *resources = cJSON_GetObjectItemCaseSensitive(payload, "resources");
	if (!strcmp(type, "prompt") && (attachments || resources)) {
		const char *display =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "text"));
		char *model_input NB_CLEANUP(nb_charp_cleanup) = NULL;
		rc = fcgi_input_resources_copy(request, attachments, resources, display, &model_input);
		if (rc) {
			fcgi_input_resources_error(request, rc);
			return;
		}

		if (!cJSON_AddStringToObject(payload, "display_text", display)) {
			reply_runtime_error(request, NB_ERR_NOMEM);
			return;
		}

		cJSON_DeleteItemFromObjectCaseSensitive(payload, "text");
		if (!cJSON_AddStringToObject(payload, "text", model_input)) {
			reply_runtime_error(request, NB_ERR_NOMEM);
			return;
		}
	}

	rc = fcgi_bridge_action(request->bridge, request->user_id, session, type, payload);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	reply_202_json(request, "{\"accepted\":true}");
}
