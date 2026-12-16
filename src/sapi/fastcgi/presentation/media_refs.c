#include "sapi/fastcgi/presentation/media_refs.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "sapi/fastcgi/services/canvas_run_document.h"
#include <nb/cleanup.h>
#include <nb/file.h>
#include "sapi/fastcgi/services/turn_job_internal.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/session_store.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "cJSON.h"
#include "errors.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <nb/buf.h>
#include <sys/stat.h>

static const char *bridge_output_dir(struct fcgi_turn_job *j)
{
	return fcgi_artifact_output_dir_borrow(j->bridge);
}

static const char *artifact_mime(const char *kind, const char *path)
{
	const char *dot = strrchr(path, '.');

	if (strcmp(kind, "image") == 0) {
		if (dot && strcmp(dot, ".jpg") == 0)
			return "image/jpeg";
		if (dot && strcmp(dot, ".jpeg") == 0)
			return "image/jpeg";
		if (dot && strcmp(dot, ".webp") == 0)
			return "image/webp";
		return "image/png";
	}
	if (!strcmp(kind, "video"))
		return dot && !strcmp(dot, ".webm") ? "video/webm" : "video/mp4";

	if (!strcmp(kind, "audio")) {
		if (dot && !strcmp(dot, ".mp3"))
			return "audio/mpeg";

		if (dot && (!strcmp(dot, ".ogg") || !strcmp(dot, ".opus")))
			return "audio/ogg";

		if (dot && !strcmp(dot, ".pcm"))
			return "audio/pcm";

		if (dot && !strcmp(dot, ".wav"))
			return "audio/wav";
	}

	return "application/octet-stream";
}

static int relative_under_root(const char *root, const char *path, char rel[512])
{
	nb_buf relative NB_CLEANUP(nb_buf_destroy) = {0};
	return nb_path_relative_under(&relative, path, root, false, NULL) == NB_OK &&
	       !nb_buf_empty(&relative) && nb_str_copy_to(nb_buf_str(&relative), rel, 512) == NB_OK;
}

static void artifact_publish_ready(struct fcgi_turn_job *j, const struct fcgi_turn_artifact *a,
				   const cJSON *generation)
{
	cJSON *obj;
	char *json;

	obj = cJSON_CreateObject();
	if (!obj)
		return;
	cJSON_AddStringToObject(obj, "id", a->id);
	cJSON_AddStringToObject(obj, "kind", a->kind);
	cJSON_AddStringToObject(obj, "mime", a->mime);
	cJSON_AddStringToObject(obj, "filename", a->filename);
	cJSON_AddNumberToObject(obj, "size_bytes", (double)a->size_bytes);
	cJSON_AddStringToObject(obj, "url", a->url);
	cJSON_AddStringToObject(obj, "turn_id", j->turn_id);
	if (generation)
		cJSON_AddItemToObject(obj, "generation", cJSON_Duplicate(generation, 1));

	json = cJSON_PrintUnformatted(obj);
	cJSON_Delete(obj);
	if (!json)
		return;
	events_publish(j->store, j->session_id, "artifact_ready", json);
	free(json);
}

static struct fcgi_turn_artifact *artifact_generated_borrow(struct fcgi_turn_job *j,
							    const char *path, const char *kind,
							    const cJSON *generation)
{
	nb_buf expanded_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	char rel[512];
	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
	const char *real;
	char *expanded;
	struct stat st;
	const char *filename;
	struct fcgi_turn_artifact *a;
	char artifact_id[64];

	if (!j || !path || !kind)
		return NULL;
	expanded = (nb_path_expand(&expanded_path_buffer, path, NULL) == NB_OK
			    ? strdup(nb_buf_cstr(&expanded_path_buffer))
			    : NULL);
	if (!expanded)
		return NULL;
	if (stat(expanded, &st) != 0 || !S_ISREG(st.st_mode)) {
		free(expanded);
		return NULL;
	}
	if (nb_path_canonical(&canonical, expanded, NULL) != NB_OK) {
		free(expanded);
		return NULL;
	}
	free(expanded);
	real = nb_buf_cstr(&canonical);
	nb_buf tenant_root NB_CLEANUP(nb_buf_cleanup) = {0};
	if (nb_path_concat(&tenant_root, bridge_output_dir(j), j->user_id) != NB_OK ||
	    !nb_path_is_within(real, nb_buf_cstr(&tenant_root), false))
		return NULL;

	if (!relative_under_root(bridge_output_dir(j), real, rel))
		return NULL;
	for (int i = 0; i < j->artifacts_count; i++) {
		if (strcmp(j->artifacts[i].path, real) == 0)
			return &j->artifacts[i];
	}
	if (j->artifacts_count >= (int)(sizeof(j->artifacts) / sizeof(j->artifacts[0])))
		return NULL;

	filename = strrchr(real, '/');
	filename = filename ? filename + 1 : real;
	a = &j->artifacts[j->artifacts_count];
	memset(a, 0, sizeof(*a));
	snprintf(a->path, sizeof(a->path), "%s", real);
	snprintf(a->kind, sizeof(a->kind), "%s", kind);
	snprintf(a->mime, sizeof(a->mime), "%s", artifact_mime(kind, real));
	snprintf(a->filename, sizeof(a->filename), "%.*s", (int)sizeof(a->filename) - 1, filename);
	a->size_bytes = st.st_size;
	char *generation_json NB_CLEANUP(nb_charp_cleanup) =
		generation ? cJSON_PrintUnformatted(generation) : NULL;
	if (generation && !generation_json)
		return NULL;

	if (store_artifact_register_generated(j->store, j->user_id, j->session_id, a->kind, a->mime,
					      a->filename, rel, st.st_size, generation_json,
					      artifact_id) != 0) {
		memset(a, 0, sizeof(*a));
		return NULL;
	}
	snprintf(a->id, sizeof(a->id), "%s", artifact_id);
	snprintf(a->url, sizeof(a->url), "/api/sessions/%s/files/content?artifact=%s",
		 j->session_id, artifact_id);
	j->artifacts_count++;
	artifact_publish_ready(j, a, generation);
	return a;
}

struct fcgi_turn_artifact *fcgi_media_artifact_borrow(struct fcgi_turn_job *job, const char *path,
						      const char *kind)
{
	return artifact_generated_borrow(job, path, kind, NULL);
}

static const char *media_string(const cJSON *object, const char *key)
{
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
	return value ? value : "";
}

int fcgi_media_track_event(struct fcgi_turn_job *job, const char *name, const char *agent,
			   const cJSON *data)
{
	if (!strcmp(name, "turn.started") && !strcmp(agent, "/root")) {
		cJSON_Delete(job->generations);
		job->generations = NULL;
	}

	if (!strcmp(name, "tool.result") || !strcmp(name, "tool.failed")) {
		if (!job->generations)
			job->generations = cJSON_CreateObject();

		if (!job->generations)
			return NB_ERR_NOMEM;

		cJSON_DeleteItemFromObjectCaseSensitive(job->generations, agent);
		const cJSON *args = cJSON_GetObjectItemCaseSensitive(data, "args");
		const char *prompt = media_string(args, "prompt");
		if (!strcmp(media_string(data, "tool"), "vid_depth"))
			prompt = "Extract video depth";

		if (!strcmp(name, "tool.result")) {
			cJSON *generation NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (!generation || !cJSON_AddStringToObject(generation, "prompt", prompt) ||
			    !cJSON_AddStringToObject(generation, "turn_id", media_string(data, "turn_id")) ||
			    !cJSON_AddStringToObject(generation, "agent_id", agent) ||
			    !cJSON_AddStringToObject(generation, "tool_call_id",
						     media_string(data, "tool_call_id")) ||
			    !cJSON_AddStringToObject(generation, "tool",
						     media_string(data, "tool")) ||
			    !cJSON_AddItemToObject(job->generations, agent, generation))
				return NB_ERR_NOMEM;

			generation = NULL;
			cJSON *parameters = cJSON_AddObjectToObject(
				cJSON_GetObjectItemCaseSensitive(job->generations, agent),
				"parameters");
			if (!parameters)
				return NB_ERR_NOMEM;

			const char *const names[] = {"model", "model_key", "size", "seed", "style",
				"video", "start_time", "duration", "resolution", "ratio", "background",
				"reference_images",
				"reference_image", "reference_videos", "reference_video",
				"reference_audios", "mask", "regions", "source_sha256",
				"source_width", "source_height"};
			for (size_t index = 0; index < NB_ARRAY_SIZE(names); index++) {
				const cJSON *value =
					cJSON_GetObjectItemCaseSensitive(args, names[index]);
				if (value && (!parameters ||
					      !cJSON_AddItemToObject(parameters, names[index],
								     cJSON_Duplicate(value, true))))
					return NB_ERR_NOMEM;
			}
		}
	}

	const cJSON *generation = cJSON_GetObjectItemCaseSensitive(job->generations, agent);
	if (!strcmp(name, "artifact.ready")) {
		if (strcmp(media_string(generation, "tool"), media_string(data, "source")))
			generation = NULL;

		artifact_generated_borrow(job, media_string(data, "path"),
					  media_string(data, "kind"), generation);
	} else if (!strcmp(name, "react.observation")) {
		if (strcmp(media_string(generation, "tool"), media_string(data, "tool")))
			generation = NULL;

		const cJSON *item;
		cJSON_ArrayForEach (item, cJSON_GetObjectItemCaseSensitive(data, "artifacts"))
			artifact_generated_borrow(job, media_string(item, "path"),
						  media_string(item, "kind"), generation);
	}

	return NB_OK;
}

static cJSON *history_generation_copy(const cJSON *messages, const char *turn, const char *call_id)
{
	const cJSON *message;
	cJSON_ArrayForEach (message, messages) {
		if (strcmp(media_string(message, "kind"), "assistant_tool_calls") ||
		    strcmp(media_string(message, "turn_id"), turn))
			continue;

		cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) =
			cJSON_Parse(media_string(message, "payload_json"));
		const cJSON *call;
		cJSON_ArrayForEach (call, cJSON_GetObjectItemCaseSensitive(payload, "calls")) {
			if (strcmp(media_string(call, "tool_call_id"), call_id))
				continue;

			const cJSON *input = cJSON_GetObjectItemCaseSensitive(call, "arguments");
			cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_IsString(input) ? cJSON_Parse(input->valuestring) : NULL;
			const char *prompt = media_string(parsed ? parsed : input, "prompt");
			if (!*prompt)
				continue;

			cJSON *generation NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (!generation || !cJSON_AddStringToObject(generation, "prompt", prompt) ||
			    !cJSON_AddStringToObject(generation, "tool",
						     media_string(call, "name")))
				return NULL;

			cJSON *result = generation;
			generation = NULL;
			return result;
		}
	}

	return NULL;
}

static cJSON *history_artifact_message(cJSON *messages, const char *path)
{
	cJSON *matched = NULL;
	double sequence = -1;
	cJSON *message;
	cJSON_ArrayForEach (message, messages) {
		if (strcmp(media_string(message, "role"), "tool"))
			continue;

		double current = cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(message, "sequence_no"));
		if (matched && current < sequence)
			continue;

		cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) =
			cJSON_Parse(media_string(message, "payload_json"));
		const cJSON *artifact;
		cJSON_ArrayForEach (artifact,
				    cJSON_GetObjectItemCaseSensitive(payload, "artifacts")) {
			if (!strcmp(media_string(artifact, "path"), path)) {
				matched = message;
				sequence = current;
			}
		}
	}

	return matched;
}

static int history_generation_bind(struct session_store *store, const char *user,
				   const char *artifact_id, const cJSON *messages,
				   const cJSON *message, cJSON *generation)
{
	const char *turn = media_string(message, "turn_id");
	const char *call = media_string(message, "tool_call_id");
	int origin_missing = strcmp(media_string(generation, "turn_id"), turn) ||
			     strcmp(media_string(generation, "tool_call_id"), call);
	int prompt_missing =
		!*media_string(generation, "prompt") &&
		!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(generation, "prompt_unavailable"));
	if (!origin_missing && !prompt_missing)
		return NB_OK;

	if (origin_missing) {
		cJSON_DeleteItemFromObjectCaseSensitive(generation, "turn_id");
		cJSON_DeleteItemFromObjectCaseSensitive(generation, "tool_call_id");
		cJSON_DeleteItemFromObjectCaseSensitive(generation, "agent_id");
		if (!cJSON_AddStringToObject(generation, "turn_id", turn) ||
		    !cJSON_AddStringToObject(generation, "tool_call_id", call) ||
		    !cJSON_AddStringToObject(generation, "agent_id", "/root"))
			return NB_ERR_NOMEM;
	}

	if (prompt_missing) {
		cJSON *found NB_CLEANUP(cJSON_DeleteOwner) =
			history_generation_copy(messages, turn, call);
		cJSON_DeleteItemFromObjectCaseSensitive(generation, "prompt");
		cJSON_DeleteItemFromObjectCaseSensitive(generation, "tool");
		if (found) {
			if (!cJSON_AddStringToObject(generation, "prompt",
						     media_string(found, "prompt")) ||
			    !cJSON_AddStringToObject(generation, "tool",
						     media_string(found, "tool")))
				return NB_ERR_NOMEM;
		} else if (!cJSON_AddBoolToObject(generation, "prompt_unavailable", 1)) {
			return NB_ERR_NOMEM;
		}
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(generation);
	return json ? store_artifact_generation_set(store, user, artifact_id, json) : NB_ERR_NOMEM;
}

static int history_questions(struct session_store *store, const char *user, const char *session,
			     cJSON *history)
{
	cJSON *runs NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *message;
	cJSON_ArrayForEach (message, cJSON_GetObjectItemCaseSensitive(history, "items")) {
		const char *content = media_string(message, "content");
		const char *turn = media_string(message, "turn_id");
		if (!*turn || strcmp(media_string(message, "role"), "user") ||
		    (strncmp(content, "Canvas request:", strlen("Canvas request:")) &&
		     strncmp(content, "Generate the selected Canvas workflow (",
			     strlen("Generate the selected Canvas workflow ("))))
			continue;

		if (!runs) {
			char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
			if (canvas_resource_list(store, session, user, "run", &json))
				return NB_OK;

			runs = cJSON_Parse(json);
			if (!runs)
				return NB_ERR_NOMEM;
		}

		const cJSON *record;
		cJSON_ArrayForEach (record, cJSON_GetObjectItemCaseSensitive(runs, "items")) {
			cJSON *plan = cJSON_GetObjectItemCaseSensitive(record, "value");
			if (strcmp(media_string(plan, "turn_id"), turn))
				continue;

			if (!cJSON_GetObjectItemCaseSensitive(plan, "questions")) {
				if (!document) {
					struct fcgi_canvas_board board
						NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
					if (canvas_board_get(store, session, user, &board))
						return NB_OK;

					document = cJSON_Parse(board.document);
				}

				if (!document || canvas_run_questions(document, plan, true))
					return NB_ERR_NOMEM;
			}

			cJSON *questions NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_DetachItemFromObjectCaseSensitive(plan, "questions");
			if (cJSON_GetArraySize(questions)) {
				nb_buf display NB_CLEANUP(nb_buf_cleanup) = {0};
				const cJSON *entry;
				cJSON_ArrayForEach (entry, questions) {
					if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(
						    entry, "target")))
						continue;

					const char *prompt = media_string(entry, "prompt");
					if (*prompt && !nb_buf_printf(&display, "%s%s",
								     display.len ? "\n\n" : "", prompt))
						return NB_ERR_NOMEM;
				}

				if (display.len && !cJSON_SetValuestring(
					    cJSON_GetObjectItemCaseSensitive(message, "content"),
					    nb_buf_cstr(&display)))
					return NB_ERR_NOMEM;

				if (!cJSON_AddItemToObject(message, "canvas_questions", questions))
					return NB_ERR_NOMEM;

				questions = NULL;
			}

			break;
		}
	}

	return NB_OK;
}

static int history_canvas_inputs(cJSON *history)
{
	cJSON *message;
	cJSON_ArrayForEach (message, cJSON_GetObjectItemCaseSensitive(history, "items")) {
		const char *content = media_string(message, "content");
		if (strcmp(media_string(message, "role"), "user"))
			continue;

		if (!strncmp(content, FCGI_CREATE_PREFIX, sizeof(FCGI_CREATE_PREFIX) - 1)) {
			const char *brief = strstr(content, FCGI_CREATE_BRIEF);
			if (brief) {
				char *display = cJSON_GetStringValue(
					cJSON_GetObjectItemCaseSensitive(message, "content"));
				brief += sizeof(FCGI_CREATE_BRIEF) - 1;
				memmove(display, brief, strlen(brief) + 1);
			}

			continue;
		}

		if (strncmp(content, "Execute this Canvas request in this conversation.",
			    strlen("Execute this Canvas request in this conversation.")))
			continue;

		const char *plan_text = strstr(content, "\nRun plan:\n");
		if (!plan_text)
			continue;

		cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) =
			cJSON_Parse(plan_text + strlen("\nRun plan:\n"));
		const cJSON *total = cJSON_GetObjectItemCaseSensitive(plan, "total");
		if (!cJSON_IsNumber(total) || strcmp(media_string(plan, "execution"), "chat"))
			continue;

		cJSON_DeleteItemFromObjectCaseSensitive(message, "content");
		if (!cJSON_AddStringToObject(message, "content", "Canvas request:"))
			return NB_ERR_NOMEM;
	}

	return NB_OK;
}

int fcgi_media_history_enrich(struct fcgi_bridge *bridge, struct session_store *store,
			      const char *user, const char *session, cJSON *history)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = history_canvas_inputs(history);
	if (!rc)
		rc = history_questions(store, user, session, history);

	if (!rc)
		rc = store_artifact_list_json(store, user, session, &json);
	if (rc)
		return rc;

	cJSON *listed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	if (!listed)
		return NB_ERR_NOMEM;

	cJSON *messages = cJSON_GetObjectItemCaseSensitive(history, "items");
	cJSON *artifact;
	cJSON_ArrayForEach (artifact, cJSON_GetObjectItemCaseSensitive(listed, "items")) {
		cJSON *generation = cJSON_GetObjectItemCaseSensitive(artifact, "generation");
		if (!generation) {
			generation = cJSON_AddObjectToObject(artifact, "generation");
			if (!generation)
				return NB_ERR_NOMEM;
		}

		const char *agent = media_string(generation, "agent_id");
		if (*agent && strcmp(agent, "/root"))
			continue;

		cJSON *matched = NULL;
		const char *turn = media_string(generation, "turn_id");
		const char *call = media_string(generation, "tool_call_id");
		if (*turn && *call) {
			cJSON *message;
			cJSON_ArrayForEach (message, messages) {
				if (!strcmp(media_string(message, "role"), "tool") &&
				    !strcmp(media_string(message, "turn_id"), turn) &&
				    !strcmp(media_string(message, "tool_call_id"), call))
					matched = message;
			}
		} else {
			struct artifact_record record = {0};
			rc = store_artifact_get(store, media_string(artifact, "id"), user, &record);
			if (rc)
				return rc;

			nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
			rc = nb_path_concat(&path, fcgi_artifact_output_dir_borrow(bridge),
					    record.relative_path);
			if (rc)
				return rc;

			matched = history_artifact_message(messages, nb_buf_cstr(&path));
		}

		if (!matched)
			continue;

		rc = history_generation_bind(store, user, media_string(artifact, "id"), messages,
					     matched, generation);
		if (rc)
			return rc;

		cJSON *attached = cJSON_GetObjectItemCaseSensitive(matched, "artifacts");
		if (!attached)
			attached = cJSON_AddArrayToObject(matched, "artifacts");

		if (!attached ||
		    !cJSON_AddStringToObject(artifact, "turn_id", media_string(matched, "turn_id")))
			return NB_ERR_NOMEM;

		int exists = 0;
		const cJSON *existing;
		cJSON_ArrayForEach (existing, attached) {
			if (!strcmp(media_string(existing, "id"), media_string(artifact, "id")))
				exists = 1;
		}

		if (!exists) {
			cJSON *copy NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(artifact, 1);
			if (!copy || !cJSON_AddItemToArray(attached, copy))
				return NB_ERR_NOMEM;

			copy = NULL;
		}
	}

	return NB_OK;
}

int fcgi_media_generation_restore(struct fcgi_bridge *bridge, struct session_store *store,
				  const char *user, const char *path, cJSON *generation)
{
	if (!generation || *media_string(generation, "prompt") ||
	    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(generation, "prompt_unavailable")))
		return NB_OK;

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!params || !cJSON_AddNumberToObject(params, "limit", 500))
		return NB_ERR_NOMEM;

	int rc = fcgi_bridge_session_request(bridge, user, media_string(generation, "session_id"),
					     "history.list", params, &history);
	if (rc)
		return rc;

	cJSON *messages = cJSON_GetObjectItemCaseSensitive(history, "items");
	cJSON *message = history_artifact_message(messages, path);
	if (message)
		return history_generation_bind(store, user, media_string(generation, "artifact_id"),
					       messages, message, generation);

	if (!cJSON_AddBoolToObject(generation, "prompt_unavailable", 1)) {
		return NB_ERR_NOMEM;
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(generation);
	return json ? store_artifact_generation_set(store, user,
						    media_string(generation, "artifact_id"), json)
		    : NB_ERR_NOMEM;
}

static int append_artifact_tag(nb_buf *buf, const struct fcgi_turn_artifact *artifact)
{
	if (!artifact)
		return NB_ERR_INVAL;

	return nb_buf_printf(buf, "![Generated %s](%s)", artifact->kind, artifact->url)
		       ? NB_OK
		       : NB_ERR_NOMEM;
}

char *fcgi_media_refs_render_copy(struct fcgi_turn_job *job, const char *text)
{
	/* Referencing a file is not evidence that this execution created it. */
	return job ? strdup(text ? text : "") : NULL;
}

char *fcgi_media_refs_summary_copy(struct fcgi_turn_job *j)
{
	nb_buf out NB_CLEANUP(nb_buf_cleanup) = {0};

	if (!j || j->artifacts_count <= 0)
		return NULL;
	if ((nb_buf_init(&out), nb_buf_reserve(&out, 256) ? 0 : NB_ERR_NOMEM) < 0)
		return NULL;
	nb_buf_append_cstr(&out, "Generation stopped after reaching the iteration limit, "
				 "but these artifacts were created:\n\n");
	for (int i = 0; i < j->artifacts_count; i++) {
		struct fcgi_turn_artifact *a = &j->artifacts[i];
		nb_buf_printf(&out, "%d. `%s`\n\n", i + 1, a->path);
		append_artifact_tag(&out, a);
		nb_buf_append_cstr(&out, "\n\n");
	}
	return (nb_buf_ok(&out) ? strdup(nb_buf_cstr(&out)) : NULL);
}
