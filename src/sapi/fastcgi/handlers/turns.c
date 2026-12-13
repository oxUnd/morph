#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/services/input_resources.h"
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
	const cJSON *title_value = cJSON_GetObjectItemCaseSensitive(input, "title_input");
	if (title_value && !cJSON_IsString(title_value)) {
		reply_400(request, "title_input must be a string");
		return;
	}

	if (!prompt || !*prompt) {
		reply_400(request, "prompt must be a nonempty string");
		return;
	}

	char *model_input NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = fcgi_input_resources_copy(request,
					 cJSON_GetObjectItemCaseSensitive(input, "attachments"),
					 cJSON_GetObjectItemCaseSensitive(input, "resources"),
					 prompt, &model_input);
	if (rc) {
		fcgi_input_resources_error(request, rc);
		return;
	}

	rc = fcgi_bridge_start_key(request->bridge, request->user_id, session, model_input,
				   prompt, cJSON_GetStringValue(title_value), NULL, &result);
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
