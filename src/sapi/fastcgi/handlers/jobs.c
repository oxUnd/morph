#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include <nb/cleanup.h>
#include <nb/err.h>

static void read_jobs(request_t *request, const char *method)
{
	const char *session = path_param_borrow(request, "id");
	const char *process = path_param_borrow(request, "job");
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params || (process && !cJSON_AddStringToObject(params, "process_id", process))) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	int rc = fcgi_bridge_session_request(request->bridge, request->user_id, session,
					     method, params, &result);
	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(result);
	if (!json) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	reply_200_json(request, json);
}

void handle_list_jobs(request_t *request)
{
	read_jobs(request, "process.list");
}

void handle_read_job(request_t *request)
{
	read_jobs(request, "process.read");
}
