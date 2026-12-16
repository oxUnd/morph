#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_canvas_internal.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include <nb/encoding.h>
#include <nb/hash.h>
#include <nb/random.h>
#include <nb/str.h>
#include <nb/time.h>

static const char *resource_text(const cJSON *value, const char *key)
{
	return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, key));
}

static bool resource_kind(const char *kind)
{
	return kind && (!strcmp(kind, "run") || !strcmp(kind, "template") ||
			!strcmp(kind, "history") || !strcmp(kind, "presence"));
}

static int resource_rows(struct session_store *store, const char *session, const char *actor,
			 const char *kind, const char *id, struct norm_rows **out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_canvas_resource, 3), orm_string(kind)),
		norm_eq(norm_col(&orm_fcgi_canvas_resource, 1), orm_string(session)),
		norm_eq(norm_col(&orm_fcgi_canvas_resource, 0), orm_string(id)),
	};
	const struct norm_expr run_kinds[] = {
		norm_eq(norm_col(&orm_fcgi_canvas_resource, 3), orm_string("run")),
		norm_eq(norm_col(&orm_fcgi_canvas_resource, 3), orm_string("run.active")),
	};
	if (!strcmp(kind, "run"))
		predicates[0] =
			session ? norm_or(run_kinds, NB_ARRAY_SIZE(run_kinds)) : run_kinds[1];

	const struct norm_expr personal[] = {
		predicates[1],
		norm_eq(norm_col(&orm_fcgi_canvas_resource, 2), orm_string(actor)),
	};
	if (actor && !strcmp(kind, "template"))
		predicates[1] = norm_or(personal, NB_ARRAY_SIZE(personal));

	const struct norm_order order[] = {
		{.column = norm_col(&orm_fcgi_canvas_resource, 7),
		 .direction = session ? NORM_DESC : NORM_ASC},
		{.column = norm_col(&orm_fcgi_canvas_resource, 0),
		 .direction = session ? NORM_DESC : NORM_ASC},
	};
	const struct norm_select_query query = {
		.where = norm_and(predicates, id ? 3 : session ? 2 : 1),
		.order = order,
		.order_count = NB_ARRAY_SIZE(order),
		.has_limit = session == NULL,
		.limit = session ? 0 : 8,
		.max_rows = 1024,
		.max_bytes = 256U * 1024U * 1024U,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc : orm_select_rows(&scope, &orm_fcgi_canvas_resource, &query, out);
}

static cJSON *resource_json(const struct orm_fcgi_canvas_resource_row *row, bool content)
{
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(row->value_json.ptr);
	if (!json || !value || !cJSON_AddStringToObject(json, "id", row->id.ptr) ||
	    !cJSON_AddStringToObject(json, "session_id", row->session_id.ptr) ||
	    !cJSON_AddStringToObject(json, "author", row->actor_id.ptr) ||
	    !cJSON_AddStringToObject(json, "revision", row->revision.ptr) ||
	    !cJSON_AddNumberToObject(json, "updated_at", (double)row->updated_at))
		return NULL;

	if (content) {
		if (!cJSON_AddItemToObject(json, "value", value))
			return NULL;

		value = NULL;
	} else {
		const char *name = resource_text(value, "name");
		if (name && !cJSON_AddStringToObject(json, "name", name))
			return NULL;
	}

	cJSON *result = json;
	json = NULL;
	return result;
}

static int resource_list(struct session_store *store, const char *session, const char *actor,
			 const char *kind, bool active, char **out)
{
	if (!store || !session || !actor || !resource_kind(kind) || !out || *out)
		return NB_ERR_INVAL;

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	int rc = canvas_board_get(store, session, actor, &board);
	if (!rc && ((!strcmp(kind, "run") && strcmp(board.role, "owner")) ||
		    (!strcmp(kind, "history") && !strcmp(board.role, "viewer"))))
		rc = NB_ERR_NOT_PERMITTED;

	if (!rc)
		rc = resource_rows(store, session, actor, active ? "run.active" : kind, NULL, &rows);

	if (rc)
		return rc;

	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = json ? cJSON_AddArrayToObject(json, "items") : NULL;
	if (!items)
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_canvas_resource_row *row = norm_rows_at(rows, index);
		if (!strcmp(kind, "template") && strcmp(row->actor_id.ptr, actor)) {
			cJSON *value NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_Parse(row->value_json.ptr);
			const char *visibility = resource_text(value, "visibility");
			if (!visibility || strcmp(visibility, "board"))
				continue;
		}

		if (!strcmp(kind, "presence") && nb_time_now_ms() - row->updated_at > 30000)
			continue;

		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) =
			resource_json(row, !strcmp(kind, "presence") || !strcmp(kind, "run"));
		if (!item || !cJSON_AddItemToArray(items, item))
			return NB_ERR_NOMEM;

		item = NULL;
	}

	*out = cJSON_PrintUnformatted(json);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int canvas_resource_list(struct session_store *store, const char *session, const char *actor,
			 const char *kind, char **out)
{
	return resource_list(store, session, actor, kind, false, out);
}

int canvas_active_runs(struct session_store *store, const char *session, const char *actor,
		       char **out)
{
	return resource_list(store, session, actor, "run", true, out);
}

static int template_confine(cJSON *record, const char *owner)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(record, "value");
	const char *source_owner = resource_text(value, "file_owner");
	if (source_owner && !strcmp(source_owner, owner))
		return NB_OK;

	cJSON *document = cJSON_GetObjectItemCaseSensitive(value, "document");
	cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	cJSON *removed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!removed)
		return NB_ERR_NOMEM;

	for (cJSON *item = items ? items->child : NULL; item;) {
		cJSON *next = item->next;
		const char *kind = resource_text(item, "kind");
		if (kind && !strcmp(kind, "file")) {
			if (!cJSON_AddBoolToObject(removed, resource_text(item, "id"), true))
				return NB_ERR_NOMEM;

			cJSON_DetachItemViaPointer(items, item);
			cJSON_Delete(item);
		} else if (kind && !strcmp(kind, "generation")) {
			const char *const fields[] = {
				"versions",	 "output_ids",	"output_text", "active_version",
				"final_version", "fingerprint", "run_turn_id", "status"};
			for (size_t index = 0; index < NB_ARRAY_SIZE(fields); index++)
				cJSON_DeleteItemFromObjectCaseSensitive(item, fields[index]);

			if (!cJSON_AddStringToObject(item, "status", "stale"))
				return NB_ERR_NOMEM;
		}

		item = next;
	}

	cJSON *edges = cJSON_GetObjectItemCaseSensitive(document, "edges");
	for (cJSON *edge = edges ? edges->child : NULL; edge;) {
		cJSON *next = edge->next;
		if (cJSON_GetObjectItemCaseSensitive(removed, resource_text(edge, "source")) ||
		    cJSON_GetObjectItemCaseSensitive(removed, resource_text(edge, "target"))) {
			cJSON_DetachItemViaPointer(edges, edge);
			cJSON_Delete(edge);
		}

		edge = next;
	}

	return cJSON_AddBoolToObject(value, "references_cleared", true) ? NB_OK : NB_ERR_NOMEM;
}

int canvas_resource_get(struct session_store *store, const char *session, const char *actor,
			const char *kind, const char *id, char **out)
{
	if (!id || !*id || !out || *out || !resource_kind(kind))
		return NB_ERR_INVAL;

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	int rc = canvas_board_get(store, session, actor, &board);
	if (!rc && ((!strcmp(kind, "run") && strcmp(board.role, "owner")) ||
		    (!strcmp(kind, "history") && !strcmp(board.role, "viewer"))))
		rc = NB_ERR_NOT_PERMITTED;

	if (!rc)
		rc = resource_rows(store, session, actor, kind, id, &rows);

	if (rc)
		return rc;

	for (size_t index = 0; index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_canvas_resource_row *row = norm_rows_at(rows, index);
		if (strcmp(row->id.ptr, id))
			continue;

		if (!strcmp(kind, "template") && strcmp(row->actor_id.ptr, actor)) {
			cJSON *value NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_Parse(row->value_json.ptr);
			const char *visibility = resource_text(value, "visibility");
			if (!visibility || strcmp(visibility, "board"))
				return NB_ERR_NOT_PERMITTED;
		}

		cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = resource_json(row, true);
		if (!json)
			return NB_ERR_NOMEM;

		if (!strcmp(kind, "template")) {
			rc = template_confine(json, board.owner);
			if (rc)
				return rc;
		}

		*out = cJSON_PrintUnformatted(json);
		return *out ? NB_OK : NB_ERR_NOMEM;
	}

	return NB_ERR_NOT_FOUND;
}

static int resource_write(struct session_store *store, const char *session, const char *actor,
			  const char *kind, const char *id, const char *expected,
			  const cJSON *value, bool remove, char **out)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	int rc = canvas_board_get(store, session, actor, &board);
	if (rc)
		return rc;

	if (strcmp(kind, "presence") && (!strcmp(board.role, "viewer") ||
					 (!strcmp(kind, "run") && strcmp(board.role, "owner"))))
		return NB_ERR_NOT_PERMITTED;

	rc = resource_rows(store, session, actor, kind, NULL, &rows);
	if (rc)
		return rc;

	const struct orm_fcgi_canvas_resource_row *prior = NULL;
	for (size_t index = 0; index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_canvas_resource_row *row = norm_rows_at(rows, index);
		if (!strcmp(row->id.ptr, id))
			prior = row;
	}

	if (prior && strcmp(prior->actor_id.ptr, actor) &&
	    (strcmp(board.role, "owner") || !strcmp(kind, "presence") ||
	     strcmp(prior->session_id.ptr, session)))
		return NB_ERR_NOT_PERMITTED;

	if (prior && !strcmp(kind, "template") && strcmp(prior->actor_id.ptr, actor)) {
		cJSON *content NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(prior->value_json.ptr);
		const char *visibility = resource_text(content, "visibility");
		if (!visibility || strcmp(visibility, "board"))
			return NB_ERR_NOT_PERMITTED;
	}

	if (prior ? strcmp(prior->revision.ptr, expected) : strcmp(expected, "0"))
		return NB_ERR_AGAIN;

	if (!prior && !strcmp(kind, "run")) {
		const cJSON *request = cJSON_GetObjectItemCaseSensitive(value, "request");
		const char *revision = resource_text(request, "revision");
		if (!revision || strcmp(revision, board.revision))
			return NB_ERR_AGAIN;

		for (size_t index = 0; index < norm_rows_count(rows); index++) {
			const struct orm_fcgi_canvas_resource_row *row = norm_rows_at(rows, index);
			cJSON *run NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(row->value_json.ptr);
			const char *status = resource_text(run, "status");
			if (status && (!strcmp(status, "queued") || !strcmp(status, "running") ||
				       !strcmp(status, "cancelling")))
				return NB_ERR_BUSY;
		}
	}

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	rc = orm_scope_begin(&store->db, &scope);
	size_t retained = 0;
	size_t retained_bytes = 0;
	for (size_t index = 0; !rc && index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_canvas_resource_row *entry = norm_rows_at(rows, index);
		bool expired =
			!strcmp(kind, "presence") && nb_time_now_ms() - entry->updated_at > 30000;
		bool old_run =
			!strcmp(kind, "run") && !strcmp(entry->kind.ptr, "run") && retained >= 31;
		if (entry != prior && (expired || old_run)) {
			rc = orm_delete_rows(&scope, &orm_fcgi_canvas_resource,
					     norm_eq(norm_col(&orm_fcgi_canvas_resource, 0),
						     norm_text(entry->id)),
					     NULL);
		} else {
			retained++;
			if (entry != prior)
				retained_bytes += entry->value_json.len;
		}
	}

	if (!rc && !prior && retained >= (!strcmp(kind, "presence") ? 128U : 64U))
		rc = NB_ERR_RANGE;

	const struct norm_expr key =
		norm_eq(norm_col(&orm_fcgi_canvas_resource, 0), orm_string(id));
	if (!rc && remove)
		return prior ? orm_delete_rows(&scope, &orm_fcgi_canvas_resource, key, NULL)
			     : NB_ERR_NOT_FOUND;

	char *text NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(value);
	nb_buf revision NB_CLEANUP(nb_buf_destroy) = {0};
	if (!text || strlen(text) > 16U * 1024U * 1024U ||
	    retained_bytes + (text ? strlen(text) : 0) > 192U * 1024U * 1024U)
		return text ? NB_ERR_RANGE : NB_ERR_NOMEM;

	if (!rc)
		rc = nb_random_hex(&revision, 16, NULL);

	const char *stored_kind = kind;
	if (!strcmp(kind, "run")) {
		const char *status = resource_text(value, "status");
		if (status && (!strcmp(status, "queued") || !strcmp(status, "running") ||
			       !strcmp(status, "cancelling")))
			stored_kind = "run.active";
	}

	const char *stored_session = session;
	if (!strcmp(kind, "template")) {
		const char *visibility = resource_text(value, "visibility");
		if (visibility && !strcmp(visibility, "personal"))
			stored_session = "";
	}

	const struct orm_fcgi_canvas_resource_row row = {
		.id = nb_str_from_cstr(id),
		.session_id = nb_str_from_cstr(stored_session),
		.actor_id = nb_str_from_cstr(actor),
		.kind = nb_str_from_cstr(stored_kind),
		.value_json = nb_str_from_cstr(text),
		.revision = nb_buf_str(&revision),
		.created_at = prior ? prior->created_at : nb_time_now_ms(),
		.updated_at = nb_time_now_ms(),
	};
	if (!rc && prior) {
		const struct norm_assignment changes[] = {
			{.column = norm_col(&orm_fcgi_canvas_resource, 1),
			 .value = orm_string(stored_session)},
			{.column = norm_col(&orm_fcgi_canvas_resource, 3),
			 .value = orm_string(stored_kind)},
			{.column = norm_col(&orm_fcgi_canvas_resource, 4),
			 .value = orm_string(text)},
			{.column = norm_col(&orm_fcgi_canvas_resource, 5),
			 .value = orm_string(nb_buf_cstr(&revision))},
			{.column = norm_col(&orm_fcgi_canvas_resource, 7),
			 .value = norm_i64(row.updated_at)},
		};
		rc = orm_update_rows(&scope, &orm_fcgi_canvas_resource, changes,
				     NB_ARRAY_SIZE(changes), key, NULL);
	} else if (!rc) {
		rc = orm_insert_row(&scope, &orm_fcgi_canvas_resource, &row, NULL, NULL);
	}

	if (!rc && out) {
		cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = resource_json(&row, true);
		*out = json ? cJSON_PrintUnformatted(json) : NULL;
		if (!*out)
			rc = NB_ERR_NOMEM;
	}

	return rc;
}

int canvas_resource_put(struct session_store *store, const char *session, const char *actor,
			const char *kind, const char *id, const char *expected, const cJSON *value,
			char **out)
{
	if (!store || !session || !actor || !resource_kind(kind) || !id || !*id ||
	    strlen(id) > 200 || !expected || !cJSON_IsObject(value) || (out && *out))
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(store,
					       resource_write(store, session, actor, kind, id,
							      expected, value, false, out));
}

int canvas_resource_remove(struct session_store *store, const char *session, const char *actor,
			   const char *kind, const char *id, const char *expected)
{
	if (!store || !session || !actor || !resource_kind(kind) || !id || !expected)
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(store,
					       resource_write(store, session, actor, kind, id,
							      expected, NULL, true, NULL));
}

int canvas_run_commit_result(struct session_store *store, const char *session, const char *actor,
	const char *id, const char *run_revision, const cJSON *run_value,
	const char *board_revision, const char *document, char **out)
{
	if (!store || !session || !actor || !id || !*id || !run_revision || !board_revision ||
	    !document || strlen(document) > FCGI_CANVAS_BYTES_LIMIT ||
	    !cJSON_IsObject(run_value) || !out || *out)
		return NB_ERR_INVAL;

	char *result NB_CLEANUP(nb_charp_cleanup) = NULL;
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = fcgi_store_transaction_begin(store);
	if (rc)
		return rc;

	rc = resource_write(store, session, actor, "run", id, run_revision, run_value, false,
		&result);
	if (!rc)
		rc = orm_fcgi_canvas_write(store, session, actor, board_revision, document, &saved);

	rc = fcgi_store_transaction_end(store, rc);
	if (rc)
		return rc;

	*out = nb_charp_steal(&result);
	return NB_OK;
}

int canvas_history_record(struct session_store *store, const char *session, const char *actor,
			  const char *revision, const char *document)
{
	if (!strcmp(revision, "0"))
		return NB_OK;

	nb_buf id NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&id, "history:%s:%s", session, revision))
		return NB_ERR_NOMEM;

	char *existing NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_get(store, session, actor, "history", nb_buf_cstr(&id), &existing);
	if (!rc)
		return NB_OK;

	if (rc != NB_ERR_NOT_FOUND)
		return rc;

	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	rc = resource_rows(store, session, actor, "history", NULL, &rows);
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	for (size_t index = 19; !rc && index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_canvas_resource_row *row = norm_rows_at(rows, index);
		rc = orm_delete_rows(
			&scope, &orm_fcgi_canvas_resource,
			norm_eq(norm_col(&orm_fcgi_canvas_resource, 0), norm_text(row->id)), NULL);
	}

	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(document);
	if (!value || !parsed || !cJSON_AddItemToObject(value, "document", parsed))
		return NB_ERR_NOMEM;

	parsed = NULL;
	return rc ? rc
		  : resource_write(store, session, actor, "history", nb_buf_cstr(&id), "0", value,
				   false, NULL);
}

int canvas_runs_pending(struct session_store *store, char **out)
{
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	int rc = resource_rows(store, NULL, NULL, "run", NULL, &rows);
	if (rc)
		return rc;

	cJSON *items NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!items)
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_canvas_resource_row *row = norm_rows_at(rows, index);
		cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = resource_json(row, true);
		const char *status =
			resource_text(cJSON_GetObjectItemCaseSensitive(json, "value"), "status");
		if (!status || (strcmp(status, "queued") && strcmp(status, "running") &&
				strcmp(status, "cancelling")))
			continue;

		if (!json || !cJSON_AddItemToArray(items, json))
			return NB_ERR_NOMEM;

		json = NULL;
	}

	*out = cJSON_PrintUnformatted(items);
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int canvas_lane_get(struct session_store *store, const char *session, const char *actor, int slot,
		    int64_t *runtime_id)
{
	if (slot < 1 || slot > 3 || !runtime_id)
		return NB_ERR_INVAL;

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(store, session, actor, &board);
	if (rc || strcmp(board.role, "owner"))
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&key, "%s:%d", session, slot))
		return NB_ERR_NOMEM;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_canvas_lane, 0), norm_text(nb_buf_str(&key))),
		.max_rows = 1,
	};
	rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_canvas_lane, &query, &rows);

	const struct orm_fcgi_canvas_lane_row *row = rc ? NULL : norm_rows_at(rows, 0);
	if (!row)
		return rc ? rc : NB_ERR_NOT_FOUND;

	*runtime_id = row->runtime_id;
	return NB_OK;
}

int canvas_lane_attach(struct session_store *store, const char *session, const char *actor,
		       int slot, int64_t runtime_id)
{
	int64_t previous = 0;
	int rc = canvas_lane_get(store, session, actor, slot, &previous);
	if (!rc)
		return previous == runtime_id ? NB_OK : NB_ERR_EXISTS;

	if (rc != NB_ERR_NOT_FOUND || runtime_id <= 0)
		return rc == NB_ERR_NOT_FOUND ? NB_ERR_INVAL : rc;

	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&key, "%s:%d", session, slot))
		return NB_ERR_NOMEM;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	const struct orm_fcgi_canvas_lane_row row = {
		.id = nb_buf_str(&key),
		.session_id = nb_str_from_cstr(session),
		.actor_id = nb_str_from_cstr(actor),
		.runtime_id = runtime_id,
	};
	rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc : orm_insert_row(&scope, &orm_fcgi_canvas_lane, &row, NULL, NULL);
}

int canvas_lane_root(struct session_store *store, const char *actor, int64_t runtime_id, char *out,
		     size_t capacity)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_canvas_lane, 2), orm_string(actor)),
		norm_eq(norm_col(&orm_fcgi_canvas_lane, 3), norm_i64(runtime_id)),
	};
	const struct norm_select_query query = {.where = norm_and(predicates, 2), .max_rows = 1};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_canvas_lane, &query, &rows);

	const struct orm_fcgi_canvas_lane_row *row = rc ? NULL : norm_rows_at(rows, 0);
	return rc ? rc : !row ? NB_ERR_NOT_FOUND : nb_str_copy_to(row->session_id, out, capacity);
}
