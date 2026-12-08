#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/err.h>
#include <nb/str.h>
#include <nb/url.h>
#include <nb/utf8.h>
#include <string.h>

#define FCGI_AGENT_ID_CAPACITY 256

static int agent_query(request_t *request, char *id, size_t capacity)
{
	nb_url_query_iter iterator;
	nb_url_query_init(&iterator, nb_str_from_cstr(request->query ? request->query : ""));
	nb_str key, value;
	int seen = 0;
	id[0] = '\0';
	while (nb_url_query_next(&iterator, &key, &value)) {
		if (!nb_str_eq(key, NB_STR_LIT("agent_id")))
			continue;

		nb_buf decoded NB_CLEANUP(nb_buf_cleanup) = {0};
		if (seen || !value.ptr || nb_url_decode(value, true, &decoded, NULL) ||
		    !nb_buf_len(&decoded) || memchr(nb_buf_cstr(&decoded), 0, nb_buf_len(&decoded)) ||
		    nb_utf8_validate(nb_buf_str(&decoded), NULL) != NB_UTF8_OK)
			return NB_ERR_INVAL;

		int rc = nb_str_copy_to(nb_buf_str(&decoded), id, capacity);
		if (rc)
			return NB_ERR_INVAL;

		seen = 1;
	}

	return seen ? NB_OK : NB_ERR_INVAL;
}

static void read_agents(request_t *request, const char *method, const cJSON *params)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_bridge_session_request(request->bridge, request->user_id,
		path_param_borrow(request, "id"), method, params, &result);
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

void handle_list_agents(request_t *request)
{
	read_agents(request, "agent.list", NULL);
}

void handle_agent_events(request_t *request)
{
	char id[FCGI_AGENT_ID_CAPACITY];
	if (agent_query(request, id, sizeof(id))) {
		reply_400(request, "one valid agent_id is required");
		return;
	}

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !cJSON_AddStringToObject(params, "agent_id", id)) {
		reply_runtime_error(request, NB_ERR_NOMEM);
		return;
	}

	read_agents(request, "agent.subscribe", params);
}
