#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/presentation/response_feedback.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <string.h>

void handle_response_feedback(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	const char *response = path_param_borrow(request, "response");
	int64_t sequence = 0;
	if (fcgi_response_feedback_sequence(response, &sequence)) {
		reply_400(request, "invalid response ID");
		return;
	}

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	const cJSON *value = cJSON_GetObjectItemCaseSensitive(body, "rating");
	const char *rating = cJSON_GetStringValue(value);
	if (!cJSON_IsNull(value) && (!rating || (strcmp(rating, "up") && strcmp(rating, "down")))) {
		reply_400(request, "rating must be up, down or null");
		return;
	}

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params || !cJSON_AddNumberToObject(params, "limit", 1) ||
	    !cJSON_AddNumberToObject(params, "before_sequence", (double)(sequence + 1))) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	rc = fcgi_bridge_session_request(request->bridge, request->user_id, session, "history.list",
					 params, &history);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	const cJSON *message =
		cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(history, "items"), 0);
	if (cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(message, "sequence_no")) !=
	    (double)sequence) {
		reply_404(request);
		return;
	}

	char expected[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY];
	rc = fcgi_response_feedback_id(message, expected);
	if (rc == NB_ERR_NO_DATA) {
		reply_400(request, "feedback requires an assistant response");
		return;
	}

	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	if (strcmp(expected, response)) {
		reply_json(request, 409,
			   "{\"error\":\"Response changed. Refresh and try again.\"}");
		return;
	}

	const char *turn =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "turn_id"));
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!result || !(rating ? cJSON_AddStringToObject(result, "rating", rating)
				: cJSON_AddNullToObject(result, "rating"))) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(result);
	if (!json) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	rc = store_response_feedback_set(request->store, request->user_id, session, response,
					 sequence, turn ? turn : "", rating);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	reply_json(request, 200, json);
}
