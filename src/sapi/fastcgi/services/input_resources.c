#include "sapi/fastcgi/services/input_resources.h"
#include "sapi/fastcgi/handlers/files.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_sessions.h"
#include "runtime/input_reference.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>

struct input_resolution {
	request_t *request;
	cJSON *files;
	cJSON *bindings;
	int materialize;
};

static const char *resource_text(const cJSON *value, const char *key)
{
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, key));
	return text ? text : "";
}

static const cJSON *resource_item(const cJSON *document, const char *id)
{
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
		if (!strcmp(resource_text(item, "id"), id))
			return item;
	}

	return NULL;
}

static int resource_field(cJSON *to, const cJSON *from, const char *key)
{
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(from, key);
	if (!value)
		return NB_OK;

	cJSON *copy = cJSON_Duplicate(value, 1);
	if (copy && cJSON_AddItemToObject(to, key, copy))
		return NB_OK;

	cJSON_Delete(copy);
	return NB_ERR_NOMEM;
}

static int resource_file(struct input_resolution *context, const char *session,
	const struct fcgi_canvas_board *board, const cJSON *item, cJSON *result)
{
	const cJSON *file = cJSON_GetObjectItemCaseSensitive(item, "file");
	if (!file)
		return NB_ERR_NOT_FOUND;

	if (!context->materialize)
		return resource_field(result, item, "file");

	nb_buf identity NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&identity, "%s:%s:%s", board->owner,
		resource_text(file, "root"), resource_text(file, "path")))
		return NB_ERR_NOMEM;

	const cJSON *bound = cJSON_GetObjectItemCaseSensitive(context->bindings,
		nb_buf_cstr(&identity));
	if (bound) {
		cJSON *copy = cJSON_Duplicate(bound, 1);
		if (copy && cJSON_AddItemToObject(result, "file", copy))
			return NB_OK;

		cJSON_Delete(copy);
		return NB_ERR_NOMEM;
	}

	if (cJSON_GetArraySize(context->files) >= 16)
		return NB_ERR_TOO_BIG;

	cJSON *transfer NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (strcmp(board->owner, context->request->user_id)) {
		cJSON *entries NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
		cJSON *entry = entries ? cJSON_CreateObject() : NULL;
		if (!entry || !cJSON_AddItemToArray(entries, entry)) {
			cJSON_Delete(entry);
			return NB_ERR_NOMEM;
		}

		if (!cJSON_AddStringToObject(entry, "id", resource_text(item, "id")) ||
		    resource_field(entry, item, "file"))
			return NB_ERR_NOMEM;

		char *response NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = fcgi_canvas_files_copy(context->request,
			path_param_borrow(context->request, "id"), session, entries, &response);
		if (rc)
			return rc;

		transfer = cJSON_Parse(response);
		file = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(transfer, 0), "file");
		if (!file)
			return NB_ERR_NOMEM;
	}

	cJSON *binding = cJSON_Duplicate(file, 1);
	if (!binding || !cJSON_AddItemToObject(context->bindings, nb_buf_cstr(&identity), binding)) {
		cJSON_Delete(binding);
		return NB_ERR_NOMEM;
	}

	cJSON *reference = cJSON_CreateObject();
	if (!reference || !cJSON_AddItemToArray(context->files, reference)) {
		cJSON_Delete(reference);
		return NB_ERR_NOMEM;
	}

	if (!cJSON_AddStringToObject(reference, "root", resource_text(file, "root")) ||
	    !cJSON_AddStringToObject(reference, "path", resource_text(file, "path")))
		return NB_ERR_NOMEM;

	cJSON *copy = cJSON_Duplicate(file, 1);
	if (copy && cJSON_AddItemToObject(result, "file", copy))
		return NB_OK;

	cJSON_Delete(copy);
	return NB_ERR_NOMEM;
}

static int resource_node(struct input_resolution *context, const char *session,
	const struct fcgi_canvas_board *board, const cJSON *document, const cJSON *item,
	const char *version_id, cJSON *result)
{
	const char *const fields[] = {"id", "kind", "title", "group", "text", "prompt",
		"settings", "status", "modality"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(fields); index++) {
		int rc = resource_field(result, item, fields[index]);
		if (rc)
			return rc;
	}

	if (!strcmp(resource_text(item, "kind"), "file"))
		return *version_id ? NB_ERR_INVAL : resource_file(context, session, board, item, result);

	if (strcmp(resource_text(item, "kind"), "generation"))
		return *version_id ? NB_ERR_INVAL : NB_OK;

	const cJSON *versions = cJSON_GetObjectItemCaseSensitive(item, "versions");
	const cJSON *chosen = NULL;
	const char *wanted = *version_id ? version_id : resource_text(item, "active_version");
	for (const cJSON *version = versions ? versions->child : NULL; version;
	     version = version->next) {
		chosen = version;
		if (!strcmp(resource_text(version, "id"), wanted))
			break;
	}

	if (*version_id && (!chosen || strcmp(resource_text(chosen, "id"), version_id))) {
		const cJSON *legacy = resource_item(document, version_id);
		const cJSON *provenance = cJSON_GetObjectItemCaseSensitive(legacy, "provenance");
		int owned = !strcmp(resource_text(provenance, "parent_id"), resource_text(item, "id"));
		const cJSON *outputs = cJSON_GetObjectItemCaseSensitive(item, "output_ids");
		for (const cJSON *output = outputs ? outputs->child : NULL; output; output = output->next) {
			const char *id = cJSON_GetStringValue(output);
			if (id && !strcmp(id, version_id))
				owned = 1;
		}

		if (legacy && owned) {
			if (!cJSON_AddStringToObject(result, "version_id", version_id))
				return NB_ERR_NOMEM;

			return resource_file(context, session, board, legacy, result);
		}

		if (strcmp(version_id, resource_text(item, "id")) ||
		    !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(item, "output_text")))
			return NB_ERR_NOT_FOUND;

		chosen = NULL;
	}

	if (chosen) {
		if (!cJSON_AddStringToObject(result, "version_id", resource_text(chosen, "id")))
			return NB_ERR_NOMEM;

		int rc = resource_field(result, chosen, "text");
		if (rc)
			return rc;

		const char *file_id = resource_text(chosen, "file_id");
		return *file_id ? resource_file(context, session, board,
			resource_item(document, file_id), result) : NB_OK;
	}

	const cJSON *text = cJSON_GetObjectItemCaseSensitive(item, "output_text");
	if (cJSON_IsString(text) && !cJSON_AddStringToObject(result, "text", text->valuestring))
		return NB_ERR_NOMEM;

	const cJSON *ids = cJSON_GetObjectItemCaseSensitive(item, "output_ids");
	const char *file_id = cJSON_GetStringValue(cJSON_GetArrayItem(ids, 0));
	return file_id ? resource_file(context, session, board,
		resource_item(document, file_id), result) : NB_OK;
}

static int resource_hidden(const cJSON *document, const cJSON *item)
{
	if (strcmp(resource_text(item, "kind"), "file") ||
	    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "pinned")))
		return 0;

	const char *id = resource_text(item, "id");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (const cJSON *owner = items ? items->child : NULL; owner; owner = owner->next) {
		if (strcmp(resource_text(owner, "kind"), "generation"))
			continue;

		const cJSON *versions = cJSON_GetObjectItemCaseSensitive(owner, "versions");
		for (const cJSON *version = versions ? versions->child : NULL; version;
		     version = version->next) {
			if (!strcmp(resource_text(version, "file_id"), id))
				return 1;
		}

		const cJSON *outputs = cJSON_GetObjectItemCaseSensitive(owner, "output_ids");
		for (const cJSON *output = outputs ? outputs->child : NULL; output;
		     output = output->next) {
			const char *value = cJSON_GetStringValue(output);
			if (value && !strcmp(value, id))
				return 1;
		}
	}

	return 0;
}

static int resource_canvas(struct input_resolution *context, const struct input_reference *ref,
	cJSON *result)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(context->request->store, ref->session,
		context->request->user_id, &board);
	if (rc)
		return rc;

	char *saved NB_CLEANUP(nb_charp_cleanup) = NULL;
	cJSON *resource NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (*ref->template_id) {
		rc = canvas_resource_get(context->request->store, ref->session,
			context->request->user_id, "template", ref->template_id, &saved);
		if (rc)
			return rc;

		resource = cJSON_Parse(saved);
	}

	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = *ref->template_id
		? cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(
			cJSON_GetObjectItemCaseSensitive(resource, "value"), "document"), 1)
		: cJSON_Parse(board.document);
	if (!document)
		return NB_ERR_NOMEM;

	const cJSON *selected = *ref->item ? resource_item(document, ref->item) : NULL;
	if (*ref->item && !selected)
		return NB_ERR_NOT_FOUND;

	const char *kind = selected ? resource_text(selected, "kind")
		: *ref->template_id ? "template" : "canvas";
	const char *name = selected ? resource_text(selected, "title")
		: *ref->template_id ? resource_text(
			cJSON_GetObjectItemCaseSensitive(resource, "value"), "name") : "Entire canvas";
	if (!*name)
		name = selected && !strcmp(kind, "file")
			? resource_text(cJSON_GetObjectItemCaseSensitive(selected, "file"), "name")
			: selected && !strcmp(kind, "note") ? resource_text(selected, "text") : kind;

	if (strlen(name) > 800)
		name = selected ? resource_text(selected, "id") : "Canvas resource";

	if (!cJSON_AddStringToObject(result, "name", name) ||
	    !cJSON_AddStringToObject(result, "kind", kind) ||
	    !cJSON_AddStringToObject(result, "session", ref->session) ||
	    !cJSON_AddStringToObject(result, "revision", *ref->template_id
		? resource_text(resource, "revision") : board.revision))
		return NB_ERR_NOMEM;

	if (selected && strcmp(kind, "frame"))
		return resource_node(context, ref->session, &board, document, selected,
			ref->version, result);

	if (*ref->version)
		return NB_ERR_INVAL;

	cJSON *included NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = cJSON_AddArrayToObject(result, "items");
	if (!included || !items)
		return NB_ERR_NOMEM;

	if (selected && !cJSON_AddTrueToObject(included, ref->item))
		return NB_ERR_NOMEM;

	const cJSON *all = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (int pass = 0; selected && pass < cJSON_GetArraySize(all); pass++) {
		int changed = 0;
		for (const cJSON *item = all ? all->child : NULL; item; item = item->next) {
			const char *id = resource_text(item, "id");
			if (!cJSON_HasObjectItem(included, id) &&
			    cJSON_HasObjectItem(included, resource_text(item, "group"))) {
				if (!cJSON_AddTrueToObject(included, id))
					return NB_ERR_NOMEM;

				changed = 1;
			}
		}

		if (!changed)
			break;
	}

	for (const cJSON *item = all ? all->child : NULL; item; item = item->next) {
		if (item == selected || (selected && !cJSON_HasObjectItem(included, resource_text(item, "id"))) ||
		    resource_hidden(document, item))
			continue;

		if (!selected && !cJSON_AddTrueToObject(included, resource_text(item, "id")))
			return NB_ERR_NOMEM;

		cJSON *entry = cJSON_CreateObject();
		if (!entry || !cJSON_AddItemToArray(items, entry)) {
			cJSON_Delete(entry);
			return NB_ERR_NOMEM;
		}

		rc = resource_node(context, ref->session, &board, document, item, "", entry);
		if (rc)
			return rc;
	}

	cJSON *edges = cJSON_AddArrayToObject(result, "edges");
	if (!edges)
		return NB_ERR_NOMEM;

	const cJSON *connections = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (const cJSON *edge = connections ? connections->child : NULL; edge; edge = edge->next) {
		if (!cJSON_HasObjectItem(included, resource_text(edge, "source")) ||
		    !cJSON_HasObjectItem(included, resource_text(edge, "target")))
			continue;

		cJSON *copy = cJSON_Duplicate(edge, 1);
		if (!copy || !cJSON_AddItemToArray(edges, copy)) {
			cJSON_Delete(copy);
			return NB_ERR_NOMEM;
		}
	}

	return cJSON_AddNumberToObject(result, "count", cJSON_GetArraySize(items))
		? NB_OK : NB_ERR_NOMEM;
}

static int resource_resolve(struct input_resolution *context, const char *uri, cJSON *result)
{
	struct input_reference ref = {0};
	int rc = input_reference_parse(uri, path_param_borrow(context->request, "id"), &ref);
	if (rc)
		return rc;

	if (!cJSON_AddStringToObject(result, "uri", uri))
		return NB_ERR_NOMEM;

	if (ref.kind == INPUT_REFERENCE_CANVAS)
		return resource_canvas(context, &ref, result);

	const char *name = strrchr(ref.path, '/');
	if (!cJSON_AddStringToObject(result, "kind", "file") ||
	    !cJSON_AddStringToObject(result, "name", name ? name + 1 : ref.path))
		return NB_ERR_NOMEM;

	cJSON *file = cJSON_CreateObject();
	if (!file || !cJSON_AddItemToArray(context->files, file)) {
		cJSON_Delete(file);
		return NB_ERR_NOMEM;
	}

	return cJSON_AddStringToObject(file, "root", ref.root) &&
		cJSON_AddStringToObject(file, "path", ref.path) ? NB_OK : NB_ERR_NOMEM;
}

int fcgi_input_resources_copy(request_t *request, const cJSON *attachments,
	const cJSON *references, const char *display, char **out)
{
	if (!references)
		return fcgi_files_model_input_copy(request, attachments, display, out);

	if (cJSON_IsArray(references) && !cJSON_GetArraySize(references))
		return fcgi_files_model_input_copy(request, attachments, display, out);

	if (!cJSON_IsArray(references) || cJSON_GetArraySize(references) > 64 ||
	    (attachments && !cJSON_IsArray(attachments)) || !out || *out || !display)
		return NB_ERR_INVAL;

	cJSON *files NB_CLEANUP(cJSON_DeleteOwner) = attachments
		? cJSON_Duplicate(attachments, 1) : cJSON_CreateArray();
	cJSON *bindings NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *resolved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	cJSON *seen NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!files || !bindings || !resolved || !seen)
		return NB_ERR_NOMEM;

	for (const cJSON *file = files->child; file; file = file->next) {
		nb_buf identity NB_CLEANUP(nb_buf_destroy) = {0};
		if (!nb_buf_printf(&identity, "%s:%s:%s", request->user_id,
			resource_text(file, "root"), resource_text(file, "path")))
			return NB_ERR_NOMEM;

		cJSON *copy = cJSON_Duplicate(file, 1);
		if (!copy || !cJSON_AddItemToObject(bindings, nb_buf_cstr(&identity), copy)) {
			cJSON_Delete(copy);
			return NB_ERR_NOMEM;
		}
	}

	struct input_resolution context = {.request = request, .files = files,
		.bindings = bindings, .materialize = 1};
	size_t retained = 0;
	for (const cJSON *reference = references->child; reference; reference = reference->next) {
		const char *uri = resource_text(reference, "uri");
		if (cJSON_HasObjectItem(seen, uri))
			continue;

		if (!cJSON_AddTrueToObject(seen, uri))
			return NB_ERR_NOMEM;

		cJSON *result = cJSON_CreateObject();
		if (!result || !cJSON_AddItemToArray(resolved, result)) {
			cJSON_Delete(result);
			return NB_ERR_NOMEM;
		}

		int rc = resource_resolve(&context, uri, result);
		if (rc)
			return rc;

		char *bounded NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(result);
		if (!bounded)
			return NB_ERR_NOMEM;

		size_t bytes = strlen(bounded);
		if (bytes > 2U * 1024U * 1024U - retained)
			return NB_ERR_TOO_BIG;

		retained += bytes;
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(resolved);
	nb_buf model NB_CLEANUP(nb_buf_destroy) = {0};
	if (!json || strlen(json) > 2 * 1024 * 1024)
		return json ? NB_ERR_TOO_BIG : NB_ERR_NOMEM;

	if (!nb_buf_append_cstr(&model, display) || !nb_buf_append_cstr(&model,
		"\n\nAttached resource references (reference inputs only; edit originals only "
		"when explicitly requested; generation runs only through Chat):\n") ||
	    !nb_buf_append_cstr(&model, json))
		return NB_ERR_NOMEM;

	cJSON *unique NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	cJSON *paths NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!unique || !paths)
		return NB_ERR_NOMEM;

	for (const cJSON *file = files->child; file; file = file->next) {
		nb_buf identity NB_CLEANUP(nb_buf_destroy) = {0};
		if (!nb_buf_printf(&identity, "%s:%s:%s", resource_text(file, "root"),
			resource_text(file, "path"), resource_text(file, "artifact")))
			return NB_ERR_NOMEM;

		if (cJSON_HasObjectItem(paths, nb_buf_cstr(&identity)))
			continue;

		cJSON *copy = cJSON_Duplicate(file, 1);
		if (!copy || !cJSON_AddItemToArray(unique, copy)) {
			cJSON_Delete(copy);
			return NB_ERR_NOMEM;
		}

		if (!cJSON_AddTrueToObject(paths, nb_buf_cstr(&identity)))
			return NB_ERR_NOMEM;
	}

	if (cJSON_GetArraySize(unique) > 16)
		return NB_ERR_TOO_BIG;

	return fcgi_files_model_input_copy(request, unique, nb_buf_cstr(&model), out);
}

void fcgi_input_resources_error(request_t *request, int rc)
{
	if (rc == NB_ERR_TOO_BIG)
		reply_json(request, 413, "{\"error\":\"References support 64 resources, "
			"16 files and 2 MiB of text. Select fewer cards.\"}");
	else if (rc == NB_ERR_UNSUPPORTED)
		reply_400(request, "Unsupported resource URI. Use morph-file:// or morph-canvas://.");
	else if (rc == NB_ERR_AGAIN)
		reply_json(request, 409, "{\"error\":\"A referenced file changed. Attach it again.\"}");
	else if (rc == NB_ERR_NO_SPACE)
		reply_json(request, 429, "{\"error\":\"storage_quota_exceeded\"}");
	else
		reply_runtime_error(request, rc);
}

void handle_resolve_input_resource(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	if (!session || !store_session_owned_by(request->store, session, request->user_id)) {
		reply_403(request);
		return;
	}

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *files NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	int rc = fcgi_request_object(request, &body);
	if (!result || !files)
		rc = NB_ERR_NOMEM;

	struct input_resolution context = {.request = request, .files = files};
	if (!rc)
		rc = resource_resolve(&context, resource_text(body, "uri"), result);

	char *validated NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (!rc && cJSON_GetArraySize(files))
		rc = fcgi_files_model_input_copy(request, files, "", &validated);

	cJSON_DeleteItemFromObjectCaseSensitive(result, "items");
	cJSON_DeleteItemFromObjectCaseSensitive(result, "edges");
	cJSON_DeleteItemFromObjectCaseSensitive(result, "text");
	cJSON_DeleteItemFromObjectCaseSensitive(result, "prompt");
	cJSON_DeleteItemFromObjectCaseSensitive(result, "settings");
	char *json NB_CLEANUP(nb_charp_cleanup) = rc ? NULL : cJSON_PrintUnformatted(result);
	if (rc || !json)
		fcgi_input_resources_error(request, rc ? rc : NB_ERR_NOMEM);
	else
		reply_200_json(request, json);
}
