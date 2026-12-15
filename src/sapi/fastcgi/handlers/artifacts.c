/* artifacts.c — zero-copy output_dir artifact access */
#define _GNU_SOURCE
#include <nb/cleanup.h>
#include "handlers.h"
#include "sapi/fastcgi/handlers/files.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "persistence/orm/fcgi_sessions.h"
#include "../session_store.h"
#include "../agent_bridge.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cJSON.h"
#include <nb/file.h>

static char *artifact_meta_json(const struct artifact_record *a)
{
	cJSON *root = cJSON_CreateObject();
	char url[128];
	char *json;

	if (!root)
		return NULL;
	snprintf(url, sizeof(url), "/api/artifacts/%s", a->id);
	cJSON_AddStringToObject(root, "id", a->id);
	cJSON_AddStringToObject(root, "session_id", a->session_id);
	cJSON_AddStringToObject(root, "kind", a->kind);
	cJSON_AddStringToObject(root, "mime", a->mime);
	cJSON_AddStringToObject(root, "filename", a->filename);
	cJSON_AddNumberToObject(root, "size_bytes", (double)a->size_bytes);
	cJSON_AddStringToObject(root, "status", a->status);
	cJSON_AddNumberToObject(root, "created_at", (double)a->created_at);
	cJSON_AddStringToObject(root, "url", url);
	json = cJSON_PrintUnformatted(root);
	cJSON_Delete(root);
	return json;
}

void handle_list_artifacts(request_t *r)
{
	const char *sid = path_param_borrow(r, "id");
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;

	if (!sid) {
		reply_400(r, "missing id");
		return;
	}
	if (!store_session_owned_by(r->store, sid, r->user_id)) {
		reply_403(r);
		return;
	}
	int64_t limit = 0, offset = 0;
	if (fcgi_query_i64(r, "limit", 50, &limit) ||
	    fcgi_query_i64(r, "offset", 0, &offset) || limit < 1 || limit > 200) {
		reply_400(r, "invalid artifact pagination");
		return;
	}

	if (store_artifact_page_json(r->store, r->user_id, sid, (int)limit, offset, &json)) {
		reply_500(r, "artifact list failed");
		return;
	}
	reply_200_json(r, json);
}

void handle_artifact_meta(request_t *r)
{
	const char *aid = path_param_borrow(r, "artifact");
	struct artifact_record a;
	char *json;

	if (!aid) {
		reply_400(r, "missing artifact");
		return;
	}
	if (store_artifact_get(r->store, aid, r->user_id, &a) != 0) {
		reply_404(r);
		return;
	}
	json = artifact_meta_json(&a);
	if (!json) {
		reply_500(r, "oom");
		return;
	}
	reply_200_json(r, json);
	free(json);
}

void handle_get_artifact(request_t *r)
{
	const char *aid = path_param_borrow(r, "artifact");
	struct artifact_record artifact;
	if (!aid || store_artifact_get(r->store, aid, r->user_id, &artifact)) {
		reply_404(r);
		return;
	}

	fcgi_file_send(r, r->user_id, fcgi_artifact_output_dir_borrow(r->bridge), artifact.relative_path);
}
