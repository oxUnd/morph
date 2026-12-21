#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_canvas.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_canvas_internal.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "errors.h"
#include <nb/encoding.h>
#include <nb/map.h>
#include <nb/hash.h>
#include <nb/random.h>
#include <nb/str.h>
#include <nb/utf8.h>
#include <nb/time.h>
#include <math.h>
#include <stdio.h>

static const char *json_text(const cJSON *value, const char *key)
{
	return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, key));
}

bool canvas_document_has_content(const cJSON *document)
{
	const char *format = json_text(document, "format");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	return format && !strcmp(format, "morph.canvas") && cJSON_IsArray(items) && items->child;
}

/* Older workspaces can also be stored as ordinary nodes. Read one document at
 * a time during the schema upgrade without changing its revision or history. */
int orm_fcgi_canvas_backfill(struct orm_scope *scope)
{
	const struct norm_model *model = &orm_fcgi_canvas_nodes;
	const size_t fields[] = {0, 9};
	const struct norm_order order = {.column = norm_col(model, 0), .direction = NORM_ASC};
	const struct norm_expr kinds[] = {
		norm_eq(norm_col(model, 3), orm_string("canvas_board")),
		norm_eq(norm_col(model, 3), orm_string("node")),
	};
	char *cursor NB_CLEANUP(nb_charp_cleanup) = NULL;
	for (;;) {
		struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
		const struct norm_expr predicates[] = {
			norm_or(kinds, NB_ARRAY_SIZE(kinds)),
			norm_gt(norm_col(model, 0), orm_string(cursor ? cursor : "")),
		};
		const struct norm_select_query query = {
			.where = norm_and(predicates, NB_ARRAY_SIZE(predicates)),
			.fields = fields,
			.field_count = NB_ARRAY_SIZE(fields),
			.order = &order,
			.order_count = 1,
			.has_limit = true,
			.limit = 1,
			.max_bytes = SIZE_MAX,
		};
		int rc = orm_select_rows(scope, model, &query, &rows);
		if (rc || !norm_rows_count(rows))
			return rc;

		const struct orm_fcgi_canvas_nodes_row *row = norm_rows_at(rows, 0);
		cJSON *document NB_CLEANUP(cJSON_DeleteOwner) =
			row->missing_meta ? NULL : cJSON_Parse(row->meta.ptr);
		const struct norm_assignment flag = {
			.column = norm_col(model, 12),
			.value = norm_bool(canvas_document_has_content(document)),
		};
		rc = orm_update_rows(scope, model, &flag, 1,
				     norm_eq(norm_col(model, 0), norm_text(row->id)), NULL);
		if (rc)
			return rc;

		free(cursor);
		cursor = orm_text_copy(row->id);
		if (!cursor)
			return NB_ERR_NOMEM;
	}
}

int canvas_board_has_content(struct session_store *store, const char *session, bool *out)
{
	if (!store || !session || !out)
		return NB_ERR_INVAL;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_model *model = &orm_fcgi_canvas_nodes;
	const size_t fields[] = {12};
	const struct norm_expr predicates[] = {
		norm_eq(norm_col(model, 1), orm_string(session)),
		norm_eq(norm_col(model, 12), norm_bool(true)),
	};
	const struct norm_select_query query = {
		.where = norm_and(predicates, NB_ARRAY_SIZE(predicates)),
		.fields = fields,
		.field_count = NB_ARRAY_SIZE(fields),
		.has_limit = true,
		.limit = 1,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, model, &query, &rows);

	if (!rc)
		*out = norm_rows_count(rows) != 0;

	return rc;
}

int orm_fcgi_canvas_digest(const char *text, char out[65])
{
	unsigned char digest[32];
	nb_buf encoded NB_CLEANUP(nb_buf_destroy) = {0};
	nb_sha256(text, strlen(text), digest);
	int rc = nb_hex_encode(digest, sizeof(digest), false, &encoded, NULL);
	return rc ? rc : nb_str_copy_to(nb_buf_str(&encoded), out, 65);
}

static int canvas_key(const char *session, const char *member, char out[40])
{
	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	char digest[65];
	if (!nb_buf_printf(&key, "%s:%s", session, member ? member : "board"))
		return NB_ERR_NOMEM;

	int rc = orm_fcgi_canvas_digest(nb_buf_cstr(&key), digest);
	if (rc)
		return rc;

	int count = snprintf(out, 40, "%s%.30s", member ? "member_" : "board_", digest);
	return count > 0 && count < 40 ? NB_OK : NB_ERR_RANGE;
}

void fcgi_canvas_board_cleanup(struct fcgi_canvas_board *board)
{
	free(board->document);
	memset(board, 0, sizeof(*board));
}

static int canvas_rows(struct session_store *store, const char *session, struct norm_rows **rows)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_canvas_nodes, 1), orm_string(session)),
		.max_rows = 2000,
		.max_bytes = 8U * 1024U * 1024U,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc : orm_select_rows(&scope, &orm_fcgi_canvas_nodes, &query, rows);
}

static int canvas_owner(struct session_store *store, const char *session, char owner[64])
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_session_owner, 0), orm_string(session)),
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_session_owner, &query, &rows);

	const struct orm_fcgi_session_owner_row *row = norm_rows_at(rows, 0);
	if (!rc && !row)
		rc = NB_ERR_NOT_FOUND;

	if (!rc)
		rc = nb_str_copy_to(row->user_id, owner, 64);

	struct fcgi_user active = {0};
	return rc ? rc : store_user_get_active(store, owner, &active);
}

int canvas_board_get(struct session_store *store, const char *session, const char *actor,
		     struct fcgi_canvas_board *out)
{
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	if (!store || !session || !actor || !out || out->document)
		return NB_ERR_INVAL;

	int rc = canvas_owner(store, session, board.owner);
	if (!rc)
		rc = canvas_rows(store, session, &rows);

	if (rc)
		return rc;

	bool owner = !strcmp(board.owner, actor);
	const char *role = owner ? "owner" : NULL;
	for (size_t i = 0; i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_canvas_nodes_row *row = norm_rows_at(rows, i);
		cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) =
			row->missing_meta ? NULL : cJSON_Parse(row->meta.ptr);
		if (!strcmp(row->kind.ptr, "canvas_member") && !row->missing_content_ref &&
		    !strcmp(row->content_ref.ptr, actor) && !row->missing_parent_id &&
		    (!strcmp(row->parent_id.ptr, "editor") ||
		     !strcmp(row->parent_id.ptr, "viewer"))) {
			if (!meta)
				return NB_ERR_STATE;

			const cJSON *since = cJSON_GetObjectItemCaseSensitive(meta, "since_seq");
			if (since && (!cJSON_IsNumber(since) || since->valuedouble < 0 ||
				      since->valuedouble > 9007199254740991.0))
				return NB_ERR_STATE;

			board.member_since = since ? (int64_t)since->valuedouble : 0;
			role = row->parent_id.ptr;
		}

		const char *format = json_text(meta, "format");
		if (!format || strcmp(format, "morph.canvas"))
			continue;

		if (board.document)
			return NB_ERR_STATE;

		board.document = orm_text_copy(row->meta);
		if (!board.document)
			return NB_ERR_NOMEM;

		rc = nb_str_copy_to(row->id, board.id, sizeof(board.id));
		if (!rc)
			rc = orm_fcgi_canvas_digest(board.document, board.revision);

		if (rc)
			return rc;
	}

	if (!role)
		return NB_ERR_NOT_PERMITTED;

	rc = nb_str_copy_to(nb_str_from_cstr(role), board.role, sizeof(board.role));
	if (!rc && !board.document) {
		board.document = strdup("{\"format\":\"morph.canvas\",\"version\":1,\"items\":[]}");
		rc = board.document ? canvas_key(session, NULL, board.id) : NB_ERR_NOMEM;
		if (!rc)
			rc = nb_str_copy_to(NB_STR_LIT("0"), board.revision,
					    sizeof(board.revision));
	}

	if (rc)
		return rc;

	*out = board;
	board.document = NULL;
	return NB_OK;
}

static bool canvas_number(const cJSON *item, const char *key, double minimum, double maximum)
{
	const cJSON *number = cJSON_GetObjectItemCaseSensitive(item, key);
	return cJSON_IsNumber(number) && isfinite(number->valuedouble) &&
	       number->valuedouble >= minimum && number->valuedouble <= maximum;
}

static bool canvas_text_valid(const cJSON *value, size_t limit, bool required)
{
	if (!value)
		return !required;

	const char *text = cJSON_GetStringValue(value);
	if (!text)
		return false;

	size_t bytes = strlen(text);
	size_t units = 0;
	for (size_t offset = 0; offset < bytes;) {
		unsigned codepoint = 0;
		size_t length = 0;
		if (!nb_utf8_read(text + offset, bytes - offset, &codepoint, &length))
			return false;

		units += codepoint > 0xffff ? 2U : 1U;
		if (units > limit)
			return false;

		offset += length;
	}

	return true;
}

static bool canvas_text_field(const cJSON *object, const char *key, size_t limit, bool required)
{
	return canvas_text_valid(cJSON_GetObjectItemCaseSensitive(object, key), limit, required);
}

static bool canvas_optional_bool(const cJSON *object, const char *key)
{
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
	return !value || cJSON_IsBool(value);
}

static bool canvas_item_metadata(const cJSON *item)
{
	const cJSON *provenance = cJSON_GetObjectItemCaseSensitive(item, "provenance");
	return canvas_text_field(item, "group", 200, false) &&
	       canvas_text_field(item, "title", 200, false) &&
	       canvas_optional_bool(item, "locked") &&
	       (!provenance || (cJSON_IsObject(provenance) &&
				canvas_text_field(provenance, "parent_id", 3000000, false) &&
				canvas_text_field(provenance, "turn_id", 3000000, false) &&
				canvas_text_field(provenance, "prompt", 20000, false)));
}

static bool canvas_versions_metadata(const cJSON *item)
{
	const cJSON *versions = cJSON_GetObjectItemCaseSensitive(item, "versions");
	if (versions && (!cJSON_IsArray(versions) || cJSON_GetArraySize(versions) > 300))
		return false;

	for (const cJSON *version = versions ? versions->child : NULL; version;
	     version = version->next) {
		const char *id = json_text(version, "id");
		const cJSON *file = cJSON_GetObjectItemCaseSensitive(version, "file_id");
		const cJSON *text = cJSON_GetObjectItemCaseSensitive(version, "text");
		if (!cJSON_IsObject(version) || !id || !*id || strlen(id) > 200 ||
		    (!file && !text) || (file && text) ||
		    (file && (!cJSON_IsString(file) || !file->valuestring || !*file->valuestring)) ||
		    !canvas_text_field(version, "file_id", 200, false) ||
		    !canvas_text_field(version, "text", 80000, false) ||
		    !canvas_text_field(version, "prompt", 20000, true) ||
		    !canvas_text_field(version, "turn_id", 200, false) ||
		    !canvas_number(version, "created_at", 0, 1e18))
			return false;

		for (const cJSON *prior = versions->child; prior != version; prior = prior->next) {
			if (!strcmp(id, json_text(prior, "id")))
				return false;
		}
	}

	const char *const choices[] = {"active_version", "final_version"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(choices); index++) {
		const cJSON *choice = cJSON_GetObjectItemCaseSensitive(item, choices[index]);
		if (!choice)
			continue;

		if (!canvas_text_valid(choice, 200, true))
			return false;

		bool found = false;
		for (const cJSON *version = versions ? versions->child : NULL; version;
		     version = version->next) {
			if (!strcmp(choice->valuestring, json_text(version, "id")))
				found = true;
		}

		if (!found)
			return false;
	}

	return true;
}

static bool canvas_generation_metadata(const cJSON *item)
{
	const cJSON *outputs = cJSON_GetObjectItemCaseSensitive(item, "output_ids");
	if (outputs && (!cJSON_IsArray(outputs) || cJSON_GetArraySize(outputs) > 300))
		return false;

	for (const cJSON *output = outputs ? outputs->child : NULL; output; output = output->next) {
		if (!canvas_text_valid(output, 3000000, true))
			return false;
	}

	const cJSON *status = cJSON_GetObjectItemCaseSensitive(item, "status");
	if (status) {
		const char *const statuses[] = {"idle",	  "running",   "completed",
						"failed", "cancelled", "stale"};
		bool known = false;
		for (size_t i = 0; i < NB_ARRAY_SIZE(statuses); i++) {
			if (cJSON_IsString(status) && !strcmp(status->valuestring, statuses[i]))
				known = true;
		}

		if (!known)
			return false;
	}

	return canvas_versions_metadata(item) &&
	       canvas_text_field(item, "run_turn_id", 3000000, false) &&
	       canvas_text_field(item, "fingerprint", 64, false) &&
	       canvas_text_field(item, "output_text", 80000, false) &&
	       canvas_text_field(item, "error", 2000, false);
}

static int canvas_item_index(const cJSON *items, const char *id)
{
	if (!id || !cJSON_IsArray(items))
		return -1;

	int index = 0;
	for (const cJSON *item = items->child; item; item = item->next, index++) {
		const char *candidate = json_text(item, "id");
		if (candidate && !strcmp(candidate, id))
			return index;
	}

	return -1;
}

static const char *canvas_output_type(const cJSON *item)
{
	const char *kind = json_text(item, "kind");
	if (kind && !strcmp(kind, "generation"))
		return json_text(item, "modality");

	if (kind && !strcmp(kind, "note"))
		return "text";

	const char *mime = json_text(cJSON_GetObjectItemCaseSensitive(item, "file"), "mime");
	if (mime && !strncmp(mime, "image/", 6))
		return "image";

	if (mime && !strncmp(mime, "video/", 6))
		return "video";

	if (mime && !strncmp(mime, "audio/", 6))
		return "audio";

	return "file";
}

static int canvas_graph_validate(const cJSON *document, const cJSON *items)
{
	const cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	if (edges && (!cJSON_IsArray(edges) || cJSON_GetArraySize(edges) > 900))
		return NB_ERR_INVAL;

	int incoming[FCGI_CANVAS_ITEM_LIMIT] = {0};
	bool processed[FCGI_CANVAS_ITEM_LIMIT] = {0};
	int count = cJSON_GetArraySize(items);
	for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
		const char *id = json_text(edge, "id");
		const char *source = json_text(edge, "source");
		const char *target = json_text(edge, "target");
		int source_index = canvas_item_index(items, source);
		int target_index = canvas_item_index(items, target);
		const cJSON *target_item = cJSON_GetArrayItem(items, target_index);
		const cJSON *source_item = cJSON_GetArrayItem(items, source_index);
		const char *kind = json_text(target_item, "kind");
		const char *source_kind = json_text(source_item, "kind");
		const cJSON *type = cJSON_GetObjectItemCaseSensitive(edge, "type");
		const char *role = json_text(edge, "role");
		const cJSON *strength = cJSON_GetObjectItemCaseSensitive(edge, "strength");
		if (cJSON_GetObjectItemCaseSensitive(edge, "role")) {
			const char *const roles[] = {"reference", "style", "composition",
						     "subject",	  "mask",  "first_frame",
						     "last_frame"};
			bool known = false;
			for (size_t index = 0; index < NB_ARRAY_SIZE(roles); index++) {
				if (role && !strcmp(role, roles[index]))
					known = true;
			}

			if (!known)
				return NB_ERR_INVAL;
		}

		if (role && !strcmp(role, "mask") && cJSON_GetObjectItemCaseSensitive(
		    cJSON_GetObjectItemCaseSensitive(target_item, "settings"), "edits"))
			return NB_ERR_INVAL;

		if (strength && !canvas_number(edge, "strength", 0, 1))
			return NB_ERR_INVAL;

		if (!id || !*id || strlen(id) > 200 || source_index < 0 || target_index < 0 ||
		    source_index == target_index || !kind || strcmp(kind, "generation") ||
		    !source_kind || !strcmp(source_kind, "frame") ||
		    (type && (!cJSON_IsString(type) ||
			      strcmp(type->valuestring, canvas_output_type(source_item)))))
			return NB_ERR_INVAL;

		for (const cJSON *prior = edges->child; prior != edge; prior = prior->next) {
			if (!strcmp(id, json_text(prior, "id")) ||
			    (!strcmp(source, json_text(prior, "source")) &&
			     !strcmp(target, json_text(prior, "target"))))
				return NB_ERR_INVAL;
		}

		incoming[target_index]++;
	}

	for (int visited = 0; visited < count; visited++) {
		int ready = -1;
		for (int index = 0; index < count; index++) {
			if (!processed[index] && !incoming[index]) {
				ready = index;
				break;
			}
		}

		if (ready < 0)
			return NB_ERR_INVAL;

		processed[ready] = true;
		const char *id = json_text(cJSON_GetArrayItem(items, ready), "id");
		for (const cJSON *edge = edges ? edges->child : NULL; edge; edge = edge->next) {
			if (!strcmp(id, json_text(edge, "source")))
				incoming[canvas_item_index(items, json_text(edge, "target"))]--;
		}
	}

	for (const cJSON *item = items->child; item; item = item->next) {
		const char *parent = json_text(item, "group");
		for (int depth = 0; parent; depth++) {
			int index = canvas_item_index(items, parent);
			const cJSON *frame = cJSON_GetArrayItem(items, index);
			const char *kind = json_text(frame, "kind");
			if (depth >= count || index < 0 || !kind || strcmp(kind, "frame"))
				return NB_ERR_INVAL;

			parent = json_text(frame, "group");
		}
	}

	return NB_OK;
}

const char *canvas_output_owner_borrow(const cJSON *items, const cJSON *file)
{
	const char *kind = json_text(file, "kind");
	const char *id = json_text(file, "id");
	if (!kind || strcmp(kind, "file") || !id)
		return NULL;

	const char *parent =
	    json_text(cJSON_GetObjectItemCaseSensitive(file, "provenance"), "parent_id");
	for (const cJSON *node = items ? items->child : NULL; node; node = node->next) {
		const char *type = json_text(node, "kind");
		const char *owner = json_text(node, "id");
		if (!type || strcmp(type, "generation") || !owner)
			continue;

		if (parent && !strcmp(parent, owner))
			return owner;

		const cJSON *versions = cJSON_GetObjectItemCaseSensitive(node, "versions");
		for (const cJSON *version = versions ? versions->child : NULL; version;
		     version = version->next) {
			const char *ref = json_text(version, "file_id");
			if (ref && !strcmp(ref, id))
				return owner;
		}

		const cJSON *outputs = cJSON_GetObjectItemCaseSensitive(node, "output_ids");
		for (const cJSON *output = outputs ? outputs->child : NULL; output;
		     output = output->next) {
			const char *ref = cJSON_GetStringValue(output);
			if (ref && !strcmp(ref, id))
				return owner;
		}
	}

	return NULL;
}

int canvas_document_object_count(const cJSON *items)
{
	int count = 0;
	for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
		if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "pinned")) ||
		    !canvas_output_owner_borrow(items, item))
			count++;
	}

	return count;
}

static bool canvas_edit_region(const cJSON *region)
{
	if (!cJSON_IsObject(region) || !canvas_number(region, "x", 0, 100) ||
	    !canvas_number(region, "y", 0, 100) ||
	    !canvas_number(region, "width", 0.001, 100) ||
	    !canvas_number(region, "height", 0.001, 100))
		return false;

	const char *const keys[] = {"x", "y", "width", "height"};
	if (cJSON_GetArraySize(region) != (int)NB_ARRAY_SIZE(keys))
		return false;

	for (const cJSON *field = region->child; field; field = field->next) {
		bool known = false;
		for (size_t index = 0; index < NB_ARRAY_SIZE(keys); index++) {
			if (field->string && !strcmp(field->string, keys[index]))
				known = true;
		}

		if (!known || cJSON_GetObjectItemCaseSensitive(region, field->string) != field)
			return false;
	}

	return cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "x")) +
		cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "width")) <= 100 &&
		cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "y")) +
		cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "height")) <= 100;
}

static bool canvas_numbered_edits(const cJSON *settings)
{
	const cJSON *edits = cJSON_GetObjectItemCaseSensitive(settings, "edits");
	if (!edits)
		return true;

	const char *operation = json_text(settings, "operation");
	const cJSON *count = cJSON_GetObjectItemCaseSensitive(settings, "count");
	if (!cJSON_IsArray(edits) || cJSON_GetArraySize(edits) < 1 ||
	    cJSON_GetArraySize(edits) > 8 || !operation || strcmp(operation, "inpaint") ||
	    cJSON_GetObjectItemCaseSensitive(settings, "region") ||
	    !cJSON_GetObjectItemCaseSensitive(settings, "source_width") ||
	    !cJSON_GetObjectItemCaseSensitive(settings, "source_height") ||
	    !cJSON_GetObjectItemCaseSensitive(settings, "source_sha256") ||
	    (count && count->valuedouble != 1))
		return false;

	int number = 1;
	for (const cJSON *edit = edits->child; edit; edit = edit->next, number++) {
		const char *id = json_text(edit, "id");
		const char *label = json_text(edit, "label");
		if (!cJSON_IsObject(edit) || cJSON_GetArraySize(edit) != 3 || !id ||
		    id[0] != '0' + number || id[1] ||
		    !canvas_text_field(edit, "label", 2000, true) || !label ||
		    !nb_str_trim(nb_str_from_cstr(label)).len ||
		    !canvas_edit_region(cJSON_GetObjectItemCaseSensitive(edit, "region")))
			return false;

		for (const cJSON *field = edit->child; field; field = field->next) {
			if (!field->string || (strcmp(field->string, "id") &&
			    strcmp(field->string, "region") && strcmp(field->string, "label")) ||
			    cJSON_GetObjectItemCaseSensitive(edit, field->string) != field)
				return false;
		}
	}

	return true;
}

/* Explicit tasks use selected results as inputs, never implicit generation. */
const char *canvas_task_modality(const char *operation)
{
	if (!operation)
		return NULL;

	if (!strcmp(operation, "agent"))
		return "text";

	if (!strcmp(operation, "extract_audio"))
		return "audio";

	if (!strcmp(operation, "extract_frame"))
		return "image";

	if (!strcmp(operation, "replace_audio") || !strcmp(operation, "mix_audio") ||
	    !strcmp(operation, "add_audio") || !strcmp(operation, "trim_video") ||
	    !strcmp(operation, "merge_video") || !strcmp(operation, "convert_video"))
		return "video";

	return NULL;
}

static bool canvas_creative_settings(const cJSON *settings)
{
	if (!settings)
		return true;

	if (!cJSON_IsObject(settings) || !canvas_text_field(settings, "size", 80, false) ||
	    !canvas_text_field(settings, "duration_source", 205, false) ||
	    !canvas_text_field(settings, "ratio_source", 205, false) ||
	    !canvas_text_field(settings, "ratio", 16, false) ||
	    !canvas_text_field(settings, "model", 127, false) ||
	    !canvas_text_field(settings, "model_key", 63, false) ||
	    !canvas_text_field(settings, "style", 2000, false))
		return false;

	if (cJSON_GetObjectItemCaseSensitive(settings, "model") &&
	    cJSON_GetObjectItemCaseSensitive(settings, "model_key"))
		return false;

	const char *const allowed[] = {
		"duration_source", "ratio_source", "ratio", "start_time", "size", "duration",
		"model", "style", "model_key", "count", "seed", "operation", "region",
		"source_width", "source_height", "source_sha256", "edits"};
	for (const cJSON *value = settings->child; value; value = value->next) {
		bool known = false;
		for (size_t index = 0; index < NB_ARRAY_SIZE(allowed); index++) {
			if (value->string && !strcmp(value->string, allowed[index]))
				known = true;
		}

		if (!known)
			return false;

		for (const cJSON *prior = settings->child; prior != value; prior = prior->next) {
			if (!strcmp(prior->string, value->string))
				return false;
		}
	}

	const cJSON *source_hash_value = cJSON_GetObjectItemCaseSensitive(settings, "source_sha256");
	if (source_hash_value) {
		const char *source_hash = cJSON_GetStringValue(source_hash_value);
		if (!source_hash || strlen(source_hash) != 64)
			return false;

		for (size_t index = 0; index < 64; index++) {
			if (!((source_hash[index] >= '0' && source_hash[index] <= '9') ||
			      (source_hash[index] >= 'a' && source_hash[index] <= 'f')))
				return false;
		}
	}

	const char *const names[] = {"duration", "count", "seed", "source_width", "source_height"};
	const double minimum[] = {1, 1, 0, 1, 1};
	const double maximum[] = {360, 8, 2147483647, 65536, 65536};
	for (size_t index = 0; index < NB_ARRAY_SIZE(names); index++) {
		const cJSON *value = cJSON_GetObjectItemCaseSensitive(settings, names[index]);
		if (value &&
		    (!canvas_number(settings, names[index], minimum[index], maximum[index]) ||
		     (index && floor(value->valuedouble) != value->valuedouble)))
			return false;
	}

	const char *operation = json_text(settings, "operation");
	if (canvas_task_modality(operation)) {
		bool trim = !strcmp(operation, "trim_video");
		bool timed = trim || !strcmp(operation, "extract_frame");
		for (const cJSON *field = settings->child; field; field = field->next) {
			if (!strcmp(field->string, "operation"))
				continue;

			if (timed && !strcmp(field->string, "start_time") &&
			    canvas_number(settings, "start_time", 0, 86400))
				continue;

			if (!trim || strcmp(field->string, "duration"))
				return false;
		}

		return !trim || cJSON_HasObjectItem(settings, "duration");
	}

	if (cJSON_GetObjectItemCaseSensitive(settings, "operation") &&
	    (!operation || (strcmp(operation, "generate") && strcmp(operation, "inpaint") &&
			    strcmp(operation, "expand") && strcmp(operation, "remove_background") &&
			    strcmp(operation, "crop") && strcmp(operation, "depth"))))
		return false;

	if (cJSON_GetObjectItemCaseSensitive(settings, "start_time") &&
	    (!operation || strcmp(operation, "depth") ||
	     !canvas_number(settings, "start_time", 0, 86400)))
		return false;

	if (operation && !strcmp(operation, "depth")) {
		const char *size = json_text(settings, "size");
		if (!size || (strcmp(size, "480p") && strcmp(size, "720p")))
			return false;

		for (const cJSON *item = settings->child; item; item = item->next) {
			const char *key = item->string;
			if (strcmp(key, "operation") && strcmp(key, "start_time") &&
			    strcmp(key, "size") && strcmp(key, "duration") &&
			    (strcmp(key, "count") || item->valuedouble != 1))
				return false;
		}
	}

	const cJSON *region = cJSON_GetObjectItemCaseSensitive(settings, "region");
	if (region) {
		if (!canvas_number(region, "x", 0, 100) || !canvas_number(region, "y", 0, 100) ||
		    !canvas_number(region, "width", 0.001, 100) ||
		    !canvas_number(region, "height", 0.001, 100))
			return false;

		double right =
			cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "x")) +
			cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "width"));
		double bottom =
			cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "y")) +
			cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(region, "height"));
		if (right > 100.001 || bottom > 100.001)
			return false;
	}

	return canvas_numbered_edits(settings);
}

int canvas_document_validate(const cJSON *document)
{
	const char *format = json_text(document, "format");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(document, "settings");
	if (!format || strcmp(format, "morph.canvas") ||
	    !canvas_number(document, "version", 1, 1) || !cJSON_IsArray(items) ||
	    cJSON_GetArraySize(items) > FCGI_CANVAS_ITEM_LIMIT ||
	    canvas_document_object_count(items) > FCGI_CANVAS_OBJECT_LIMIT ||
	    (settings && (!cJSON_IsObject(settings) || !canvas_optional_bool(settings, "snap") ||
			  !canvas_optional_bool(settings, "autoCollect"))))
		return NB_ERR_INVAL;

	int assets = 0;
	for (const cJSON *item = items->child; item; item = item->next) {
		const char *id = json_text(item, "id");
		const char *kind = json_text(item, "kind");
		if (!id || !*id || strlen(id) > 200 || !kind || !canvas_item_metadata(item) ||
		    (strcmp(kind, "file") && strcmp(kind, "note") && strcmp(kind, "frame") &&
		     strcmp(kind, "generation")) ||
		    !canvas_number(item, "x", -100000, 100000) ||
		    !canvas_number(item, "y", -100000, 100000) ||
		    !canvas_number(item, "width", 160, 2400) ||
		    !canvas_number(item, "height", 120, 2400))
			return NB_ERR_INVAL;

		for (const cJSON *prior = items->child; prior != item; prior = prior->next) {
			if (!strcmp(id, json_text(prior, "id")))
				return NB_ERR_INVAL;
		}

		if (!strcmp(kind, "note") && !canvas_text_field(item, "text", 20000, true))
			return NB_ERR_INVAL;

		if (!strcmp(kind, "file")) {
			if (++assets > FCGI_CANVAS_ASSET_LIMIT)
				return NB_ERR_RANGE;

			const cJSON *file = cJSON_GetObjectItemCaseSensitive(item, "file");
			const char *root = json_text(file, "root");
			const char *path = json_text(file, "path");
			const char *name = json_text(file, "name");
			const char *mime = json_text(file, "mime");
			const char *file_type = json_text(file, "type");
			const cJSON *generation =
				cJSON_GetObjectItemCaseSensitive(file, "generation");
			if (!canvas_optional_bool(item, "pinned") ||
			    !root || (strcmp(root, "workspace") && strcmp(root, "output")) ||
			    !path || strlen(path) > 4096 || !name || strlen(name) > 16384 ||
			    !mime || strlen(mime) > 800 || !file_type ||
			    strcmp(file_type, "file") ||
			    !canvas_number(file, "size_bytes", 0, 1e18) ||
			    !canvas_number(file, "modified_at", -1e18, 1e18))
				return NB_ERR_INVAL;

			if (!canvas_text_field(file, "name", 4096, true) ||
			    !canvas_text_field(file, "mime", 200, true) ||
			    !canvas_text_field(file, "version", 3000000, false) ||
			    !canvas_text_field(file, "artifact", 200, false) ||
			    (generation &&
			     (!cJSON_IsObject(generation) ||
			      !canvas_text_field(generation, "prompt", 20000, false) ||
			      !canvas_text_field(generation, "tool", 3000000, false) ||
			      !canvas_text_field(generation, "turn_id", 3000000, false))))
				return NB_ERR_INVAL;
		}

		if (!strcmp(kind, "frame") && !canvas_text_field(item, "title", 200, true))
			return NB_ERR_INVAL;

		if (!strcmp(kind, "generation")) {
			const char *modality = json_text(item, "modality");
			const char *prompt = json_text(item, "prompt");
			if (!modality || !prompt ||
			    !canvas_text_field(item, "prompt", 20000, true) ||
			    !canvas_generation_metadata(item) ||
			    (strcmp(modality, "text") && strcmp(modality, "image") &&
			     strcmp(modality, "video") && strcmp(modality, "audio")))
				return NB_ERR_INVAL;

			const cJSON *parameters =
				cJSON_GetObjectItemCaseSensitive(item, "settings");
			const char *operation = json_text(parameters, "operation");
			const char *task = canvas_task_modality(operation);
			if (!canvas_creative_settings(parameters) || (task && strcmp(task, modality)) ||
			    (operation && !strcmp(operation, "depth") && strcmp(modality, "video")) ||
			    (cJSON_GetObjectItemCaseSensitive(parameters, "edits") &&
			     strcmp(modality, "image")))
				return NB_ERR_INVAL;
		}
	}

	return canvas_graph_validate(document, items);
}

bool canvas_document_references_retained(const cJSON *before, const cJSON *after)
{
	const cJSON *original = cJSON_GetObjectItemCaseSensitive(before, "items");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(after, "items");
	for (const cJSON *item = items->child; item; item = item->next) {
		const cJSON *file = cJSON_GetObjectItemCaseSensitive(item, "file");
		if (!file)
			continue;

		bool found = false;
		for (const cJSON *prior = original ? original->child : NULL; prior;
		     prior = prior->next) {
			const cJSON *reference = cJSON_GetObjectItemCaseSensitive(prior, "file");
			if (reference && cJSON_Compare(file, reference, 1))
				found = true;
		}

		if (!found)
			return false;
	}

	return true;
}

/* Check the completed batch, so deleting all users of a file in the same edit
 * is order independent. Compare with the previous board to allow legacy boards
 * with missing records to be repaired incrementally. */
static int canvas_history_check(const cJSON *before, const cJSON *after)
{
	const cJSON *original = cJSON_GetObjectItemCaseSensitive(before, "items");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(after, "items");
	nb_map *remaining NB_CLEANUP(nb_map_cleanup) = nb_map_new();
	if (!remaining)
		return NB_ERR_NOMEM;

	for (cJSON *item = items->child; item; item = item->next) {
		if (!nb_map_put_cstr(remaining, json_text(item, "id"), item, NULL))
			return NB_ERR_NOMEM;
	}

	for (const cJSON *prior = original ? original->child : NULL; prior; prior = prior->next) {
		const char *id = json_text(prior, "id");
		const cJSON *item = id ? nb_map_get_cstr(remaining, id) : NULL;
		const char *kind = json_text(item, "kind");
		if ((!kind || strcmp(kind, "file")) && canvas_output_owner_borrow(items, prior))
			return MORPH_ERR_CANVAS_OUTPUT_IN_USE;

		const cJSON *versions = cJSON_GetObjectItemCaseSensitive(prior, "versions");
		if (kind && !strcmp(kind, "generation") && cJSON_GetArraySize(versions) &&
		    !cJSON_GetObjectItemCaseSensitive(item, "versions"))
			return NB_ERR_STALE;
	}

	return NB_OK;
}

int orm_fcgi_canvas_write(struct session_store *store, const char *session, const char *actor,
			const char *expected, const char *text, struct fcgi_canvas_board *out)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_ParseWithOpts(text, NULL, 1);
	int rc = canvas_document_validate(document);
	if (!rc)
		rc = canvas_board_get(store, session, actor, &board);

	if (rc)
		return rc;

	if (!strcmp(board.role, "viewer"))
		return NB_ERR_NOT_PERMITTED;

	if (!expected || strcmp(expected, board.revision))
		return NB_ERR_AGAIN;

	cJSON *before NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
	if (!before)
		return NB_ERR_NOMEM;

	rc = canvas_history_check(before, document);
	if (rc)
		return rc;

	if (strcmp(board.role, "owner")) {
		if (!canvas_document_references_retained(before, document))
			return NB_ERR_NOT_PERMITTED;
	}

	rc = canvas_history_record(store, session, actor, board.revision, board.document);
	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	if (rc)
		return rc;

	int64_t now = fcgi_store_now();
	bool has_content = canvas_document_has_content(document);
	if (!strcmp(expected, "0")) {
		const struct orm_fcgi_canvas_nodes_row row = {
			.id = nb_str_from_cstr(board.id),
			.session_id = nb_str_from_cstr(session),
			.kind = NB_STR_LIT("canvas_board"),
			.missing_parent_id = true,
			.missing_content_ref = true,
			.meta = nb_str_from_cstr(text),
			.has_content = has_content,
			.created_at = now,
			.updated_at = now,
		};
		rc = orm_insert_row(&scope, &orm_fcgi_canvas_nodes, &row, NULL, NULL);
	} else {
		const struct norm_assignment assignments[] = {
			{.column = norm_col(&orm_fcgi_canvas_nodes, 9), .value = orm_string(text)},
			{.column = norm_col(&orm_fcgi_canvas_nodes, 11), .value = norm_i64(now)},
			{.column = norm_col(&orm_fcgi_canvas_nodes, 12),
			 .value = norm_bool(has_content)},
		};
		const struct norm_expr predicates[] = {
			norm_eq(norm_col(&orm_fcgi_canvas_nodes, 0), orm_string(board.id)),
			norm_eq(norm_col(&orm_fcgi_canvas_nodes, 9), orm_string(board.document)),
		};
		struct norm_write_result result = {0};
		rc = orm_update_rows(&scope, &orm_fcgi_canvas_nodes, assignments,
				     NB_ARRAY_SIZE(assignments),
				     norm_and(predicates, NB_ARRAY_SIZE(predicates)), &result);
		if (!rc && !result.affected_rows)
			rc = NB_ERR_AGAIN;
	}

	return rc ? rc : canvas_board_get(store, session, actor, out);
}

int canvas_board_put(struct session_store *store, const char *session, const char *actor,
		     const char *expected, const char *document, struct fcgi_canvas_board *out)
{
	struct fcgi_canvas_board result NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	if (!store || !session || !actor || !document || !out || out->document ||
	    strlen(document) > FCGI_CANVAS_BYTES_LIMIT)
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	if (!rc)
		rc = fcgi_store_transaction_end(
			store, orm_fcgi_canvas_write(store, session, actor, expected, document, &result));

	if (rc)
		return rc;

	*out = result;
	result.document = NULL;
	return NB_OK;
}

static bool canvas_json_attach(cJSON *parent, const char *key, cJSON **item)
{
	if (!*item || !(key ? cJSON_AddItemToObject(parent, key, *item)
			    : cJSON_AddItemToArray(parent, *item)))
		return false;

	*item = NULL;
	return true;
}

static cJSON *canvas_auxiliary(const struct norm_rows *rows, const char *kind)
{
	cJSON *items NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!items)
		return NULL;

	for (size_t i = 0; i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_canvas_nodes_row *row = norm_rows_at(rows, i);
		if (strcmp(row->kind.ptr, kind) || row->missing_meta)
			continue;

		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(row->meta.ptr);
		if (item && !canvas_json_attach(items, NULL, &item))
			return NULL;
	}

	cJSON *result = items;
	items = NULL;
	return result;
}

static int canvas_snapshot_read(struct session_store *store, const char *session, const char *actor,
			  char **out)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!out || *out)
		return NB_ERR_INVAL;

	int rc = canvas_board_get(store, session, actor, &board);
	if (!rc)
		rc = canvas_rows(store, session, &rows);

	if (rc)
		return rc;

	int64_t sequence = 0;
	rc = orm_fcgi_canvas_sequence(store, session, &sequence);
	if (rc)
		return rc;

	cJSON *nodes = json ? cJSON_AddArrayToObject(json, "nodes") : NULL;
	cJSON *node NB_CLEANUP(cJSON_DeleteOwner) = nodes ? cJSON_CreateObject() : NULL;
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
	cJSON *members NB_CLEANUP(cJSON_DeleteOwner) = canvas_auxiliary(rows, "canvas_member");
	cJSON *comments NB_CLEANUP(cJSON_DeleteOwner) = canvas_auxiliary(rows, "canvas_comment");
	if (!node || !cJSON_AddStringToObject(node, "id", board.id) ||
	    !cJSON_AddBoolToObject(json, "workflow_api", true) ||
	    !cJSON_AddBoolToObject(json, "operation_api", true) ||
	    !cJSON_AddNumberToObject(json, "seq", (double)sequence) ||
	    !cJSON_AddStringToObject(node, "revision", board.revision) ||
	    !canvas_json_attach(node, "meta", &document) ||
	    !canvas_json_attach(nodes, NULL, &node) ||
	    !cJSON_AddStringToObject(json, "owner_id", board.owner) ||
	    !cJSON_AddStringToObject(json, "role", board.role) ||
	    !canvas_json_attach(json, "members", &members) ||
	    !canvas_json_attach(json, "comments", &comments))
		return NB_ERR_NOMEM;

	*out = cJSON_PrintUnformatted(json);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int canvas_board_snapshot(struct session_store *store, const char *session, const char *actor,
			  char **out)
{
	char *snapshot NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (!store || !out || *out)
		return NB_ERR_INVAL;

	/* Read the cursor, document and grants from the same snapshot. */
	int rc = orm_write_begin(&store->db, NORM_SQLITE_DEFERRED);
	if (!rc)
		rc = orm_write_finish(&store->db,
				      canvas_snapshot_read(store, session, actor, &snapshot));

	if (!rc)
		*out = nb_charp_steal(&snapshot);

	return rc;
}

static int canvas_aux_put(struct session_store *store, const char *session, const char *id,
			  const char *kind, const char *parent, const char *actor, cJSON *meta)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	char *text NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(meta);
	if (!text)
		return NB_ERR_NOMEM;

	int rc = orm_scope_begin(&store->db, &scope);
	const struct orm_fcgi_canvas_nodes_row row = {
		.id = nb_str_from_cstr(id),
		.session_id = nb_str_from_cstr(session),
		.kind = nb_str_from_cstr(kind),
		.parent_id = nb_str_from_cstr(parent),
		.content_ref = nb_str_from_cstr(actor),
		.meta = nb_str_from_cstr(text),
		.created_at = fcgi_store_now(),
		.updated_at = fcgi_store_now(),
	};
	const size_t keys[] = {0};
	const struct norm_assignment changes[] = {
		{.column = norm_col(&orm_fcgi_canvas_nodes, 2), .value = orm_string(parent)},
		{.column = norm_col(&orm_fcgi_canvas_nodes, 9), .value = orm_string(text)},
	};
	const struct norm_conflict conflict = {
		.action = NORM_CONFLICT_UPDATE,
		.fields = keys,
		.field_count = 1,
		.set = changes,
		.set_count = NB_ARRAY_SIZE(changes),
	};
	const struct norm_insert_options options = {.conflict = &conflict};
	return rc ? rc : orm_insert_row(&scope, &orm_fcgi_canvas_nodes, &row, &options, NULL);
}

static int canvas_aux_limit(struct session_store *store, const char *session, const char *kind,
			    const char *existing, size_t limit)
{
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	int rc = canvas_rows(store, session, &rows);
	if (rc)
		return rc;

	size_t count = 0;
	for (size_t i = 0; i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_canvas_nodes_row *row = norm_rows_at(rows, i);
		if (existing && !strcmp(row->id.ptr, existing))
			return NB_OK;

		if (!strcmp(row->kind.ptr, kind))
			count++;
	}

	return count < limit ? NB_OK : NB_ERR_RANGE;
}

static int canvas_members_write(struct session_store *store, const char *session, const char *actor,
				const char *username, const char *role)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!username || !*username || !role ||
	    (strcmp(role, "editor") && strcmp(role, "viewer") && strcmp(role, "remove")))
		return NB_ERR_INVAL;

	int rc = canvas_board_get(store, session, actor, &board);
	if (!rc && strcmp(board.role, "owner"))
		rc = NB_ERR_NOT_PERMITTED;

	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_users, 2), orm_string(username)),
	};
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_users, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_users_row *user = norm_rows_at(rows, 0);
	if (!user || user->disabled)
		return NB_ERR_NOT_FOUND;

	if (!strcmp(user->user_id.ptr, board.owner))
		return NB_ERR_NOT_PERMITTED;

	char id[40];
	rc = canvas_key(session, user->user_id.ptr, id);
	if (!rc && !strcmp(role, "remove"))
		return orm_delete_rows(&scope, &orm_fcgi_canvas_nodes,
				       norm_eq(norm_col(&orm_fcgi_canvas_nodes, 0), orm_string(id)),
				       NULL);

	if (rc)
		return rc;

	rc = canvas_aux_limit(store, session, "canvas_member", id, 64);
	if (rc)
		return rc;

	/* A new or changed grant must not expose the earlier editing log. */
	int64_t sequence = 0;
	rc = orm_fcgi_canvas_sequence(store, session, &sequence);
	if (rc)
		return rc;

	if (!meta || !cJSON_AddNumberToObject(meta, "since_seq", (double)sequence) ||
	    !cJSON_AddStringToObject(meta, "user_id", user->user_id.ptr) ||
	    !cJSON_AddStringToObject(meta, "username", user->username.ptr) ||
	    !cJSON_AddStringToObject(meta, "role", role))
		return NB_ERR_NOMEM;

	return canvas_aux_put(store, session, id, "canvas_member", role, user->user_id.ptr, meta);
}

int canvas_board_members(struct session_store *store, const char *session, const char *actor,
			 const char *username, const char *role)
{
	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(
			    store, canvas_members_write(store, session, actor, username, role));
}

static int canvas_comment_write(struct session_store *store, const char *session, const char *actor,
				const char *item, const char *text)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct fcgi_user author = {0};
	cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	nb_buf random NB_CLEANUP(nb_buf_destroy) = {0};
	if (!item || strlen(item) > 200 || !text || !*text || strlen(text) > 8000)
		return NB_ERR_INVAL;

	int rc = canvas_board_get(store, session, actor, &board);
	if (!rc)
		rc = store_user_get_active(store, actor, &author);

	if (!rc)
		rc = nb_random_hex(&random, 16, NULL);

	if (!rc)
		rc = canvas_aux_limit(store, session, "canvas_comment", NULL, 500);

	if (rc)
		return rc;

	if (*item) {
		cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
		if (canvas_item_index(cJSON_GetObjectItemCaseSensitive(document, "items"), item) <
		    0)
			return NB_ERR_NOT_FOUND;
	}

	if (!meta || !cJSON_AddStringToObject(meta, "id", nb_buf_cstr(&random)) ||
	    !cJSON_AddStringToObject(meta, "item_id", item) ||
	    !cJSON_AddStringToObject(meta, "text", text) ||
	    !cJSON_AddStringToObject(meta, "author", author.username) ||
	    !cJSON_AddNumberToObject(meta, "created_at", (double)fcgi_store_now()))
		return NB_ERR_NOMEM;

	return canvas_aux_put(store, session, nb_buf_cstr(&random), "canvas_comment", item, actor,
			      meta);
}

int canvas_board_comment(struct session_store *store, const char *session, const char *actor,
			 const char *item, const char *text)
{
	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(
			    store, canvas_comment_write(store, session, actor, item, text));
}

int canvas_board_shared(struct session_store *store, const char *actor, char **out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_canvas_nodes, 3), orm_string("canvas_member")),
		norm_eq(norm_col(&orm_fcgi_canvas_nodes, 8), orm_string(actor)),
	};
	const struct norm_select_query query = {
		.where = norm_and(predicates, NB_ARRAY_SIZE(predicates)),
		.max_rows = 500,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_canvas_nodes, &query, &rows);

	if (rc)
		return rc;

	cJSON *items = json ? cJSON_AddArrayToObject(json, "items") : NULL;
	if (!items)
		return NB_ERR_NOMEM;

	for (size_t i = 0; i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_canvas_nodes_row *row = norm_rows_at(rows, i);
		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!item || !cJSON_AddStringToObject(item, "id", row->session_id.ptr) ||
		    !cJSON_AddStringToObject(item, "role", row->parent_id.ptr) ||
		    !canvas_json_attach(items, NULL, &item))
			return NB_ERR_NOMEM;
	}

	*out = cJSON_PrintUnformatted(json);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int canvas_board_file(struct session_store *store, const char *session, const char *actor,
		      const char *item, char owner[64], char root[16], char **path)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(store, session, actor, &board);
	if (rc)
		return rc;

	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(board.document);
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	for (const cJSON *entry = items ? items->child : NULL; entry; entry = entry->next) {
		const char *id = json_text(entry, "id");
		const cJSON *file = cJSON_GetObjectItemCaseSensitive(entry, "file");
		if (!id || strcmp(id, item) || !file)
			continue;

		const char *file_root = json_text(file, "root");
		const char *file_path = json_text(file, "path");
		if (!file_root || !file_path)
			return NB_ERR_NOT_FOUND;

		rc = nb_str_copy_to(nb_str_from_cstr(board.owner), owner, 64);
		if (!rc)
			rc = nb_str_copy_to(nb_str_from_cstr(file_root), root, 16);

		if (!rc) {
			*path = strdup(file_path);
			rc = *path ? NB_OK : NB_ERR_NOMEM;
		}

		return rc;
	}

	return NB_ERR_NOT_FOUND;
}

static int canvas_command_key(const char *session, const char *actor, const char *request,
			      char out[65])
{
	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	if (!session || !actor || !request || !*request || strlen(request) > 100 ||
	    nb_utf8_validate(nb_str_from_cstr(request), NULL) != NB_UTF8_OK)
		return NB_ERR_INVAL;

	if (!nb_buf_printf(&key, "%s:%s:%s", session, actor, request))
		return NB_ERR_NOMEM;

	return orm_fcgi_canvas_digest(nb_buf_cstr(&key), out);
}

static int canvas_command_rows(struct session_store *store, const char *key, struct norm_rows **out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	const struct norm_select_query query = {
	    .where = norm_eq(norm_col(&orm_fcgi_canvas_command, 0), orm_string(key)),
	    .max_bytes = 8U * 1024U * 1024U,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc : orm_select_rows(&scope, &orm_fcgi_canvas_command, &query, out);
}

int canvas_command_replay(struct session_store *store, const char *session, const char *actor,
			  const char *request_id, const char *request_json, char **out)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	char key[65];
	if (!out || *out || !request_json)
		return NB_ERR_INVAL;

	int rc = canvas_command_key(session, actor, request_id, key);
	if (!rc)
		rc = canvas_board_get(store, session, actor, &board);

	if (!rc && !strcmp(board.role, "viewer"))
		rc = NB_ERR_NOT_PERMITTED;

	if (!rc)
		rc = canvas_command_rows(store, key, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_canvas_command_row *row = norm_rows_at(rows, 0);
	if (!row)
		return NB_OK;

	cJSON *prior NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(row->request_json.ptr);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(request_json);
	if (!prior || !request)
		return NB_ERR_INVAL;

	if (!cJSON_Compare(prior, request, 1))
		return NB_ERR_EXISTS;

	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(row->response_json.ptr);
	if (!response)
		return NB_ERR_STATE;

	cJSON_DeleteItemFromObjectCaseSensitive(response, "replayed");
	if (!cJSON_AddBoolToObject(response, "replayed", 1) ||
	    !cJSON_AddStringToObject(response, "current_revision", board.revision))
		return NB_ERR_NOMEM;

	*out = cJSON_PrintUnformatted(response);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

static int canvas_command_prune(struct session_store *store, const char *session, const char *key)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const size_t fields[] = {0, 7};
	const struct norm_order order[] = {
	    {.column = norm_col(&orm_fcgi_canvas_command, 7), .direction = NORM_DESC},
	    {.column = norm_col(&orm_fcgi_canvas_command, 0), .direction = NORM_DESC},
	};
	const struct norm_select_query query = {
	    .where = norm_eq(norm_col(&orm_fcgi_canvas_command, 1), orm_string(session)),
	    .fields = fields,
	    .field_count = NB_ARRAY_SIZE(fields),
	    .order = order,
	    .order_count = NB_ARRAY_SIZE(order),
	    .max_rows = 32,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_canvas_command, &query, &rows);

	size_t retained = 1;
	for (size_t index = 0; !rc && index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_canvas_command_row *row = norm_rows_at(rows, index);
		if (!strcmp(row->id.ptr, key))
			continue;

		if (retained++ < 16)
			continue;

		rc = orm_delete_rows(
		    &scope, &orm_fcgi_canvas_command,
		    norm_eq(norm_col(&orm_fcgi_canvas_command, 0), norm_text(row->id)), NULL);
	}

	return rc;
}

static int canvas_command_time(struct session_store *store, const char *session, int64_t *out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const size_t fields[] = {7};
	const struct norm_order order = {
	    .column = norm_col(&orm_fcgi_canvas_command, 7),
	    .direction = NORM_DESC,
	};
	const struct norm_select_query query = {
	    .where = norm_eq(norm_col(&orm_fcgi_canvas_command, 1), orm_string(session)),
	    .fields = fields,
	    .field_count = 1,
	    .order = &order,
	    .order_count = 1,
	    .max_rows = 1,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_canvas_command, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_canvas_command_row *prior = norm_rows_at(rows, 0);
	if (prior && prior->created_at == INT64_MAX)
		return NB_ERR_RANGE;

	*out = nb_time_now_ms();
	if (prior && prior->created_at >= *out)
		*out = prior->created_at + 1;

	return NB_OK;
}

static int canvas_command_write(struct session_store *store, const char *session, const char *actor,
				const char *request_id, const char *request_json,
				const char *expected, const char *document, const cJSON *changes,
				char **out)
{
	int rc = canvas_command_replay(store, session, actor, request_id, request_json, out);
	if (rc || *out)
		return rc;

	struct fcgi_canvas_board before NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct fcgi_canvas_board after NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	char key[65];
	rc = canvas_command_key(session, actor, request_id, key);
	if (!rc)
		rc = canvas_board_get(store, session, actor, &before);

	if (!rc)
		rc = orm_fcgi_canvas_write(store, session, actor, expected, document, &after);

	if (rc)
		return rc;

	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *results NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(changes, 1);
	if (!response || !results || !cJSON_AddStringToObject(response, "request_id", request_id) ||
	    !cJSON_AddStringToObject(response, "revision", after.revision) ||
	    !cJSON_AddBoolToObject(response, "replayed", 0) ||
	    !cJSON_AddItemToObject(response, "changes", results))
		return NB_ERR_NOMEM;

	results = NULL;
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(response);
	if (!json)
		return NB_ERR_NOMEM;

	int64_t sequence = 0;
	rc = canvas_command_time(store, session, &sequence);
	if (rc)
		return rc;

	const struct orm_fcgi_canvas_command_row row = {
	    .id = nb_str_from_cstr(key),
	    .session_id = nb_str_from_cstr(session),
	    .actor_id = nb_str_from_cstr(actor),
	    .request_json = nb_str_from_cstr(request_json),
	    .before_document = nb_str_from_cstr(before.document),
	    .after_revision = nb_str_from_cstr(after.revision),
	    .response_json = nb_str_from_cstr(json),
	    .created_at = sequence,
	};
	rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_insert_row(&scope, &orm_fcgi_canvas_command, &row, NULL, NULL);

	if (!rc)
		rc = canvas_command_prune(store, session, key);

	if (rc)
		return rc;

	*out = nb_charp_steal(&json);
	return NB_OK;
}

int canvas_command_commit(struct session_store *store, const char *session, const char *actor,
			  const char *request_id, const char *request_json, const char *expected,
			  const char *document, const cJSON *changes, char **out)
{
	char *response NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (!store || !out || *out || !document || strlen(document) > FCGI_CANVAS_BYTES_LIMIT ||
	    !cJSON_IsArray(changes))
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	if (!rc)
		rc = fcgi_store_transaction_end(
		    store, canvas_command_write(store, session, actor, request_id, request_json,
						expected, document, changes, &response));

	if (rc)
		return rc;

	*out = nb_charp_steal(&response);
	return NB_OK;
}

int canvas_command_undo_document(struct session_store *store, const char *session,
				 const char *actor, const char *request_id, const char *expected,
				 char **out)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	char key[65];
	if (!out || *out || !expected)
		return NB_ERR_INVAL;

	int rc = canvas_command_key(session, actor, request_id, key);
	if (!rc)
		rc = canvas_board_get(store, session, actor, &board);

	if (!rc && (!strcmp(board.role, "viewer") || strcmp(board.revision, expected)))
		rc = !strcmp(board.role, "viewer") ? NB_ERR_NOT_PERMITTED : NB_ERR_AGAIN;

	if (!rc)
		rc = canvas_command_rows(store, key, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_canvas_command_row *row = norm_rows_at(rows, 0);
	if (!row)
		return NB_ERR_NOT_FOUND;

	if (strcmp(row->after_revision.ptr, expected))
		return NB_ERR_AGAIN;

	*out = orm_text_copy(row->before_document);
	return *out ? NB_OK : NB_ERR_NOMEM;
}
