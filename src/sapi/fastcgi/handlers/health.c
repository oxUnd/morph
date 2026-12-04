#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_users.h"
#include <nb/cleanup.h>
#include <nb/time.h>
#include <stdlib.h>
#include <string.h>

void handle_health(request_t *request)
{
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!root) {
		reply_500(request, "response allocation failed");
		return;
	}

	int users = 0;
	int sessions = 0;
	fcgi_bridge_status(request->bridge, &users, &sessions);
	cJSON_AddStringToObject(root, "status", "ok");
	int setup = store_setup_required(request->store);
	cJSON_AddBoolToObject(root, "setup_required", setup);
	const char *signup = getenv("MORPH_FCGI_ALLOW_SIGNUP");
	cJSON_AddBoolToObject(root, "signup_enabled", !setup && (!signup || strcmp(signup, "0")));
	cJSON_AddBoolToObject(root, "invitation_required", 1);
	cJSON_AddNumberToObject(root, "ts", (double)(nb_time_now_ms() / 1000));
	cJSON *runtime = cJSON_AddObjectToObject(root, "runtime");
	cJSON_AddStringToObject(runtime, "interface", "client");
	cJSON_AddNumberToObject(runtime, "users", users);
	cJSON_AddNumberToObject(runtime, "sessions", sessions);
	cJSON *metrics = cJSON_AddObjectToObject(root, "metrics");
	if (request->metrics) {
		cJSON_AddNumberToObject(metrics, "requests_total",
					(double)__atomic_load_n(&request->metrics->requests_total,
								__ATOMIC_RELAXED));
		cJSON_AddNumberToObject(
			metrics, "active",
			(double)__atomic_load_n(&request->metrics->active, __ATOMIC_RELAXED));
		cJSON_AddNumberToObject(metrics, "2xx",
					(double)__atomic_load_n(&request->metrics->responses_2xx,
								__ATOMIC_RELAXED));
		cJSON_AddNumberToObject(metrics, "4xx",
					(double)__atomic_load_n(&request->metrics->responses_4xx,
								__ATOMIC_RELAXED));
		cJSON_AddNumberToObject(metrics, "5xx",
					(double)__atomic_load_n(&request->metrics->responses_5xx,
								__ATOMIC_RELAXED));
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(root);
	if (!json) {
		reply_500(request, "response allocation failed");
		return;
	}

	reply_200_json(request, json);
}
