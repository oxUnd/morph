#include "sapi/fastcgi/services/canvas_run_document.h"
#include "sapi/fastcgi/services/canvas_actions.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_artifacts.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/hash.h>
#include <nb/str.h>
#include <nb/time.h>
#include <string.h>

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

static int run_visit(const cJSON *document, const char *id, cJSON *visited, cJSON *steps)
{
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

	char definition[65];
	int rc = canvas_run_definition(document, id, definition);
	if (rc)
		return rc;

	cJSON *step NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!step || !cJSON_AddStringToObject(step, "definition", definition) ||
	    !cJSON_AddStringToObject(step, "node_id", id) ||
	    !cJSON_AddStringToObject(step, "status", "pending") ||
	    !cJSON_AddItemToArray(steps, step))
		return NB_ERR_NOMEM;

	step = NULL;
	return NB_OK;
}

int canvas_run_plan(const cJSON *document, const cJSON *request, cJSON **out)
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
		if (!node || strcmp(run_text(node, "kind"), "generation"))
			return NB_ERR_INVAL;

		rc = run_visit(document, id, visited, steps);
		if (rc)
			return rc;
	}

	if (!cJSON_AddStringToObject(plan, "status", "queued") ||
	    !cJSON_AddNumberToObject(plan, "completed", 0) ||
	    !cJSON_AddNumberToObject(plan, "total", cJSON_GetArraySize(steps)) ||
	    !cJSON_AddItemToObject(plan, "request", cJSON_Duplicate(request, true)))
		return NB_ERR_NOMEM;

	*out = plan;
	plan = NULL;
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

static int run_fingerprint(const cJSON *document, const char *node_id, bool outputs, char out[65])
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
	return run_fingerprint(document, node_id, true, out);
}

int canvas_run_definition(const cJSON *document, const char *node_id, char out[65])
{
	return run_fingerprint(document, node_id, false, out);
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

	if (cJSON_GetArraySize(references) >= 16)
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

int canvas_run_input(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
		     const cJSON *node, const cJSON *request, char **out)
{
	nb_buf prompt NB_CLEANUP(nb_buf_destroy) = {0};
	cJSON *references NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!references || !*run_text(node, "prompt") ||
	    !nb_buf_printf(&prompt,
			   "Execute this %s canvas step using normal model tools, "
			   "permissions and quotas. Preserve all source files.\n\nDirection:\n%s\n",
			   run_text(node, "modality"), run_text(node, "prompt")))
		return references ? NB_ERR_INVAL : NB_ERR_NOMEM;

	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(node, "settings");
	char *parameters NB_CLEANUP(nb_charp_cleanup) =
		settings ? cJSON_PrintUnformatted(settings) : strdup("{}");
	if (!parameters)
		return NB_ERR_NOMEM;

	nb_buf_printf(&prompt, "\nCreative parameters:\n%s\n", parameters);
	nb_buf_printf(
		&prompt,
		"\nUse configured model_key=%s for this modality. Pass this exact key to "
		"media generation tools. For text, run in a Chat child with this model_key "
		"and fork_turns=none. Never replace a configured key with a raw model name.\n",
		run_text(settings, "model_key"));
	if (!strcmp(run_text(node, "modality"), "video")) {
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

		nb_buf_printf(&prompt, "\nConnected text (%s):\n%s%s\n", run_text(edge, "role"),
			      run_text(input, "text"), run_text(input, "output_text"));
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

		if (mask) {
			nb_buf_printf(&prompt,
				      "\nUse img_gen with reference_images containing only %s "
				      "and mask=%s. Transparent mask pixels identify edits. If the "
				      "selected "
				      "adapter does not support masks, report the failure and "
				      "stop; do not "
				      "substitute an unmasked edit.\n",
				      run_text(source, "path"), mask);
		} else if (region) {
			double width = cJSON_GetNumberValue(
				cJSON_GetObjectItemCaseSensitive(settings, "source_width"));
			double height = cJSON_GetNumberValue(
				cJSON_GetObjectItemCaseSensitive(settings, "source_height"));
			if (!(width > 0) || !(height > 0))
				return NB_ERR_INVAL;

			cJSON *annotation NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			cJSON *images =
				annotation ? cJSON_AddArrayToObject(annotation, "images") : NULL;
			cJSON *boxes =
				annotation ? cJSON_AddArrayToObject(annotation, "bboxes") : NULL;
			cJSON *image_owner NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			cJSON *box_owner NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (!images || !boxes || !image_owner || !box_owner)
				return NB_ERR_NOMEM;

			cJSON *image = image_owner;
			cJSON *box = box_owner;
			if (!cJSON_AddItemToArray(images, image_owner))
				return NB_ERR_NOMEM;

			image_owner = NULL;
			if (!cJSON_AddItemToArray(boxes, box_owner))
				return NB_ERR_NOMEM;

			box_owner = NULL;
			if (!cJSON_AddStringToObject(image, "path", run_text(source, "path")) ||
			    !cJSON_AddNumberToObject(image, "width", width) ||
			    !cJSON_AddNumberToObject(image, "height", height) ||
			    !cJSON_AddNumberToObject(box, "image_index", 0))
				return NB_ERR_NOMEM;

			const char *const keys[] = {"x", "y", "width", "height"};
			const char *const output_keys[] = {"x", "y", "w", "h"};
			for (size_t index = 0; index < NB_ARRAY_SIZE(keys); index++) {
				double coordinate =
					cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(
						region, keys[index])) *
					(index % 2 ? height : width) / 100;
				if (!cJSON_AddNumberToObject(box, output_keys[index], coordinate))
					return NB_ERR_NOMEM;
			}

			if (!cJSON_AddStringToObject(box, "label", run_text(node, "prompt")))
				return NB_ERR_NOMEM;

			char *encoded NB_CLEANUP(nb_charp_cleanup) =
				cJSON_PrintUnformatted(annotation);
			if (!encoded)
				return NB_ERR_NOMEM;

			nb_buf_printf(&prompt,
				      "\nUse img_inpaint with this exact annotation:\n%s\n",
				      encoded);
		}
	}

	if (!strcmp(run_text(settings, "operation"), "remove_background"))
		nb_buf_append_cstr(
			&prompt,
			"\nUse img_gen with the subject reference and background=transparent. "
			"Remove only the background and keep the subject. A PNG with an alpha "
			"channel is "
			"required. If the adapter cannot produce transparency, report the failure; "
			"do not "
			"return a painted checkerboard or opaque replacement.\n");

	nb_buf_printf(
		&prompt,
		"\nAttached local files for file and media tools:\n%s\n"
		"Reference roles and strengths specify creative intent. Follow the exact tool "
		"and mask/annotation instruction above for local edits; do not open an external "
		"annotation editor. Create exactly one variant in this turn. "
		"Do not substitute an unsupported parameter silently: report it. "
		"Record the chosen generated asset with canvas_result before finishing.\n",
		files);
	if (!nb_buf_ok(&prompt))
		return NB_ERR_NOMEM;

	*out = strdup(nb_buf_cstr(&prompt));
	return *out ? NB_OK : NB_ERR_NOMEM;
}

static int run_record_document(struct session_store *store, const char *session, const char *actor,
			       const char *node_id, const char *turn_id, const char *final_text,
			       const char *fingerprint, const char *preferred,
			       const cJSON *requested, struct fcgi_canvas_board *board)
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
		if (!strcmp(run_text(version, "turn_id"), turn_id))
			return NB_OK;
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
			int rc = snapshot ? canvas_actions_prepare(store, session, actor, snapshot,
								   operations, NULL, &updated, &changes,
								   &failed_operation)
					  : NB_ERR_NOMEM;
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

	char *updated NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(document);
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	return rc ? rc
	       : !updated
		       ? NB_ERR_NOMEM
		       : canvas_board_put(store, session, actor, board->revision, updated, &saved);
}

int canvas_run_record(struct session_store *store, const char *session, const char *actor,
		      const char *node_id, const char *turn_id, const char *final_text,
		      const char *fingerprint, const char *preferred_asset, const cJSON *requested)
{
	for (int attempt = 0; attempt < 4; attempt++) {
		struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
		int rc = canvas_board_get(store, session, actor, &board);
		if (!rc)
			rc = run_record_document(
				store, session, actor, node_id, turn_id, final_text, fingerprint,
				preferred_asset ? preferred_asset : "", requested, &board);

		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
}
