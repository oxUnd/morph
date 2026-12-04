#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/cleanup.h>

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
	const cJSON *payload = cJSON_GetObjectItemCaseSensitive(body, "payload");
	if (!type || !*type || !cJSON_IsObject(payload)) {
		reply_400(request, "type and object payload are required");
		return;
	}

	rc = fcgi_bridge_action(request->bridge, request->user_id, session, type, payload);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	reply_202_json(request, "{\"accepted\":true}");
}
