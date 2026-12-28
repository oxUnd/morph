#include "sapi/fastcgi/services/canvas_actions.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "sapi/fastcgi/services/file_manager.h"
#include "sapi/fastcgi/services/media_info.h"
#include "canvas/layout.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include "media/image.h"
#include <nb/file.h>
#include <nb/time.h>
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_artifacts.h"
#include <math.h>
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/random.h>
#include <nb/utf8.h>
#include <string.h>
#include <strings.h>

static cJSON *field(const cJSON *item, const char *key)
{
	return cJSON_GetObjectItemCaseSensitive(item, key);
}

static const char *text(const cJSON *item, const char *key)
{
	return cJSON_GetStringValue(field(item, key));
}

static bool same(const char *left, const char *right)
{
	return left && right && !strcmp(left, right);
}

static bool listed(const char *list, const char *name)
{
	size_t length = strlen(name);
	for (const char *start = list; start && *start;) {
		const char *end = strchr(start, ',');
		size_t size = end ? (size_t)(end - start) : strlen(start);
		if (size == length && !strncmp(start, name, length))
			return true;

		start = end ? end + 1 : NULL;
	}

	return false;
}

struct action_spec {
	const char *op;
	const char *allowed;
	const char *required;
};
static const struct action_spec specs[] = {
	{"add_file", "asset_id,name,ref,x,y", "asset_id"},
	{"add_html", "path,name,ref,x,y", "path"},
	{"add_note", "text,name,ref,x,y", "text"},
	{"add_frame", "name,ref,x,y", "name"},
	{"add_generation", "modality,prompt,name,ref,x,y", "modality,prompt"},
	{"rename", "node_id,name", "node_id,name"},
	{"move", "node_id,x,y", "node_id,x,y"},
	{"layout", "node_ids,direction", ""},
	{"resize", "node_id,width,height", "node_id,width,height"},
	{"set_text", "node_id,text", "node_id,text"},
	{"set_prompt", "node_id,prompt", "node_id,prompt"},
	{"configure", "node_id,settings", "node_id,settings"},
	{"set_group", "node_id,group_id", "node_id,group_id"},
	{"set_reference", "connection_id,role,strength", "connection_id,role,strength"},
	{"connect", "source,target", "source,target"},
	{"disconnect", "connection_id", "connection_id"},
	{"remove", "node_id", "node_id"},
	{"select_version", "node_id,version_id", "node_id,version_id"},
	{"mark_final", "node_id,version_id", "node_id,version_id"},
};

static int validate_action(const cJSON *action)
{
	if (!cJSON_IsObject(action))
		return NB_ERR_INVAL;

	const struct action_spec *spec = NULL;
	for (size_t index = 0; index < NB_ARRAY_SIZE(specs); index++) {
		if (same(text(action, "op"), specs[index].op))
			spec = &specs[index];
	}

	if (!spec)
		return NB_ERR_INVAL;

	for (const cJSON *value = action->child; value; value = value->next) {
		if (!value->string ||
		    (!same(value->string, "op") && !listed(spec->allowed, value->string)))
			return NB_ERR_INVAL;

		for (const cJSON *prior = action->child; prior != value; prior = prior->next) {
			if (same(prior->string, value->string))
				return NB_ERR_INVAL;
		}

		if (same(value->string, "node_ids")) {
			if (!cJSON_IsArray(value) || cJSON_GetArraySize(value) < 1 ||
			    cJSON_GetArraySize(value) > 300)
				return NB_ERR_INVAL;

			for (const cJSON *id = value->child; id; id = id->next) {
				if (!cJSON_IsString(id) || !*id->valuestring ||
				    strlen(id->valuestring) > 200 ||
				    nb_utf8_validate(nb_str_from_cstr(id->valuestring), NULL) !=
					    NB_UTF8_OK)
					return NB_ERR_INVAL;
			}
		} else if (same(value->string, "settings")) {
			if (!cJSON_IsObject(value))
				return NB_ERR_INVAL;

		} else if (same(value->string, "group_id") && cJSON_IsNull(value)) {
			continue;
		} else if (same(value->string, "strength")) {
			if (!cJSON_IsNumber(value) || !isfinite(value->valuedouble) ||
			    value->valuedouble < 0 || value->valuedouble > 1)
				return NB_ERR_INVAL;

		} else if (listed("x,y,width,height", value->string)) {
			double minimum = listed("width,height", value->string)
						 ? (same(value->string, "width") ? 160 : 120)
						 : -100000;
			double maximum = listed("width,height", value->string) ? 2400 : 100000;
			if (!cJSON_IsNumber(value) || !isfinite(value->valuedouble) ||
			    value->valuedouble < minimum || value->valuedouble > maximum)
				return NB_ERR_INVAL;
		} else {
			bool content = listed("text,prompt", value->string);
			bool name = same(value->string, "name");
			size_t limit = content ? 60000 : name ? 600 :
				       same(value->string, "path") ? 4096 : 200;
			if (!cJSON_IsString(value) || (!content && !*value->valuestring) ||
			    strlen(value->valuestring) > limit ||
			    nb_utf8_validate(nb_str_from_cstr(value->valuestring), NULL) !=
				    NB_UTF8_OK ||
			    (name && nb_utf8_count(nb_str_from_cstr(value->valuestring)) > 200))
				return NB_ERR_INVAL;
		}
	}

	const char *const names[] = {"asset_id",      "name",	    "modality", "prompt",
				     "text",	      "node_id",    "x",	"y",
				     "width",	      "height",	    "source",	"target",
				     "connection_id", "version_id", "settings", "group_id",
				     "role",	      "strength", "path"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(names); index++) {
		if (listed(spec->required, names[index]) && !field(action, names[index]))
			return NB_ERR_INVAL;
	}

	const char *modality = text(action, "modality");
	const char *direction = text(action, "direction");
	if (direction && !listed("right,down", direction))
		return NB_ERR_INVAL;

	return !modality || listed("text,image,video,audio", modality) ? NB_OK : NB_ERR_INVAL;
}

static int set_value(cJSON *item, const char *key, const cJSON *value)
{
	cJSON *copy NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(value, 1);
	if (!copy)
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(item, key);
	if (!cJSON_AddItemToObject(item, key, copy))
		return NB_ERR_NOMEM;

	copy = NULL;
	return NB_OK;
}

static int set_text(cJSON *item, const char *key, const char *value)
{
	cJSON_DeleteItemFromObjectCaseSensitive(item, key);
	return cJSON_AddStringToObject(item, key, value) ? NB_OK : NB_ERR_NOMEM;
}

static cJSON *find_item(cJSON *array, const char *id)
{
	for (cJSON *item = array ? array->child : NULL; item; item = item->next) {
		if (same(text(item, "id"), id))
			return item;
	}

	return NULL;
}

static const char *resolve(const cJSON *refs, const char *id)
{
	return id && *id == '@' ? text(refs, id + 1) : id;
}

static int fresh_id(cJSON *item, const char *key)
{
	nb_buf id NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_append_cstr(&id, "canvas_"))
		return NB_ERR_NOMEM;

	int rc = nb_random_hex(&id, 16, NULL);
	return rc ? rc : set_text(item, key, nb_buf_cstr(&id));
}

static int result_add(cJSON *results, const char *op, const char *key, const char *id,
		      const char *status)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!result || !cJSON_AddStringToObject(result, "op", op) ||
	    !cJSON_AddStringToObject(result, key, id) ||
	    !cJSON_AddStringToObject(result, "status", status) ||
	    !cJSON_AddItemToArray(results, result))
		return NB_ERR_NOMEM;

	result = NULL;
	return NB_OK;
}

static int invalidate(cJSON *document, const char *id, bool self)
{
	cJSON *items = field(document, "items"), *edges = field(document, "edges");
	cJSON *changed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!changed || !cJSON_AddBoolToObject(changed, id, 1))
		return NB_ERR_NOMEM;

	for (int pass = 0; pass < cJSON_GetArraySize(items); pass++) {
		bool added = false;
		for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
			const char *source = text(edge, "source"), *target = text(edge, "target");
			if (source && target && field(changed, source) && !field(changed, target)) {
				if (!cJSON_AddBoolToObject(changed, target, 1))
					return NB_ERR_NOMEM;

				added = true;
			}
		}

		if (!added)
			break;
	}

	for (cJSON *item = items->child; item; item = item->next) {
		const char *candidate = text(item, "id");
		if (candidate && field(changed, candidate) && (self || !same(id, candidate)) &&
		    same(text(item, "kind"), "generation") &&
		    same(text(item, "status"), "completed")) {
			int rc = set_text(item, "status", "stale");
			if (rc)
				return rc;
		}
	}

	return NB_OK;
}

int canvas_actions_invalidate(cJSON *document, const char *id, bool self)
{
	return invalidate(document, id, self);
}

static int artifact_file(struct session_store *store, const char *session, const char *actor,
			 const char *asset, cJSON *item)
{
	struct artifact_record record = {0};
	int rc = store_artifact_get(store, asset, actor, &record);
	if (rc)
		return rc;

	if (strcmp(record.session_id, session) || strcmp(record.status, "ready"))
		return NB_ERR_NOT_PERMITTED;

	const char *path = record.relative_path;
	size_t prefix = strlen(actor);
	if (!strncmp(path, actor, prefix) && path[prefix] == '/')
		path += prefix + 1;

	cJSON *file = cJSON_AddObjectToObject(item, "file");
	if (!file || !cJSON_AddStringToObject(file, "root", "output") ||
	    !cJSON_AddStringToObject(file, "path", path) ||
	    !cJSON_AddStringToObject(file, "artifact", record.id) ||
	    !cJSON_AddStringToObject(file, "name", record.filename) ||
	    !cJSON_AddStringToObject(file, "type", "file") ||
	    !cJSON_AddStringToObject(file, "mime", record.mime) ||
	    !cJSON_AddNumberToObject(file, "size_bytes", (double)record.size_bytes) ||
	    !cJSON_AddNumberToObject(file, "modified_at", (double)record.created_at))
		return NB_ERR_NOMEM;

	char *metadata NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = store_artifact_generation_copy(store, actor, record.relative_path, &metadata);
	if (rc)
		return rc;

	cJSON *generation NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(metadata);
	cJSON *retained = cJSON_AddObjectToObject(file, "generation");
	if (!generation || !retained)
		return NB_ERR_NOMEM;

	const char *const fields[] = {"prompt", "tool", "turn_id", "parameters"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(fields); index++) {
		const cJSON *value = field(generation, fields[index]);
		if (value &&
		    !cJSON_AddItemToObject(retained, fields[index], cJSON_Duplicate(value, true)))
			return NB_ERR_NOMEM;
	}
	return NB_OK;
}

static int html_file(struct fcgi_bridge *bridge, const struct tool_runtime_context *runtime,
		     const char *path, cJSON *item)
{
	if (!bridge || !runtime || !runtime->permission_context)
		return NB_ERR_NOT_PERMITTED;

	const char *extension = strrchr(path, '.');
	if (!extension || (strcasecmp(extension, ".html") && strcasecmp(extension, ".htm")) ||
	    path[0] == '/' || strchr(path, '\\') || strstr(path, "//") ||
	    !strncmp(path, "../", 3) || !strncmp(path, "./", 2) ||
	    strstr(path, "/../") || strstr(path, "/./"))
		return NB_ERR_FORMAT;

	for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
		if (*p < 32 || *p == 127)
			return NB_ERR_FORMAT;
	}

	char workspace[PATH_MAX], output[PATH_MAX];
	int rc = fcgi_bridge_file_roots(bridge, runtime->user_id, workspace, output,
					sizeof(workspace));
	if (rc)
		return rc;

	nb_buf absolute NB_CLEANUP(nb_buf_cleanup) = {0};
	rc = nb_path_concat(&absolute, workspace, path);
	if (rc)
		return rc;

	rc = tool_context_authorize_path(runtime->permission_context, TOOL_PATH_READ,
					 nb_buf_cstr(&absolute), NULL, 0);
	if (rc)
		return rc;

	int fd NB_CLEANUP(file_descriptor_cleanup) = -1;
	struct stat info;
	rc = fcgi_open_under(&fd, &info, workspace, path);
	if (rc)
		return rc;

	if (!S_ISREG(info.st_mode))
		return NB_ERR_FORMAT;

	cJSON *file NB_CLEANUP(cJSON_DeleteOwner) =
		fcgi_file_metadata("workspace", path, &info, 0);
	if (!file)
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(file, "file_id");
	cJSON_DeleteItemFromObjectCaseSensitive(file, "created_at");
	if (!cJSON_AddItemToObject(item, "file", file))
		return NB_ERR_NOMEM;

	file = NULL;
	return NB_OK;
}

static int create_item(const struct canvas_tool_binding *binding,
		       const struct tool_runtime_context *runtime, const char *session,
		       const char *actor, cJSON *document, const cJSON *action, cJSON *refs,
		       cJSON *results)
{
	const char *op = text(action, "op"), *ref = text(action, "ref");
	if (ref && (strchr(ref, '@') || field(refs, ref)))
		return NB_ERR_INVAL;

	cJSON *items = field(document, "items");
	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!item)
		return NB_ERR_NOMEM;

	bool html = same(op, "add_html");
	int rc = NB_OK;
	if (html)
		rc = html_file(binding->bridge, runtime, text(action, "path"), item);
	else if (same(op, "add_file"))
		rc = artifact_file(binding->store, session, actor, text(action, "asset_id"), item);

	if (rc)
		return rc;

	if (html || same(op, "add_file")) {
		const cJSON *file = field(item, "file");
		for (cJSON *prior = items->child; prior; prior = prior->next) {
			const cJSON *original = field(prior, "file");
			if (same(text(original, "artifact"), text(file, "artifact")) ||
			    (same(text(original, "root"), text(file, "root")) &&
			     same(text(original, "path"), text(file, "path")))) {
				if (ref && !cJSON_AddStringToObject(refs, ref, text(prior, "id")))
					return NB_ERR_NOMEM;

				return result_add(results, op, "node_id", text(prior, "id"),
						  "reused");
			}
		}
	}

	const char *kind = html ? "file" : op + 4;
	double width = same(kind, "frame") ? 640 : same(kind, "note") ? 280 : 360;
	double height = same(kind, "frame")	   ? 480
			: same(kind, "note")	   ? 180
			: same(kind, "generation") ? 440
						   : 240;
	if (html) {
		width = 640;
		height = 480;
	}

	double x = 0;
	for (const cJSON *prior = items->child; prior; prior = prior->next) {
		double right = cJSON_GetNumberValue(field(prior, "x")) +
			       cJSON_GetNumberValue(field(prior, "width")) + 64;
		if (right > x)
			x = right;
	}

	if (field(action, "x"))
		x = cJSON_GetNumberValue(field(action, "x"));

	if (x > 100000 || cJSON_GetArraySize(items) >= FCGI_CANVAS_ITEM_LIMIT ||
	    (!same(kind, "file") &&
	     canvas_document_object_count(items) >= FCGI_CANVAS_OBJECT_LIMIT))
		return NB_ERR_RANGE;

	rc = fresh_id(item, "id");
	if (!rc && (!cJSON_AddStringToObject(item, "kind", kind) ||
		    !cJSON_AddNumberToObject(item, "x", x) ||
		    !cJSON_AddNumberToObject(
			    item, "y",
			    field(action, "y") ? cJSON_GetNumberValue(field(action, "y")) : 0) ||
		    !cJSON_AddNumberToObject(item, "width", width) ||
		    !cJSON_AddNumberToObject(item, "height", height)))
		rc = NB_ERR_NOMEM;

	const char *name = text(action, "name");
	if (!rc && name)
		rc = set_text(same(kind, "file") ? field(item, "file") : item,
			      same(kind, "file") ? "name" : "title", name);

	if (!rc && same(kind, "note"))
		rc = set_text(item, "text", text(action, "text"));

	if (!rc && same(kind, "generation")) {
		if (!cJSON_AddStringToObject(item, "modality", text(action, "modality")) ||
		    !cJSON_AddStringToObject(item, "prompt", text(action, "prompt")) ||
		    !cJSON_AddStringToObject(item, "status", "idle") ||
		    !cJSON_AddArrayToObject(item, "versions"))
			rc = NB_ERR_NOMEM;
	}

	if (!rc && ref && !cJSON_AddStringToObject(refs, ref, text(item, "id")))
		rc = NB_ERR_NOMEM;

	if (!rc)
		rc = result_add(results, op, "node_id", text(item, "id"), "created");

	if (!rc && !cJSON_AddItemToArray(items, item))
		rc = NB_ERR_NOMEM;

	if (rc)
		return rc;

	item = NULL;
	return NB_OK;
}

static bool editable(const cJSON *item)
{
	return item && !cJSON_IsTrue(field(item, "locked")) &&
	       !same(text(item, "status"), "running");
}

static int connect_items(cJSON *document, const cJSON *action, cJSON *refs, cJSON *results)
{
	cJSON *items = field(document, "items"), *edges = field(document, "edges");
	const char *source = resolve(refs, text(action, "source"));
	const char *target = resolve(refs, text(action, "target"));
	cJSON *from = find_item(items, source), *to = find_item(items, target);
	if (!from || !to || same(source, target) || same(text(from, "kind"), "frame") ||
	    !same(text(to, "kind"), "generation"))
		return NB_ERR_INVAL;

	if (!editable(to))
		return NB_ERR_NOT_PERMITTED;

	if (!edges)
		edges = cJSON_AddArrayToObject(document, "edges");

	if (!edges)
		return NB_ERR_NOMEM;

	for (const cJSON *edge = edges->child; edge; edge = edge->next) {
		if (same(text(edge, "source"), source) && same(text(edge, "target"), target))
			return result_add(results, "connect", "connection_id", text(edge, "id"),
					  "reused");
	}

	cJSON *edge NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!edge)
		return NB_ERR_NOMEM;

	int rc = fresh_id(edge, "id");
	if (!rc && (!cJSON_AddStringToObject(edge, "source", source) ||
		    !cJSON_AddStringToObject(edge, "target", target)))
		rc = NB_ERR_NOMEM;

	if (!rc)
		rc = result_add(results, "connect", "connection_id", text(edge, "id"), "created");

	if (!rc && !cJSON_AddItemToArray(edges, edge))
		rc = NB_ERR_NOMEM;

	if (rc)
		return rc;

	edge = NULL;
	return invalidate(document, target, true);
}

static int choose_version(cJSON *document, cJSON *item, const cJSON *action)
{
	if (!same(text(item, "kind"), "generation"))
		return NB_ERR_INVAL;

	const char *id = text(action, "version_id");
	const cJSON *version = find_item(field(item, "versions"), id);
	if (!version)
		return NB_ERR_NOT_FOUND;

	const char *file = text(version, "file_id");
	if (file && !find_item(field(document, "items"), file))
		return NB_ERR_NOT_FOUND;

	if (same(text(action, "op"), "mark_final"))
		return set_text(item, "final_version", id);

	if (same(text(item, "active_version"), id))
		return NB_OK;

	int rc = set_text(item, "active_version", id);
	if (rc)
		return rc;

	cJSON_DeleteItemFromObjectCaseSensitive(item, "output_ids");
	cJSON_DeleteItemFromObjectCaseSensitive(item, "output_text");
	if (file) {
		cJSON *outputs = cJSON_AddArrayToObject(item, "output_ids");
		cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateString(file);
		if (!outputs || !value || !cJSON_AddItemToArray(outputs, value))
			return NB_ERR_NOMEM;

		value = NULL;
	} else {
		rc = set_value(item, "output_text", field(version, "text"));
	}

	return rc ? rc : invalidate(document, text(item, "id"), false);
}

static int change_item(cJSON *document, const cJSON *action, cJSON *refs, cJSON *results,
		       const cJSON *image_sizes)
{
	const char *op = text(action, "op");
	cJSON *items = field(document, "items"), *edges = field(document, "edges");
	if (same(op, "layout")) {
		cJSON *options NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(action, 1);
		cJSON *layout NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		if (!options)
			return NB_ERR_NOMEM;

		if (image_sizes && set_value(options, "image_sizes", image_sizes))
			return NB_ERR_NOMEM;

		for (cJSON *id = field(options, "node_ids") ? field(options, "node_ids")->child
							    : NULL;
		     id; id = id->next) {
			const char *resolved = resolve(refs, id->valuestring);
			if (!find_item(items, resolved))
				return NB_ERR_NOT_FOUND;

			if (resolved != id->valuestring && !cJSON_SetValuestring(id, resolved))
				return NB_ERR_NOMEM;
		}

		int rc = canvas_layout_compute(document, options, &layout);
		if (rc)
			return rc;

		for (const cJSON *position = field(layout, "positions")->child; position;
		     position = position->next) {
			cJSON *item = find_item(items, text(position, "id"));
			if (!item || !editable(item))
				return NB_ERR_NOT_PERMITTED;

			cJSON_SetNumberValue(field(item, "x"), field(position, "x")->valuedouble);
			cJSON_SetNumberValue(field(item, "y"), field(position, "y")->valuedouble);
		}

		cJSON_DeleteItemFromObjectCaseSensitive(layout, "positions");
		if (!cJSON_AddStringToObject(layout, "op", "layout") ||
		    !cJSON_AddStringToObject(layout, "status", "updated") ||
		    !cJSON_AddItemToArray(results, layout))
			return NB_ERR_NOMEM;

		layout = NULL;
		return NB_OK;
	}

	if (same(op, "connect"))
		return connect_items(document, action, refs, results);

	if (same(op, "set_reference")) {
		const char *id = text(action, "connection_id");
		cJSON *edge = find_item(edges, id);
		if (!edge)
			return NB_ERR_NOT_FOUND;

		if (!editable(find_item(items, text(edge, "target"))))
			return NB_ERR_NOT_PERMITTED;

		int rc = set_value(edge, "role", field(action, "role"));
		if (!rc)
			rc = set_value(edge, "strength", field(action, "strength"));

		if (!rc)
			rc = invalidate(document, text(edge, "target"), true);

		return rc ? rc : result_add(results, op, "connection_id", id, "updated");
	}

	if (same(op, "disconnect")) {
		const char *id = text(action, "connection_id");
		cJSON *edge = find_item(edges, id);
		if (!edge)
			return NB_ERR_NOT_FOUND;

		if (!editable(find_item(items, text(edge, "target"))))
			return NB_ERR_NOT_PERMITTED;

		int rc = invalidate(document, text(edge, "target"), true);
		if (!rc)
			rc = result_add(results, op, "connection_id", id, "removed");

		if (!rc) {
			cJSON_DetachItemViaPointer(edges, edge);
			cJSON_Delete(edge);
		}

		return rc;
	}

	const char *id = resolve(refs, text(action, "node_id"));
	cJSON *item = find_item(items, id);
	if (!item)
		return NB_ERR_NOT_FOUND;

	if (!editable(item))
		return NB_ERR_NOT_PERMITTED;

	int rc = NB_OK;
	if (same(op, "rename")) {
		bool file = same(text(item, "kind"), "file");
		rc = set_text(file ? field(item, "file") : item, file ? "name" : "title",
			      text(action, "name"));
	} else if (same(op, "move") || same(op, "resize")) {
		const char *const keys[] = {"x", "y", "width", "height"};
		for (size_t index = 0; !rc && index < NB_ARRAY_SIZE(keys); index++) {
			const cJSON *value = field(action, keys[index]);
			if (value)
				rc = set_value(item, keys[index], value);
		}
	} else if (same(op, "set_text") || same(op, "set_prompt")) {
		bool note = same(op, "set_text");
		if (!same(text(item, "kind"), note ? "note" : "generation"))
			return NB_ERR_INVAL;

		const char *key = note ? "text" : "prompt";
		if (!same(text(item, key), text(action, key))) {
			rc = set_text(item, key, text(action, key));
			if (!rc)
				rc = invalidate(document, id, true);
		}
	} else if (same(op, "configure")) {
		if (!same(text(item, "kind"), "generation"))
			return NB_ERR_INVAL;

		rc = set_value(item, "settings", field(action, "settings"));
		if (!rc)
			rc = invalidate(document, id, true);

	} else if (same(op, "set_group")) {
		const char *group = resolve(refs, text(action, "group_id"));
		if (group) {
			const cJSON *frame = find_item(items, group);
			if (!same(text(frame, "kind"), "frame") || same(id, group))
				return NB_ERR_INVAL;

			rc = set_text(item, "group", group);
		} else {
			cJSON_DeleteItemFromObjectCaseSensitive(item, "group");
		}
	} else if (same(op, "select_version") || same(op, "mark_final")) {
		rc = choose_version(document, item, action);
	} else if (same(op, "remove")) {
		rc = invalidate(document, id, false);
		if (rc)
			return rc;

		for (cJSON *edge = edges ? edges->child : NULL; edge;) {
			cJSON *next = edge->next;
			if (same(text(edge, "source"), id) || same(text(edge, "target"), id)) {
				cJSON_DetachItemViaPointer(edges, edge);
				cJSON_Delete(edge);
			}

			edge = next;
		}

		for (cJSON *child = items->child; child; child = child->next) {
			if (same(text(child, "group"), id))
				cJSON_DeleteItemFromObjectCaseSensitive(child, "group");
		}

		rc = result_add(results, op, "node_id", id, "removed");
		if (!rc) {
			cJSON_DetachItemViaPointer(items, item);
			cJSON_Delete(item);
		}

		return rc;
	} else {
		return NB_ERR_INVAL;
	}

	return rc ? rc : result_add(results, op, "node_id", id, "updated");
}

static int canvas_layout_image_sizes(const struct tool_runtime_context *runtime,
				     const cJSON *document, cJSON **out)
{
	cJSON *sizes NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!sizes)
		return NB_ERR_NOMEM;

	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	int64_t deadline = nb_time_deadline_after_ns(INT64_C(5000000000));
	for (const cJSON *item = items->child; item; item = item->next) {
		const cJSON *file = cJSON_GetObjectItemCaseSensitive(item, "file");
		const char *mime =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(file, "mime"));
		if (!mime || strncmp(mime, "image/", 6) ||
		    cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(file, "size_bytes")) >
			    MORPH_MEDIA_MAX_FILE_BYTES)
			continue;

		if (!nb_time_remaining_ns(deadline))
			return NB_ERR_TIMEOUT;

		const char *id = text(item, "id"), *root = text(file, "root"),
			   *path = text(file, "path");
		if (!id || !root || !path || !*path)
			continue;

		const char *mount =
			!strcmp(root, "output")
				? tool_context_output_dir_borrow(runtime->permission_context)
				: tool_context_workdir_borrow(runtime->permission_context);
		if (!mount || !*mount)
			continue;

		nb_buf canonical_mount NB_CLEANUP(nb_buf_destroy) = {0};
		if (nb_path_canonical(&canonical_mount, mount, NULL))
			continue;

		nb_buf joined NB_CLEANUP(nb_buf_destroy) = {0};
		nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
		int rc = path[0] == '/' ? (nb_buf_append_cstr(&joined, path) ? NB_OK : NB_ERR_NOMEM)
					: nb_path_concat(&joined, mount, path);
		if (rc)
			return rc;

		rc = nb_path_canonical(&canonical, nb_buf_cstr(&joined), NULL);
		if (rc || !nb_path_is_within(nb_buf_cstr(&canonical), nb_buf_cstr(&canonical_mount),
					     false))
			continue;

		nb_file_info info = {0};
		if (nb_file_stat(nb_buf_cstr(&canonical), false, &info, NULL) || !info.is_regular ||
		    info.size > MORPH_MEDIA_MAX_FILE_BYTES)
			continue;

		int width = 0, height = 0;
		if (image_probe_size(nb_buf_cstr(&canonical), &width, &height))
			continue;

		cJSON *size NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!size || !cJSON_AddNumberToObject(size, "width", width) ||
		    !cJSON_AddNumberToObject(size, "height", height) ||
		    !cJSON_AddItemToObject(sizes, id, size))
			return NB_ERR_NOMEM;

		size = NULL;
	}

	*out = sizes;
	sizes = NULL;
	return NB_OK;
}

int canvas_actions_prepare(const struct canvas_tool_binding *binding, const char *session,
			   const char *actor, const char *before, const cJSON *operations,
			   const struct tool_runtime_context *runtime, char **document,
			   cJSON **changes, int *failed_operation)
{
	cJSON *next NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(before);
	cJSON *results NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	cJSON *refs NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!document || *document || !changes || *changes || !cJSON_IsArray(operations) ||
	    cJSON_GetArraySize(operations) < 1 || cJSON_GetArraySize(operations) > 50)
		return NB_ERR_INVAL;

	if (!next || !results || !refs)
		return NB_ERR_NOMEM;

	int index = 0;
	bool layout_seen = false;
	for (const cJSON *action = operations->child; action; action = action->next, index++) {
		if (failed_operation)
			*failed_operation = index;

		int rc = validate_action(action);
		cJSON *image_sizes NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		if (!rc && same(text(action, "op"), "layout")) {
			if (layout_seen)
				return NB_ERR_INVAL;

			layout_seen = true;
			if (runtime)
				rc = canvas_layout_image_sizes(runtime, next, &image_sizes);
		}

		if (!rc)
			rc = !strncmp(text(action, "op"), "add_", 4)
				     ? create_item(binding, runtime, session, actor, next,
						   action, refs, results)
				     : change_item(next, action, refs, results, image_sizes);

		if (rc)
			return rc;
	}

	*document = cJSON_PrintUnformatted(next);
	if (!*document)
		return NB_ERR_NOMEM;

	*changes = results;
	results = NULL;
	if (failed_operation)
		*failed_operation = -1;

	return NB_OK;
}

static const char *const creation_schemas[] = {
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"add_html\"]},\"path\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":4096,"
	"\"description\":\"Existing workspace-relative .html or .htm file, e.g. "
	"site/index.html. Omit any leading slash or dot segments.\"},"
	"\"name\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200},"
	"\"ref\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200},"
	"\"x\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000},"
	"\"y\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000}},"
	"\"required\":[\"op\",\"path\"],\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"add_file\"]},\"asset_id\":{\"type\":\"string\",\"minLength\":1,\"max"
	"Length\":200},\"name\":{\"type\":\"string\",\"minLength\":1,\"maxLengt"
	"h\":200},\"ref\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200"
	"},\"x\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000},\""
	"y\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000}},\"re"
	"quired\":[\"op\",\"asset_id\"],\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"add_note\"]},\"text\":{\"type\":\"string\",\"maxLength\":20000},\"na"
	"me\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200},\"ref\":{\""
	"type\":\"string\",\"minLength\":1,\"maxLength\":200},\"x\":{\"type\":\"n"
	"umber\",\"minimum\":-100000,\"maximum\":100000},\"y\":{\"type\":\"numb"
	"er\",\"minimum\":-100000,\"maximum\":100000}},\"required\":[\"op\",\"t"
	"ext\"],\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"add_frame\"]},\"name\":{\"type\":\"string\",\"minLength\":1,\"maxLen"
	"gth\":200},\"ref\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":2"
	"00},\"x\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000}"
	",\"y\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000}},\""
	"required\":[\"op\",\"name\"],\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"add_generation\"]},\"modality\":{\"type\":\"string\",\"enum\":[\"tex"
	"t\",\"image\",\"video\",\"audio\"]},\"prompt\":{\"type\":\"string\",\"maxL"
	"ength\":20000},\"name\":{\"type\":\"string\",\"minLength\":1,\"maxLeng"
	"th\":200},\"ref\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":20"
	"0},\"x\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000},"
	"\"y\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000}},\"r"
	"equired\":[\"op\",\"modality\",\"prompt\"],\"additionalProperties\":f"
	"alse}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"connect\"]},\"source\":{\"type\":\"string\",\"minLength\":1,\"maxLen"
	"gth\":200},\"target\":{\"type\":\"string\",\"minLength\":1,\"maxLength"
	"\":200}},\"required\":[\"op\",\"source\",\"target\"],\"additionalPrope"
	"rties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":[\"con"
	"figure\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":20"
	"0},\"settings\":{\"type\":\"object\",\"properties\":{\"size\":{\"type\":\"stri"
	"ng\",\"maxLength\":80},\"model_key\":{\"type\":\"string\",\"maxLength\":63},\"st"
	"yle\":{\"type\":\"string\",\"maxLength\":2000},"
	"\"duration_source\":{\"type\":\"string\",\"maxLength\":205},"
	"\"ratio_source\":{\"type\":\"string\",\"maxLength\":205},"
	"\"ratio\":{\"type\":\"string\",\"maxLength\":16},\"duration\":{\"type\":\"numbe"
	"r\",\"minimum\":1,\"maximum\":360},\"count\":{\"type\":\"integer\",\"minimum\""
	":1,\"maximum\":8},\"seed\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":21"
	"47483647},\"source_width\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":"
	"65536},\"source_sha256\":{\"type\":\"string\",\"pattern\":\"^[a-f0-9]{64}$\"},"
	"\"source_height\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65"
	"536},\"operation\":{\"type\":\"string\",\"enum\":[\"generate\",\"inpaint\",\"e"
	"xpand\",\"remove_background\",\"crop\",\"depth\",\"agent\",\"extract_audio\","
	"\"replace_audio\",\"mix_audio\",\"add_audio\",\"trim_video\",\"extract_frame\","
	"\"merge_video\",\"convert_video\"]},"
	"\"start_time\":{\"type\":\"number\",\"minimum\":0,\"maximum\":86400},"
	"\"region\":{\"type\":\"object\",\"pr"
	"operties\":{\"x\":{\"type\":\"number\",\"minimum\":0,\"maximum\":100},\"y\":{\""
	"type\":\"number\",\"minimum\":0,\"maximum\":100},\"width\":{\"type\":\"number"
	"\",\"minimum\":0.001,\"maximum\":100},\"height\":{\"type\":\"number\",\"minim"
	"um\":0.001,\"maximum\":100}},\"required\":[\"x\",\"y\",\"width\",\"height\"],\""
	"additionalProperties\":false},\"edits\":{\"type\":\"array\",\"minItems\":1,"
	"\"maxItems\":8,\"items\":{\"type\":\"object\",\"properties\":{"
	"\"id\":{\"type\":\"string\",\"pattern\":\"^[1-8]$\"},"
	"\"label\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":2000},"
	"\"region\":{\"type\":\"object\",\"properties\":{"
	"\"x\":{\"type\":\"number\",\"minimum\":0,\"maximum\":100},"
	"\"y\":{\"type\":\"number\",\"minimum\":0,\"maximum\":100},"
	"\"width\":{\"type\":\"number\",\"minimum\":0.001,\"maximum\":100},"
	"\"height\":{\"type\":\"number\",\"minimum\":0.001,\"maximum\":100}},"
	"\"required\":[\"x\",\"y\",\"width\",\"height\"],\"additionalProperties\":false}},"
	"\"required\":[\"id\",\"region\",\"label\"],\"additionalProperties\":false}}},"
	"\"additionalProperties\":false}},\"req"
	"uired\":[\"op\",\"node_id\",\"settings\"],\"additionalProperties\":false}",
};

static const char *const operation_schemas[] = {
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":[\"layout\"]},"
	"\"direction\":{\"type\":\"string\",\"enum\":[\"right\",\"down\"]},\"node_ids\":{\"type\":"
	"\"array\","
	"\"minItems\":1,\"maxItems\":300,\"items\":{\"type\":\"string\",\"minLength\":1,"
	"\"maxLength\":200}}},"
	"\"required\":[\"op\"],\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"rename\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxLen"
	"gth\":200},\"name\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":"
	"200}},\"required\":[\"op\",\"node_id\",\"name\"],\"additionalProperti"
	"es\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"move\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxLengt"
	"h\":200},\"x\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100"
	"000},\"y\":{\"type\":\"number\",\"minimum\":-100000,\"maximum\":100000"
	"}},\"required\":[\"op\",\"node_id\",\"x\",\"y\"],\"additionalProperties"
	"\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"resize\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxLen"
	"gth\":200},\"width\":{\"type\":\"number\",\"minimum\":160,\"maximum\":2"
	"400},\"height\":{\"type\":\"number\",\"minimum\":120,\"maximum\":2400}"
	"},\"required\":[\"op\",\"node_id\",\"width\",\"height\"],\"additionalPr"
	"operties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"set_text\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxL"
	"ength\":200},\"text\":{\"type\":\"string\",\"maxLength\":20000}},\"req"
	"uired\":[\"op\",\"node_id\",\"text\"],\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"set_prompt\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"ma"
	"xLength\":200},\"prompt\":{\"type\":\"string\",\"maxLength\":20000}},"
	"\"required\":[\"op\",\"node_id\",\"prompt\"],\"additionalProperties\":"
	"false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"disconnect\"]},\"connection_id\":{\"type\":\"string\",\"minLength\""
	":1,\"maxLength\":200}},\"required\":[\"op\",\"connection_id\"],\"addi"
	"tionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"remove\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxLen"
	"gth\":200}},\"required\":[\"op\",\"node_id\"],\"additionalProperties"
	"\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"select_version\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1"
	",\"maxLength\":200},\"version_id\":{\"type\":\"string\",\"minLength\":"
	"1,\"maxLength\":200}},\"required\":[\"op\",\"node_id\",\"version_id\"]"
	",\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"mark_final\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"ma"
	"xLength\":200},\"version_id\":{\"type\":\"string\",\"minLength\":1,\"m"
	"axLength\":200}},\"required\":[\"op\",\"node_id\",\"version_id\"],\"ad"
	"ditionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":"
	"[\"undo\"]},\"request_id\":{\"type\":\"string\",\"minLength\":1,\"maxLe"
	"ngth\":100}},\"required\":[\"op\",\"request_id\"],\"additionalProper"
	"ties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":[\"set_grou"
	"p\"]},\"node_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":200},\"group_"
	"id\":{\"type\":[\"string\",\"null\"],\"maxLength\":200}},\"required\":[\"op\",\"node"
	"_id\",\"group_id\"],\"additionalProperties\":false}",
	"{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":[\"set_refe"
	"rence\"]},\"connection_id\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":20"
	"0},\"role\":{\"type\":\"string\",\"enum\":[\"reference\",\"style\",\"composition\",\""
	"subject\",\"mask\",\"first_frame\",\"last_frame\"]},\"strength\":{\"type\":\"numbe"
	"r\",\"minimum\":0,\"maximum\":1}},\"required\":[\"op\",\"connection_id\",\"role\",\""
	"strength\"],\"additionalProperties\":false}",
};

int canvas_actions_schema_copy(bool create, char **out)
{
	nb_buf schema NB_CLEANUP(nb_buf_destroy) = {0};
	if (!out || *out)
		return NB_ERR_INVAL;

	if (!nb_buf_append_cstr(&schema, "{\"type\":\"object\","))
		return NB_ERR_NOMEM;

	if (create && !nb_buf_append_cstr(&schema,
			"\"description\":\"Start with add_generation, add_html, add_note, "
			"add_frame or add_file. Only configure or connect to new cards by @ref. "
			"Use canvas_apply for edits.\","))
		return NB_ERR_NOMEM;

	if (!nb_buf_append_cstr(
		    &schema,
		    "\"properties\":{\"request_id\":{\"type\":\"string\","
		    "\"minLength\":1,\"maxLength\":100},\"revision\":{\"type\":\"string\","
		    "\"minLength\":1,\"maxLength\":64},\"operations\":{\"type\":\"array\","
		    "\"minItems\":1,\"maxItems\":50,\"items\":{\"anyOf\":["))
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < NB_ARRAY_SIZE(creation_schemas); index++) {
		if ((index && !nb_buf_append_char(&schema, ',')) ||
		    !nb_buf_append_cstr(&schema, creation_schemas[index]))
			return NB_ERR_NOMEM;
	}

	if (!create) {
		for (size_t index = 0; index < NB_ARRAY_SIZE(operation_schemas); index++) {
			if (!nb_buf_append_char(&schema, ',') ||
			    !nb_buf_append_cstr(&schema, operation_schemas[index]))
				return NB_ERR_NOMEM;
		}
	}

	if (!nb_buf_append_cstr(&schema, "]}}},\"required\":[\"request_id\",\"revision\","
					 "\"operations\"],\"additionalProperties\":false}"))
		return NB_ERR_NOMEM;

	*out = strdup(nb_buf_cstr(&schema));
	return *out ? NB_OK : NB_ERR_NOMEM;
}
