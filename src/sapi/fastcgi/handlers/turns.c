#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/cleanup.h>
#include <nb/err.h>

void handle_post_turn(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	if (!session || !store_session_owned_by(request->store, session, request->user_id)) {
		reply_403(request);
		return;
	}

	cJSON *input NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &input);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	const char *prompt =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, "prompt"));
	if (!prompt || !*prompt) {
		reply_400(request, "prompt must be a nonempty string");
		return;
	}

	rc = fcgi_bridge_start(request->bridge, request->user_id, session, prompt, &result);
	if (rc == NB_ERR_NO_SPACE || rc == NB_ERR_AGAIN) {
		reply_json(request, 429, "{\"error\":\"quota_exceeded\"}");
		return;
	}

	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	cJSON_AddBoolToObject(result, "accepted", 1);
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(result);
	if (!json) {
		reply_500(request, "response allocation failed");
		return;
	}

	reply_202_json(request, json);
}
