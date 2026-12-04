#include "sapi/fastcgi/adapters/turn_events.h"
#include "sapi/fastcgi/services/turn_job_internal.h"
#include "sapi/fastcgi/event_store.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "runtime/protocol.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>

static const char *string(const cJSON *object, const char *key)
{
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
	return value ? value : "";
}

static int publish(struct fcgi_turn_job *view, const char *type, cJSON *payload)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(payload);
	return json ? events_publish(view->store, view->session_id, type, json) : NB_ERR_NOMEM;
}

static int interaction(struct fcgi_turn_job *view, const struct runtime_message *message)
{
	const char *kind = string(message->data, "kind");
	const cJSON *request = cJSON_GetObjectItemCaseSensitive(message->data, "request");
	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *data = cJSON_Duplicate(request, 1);
	if (!payload || !data) {
		cJSON_Delete(data);
		return NB_ERR_NOMEM;
	}

	cJSON_AddItemToObject(payload, "data", data);
	cJSON_AddStringToObject(payload, "turn_id", message->turn_id ? message->turn_id : "");
	cJSON_AddStringToObject(payload, "message", kind);
	cJSON_AddStringToObject(data, "request_id", message->id);
	cJSON_AddStringToObject(data, "tool", string(request, "tool_name"));
	if (!strcmp(kind, "tool_approval"))
		cJSON_AddStringToObject(data, "args", string(request, "arguments_json"));

	const char *type = !strcmp(kind, "ask_user")		 ? "ask_user"
			   : !strcmp(kind, "tool_approval")	 ? "approval_required"
			   : !strcmp(kind, "operation_approval") ? "operation_approval_required"
								 : "interaction_required";
	return publish(view, type, payload);
}

int fcgi_turn_events_message(struct fcgi_turn_job *view, const struct runtime_message *message)
{
	if (!view || !message || !message->method)
		return NB_ERR_INVAL;

	if (message->kind == RUNTIME_MESSAGE_SERVER_REQUEST)
		return interaction(view, message);

	if (message->kind != RUNTIME_MESSAGE_EVENT)
		return NB_OK;

	const char *name = message->method;
	const cJSON *data = cJSON_GetObjectItemCaseSensitive(message->data, "data");
	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) =
		data ? cJSON_Duplicate(data, 1) : cJSON_CreateObject();
	if (!payload)
		return NB_ERR_NOMEM;

	const char *turn = message->turn_id ? message->turn_id : "";
	cJSON_DeleteItemFromObjectCaseSensitive(payload, "turn_id");
	cJSON_AddStringToObject(payload, "turn_id", turn);
	cJSON_AddStringToObject(payload, "agent_id", string(message->data, "agent_id"));
	cJSON_AddNumberToObject(payload, "sequence", (double)message->sequence);
	const char *agent = string(message->data, "agent_id");
	if (*agent && strcmp(agent, "/root")) {
		cJSON_AddItemToObject(payload, "event", cJSON_Duplicate(message->data, 1));
		return publish(view, "runtime_event", payload);
	}

	const char *type = "runtime_event";
	if (!strcmp(name, "turn.started")) {
		view->artifacts_count = 0;
		int rc = nb_str_copy_to(nb_str_from_cstr(turn), view->turn_id,
					sizeof(view->turn_id));
		if (rc)
			return rc;
		type = "turn_start";
	} else if (!strcmp(name, "turn.completed")) {
		const char *status = string(data, "status");
		if (!strcmp(status, "failed") || !strcmp(status, "cancelled") ||
		    !strcmp(status, "interrupted")) {
			const char *detail = string(data, "error_detail");
			cJSON_AddStringToObject(payload, "message", *detail ? detail : status);
			int rc = publish(view, "error", payload);
			if (rc)
				return rc;
		}

		type = "turn_end";
	} else if (!strcmp(name, "react.reasoning.delta")) {
		type = "reasoning";
	} else if (!strcmp(name, "react.content.delta") || !strcmp(name, "react.thought.delta") ||
		   !strcmp(name, "react.final.delta")) {
		type = "thought";
	} else if (!strcmp(name, "react.reflection")) {
		type = "reflection";
	} else if (!strcmp(name, "tool.call")) {
		type = "tool_call";
	} else if (!strcmp(name, "tool.stream.delta")) {
		type = "tool_stream";
	} else if (!strcmp(name, "tool.result") || !strcmp(name, "tool.failed")) {
		type = "tool_result";
	} else if (!strcmp(name, "react.final")) {
		char *rendered NB_CLEANUP(nb_charp_cleanup) =
			fcgi_media_refs_render_copy(view, string(data, "text"));
		if (rendered) {
			cJSON_DeleteItemFromObjectCaseSensitive(payload, "text");
			cJSON_AddStringToObject(payload, "text", rendered);
		}

		type = "final";
	} else if (!strcmp(name, "artifact.ready")) {
		fcgi_media_artifact_borrow(view, string(data, "path"), string(data, "kind"));
	} else if (!strcmp(name, "react.observation")) {
		const cJSON *artifacts = cJSON_GetObjectItemCaseSensitive(data, "artifacts");
		const cJSON *item;
		cJSON_ArrayForEach (item, artifacts)
			fcgi_media_artifact_borrow(view, string(item, "path"),
						   string(item, "kind"));
	} else if (!strcmp(name, "interaction.resolved")) {
		type = "interaction.resolved";
	} else if (!strcmp(name, "auth.required")) {
		type = "auth_required";
	} else if (!strcmp(name, "runtime.resync_required")) {
		type = "resync_required";
	}

	/* Unknown and child events retain their complete runtime envelope. */
	if (!strcmp(type, "runtime_event"))
		cJSON_AddItemToObject(payload, "event", cJSON_Duplicate(message->data, 1));

	return publish(view, type, payload);
}
