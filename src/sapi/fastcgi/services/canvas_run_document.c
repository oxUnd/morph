#include "sapi/fastcgi/services/canvas_run_document.h"
#include "sapi/fastcgi/services/canvas_actions.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "models/reference_limits.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/hash.h>
#include <nb/str.h>
#include <nb/time.h>
#include "sapi/fastcgi/services/canvas_execution.h"
#include "sapi/fastcgi/services/media_info.h"
#include "sapi/fastcgi/services/file_manager.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *run_text(const cJSON *value, const char *key)
{
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, key));
	return text ? text : "";
}

static cJSON *run_item(const cJSON *document, const char *id)
{
	cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (cJSON *item = items ? items->child : NULL; item; item = item->next) {
		if (!strcmp(run_text(item, "id"), id))
			return item;
	}

	return NULL;
}

static bool run_contains(const cJSON *array, const char *id)
{
	for (const cJSON *value = array ? array->child : NULL; value; value = value->next) {
		const char *text = cJSON_GetStringValue(value);
		if (text && !strcmp(text, id))
			return true;
	}

	return false;
}

static bool run_task(const cJSON *item)
{
	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(item, "settings");
	return !strcmp(run_text(item, "kind"), "generation") &&
	       canvas_task_modality(run_text(settings, "operation"));
}

static int run_dependencies(const cJSON *document, const char *id, cJSON *visited,
			    cJSON *dependencies)
{
	if (run_contains(visited, id))
		return NB_OK;

	if (!cJSON_AddItemToArray(visited, cJSON_CreateString(id)))
		return NB_ERR_NOMEM;

	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		if (strcmp(run_text(edge, "target"), id))
			continue;

		const char *source = run_text(edge, "source");
		if (run_task(run_item(document, source)))
			continue;

		if (!strcmp(run_text(run_item(document, source), "kind"), "generation")) {
			if (!run_contains(dependencies, source) &&
			    !cJSON_AddItemToArray(dependencies, cJSON_CreateString(source)))
				return NB_ERR_NOMEM;
		} else {
			int rc = run_dependencies(document, source, visited, dependencies);
			if (rc)
				return rc;
		}
	}

	return NB_OK;
}

static int run_visit(const cJSON *document, const char *id, cJSON *visited, cJSON *steps)
{
	/* Tasks are materialized inputs. Never run their upstream graph again. */
	const cJSON *input = run_item(document, id);
	if (run_task(input)) {
		if (!strcmp(run_text(input, "modality"), "text"))
			return *run_text(input, "output_text") ? NB_OK : NB_ERR_NOT_FOUND;

		return cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(input, "output_ids"))
			? NB_OK : NB_ERR_NOT_FOUND;
	}

	if (run_contains(visited, id))
		return NB_OK;

	if (!cJSON_AddItemToArray(visited, cJSON_CreateString(id)))
		return NB_ERR_NOMEM;

	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		if (strcmp(run_text(edge, "target"), id))
			continue;

		int rc = run_visit(document, run_text(edge, "source"), visited, steps);
		if (rc)
			return rc;
	}

	const cJSON *node = run_item(document, id);
	if (strcmp(run_text(node, "kind"), "generation"))
		return NB_OK;

	char definition[65], fixed[65];
	int rc = canvas_run_definition(document, id, definition);
	if (!rc)
		rc = canvas_run_fixed_inputs(document, id, fixed);

	if (rc)
		return rc;

	cJSON *step NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *ancestry NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	cJSON *dependencies = step ? cJSON_AddArrayToObject(step, "dependencies") : NULL;
	if (!dependencies || !ancestry)
		return NB_ERR_NOMEM;

	rc = run_dependencies(document, id, ancestry, dependencies);
	if (rc)
		return rc;

	if (!cJSON_AddStringToObject(step, "definition", definition) ||
	    !cJSON_AddStringToObject(step, "fixed_inputs", fixed) ||
	    !cJSON_AddStringToObject(step, "node_id", id) ||
	    !cJSON_AddStringToObject(step, "status", "pending") ||
	    !cJSON_AddItemToArray(steps, step))
		return NB_ERR_NOMEM;

	step = NULL;
	return NB_OK;
}

static const cJSON *run_file(const cJSON *document, const cJSON *item)
{
	if (!strcmp(run_text(item, "kind"), "file"))
		return cJSON_GetObjectItemCaseSensitive(item, "file");

	const cJSON *versions = cJSON_GetObjectItemCaseSensitive(item, "versions");
	const cJSON *chosen = NULL;
	for (const cJSON *version = versions ? versions->child : NULL; version;
	     version = version->next) {
		chosen = version;

		if (!strcmp(run_text(version, "id"), run_text(item, "active_version")))
			break;
	}

	const char *id = run_text(chosen, "file_id");
	if (!*id) {
		const cJSON *output =
			cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(item, "output_ids"), 0);
		id = cJSON_GetStringValue(output);
	}

	return id ? cJSON_GetObjectItemCaseSensitive(run_item(document, id), "file") : NULL;
}

static const cJSON *question_version(const cJSON *node, const char *key, const char *id)
{
	const cJSON *version;
	cJSON_ArrayForEach (version, cJSON_GetObjectItemCaseSensitive(node, "versions")) {
		if (*id && !strcmp(run_text(version, key), id))
			return version;
	}

	return NULL;
}

static bool question_reference(cJSON *refs, const cJSON *file)
{
	if (!file)
		return true;

	cJSON *copy NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(file, true);
	if (!copy)
		return false;

	cJSON_DeleteItemFromObjectCaseSensitive(copy, "generation");
	if (!cJSON_AddItemToArray(refs, copy))
		return false;

	copy = NULL;
	return true;
}

static bool question_inputs(const cJSON *document, const cJSON *plan, const char *id,
			    const cJSON *node, cJSON *refs)
{
	const cJSON *request = cJSON_GetObjectItemCaseSensitive(plan, "request");
	if (!strcmp(id, run_text(request, "revision_node"))) {
		const cJSON *version = question_version(node, "id",
						       run_text(request, "revision_version"));
		const cJSON *item = run_item(document, run_text(version, "file_id"));
		if (!question_reference(refs, run_file(document, item)))
			return false;
	}

	const cJSON *edge;
	cJSON_ArrayForEach (edge, cJSON_GetObjectItemCaseSensitive(document, "edges")) {
		if (strcmp(run_text(edge, "target"), id))
			continue;

		const char *source = run_text(edge, "source");
		const cJSON *input = run_item(document, source);
		if (!strcmp(run_text(input, "kind"), "generation")) {
			const cJSON *step;
			cJSON_ArrayForEach (step, cJSON_GetObjectItemCaseSensitive(plan, "steps")) {
				if (!strcmp(run_text(step, "node_id"), source))
					break;
			}

			if (step && strcmp(run_text(step, "status"), "reused"))
				continue;
		}

		if (!question_reference(refs, run_file(document, input)))
			return false;
	}

	return true;
}

int canvas_run_questions(const cJSON *document, cJSON *plan, bool historical)
{
	const cJSON *request = cJSON_GetObjectItemCaseSensitive(plan, "request");
	const cJSON *targets = cJSON_GetObjectItemCaseSensitive(request, "node_ids");
	cJSON *questions = cJSON_AddArrayToObject(plan, "questions");
	if (!questions)
		return NB_ERR_NOMEM;

	const cJSON *step;
	cJSON_ArrayForEach (step, cJSON_GetObjectItemCaseSensitive(plan, "steps")) {
		const char *id = run_text(step, "node_id");
		const cJSON *node = run_item(document, id);
		const cJSON *versions = cJSON_GetObjectItemCaseSensitive(node, "versions");
		const cJSON *input = node;
		if (historical) {
			input = question_version(node, "turn_id", run_text(step, "turn_id"));
			if (!input)
				input = question_version(node, "turn_id", run_text(plan, "turn_id"));

			if (!input && node &&
			    cJSON_IsString(cJSON_GetObjectItemCaseSensitive(step, "prompt")))
				input = step;
		}

		if (!input || !strcmp(run_text(step, "status"), "reused"))
			continue;

		cJSON *entry NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON *refs = entry ? cJSON_AddArrayToObject(entry, "references") : NULL;
		const cJSON *settings = cJSON_GetObjectItemCaseSensitive(input, "settings");
		cJSON *options NB_CLEANUP(cJSON_DeleteOwner) =
			settings ? cJSON_Duplicate(settings, true) : cJSON_CreateObject();
		if (!options)
			return NB_ERR_NOMEM;

		/* Each worker retains count=1. The run owns the original batch size. */
		const cJSON *total = cJSON_GetObjectItemCaseSensitive(step, "variant_total");
		if (historical && cJSON_IsNumber(total) && total->valueint > 1) {
			cJSON_DeleteItemFromObjectCaseSensitive(options, "count");
			if (!cJSON_AddNumberToObject(options, "count", total->valueint))
				return NB_ERR_NOMEM;
		}

		bool again = !historical && (cJSON_GetArraySize(versions) ||
					     *run_text(request, "retry_of"));
		if (!refs ||
		    !cJSON_AddStringToObject(entry, "node_id", id) ||
		    !cJSON_AddStringToObject(entry, "modality", run_text(node, "modality")) ||
		    !cJSON_AddStringToObject(entry, "prompt", run_text(input, "prompt")) ||
		    !cJSON_AddBoolToObject(entry, "target", run_contains(targets, id)) ||
		    !cJSON_AddBoolToObject(entry, "again", again) ||
		    (!historical && !question_inputs(document, plan, id, node, refs)) ||
		    !cJSON_AddItemToObject(entry, "settings", options))
			return NB_ERR_NOMEM;

		options = NULL;
		if (!cJSON_AddItemToArray(questions, entry))
			return NB_ERR_NOMEM;

		entry = NULL;
	}

	return NB_OK;
}

static int run_fingerprint(const cJSON *document, const char *node_id, bool outputs,
			   bool fixed, char out[65])
{
	const cJSON *node = run_item(document, node_id);
	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *inputs = payload ? cJSON_AddArrayToObject(payload, "inputs") : NULL;
	if (!node || !inputs ||
	    !cJSON_AddStringToObject(payload, "prompt", run_text(node, "prompt")) ||
	    !cJSON_AddStringToObject(payload, "modality", run_text(node, "modality")))
		return node ? NB_ERR_NOMEM : NB_ERR_NOT_FOUND;

	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
	if (settings &&
	    !cJSON_AddItemToObject(payload, "settings", cJSON_Duplicate(settings, true)))
		return NB_ERR_NOMEM;

	if (fixed && settings) {
		cJSON *copy = cJSON_GetObjectItemCaseSensitive(payload, "settings");
		const char *const format[] = {"size", "ratio", "ratio_source", "duration",
			"duration_source"};
		for (size_t index = 0; index < NB_ARRAY_SIZE(format); index++)
			cJSON_DeleteItemFromObjectCaseSensitive(copy, format[index]);

		if (!*run_text(copy, "model_key"))
			cJSON_DeleteItemFromObjectCaseSensitive(copy, "model_key");

		if (cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(copy, "count")) == 1)
			cJSON_DeleteItemFromObjectCaseSensitive(copy, "count");

		if (!copy->child)
			cJSON_DeleteItemFromObjectCaseSensitive(payload, "settings");
	}

	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		if (strcmp(run_text(edge, "target"), node_id))
			continue;

		const cJSON *item = run_item(document, run_text(edge, "source"));
		cJSON *input = cJSON_CreateObject();
		if (!input || !cJSON_AddItemToArray(inputs, input)) {
			cJSON_Delete(input);
			return NB_ERR_NOMEM;
		}

		const cJSON *file = !outputs && !strcmp(run_text(item, "kind"), "generation")
					    ? NULL
					    : run_file(document, item);
		if (!cJSON_AddStringToObject(input, "id", run_text(item, "id")) ||
		    !cJSON_AddStringToObject(input, "text", run_text(item, "text")) ||
		    !cJSON_AddStringToObject(input, "output_text",
					     outputs ? run_text(item, "output_text") : "") ||
		    !cJSON_AddStringToObject(input, "version",
					     outputs ? run_text(item, "active_version") : "") ||
		    !cJSON_AddStringToObject(input, "role", run_text(edge, "role")) ||
		    (file && !cJSON_AddItemToObject(input, "file", cJSON_Duplicate(file, true))))
			return NB_ERR_NOMEM;

		const cJSON *strength = cJSON_GetObjectItemCaseSensitive(edge, "strength");
		if (strength &&
		    !cJSON_AddItemToObject(input, "strength", cJSON_Duplicate(strength, true)))
			return NB_ERR_NOMEM;
	}

	char *text NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(payload);
	unsigned char digest[32];
	nb_buf hex NB_CLEANUP(nb_buf_destroy) = {0};
	if (!text)
		return NB_ERR_NOMEM;

	nb_sha256(text, strlen(text), digest);
	int rc = nb_hex_encode(digest, sizeof(digest), false, &hex, NULL);
	return rc ? rc : nb_str_copy_to(nb_buf_str(&hex), out, 65);
}

int canvas_run_fingerprint(const cJSON *document, const char *node_id, char out[65])
{
	return run_fingerprint(document, node_id, true, false, out);
}

int canvas_run_definition(const cJSON *document, const char *node_id, char out[65])
{
	return run_fingerprint(document, node_id, false, false, out);
}

int canvas_run_fixed_inputs(const cJSON *document, const char *node_id, char out[65])
{
	return run_fingerprint(document, node_id, false, true, out);
}

static void run_descriptor_cleanup(int *fd)
{
	if (*fd >= 0)
		close(*fd);
}

static int run_output_ready(struct fcgi_bridge *bridge, const char *actor,
			    const cJSON *document, const cJSON *node, bool *ready)
{
	*ready = false;
	if (!strcmp(run_text(node, "modality"), "text")) {
		*ready = *run_text(node, "output_text") != 0;
		return NB_OK;
	}

	const cJSON *file = run_file(document, node);
	if (!file)
		return NB_OK;

	char workspace[PATH_MAX], output[PATH_MAX];
	int rc = fcgi_bridge_file_roots(bridge, actor, workspace, output, sizeof(workspace));
	if (rc)
		return rc;

	const char *root = run_text(file, "root");
	const char *mount = !strcmp(root, "workspace") ? workspace :
			    !strcmp(root, "output") ? output : NULL;
	if (!mount)
		return NB_ERR_INVAL;

	int fd NB_CLEANUP(run_descriptor_cleanup) = -1;
	struct stat info = {0};
	rc = fcgi_open_under(&fd, &info, mount, run_text(file, "path"));
	if (rc == NB_ERR_NOT_FOUND)
		return NB_OK;

	if (rc)
		return rc;

	if (!S_ISREG(info.st_mode) || info.st_nlink != 1)
		return NB_ERR_NOT_PERMITTED;

	*ready = info.st_size > 0;
	return NB_OK;
}

/* run_visit emits dependencies first. A pending ancestor invalidates the whole
 * dependent chain even when its previous output still matches a fingerprint. */
static int run_reuse(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
		     const cJSON *targets, cJSON *steps, int *completed)
{
	cJSON *reused NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!reused)
		return NB_ERR_NOMEM;

	for (cJSON *step = steps->child; step; step = step->next) {
		const char *id = run_text(step, "node_id");
		const cJSON *node = run_item(document, id);
		if (run_contains(targets, id) || strcmp(run_text(node, "status"), "completed"))
			continue;

		const cJSON *inputs = cJSON_GetObjectItemCaseSensitive(step, "dependencies");
		const cJSON *input = inputs->child;
		while (input && run_contains(reused, cJSON_GetStringValue(input)))
			input = input->next;

		if (input)
			continue;

		char fingerprint[65];
		int rc = canvas_run_fingerprint(document, id, fingerprint);
		if (rc)
			return rc;

		if (strcmp(run_text(node, "fingerprint"), fingerprint))
			continue;

		bool ready = false;
		rc = run_output_ready(bridge, actor, document, node, &ready);
		if (rc)
			return rc;

		if (!ready)
			continue;

		cJSON *key NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateString(id);
		if (!key || !cJSON_AddItemToArray(reused, key))
			return NB_ERR_NOMEM;

		key = NULL;
		if (!cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(step, "status"),
					  "reused") ||
		    !cJSON_AddStringToObject(step, "fingerprint", fingerprint) ||
		    !cJSON_AddStringToObject(step, "active_version",
					     run_text(node, "active_version")))
			return NB_ERR_NOMEM;
	}

	*completed = cJSON_GetArraySize(reused);
	return NB_OK;
}

int canvas_run_check_inputs(struct fcgi_bridge *bridge, const char *actor,
			    const cJSON *document, const cJSON *steps, const cJSON *step)
{
	/* Walk backwards so shared ancestors are checked once per claim. */
	cJSON *needed NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(step, "dependencies"), true);
	if (!needed)
		return NB_ERR_NOMEM;

	for (const cJSON *entry = step; entry != steps->child;) {
		entry = entry->prev;
		const char *id = run_text(entry, "node_id");
		if (strcmp(run_text(entry, "status"), "reused") || !run_contains(needed, id))
			continue;

		const cJSON *node = run_item(document, id);
		char fingerprint[65];
		int rc = canvas_run_fingerprint(document, id, fingerprint);
		if (rc)
			return rc;

		if (strcmp(run_text(node, "status"), "completed") ||
		    strcmp(run_text(node, "fingerprint"), fingerprint) ||
		    strcmp(run_text(entry, "fingerprint"), fingerprint) ||
		    strcmp(run_text(entry, "active_version"), run_text(node, "active_version")))
			return NB_ERR_STALE;

		bool ready = false;
		rc = run_output_ready(bridge, actor, document, node, &ready);
		if (rc || !ready)
			return rc ? rc : NB_ERR_STALE;

		const cJSON *inputs = cJSON_GetObjectItemCaseSensitive(entry, "dependencies");
		for (const cJSON *input = inputs ? inputs->child : NULL; input;
		     input = input->next) {
			if (run_contains(needed, cJSON_GetStringValue(input)))
				continue;

			cJSON *copy NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(input, true);
			if (!copy || !cJSON_AddItemToArray(needed, copy))
				return NB_ERR_NOMEM;

			copy = NULL;
		}
	}

	return NB_OK;
}

int canvas_run_plan(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
		    const cJSON *request, cJSON **out)
{
	int rc = canvas_document_validate(document);
	const cJSON *targets = cJSON_GetObjectItemCaseSensitive(request, "node_ids");
	if (rc || !out || *out || !cJSON_IsArray(targets) || !cJSON_GetArraySize(targets) ||
	    cJSON_GetArraySize(targets) > 300)
		return rc ? rc : NB_ERR_INVAL;

	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *visited NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	cJSON *steps = plan ? cJSON_AddArrayToObject(plan, "steps") : NULL;
	if (!steps || !visited)
		return NB_ERR_NOMEM;

	for (const cJSON *target = targets->child; target; target = target->next) {
		const char *id = cJSON_GetStringValue(target);
		const cJSON *node = id ? run_item(document, id) : NULL;
		if (!node || run_task(node) || strcmp(run_text(node, "kind"), "generation"))
			return NB_ERR_INVAL;

		rc = run_visit(document, id, visited, steps);
		if (rc)
			return rc;
	}

	int completed = 0;
	rc = run_reuse(bridge, actor, document, targets, steps, &completed);
	if (rc)
		return rc;

	if (!cJSON_AddStringToObject(plan, "status", "queued") ||
	    !cJSON_AddNumberToObject(plan, "completed", completed) ||
	    !cJSON_AddNumberToObject(plan, "total", cJSON_GetArraySize(steps)) ||
	    !cJSON_AddItemToObject(plan, "request", cJSON_Duplicate(request, true)))
		return NB_ERR_NOMEM;

	*out = plan;
	plan = NULL;
	return NB_OK;
}

static const cJSON *run_source(const cJSON *document, const cJSON *node, const char *mode,
	bool duration)
{
	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	const cJSON *best = NULL;
	int rank = 0;
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		if (strcmp(run_text(edge, "target"), run_text(node, "id")) ||
		    !strcmp(run_text(edge, "role"), "mask"))
			continue;

		const char *id = run_text(edge, "source");
		if (*mode && (strncmp(mode, "node:", 5) || strcmp(mode + 5, id)))
			continue;

		const cJSON *input = run_item(document, id);
		const cJSON *file = run_file(document, input);
		const char *kind = file ? run_text(file, "mime") : run_text(input, "modality");
		bool video = !strncmp(kind, "video", 5);
		if (!video && (duration ? strncmp(kind, "audio", 5) : strncmp(kind, "image", 5)))
			continue;

		if (video && !strcmp(run_text(node, "modality"), "image"))
			continue;

		int score = (video ? 3 : 1) + !strcmp(run_text(edge, "role"), "subject");
		if (score > rank) {
			rank = score;
			best = input;
		}
	}

	return best;
}

static int run_probe(struct fcgi_bridge *bridge, const char *actor, const cJSON *file,
	cJSON **out)
{
	char workspace[PATH_MAX], output[PATH_MAX];
	int rc = fcgi_bridge_file_roots(bridge, actor, workspace, output, sizeof(workspace));
	if (rc)
		return rc;

	const char *root = run_text(file, "root");
	const char *mount = !strcmp(root, "workspace") ? workspace :
			    !strcmp(root, "output") ? output : NULL;
	if (!mount)
		return NB_ERR_INVAL;

	int fd NB_CLEANUP(run_descriptor_cleanup) = -1;
	struct stat info = {0};
	rc = fcgi_open_under(&fd, &info, mount, run_text(file, "path"));
	if (rc == NB_ERR_NOT_FOUND) {
		char resolved[PATH_MAX], location[16];
		rc = nb_str_copy_to(nb_str_from_cstr(root), location, sizeof(location));
		if (!rc)
			rc = nb_str_copy_to(nb_str_from_cstr(run_text(file, "path")),
					    resolved, sizeof(resolved));

		if (!rc)
			rc = file_journal_follow(bridge, actor, location, resolved, &fd, &info);
	}

	if (rc || !S_ISREG(info.st_mode) || info.st_nlink != 1)
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	const char *mime = run_text(file, "mime");
	enum fcgi_media_kind kind = !strncmp(mime, "video/", 6) ? FCGI_MEDIA_VIDEO :
		!strncmp(mime, "audio/", 6) ? FCGI_MEDIA_AUDIO : FCGI_MEDIA_IMAGE;
	return fcgi_media_info_copy(NULL, fd, kind, out);
}

static const cJSON *run_metadata(struct fcgi_bridge *bridge, const char *actor,
	const cJSON *file, cJSON *cache)
{
	if (!file)
		return NULL;

	const char *path = run_text(file, "path");
	const char *root = run_text(file, "root");
	for (const cJSON *item = cache->child; item; item = item->next) {
		if (!strcmp(path, run_text(item, "path")) && !strcmp(root, run_text(item, "root")))
			return item;
	}

	cJSON *info NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (run_probe(bridge, actor, file, &info) ||
	    !cJSON_AddStringToObject(info, "path", path) ||
	    !cJSON_AddStringToObject(info, "root", root) ||
	    !cJSON_AddItemToArray(cache, info))
		return NULL;

	const cJSON *result = info;
	info = NULL;
	return result;
}

static int run_clip_limits(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
	const cJSON *node, const cJSON *controls, const cJSON *request, cJSON *cache,
	struct canvas_reference_error *error)
{
	const char *id = run_text(node, "id");
	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	double video_sum = 0, audio_sum = 0;
	bool revision = !strcmp(run_text(request, "revision_node"), id);
	const cJSON *edge = edges ? edges->child : NULL;
	while (edge || revision) {
		const cJSON *file = NULL;
		if (edge) {
			const cJSON *link = edge;
			edge = edge->next;
			if (strcmp(run_text(link, "target"), id))
				continue;

			file = run_file(document, run_item(document, run_text(link, "source")));
		} else {
			revision = false;
			const cJSON *list = cJSON_GetObjectItemCaseSensitive(node, "versions");
			for (const cJSON *v = list ? list->child : NULL; v; v = v->next) {
				if (!strcmp(run_text(v, "id"), run_text(request, "revision_version")))
					file = run_file(document,
						run_item(document, run_text(v, "file_id")));
			}
		}

		const char *mime = run_text(file, "mime");
		bool video = !strncmp(mime, "video/", 6);
		if (!video && strncmp(mime, "audio/", 6))
			continue;

		double min = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(controls,
			video ? "reference_video_min_seconds" : "reference_audio_min_seconds"));
		double max = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(controls,
			video ? "reference_video_max_seconds" : "reference_audio_max_seconds"));
		double limit = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(controls,
			video ? "reference_video_total_seconds" : "reference_audio_total_seconds"));
		if (!(min > 0 || max > 0 || limit > 0))
			continue;

		const cJSON *info = run_metadata(bridge, actor, file, cache);
		double seconds = cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(info, "duration_seconds"));
		const char *kind = video ? "video" : "audio";
		if (!(seconds > 0)) {
			snprintf(error->message, sizeof(error->message),
				"Cannot read reference %s length. Check the file and ffprobe.", kind);
			return NB_ERR_INVAL;
		}

		double *sum = video ? &video_sum : &audio_sum;
		*sum += seconds;
		if (seconds < min || (max > 0 && seconds > max)) {
			snprintf(error->message, sizeof(error->message),
				"Reference %s is %.3fs. %s %.0fs. Change the clip or model.",
				kind, seconds, seconds < min ? "Minimum" : "Maximum",
				seconds < min ? min : max);
			return NB_ERR_INVAL;
		}

		if (limit > 0 && *sum > limit + 0.000001) {
			snprintf(error->message, sizeof(error->message),
				"Reference %s total %.3fs exceeds %.0fs. Trim or remove a clip.",
				kind, *sum, limit);
			return NB_ERR_INVAL;
		}
	}

	return NB_OK;
}

static int run_follow_value(cJSON *settings, const cJSON *info, const cJSON *controls,
	bool duration, bool video, struct canvas_reference_error *error)
{
	if (duration) {
		double seconds = round(cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(info, "duration_seconds")));
		const cJSON *values = cJSON_GetObjectItemCaseSensitive(controls, "durations");
		for (const cJSON *value = values ? values->child : NULL; value; value = value->next) {
			if (seconds == cJSON_GetNumberValue(value))
				return cJSON_AddNumberToObject(settings, "duration", seconds)
					? NB_OK : NB_ERR_NOMEM;
		}

		snprintf(error->message, sizeof(error->message),
			"Cannot match the reference length (%.0fs). Choose a supported "
			"duration or another model.", seconds);
		return NB_ERR_INVAL;
	}

	double width = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(info, "aspect_width"));
	double height = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(info, "aspect_height"));
	const cJSON *values = cJSON_GetObjectItemCaseSensitive(controls, video ? "ratios" : "sizes");
	const char *best = NULL;
	/* Video models accept reference images at a different aspect ratio. */
	double distance = video ? INFINITY : 0.0300001;
	for (const cJSON *item = values ? values->child : NULL; item; item = item->next) {
		const char *value = video ? cJSON_GetStringValue(item) : run_text(item, "value");
		int x = 0, y = 0;
		if (!value || sscanf(value, video ? "%d:%d" : "%dx%d", &x, &y) != 2 ||
		    x <= 0 || y <= 0)
			continue;

		double difference = fabs((width * y) / (height * x) - 1.0);
		if (difference < distance) {
			best = value;
			distance = difference;
		}
	}

	if (!best && video && !cJSON_GetArraySize(values))
		return NB_OK;

	if (!best) {
		snprintf(error->message, sizeof(error->message),
			"No matching aspect ratio. Choose a supported format or model default.");
		return NB_ERR_INVAL;
	}

	return cJSON_AddStringToObject(settings, video ? "ratio" : "size", best)
		? NB_OK : NB_ERR_NOMEM;
}

int canvas_run_follow(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
	cJSON *node, const cJSON *controls, const cJSON *request, bool preview,
	struct canvas_reference_error *error)
{
	bool video = !strcmp(run_text(node, "modality"), "video");
	cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
	const char *op = run_text(settings, "operation");
	if ((!video && strcmp(run_text(node, "modality"), "image")) ||
	    (*op && strcmp(op, "generate")))
		return NB_OK;

	if (!settings)
		settings = cJSON_AddObjectToObject(node, "settings");

	if (!settings)
		return NB_ERR_NOMEM;

	cJSON *cache NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!cache)
		return NB_ERR_NOMEM;

	if (video) {
		int rc = run_clip_limits(bridge, actor, document, node, controls, request,
			cache, error);
		if (rc)
			return rc;
	}

	for (int pass = video ? 0 : 1; pass < 2; pass++) {
		bool duration = pass == 0;
		const char *key = duration ? "duration" : video ? "ratio" : "size";
		const char *mode = run_text(settings, duration ? "duration_source" : "ratio_source");
		if (cJSON_GetObjectItemCaseSensitive(settings, key) || !strcmp(mode, "model"))
			continue;

		const cJSON *source = run_source(document, node, mode, duration);
		if (!source && !*mode)
			continue;

		const cJSON *file = run_file(document, source);
		if (preview && source && !file && !strcmp(run_text(source, "kind"), "generation"))
			continue;

		const cJSON *info = run_metadata(bridge, actor, file, cache);
		if (!info) {
			snprintf(error->message, sizeof(error->message),
				"Cannot read the linked reference. Select another input or "
				"choose an explicit format and length.");
			return NB_ERR_INVAL;
		}

		int rc = run_follow_value(settings, info, controls, duration, video, error);
		if (rc)
			return rc;
	}

	return NB_OK;
}

static int run_attach(struct fcgi_bridge *bridge, const char *actor, const cJSON *file,
		      const char *role, const cJSON *strength, cJSON *references)
{
	char workspace[PATH_MAX], output[PATH_MAX];
	int rc = fcgi_bridge_file_roots(bridge, actor, workspace, output, sizeof(workspace));
	const char *root = run_text(file, "root");
	if (rc || (strcmp(root, "workspace") && strcmp(root, "output")))
		return rc ? rc : NB_ERR_INVAL;

	const char *mount = !strcmp(root, "workspace") ? workspace : output;
	nb_buf path NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
	rc = nb_path_concat(&path, mount, run_text(file, "path"));
	if (!rc)
		rc = nb_path_canonical(&canonical, nb_buf_cstr(&path), NULL);

	if (!rc && !nb_path_is_within(nb_buf_cstr(&canonical), mount, false))
		rc = NB_ERR_NOT_PERMITTED;

	if (rc)
		return rc;

	for (const cJSON *prior = references->child; prior; prior = prior->next) {
		if (!strcmp(run_text(prior, "path"), nb_buf_cstr(&canonical)) &&
		    !strcmp(run_text(prior, "role"), role))
			return NB_OK;
	}

	if (cJSON_GetArraySize(references) >= VIDEO_GEN_MAX_REFERENCES)
		return NB_ERR_RANGE;

	cJSON *entry NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!entry || !cJSON_AddStringToObject(entry, "path", nb_buf_cstr(&canonical)) ||
	    !cJSON_AddStringToObject(entry, "role", *role ? role : "reference") ||
	    !cJSON_AddStringToObject(entry, "mime", run_text(file, "mime")) ||
	    (strength &&
	     !cJSON_AddItemToObject(entry, "strength", cJSON_Duplicate(strength, true))) ||
	    !cJSON_AddItemToArray(references, entry))
		return NB_ERR_NOMEM;

	entry = NULL;
	return NB_OK;
}

static int run_edit_region(cJSON *boxes, const cJSON *region, double width, double height,
			      const char *label)
{
	cJSON *box NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *bbox = box ? cJSON_AddArrayToObject(box, "bbox") : NULL;
	if (!bbox)
		return NB_ERR_NOMEM;

	const char *const keys[] = {"x", "y", "width", "height"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(keys); index++) {
		double coordinate = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(
			region, keys[index])) * (index % 2 ? height : width) / 100;
		if (!cJSON_AddItemToArray(bbox, cJSON_CreateNumber(coordinate)))
			return NB_ERR_NOMEM;
	}

	if (!cJSON_AddStringToObject(box, "prompt", label) || !cJSON_AddItemToArray(boxes, box))
		return NB_ERR_NOMEM;

	box = NULL;
	return NB_OK;
}

int canvas_run_input(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
		     const cJSON *node, const cJSON *request, char **out, cJSON **contract)
{
	nb_buf prompt NB_CLEANUP(nb_buf_destroy) = {0};
	cJSON *binding NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *hard = binding ? cJSON_AddObjectToObject(binding, "parameters") : NULL;
	cJSON *references NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!contract || *contract || !hard || !references || !*run_text(node, "prompt") ||
	    !nb_buf_printf(&prompt,
			   "Execute this %s canvas step using normal model tools, "
			   "permissions and quotas. Preserve all source files.\n\nDirection:\n%s\n",
			   run_text(node, "modality"), run_text(node, "prompt")))
		return references ? NB_ERR_INVAL : NB_ERR_NOMEM;

	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
	const char *modality = run_text(node, "modality");
	const cJSON *edits = cJSON_GetObjectItemCaseSensitive(settings, "edits");
	if (edits && (!cJSON_IsArray(edits) || cJSON_GetArraySize(edits) < 1 ||
	    cJSON_GetArraySize(edits) > 8 || strcmp(modality, "image") ||
	    strcmp(run_text(settings, "operation"), "inpaint") ||
	    cJSON_GetObjectItemCaseSensitive(settings, "region")))
		return NB_ERR_INVAL;

	bool depth = !strcmp(run_text(settings, "operation"), "depth");
	if (depth && strcmp(modality, "video"))
		return NB_ERR_INVAL;

	const char *tool = depth ? "vid_depth" : !strcmp(modality, "image") ? "img_gen"
			 : !strcmp(modality, "video") ? "vid_gen"
			 : !strcmp(modality, "audio") ? "audio_gen" : "";
	if (!cJSON_AddStringToObject(binding, "modality", modality) ||
	    !cJSON_AddStringToObject(binding, "model_key", run_text(settings, "model_key")))
		return NB_ERR_NOMEM;

	const char *const copied[] = {"model_key", "size", "seed", "style", "ratio"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(copied); index++) {
		if (!strcmp(modality, "image") && !strcmp(copied[index], "style"))
			continue;

		const cJSON *field = cJSON_GetObjectItemCaseSensitive(settings, copied[index]);
		if (!field)
			continue;

		const char *key = !strcmp(modality, "video") && !strcmp(copied[index], "size")
				? "resolution" : copied[index];
		if (!cJSON_AddItemToObject(hard, key, cJSON_Duplicate(field, true)))
			return NB_ERR_NOMEM;
	}

	if (!depth && *tool && !cJSON_GetObjectItemCaseSensitive(hard, "model_key") &&
	    !cJSON_AddStringToObject(hard, "model_key", ""))
		return NB_ERR_NOMEM;

	const cJSON *hard_duration = cJSON_GetObjectItemCaseSensitive(settings, "duration");
	if (!strcmp(modality, "video") && hard_duration &&
	    !cJSON_AddItemToObject(hard, "duration", cJSON_Duplicate(hard_duration, true)))
		return NB_ERR_NOMEM;
	cJSON *creative NB_CLEANUP(cJSON_DeleteOwner) =
		settings ? cJSON_Duplicate(settings, true) : cJSON_CreateObject();
	if (!creative)
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(creative, "source_sha256");
	cJSON_DeleteItemFromObjectCaseSensitive(creative, "source_width");
	cJSON_DeleteItemFromObjectCaseSensitive(creative, "source_height");
	char *parameters NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(creative);
	if (!parameters)
		return NB_ERR_NOMEM;

	nb_buf_printf(&prompt, "\nCreative parameters:\n%s\n", parameters);
	if (!strcmp(modality, "image") && *run_text(settings, "style"))
		nb_buf_append_cstr(&prompt, "Include the selected style in the image prompt.\n");

	const char *model_key = run_text(settings, "model_key");
	if (depth) {
		const cJSON *start = cJSON_GetObjectItemCaseSensitive(settings, "start_time");
		if (start && !cJSON_AddNumberToObject(hard, "start_time", start->valuedouble))
			return NB_ERR_NOMEM;

		nb_buf_append_cstr(&prompt, "Use vid_depth locally. Never call vid_gen or "
			"add a prompt or model_key for this step.\n");
	} else if (!*tool) {
		nb_buf_append_cstr(&prompt, "\nWrite the requested text yourself in this turn.\n");
	} else if (*model_key) {
		nb_buf_printf(&prompt, "\nPass the configured model_key=%s exactly to the "
			      "media tool. Never substitute a raw model name.\n", model_key);
	} else {
		nb_buf_append_cstr(&prompt, "\nUse the configured default for this modality. "
			"Pass model_key=\"\" and omit model in media calls.\n");
	}

	if (!depth && !strcmp(run_text(node, "modality"), "video")) {
		const char *resolution = run_text(settings, "size");
		if (*resolution)
			nb_buf_printf(&prompt,
				"\nPass resolution=%s to vid_gen as a structured API parameter.\n",
				resolution);

		const cJSON *duration = cJSON_GetObjectItemCaseSensitive(settings, "duration");
		if (duration)
			nb_buf_printf(&prompt,
				"\nPass duration=%d to vid_gen as a structured API parameter.\n",
				duration->valueint);
	} else if (!strcmp(run_text(node, "modality"), "audio")) {
		const cJSON *duration = cJSON_GetObjectItemCaseSensitive(settings, "duration");
		if (duration)
			nb_buf_printf(&prompt,
				"\nAsk for approximately %.0f seconds in audio_gen's prompt. "
				"This is a target length, not an exact duration API parameter.\n",
				duration->valuedouble);
	}

	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		if (strcmp(run_text(edge, "target"), run_text(node, "id")))
			continue;

		const cJSON *input = run_item(document, run_text(edge, "source"));
		const cJSON *file = run_file(document, input);
		int rc = file ? run_attach(bridge, actor, file, run_text(edge, "role"),
					   cJSON_GetObjectItemCaseSensitive(edge, "strength"),
					   references)
			      : NB_OK;
		if (rc)
			return rc;

		nb_buf_printf(&prompt, "\nConnected text (source_node_id=%s; role=%s",
			run_text(edge, "source"), run_text(edge, "role"));
		const cJSON *strength = cJSON_GetObjectItemCaseSensitive(edge, "strength");
		if (cJSON_IsNumber(strength))
			nb_buf_printf(&prompt, "; strength=%.17g (creative intent)",
				strength->valuedouble);

		nb_buf_printf(&prompt, "):\n%s%s\n", run_text(input, "text"),
			run_text(input, "output_text"));
	}

	if (!strcmp(run_text(request, "revision_node"), run_text(node, "id"))) {
		const char *version_id = run_text(request, "revision_version");
		const cJSON *versions = cJSON_GetObjectItemCaseSensitive(node, "versions");
		const cJSON *selected = NULL;
		for (const cJSON *version = versions ? versions->child : NULL; version;
		     version = version->next) {
			if (!strcmp(run_text(version, "id"), version_id))
				selected = version;
		}

		if (!selected)
			return NB_ERR_NOT_FOUND;

		const char *file_id = run_text(selected, "file_id");
		const cJSON *file =
			cJSON_GetObjectItemCaseSensitive(run_item(document, file_id), "file");
		if (*file_id && !file)
			return NB_ERR_NOT_FOUND;

		int rc =
			file ? run_attach(bridge, actor, file, "subject", NULL, references) : NB_OK;
		if (rc)
			return rc;

		nb_buf_printf(&prompt,
			      "\nRevise this selected previous result. Keep its original.\n%s\n",
			      run_text(selected, "text"));
	}

	char *files NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(references);
	if (!files)
		return NB_ERR_NOMEM;

	const cJSON *region = cJSON_GetObjectItemCaseSensitive(settings, "region");
	if (!strcmp(run_text(settings, "operation"), "inpaint") ||
	    !strcmp(run_text(settings, "operation"), "expand")) {
		const cJSON *source = NULL;
		const char *mask = NULL;
		for (const cJSON *reference = references->child; reference;
		     reference = reference->next) {
			if (!strcmp(run_text(reference, "role"), "mask"))
				mask = run_text(reference, "path");
			else if (!source)
				source = reference;
		}

		if (!source)
			return NB_ERR_INVAL;

		if (edits && (mask ||
		    strncmp(run_text(source, "mime"), "image/", 6) ||
		    !*run_text(settings, "source_sha256")))
			return NB_ERR_INVAL;

		if (mask) {
			if (cJSON_GetArraySize(references) != 2)
				return NB_ERR_INVAL;

			if (!cJSON_AddStringToObject(hard, "mask", mask))
				return NB_ERR_NOMEM;

			nb_buf_printf(&prompt,
				      "\nUse img_gen with reference_images containing only %s "
				      "and mask=%s. Transparent mask pixels identify edits. If the "
				      "selected "
				      "adapter does not support masks, report the failure and "
				      "stop; do not "
				      "substitute an unmasked edit.\n",
				      run_text(source, "path"), mask);
		} else if (region || edits) {
			if (cJSON_GetArraySize(references) > IMAGE_GEN_MAX_REFERENCE_IMAGES ||
			    strncmp(run_text(source, "mime"), "image/", 6))
				return NB_ERR_INVAL;

			double width = cJSON_GetNumberValue(
				cJSON_GetObjectItemCaseSensitive(settings, "source_width"));
			double height = cJSON_GetNumberValue(
				cJSON_GetObjectItemCaseSensitive(settings, "source_height"));
			if (!(width > 0) || !(height > 0))
				return NB_ERR_INVAL;

			cJSON *boxes = cJSON_AddArrayToObject(hard, "regions");
			if (!boxes)
				return NB_ERR_NOMEM;

			if (edits) {
				for (const cJSON *edit = edits->child; edit; edit = edit->next) {
					nb_buf label NB_CLEANUP(nb_buf_destroy) = {0};
					if (!nb_buf_printf(&label, "%s. %s", run_text(edit, "id"),
						run_text(edit, "label")))
						return NB_ERR_NOMEM;

					int rc = run_edit_region(boxes,
						cJSON_GetObjectItemCaseSensitive(edit, "region"),
						width, height, nb_buf_cstr(&label));
					if (rc)
						return rc;
				}
			} else {
				int rc = run_edit_region(boxes, region, width, height,
					run_text(node, "prompt"));
				if (rc)
					return rc;
			}

			nb_buf_append_cstr(&prompt,
				"Apply all region instructions together in one img_gen call. "
				"Edit image#1. Other images are ordered guides only. "
				"Use the direction above as common guidance. Preserve all pixels "
				"outside the union of these rectangles. Do not split overlaps.\n");
		}
	}

	if (!strcmp(run_text(settings, "operation"), "remove_background")) {
		if (!cJSON_AddStringToObject(hard, "background", "transparent"))
			return NB_ERR_NOMEM;

		nb_buf_append_cstr(
			&prompt,
			"\nUse img_gen with the subject reference and background=transparent. "
			"Remove only the background and keep the subject. A PNG with an alpha "
			"channel is "
			"required. If the adapter cannot produce transparency, report the failure; "
			"do not "
			"return a painted checkerboard or opaque replacement.\n");
	}

	if (depth) {
		const cJSON *source = cJSON_GetArrayItem(references, 0);
		if (cJSON_GetArraySize(references) != 1 ||
		    strncmp(run_text(source, "mime"), "video/", 6) ||
		    !strcmp(run_text(source, "role"), "mask"))
			return NB_ERR_INVAL;

		if (!cJSON_AddStringToObject(hard, "video", run_text(source, "path")))
			return NB_ERR_NOMEM;
	}

	const char *const types[] = {"image/", "video/", "audio/"};
	const char *const keys[] = {"reference_images", "reference_videos", "reference_audios"};
	for (size_t index = 0; !depth && *tool &&
	     index < NB_ARRAY_SIZE(types);
	     index++) {
		cJSON *paths NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
		if (!paths)
			return NB_ERR_NOMEM;

		for (const cJSON *reference = references->child; reference;
		     reference = reference->next) {
			if (strcmp(run_text(reference, "role"), "mask") &&
			    !strncmp(run_text(reference, "mime"), types[index],
				     strlen(types[index])) &&
			    !cJSON_AddItemToArray(paths,
				cJSON_CreateString(run_text(reference, "path"))))
				return NB_ERR_NOMEM;
		}

		if (!cJSON_GetArraySize(paths))
			continue;

		if (!strcmp(tool, "audio_gen") && index < 2) {
			if (cJSON_GetArraySize(paths) != 1 ||
			    !cJSON_AddItemToObject(hard,
				index ? "reference_video" : "reference_image",
				cJSON_Duplicate(cJSON_GetArrayItem(paths, 0), true)))
				return NB_ERR_INVAL;
		} else if (!strcmp(tool, "img_gen") && index) {
			return NB_ERR_UNSUPPORTED;
		} else if (!cJSON_AddItemToObject(hard, keys[index], paths)) {
			return NB_ERR_NOMEM;
		} else {
			paths = NULL;
		}
	}

	if (!cJSON_AddStringToObject(binding, "tool", tool))
		return NB_ERR_NOMEM;

	char *exact NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(hard);
	if (!exact || !nb_buf_printf(&prompt,
		"\nRequired tool: %s. Exact tool_parameters %s:\n%s\n",
		*tool ? tool : "text response from the selected Chat model",
		depth ? "(no additional fields)" : "(add your creative prompt only)", exact))
		return NB_ERR_NOMEM;

	nb_buf_printf(
		&prompt,
		"\nAttached local files for file and media tools:\n%s\n"
		"Reference roles and strengths specify creative intent. Follow the exact tool "
		"and exact mask or regions for local edits. "
		"Create exactly one variant in this turn. "
		"Do not substitute an unsupported parameter silently: report it. "
		"Chat retains the generated asset or final text on automatic dispatch.\n",
		files);
	if (!nb_buf_ok(&prompt))
		return NB_ERR_NOMEM;

	*out = strdup(nb_buf_cstr(&prompt));
	if (!*out)
		return NB_ERR_NOMEM;

	*contract = binding;
	binding = NULL;
	return NB_OK;
}

static bool run_json_unambiguous(const cJSON *value)
{
	for (const cJSON *field = value ? value->child : NULL; field; field = field->next) {
		if (cJSON_IsObject(value) &&
		    (!field->string || cJSON_GetObjectItem(value, field->string) != field))
			return false;

		if (!run_json_unambiguous(field))
			return false;
	}

	return true;
}

int canvas_run_contract_validate(const cJSON *contract, const char *tool,
				 const cJSON *parameters)
{
	if (!tool || !cJSON_IsObject(contract) || strcmp(run_text(contract, "tool"), tool) ||
	    !cJSON_IsObject(parameters) || !run_json_unambiguous(parameters) ||
	    cJSON_GetObjectItem(parameters, "model") || cJSON_GetObjectItem(parameters, "annotation"))
		return NB_ERR_INVAL;

	const cJSON *required = cJSON_GetObjectItemCaseSensitive(contract, "parameters");
	if (!strcmp(tool, "vid_gen") && (cJSON_GetObjectItem(parameters, "task_id") ||
	    (cJSON_GetObjectItem(parameters, "action") &&
	     strcmp(run_text(parameters, "action"), "generate"))))
		return NB_ERR_INVAL;

	if (!strcmp(tool, "vid_depth"))
		return cJSON_Compare(required, parameters, true) ? NB_OK : NB_ERR_INVAL;

	for (const cJSON *field = required ? required->child : NULL; field; field = field->next) {
		if (!cJSON_Compare(field,
			cJSON_GetObjectItemCaseSensitive(parameters, field->string), true))
			return NB_ERR_INVAL;
	}

	const char *const exact[] = {"model_key", "size", "resolution", "ratio", "duration", "seed",
		"source_sha256",
		"style", "background", "mask", "regions", "source_width", "source_height",
		"reference_images",
		"reference_image", "reference_videos", "reference_video", "reference_audios"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(exact); index++) {
		const cJSON *field = cJSON_GetObjectItemCaseSensitive(parameters, exact[index]);
		if (cJSON_GetObjectItem(parameters, exact[index]) != field)
			return NB_ERR_INVAL;

		if (field &&
		    !cJSON_GetObjectItemCaseSensitive(required, exact[index]))
			return NB_ERR_INVAL;
	}

	return NB_OK;
}

static int run_record_document(struct session_store *store, const char *session, const char *actor,
			       const char *node_id, const char *turn_id, const char *final_text,
			       const char *fingerprint, const char *preferred,
			       const cJSON *requested, struct fcgi_canvas_board *board, char **out)
{
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board->document);
	cJSON *node = run_item(document, node_id);
	if (!node || strcmp(run_text(node, "kind"), "generation"))
		return NB_ERR_NOT_FOUND;

	cJSON *versions = cJSON_GetObjectItemCaseSensitive(node, "versions");
	if (!versions)
		versions = cJSON_AddArrayToObject(node, "versions");

	if (!versions)
		return NB_ERR_NOMEM;

	for (const cJSON *version = versions->child; version; version = version->next) {
		if (!strcmp(run_text(version, "turn_id"), turn_id)) {
			*out = strdup(board->document);
			return *out ? NB_OK : NB_ERR_NOMEM;
		}
	}

	cJSON *assets NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!assets)
		return NB_ERR_NOMEM;

	bool text = !strcmp(run_text(node, "modality"), "text");
	for (int64_t offset = 0; !text && offset < 3000; offset += 100) {
		char *page NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = store_artifact_page_json(store, actor, session, 100, offset, &page);
		if (rc)
			return rc;

		cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(page);
		const cJSON *items = cJSON_GetObjectItemCaseSensitive(response, "items");
		for (const cJSON *asset = items ? items->child : NULL; asset; asset = asset->next) {
			const cJSON *generation =
				cJSON_GetObjectItemCaseSensitive(asset, "generation");
			if (strcmp(run_text(generation, "turn_id"), turn_id) ||
			    strcmp(run_text(asset, "kind"), run_text(node, "modality")) ||
			    strcmp(run_text(asset, "status"), "ready") ||
			    (*preferred && strcmp(run_text(asset, "id"), preferred)))
				continue;

			const cJSON *contract =
				cJSON_GetObjectItemCaseSensitive(requested, "contract");
			if (contract) {
				if (strcmp(run_text(generation, "agent_id"),
					   run_text(requested, "agent_id")) ||
				    !run_contains(cJSON_GetObjectItemCaseSensitive(
						  requested, "tool_call_ids"),
						  run_text(generation, "tool_call_id")) ||
				    canvas_run_contract_validate(contract,
					run_text(generation, "tool"),
					cJSON_GetObjectItemCaseSensitive(generation, "parameters")))
					continue;
			}

			if (!cJSON_AddItemToArray(assets, cJSON_Duplicate(asset, true)))
				return NB_ERR_NOMEM;
		}

		if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(response, "has_more")))
			break;
	}

	int count = text ? 1 : cJSON_GetArraySize(assets);
	if (!count || (text && (!final_text || !*final_text)))
		return NB_ERR_NOT_FOUND;

	if (cJSON_GetArraySize(versions) + count > 300)
		return NB_ERR_RANGE;

	char *selected NB_CLEANUP(nb_charp_cleanup) = NULL;
	bool preferred_found = false;
	for (int index = count - 1; index >= 0; index--) {
		const cJSON *asset = text ? NULL : cJSON_GetArrayItem(assets, index);
		const char *asset_id = run_text(asset, "id");
		if (!text) {
			cJSON *operations NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
			cJSON *operation_owner NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (!operations || !operation_owner ||
			    !cJSON_AddItemToArray(operations, operation_owner))
				return NB_ERR_NOMEM;

			cJSON *operation = operation_owner;
			operation_owner = NULL;

			cJSON_AddStringToObject(operation, "op", "add_file");
			cJSON_AddStringToObject(operation, "asset_id", asset_id);
			cJSON_AddNumberToObject(
				operation, "x",
				cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(node, "x")));
			cJSON_AddNumberToObject(
				operation, "y",
				cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(node, "y")));
			char *snapshot NB_CLEANUP(nb_charp_cleanup) =
				cJSON_PrintUnformatted(document);
			char *updated NB_CLEANUP(nb_charp_cleanup) = NULL;
			cJSON *changes NB_CLEANUP(cJSON_DeleteOwner) = NULL;
			int failed_operation = -1;
			const struct canvas_tool_binding binding = {.store = store};
			if (!snapshot)
				return NB_ERR_NOMEM;

			int rc = canvas_actions_prepare(&binding, session, actor, snapshot,
							operations, NULL, &updated, &changes,
							&failed_operation);
			if (rc) {
				return rc;
			}

			cJSON *next = cJSON_Parse(updated);
			if (!next) {
				return NB_ERR_NOMEM;
			}

			cJSON_Delete(document);
			document = next;
			node = run_item(document, node_id);
			versions = cJSON_GetObjectItemCaseSensitive(node, "versions");
		}

		nb_buf version_id NB_CLEANUP(nb_buf_destroy) = {0};
		nb_buf_printf(&version_id, "version:%s:%d", turn_id, index);
		cJSON *version NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!version || !nb_buf_ok(&version_id)) {
			return NB_ERR_NOMEM;
		}

		cJSON_AddStringToObject(version, "id", nb_buf_cstr(&version_id));
		cJSON_AddStringToObject(version, "prompt",
					requested ? run_text(requested, "prompt")
						  : run_text(node, "prompt"));
		cJSON_AddStringToObject(version, "turn_id", turn_id);
		cJSON_AddNumberToObject(version, "created_at", (double)nb_time_now_ms());
		const cJSON *settings =
			cJSON_GetObjectItemCaseSensitive(requested ? requested : node, "settings");
		if (settings)
			cJSON_AddItemToObject(version, "settings", cJSON_Duplicate(settings, true));

		if (text) {
			cJSON_AddStringToObject(version, "text", final_text);
		} else {
			const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
			for (cJSON *item = items->child; item; item = item->next) {
				const cJSON *file = cJSON_GetObjectItemCaseSensitive(item, "file");
				if (!strcmp(run_text(file, "artifact"), asset_id)) {
					cJSON_AddStringToObject(version, "file_id",
								run_text(item, "id"));
					break;
				}
			}
		}

		if (!cJSON_AddItemToArray(versions, version))
			return NB_ERR_NOMEM;

		version = NULL;
		if (!preferred_found) {
			free(selected);
			selected = strdup(nb_buf_cstr(&version_id));
			preferred_found = *preferred && !strcmp(preferred, asset_id);
		}
	}

	const char *choice = selected;
	const cJSON *current = NULL;
	for (const cJSON *version = versions->child; version; version = version->next) {
		if (choice && !strcmp(run_text(version, "id"), choice))
			current = version;
	}

	if (!current)
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(node, "active_version");
	cJSON_DeleteItemFromObjectCaseSensitive(node, "output_text");
	cJSON_DeleteItemFromObjectCaseSensitive(node, "output_ids");
	cJSON_DeleteItemFromObjectCaseSensitive(node, "status");
	cJSON_DeleteItemFromObjectCaseSensitive(node, "fingerprint");
	cJSON_AddStringToObject(node, "active_version", choice);
	cJSON_AddStringToObject(node, "output_text", run_text(current, "text"));
	cJSON *outputs = cJSON_AddArrayToObject(node, "output_ids");
	if (*run_text(current, "file_id"))
		cJSON_AddItemToArray(outputs, cJSON_CreateString(run_text(current, "file_id")));

	char actual[65];
	int rc = canvas_run_fingerprint(document, node_id, actual);
	if (!rc) {
		cJSON_AddStringToObject(node, "status",
					strcmp(actual, fingerprint) ? "stale" : "completed");
		cJSON_AddStringToObject(node, "fingerprint", fingerprint);
		rc = canvas_actions_invalidate(document, node_id, false);
	}

	if (rc)
		return rc;

	*out = cJSON_PrintUnformatted(document);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int canvas_run_prepare(struct session_store *store, const char *session, const char *actor,
	const char *node_id, const char *turn_id, const char *final_text, const char *fingerprint,
	const char *preferred_asset, const cJSON *requested, struct fcgi_canvas_board *board,
	char **document)
{
	if (!board || board->document || !document || *document)
		return NB_ERR_INVAL;

	int rc = canvas_board_get(store, session, actor, board);
	return rc ? rc : run_record_document(store, session, actor, node_id, turn_id, final_text,
		fingerprint, preferred_asset ? preferred_asset : "", requested, board, document);
}

int canvas_run_record(struct session_store *store, const char *session, const char *actor,
		      const char *node_id, const char *turn_id, const char *final_text,
		      const char *fingerprint, const char *preferred_asset, const cJSON *requested)
{
	for (int attempt = 0; attempt < 4; attempt++) {
		struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
		struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
		char *document NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = canvas_run_prepare(store, session, actor, node_id, turn_id, final_text,
			fingerprint, preferred_asset, requested, &board, &document);
		if (!rc)
			rc = !strcmp(board.document, document) ? NB_OK : canvas_board_put(store,
				session, actor, board.revision, document, &saved);

		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
}
