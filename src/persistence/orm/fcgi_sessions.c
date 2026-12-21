#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/fcgi_quota_internal.h"
#include "persistence/orm/fcgi_shares.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "cJSON.h"

int store_session_attach(struct session_store *store, const char *user_id, const char *session_id,
			 int64_t runtime_id)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	if (!store || !user_id || !session_id || runtime_id <= 0)
		return NB_ERR_INVAL;

	int rc = orm_scope_begin(&store->db, &scope);
	const struct orm_fcgi_session_owner_row row = {
		.session_id = nb_str_from_cstr(session_id),
		.user_id = nb_str_from_cstr(user_id),
		.runtime_id = runtime_id,
		.missing_title = true,
		.uploads_before = 0,
	};
	return rc ? rc : orm_insert_row(&scope, &orm_fcgi_session_owner, &row, NULL, NULL);
}

int store_session_resolve(struct session_store *store, const char *session_id, const char *user_id,
			  int64_t *runtime_id)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	if (!store || !session_id || !user_id || !runtime_id)
		return NB_ERR_INVAL;

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_session_owner, 0), orm_string(session_id)),
		norm_eq(norm_col(&orm_fcgi_session_owner, 1), orm_string(user_id)),
	};
	const struct norm_select_query query = {.where = norm_and(predicates, 2)};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_session_owner, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_session_owner_row *row = norm_rows_at(rows, 0);
	if (!row)
		return NB_ERR_NOT_FOUND;

	*runtime_id = row->runtime_id;
	return NB_OK;
}

int store_session_owned_by(struct session_store *store, const char *session_id, const char *user_id)
{
	int64_t runtime_id = 0;
	return store_session_resolve(store, session_id, user_id, &runtime_id) == NB_OK;
}

int store_session_web_id(struct session_store *store, const char *user_id, int64_t runtime_id,
			 char *out, size_t capacity)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	if (!store || !user_id || runtime_id <= 0 || !out || !capacity)
		return NB_ERR_INVAL;

	out[0] = '\0';
	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_session_owner, 1), orm_string(user_id)),
		norm_eq(norm_col(&orm_fcgi_session_owner, 2), norm_i64(runtime_id)),
	};
	const struct norm_select_query query = {.where = norm_and(predicates, 2), .max_rows = 1};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_session_owner, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_session_owner_row *row = norm_rows_at(rows, 0);
	return row ? nb_str_copy_to(row->session_id, out, capacity) : NB_ERR_NOT_FOUND;
}

int store_session_web_ids(struct session_store *store, const char *user_id,
			  struct fcgi_session_lookup *entries, size_t count)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	struct norm_value ids[FCGI_SESSION_LOOKUP_MAX] = {0};
	if (!store || !user_id || !entries || count > NB_ARRAY_SIZE(ids))
		return NB_ERR_INVAL;

	if (!count)
		return NB_OK;

	for (size_t i = 0; i < count; i++) {
		entries[i].web_id[0] = '\0';
		ids[i] = norm_i64(entries[i].runtime_id);
	}

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_session_owner, 1), orm_string(user_id)),
		norm_in(norm_col(&orm_fcgi_session_owner, 2), ids, count),
	};
	const size_t fields[] = {0, 2};
	const struct norm_select_query query = {
		.fields = fields,
		.field_count = NB_ARRAY_SIZE(fields),
		.where = norm_and(predicates, 2),
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_session_owner, &query, &rows);

	for (size_t i = 0; !rc && i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_session_owner_row *row = norm_rows_at(rows, i);
		for (size_t j = 0; j < count; j++) {
			if (entries[j].runtime_id != row->runtime_id)
				continue;

			rc = nb_str_copy_to(row->session_id, entries[j].web_id,
					    sizeof(entries[j].web_id));
			break;
		}
	}

	return rc;
}

int store_session_title_copy(struct session_store *store, const char *session_id,
			     const char *user_id, char **title)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	if (!store || !session_id || !user_id || !title || *title)
		return NB_ERR_INVAL;

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_session_owner, 0), orm_string(session_id)),
		norm_eq(norm_col(&orm_fcgi_session_owner, 1), orm_string(user_id)),
	};
	const struct norm_select_query query = {.where = norm_and(predicates, 2)};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_session_owner, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_session_owner_row *row = norm_rows_at(rows, 0);
	if (!row)
		return NB_ERR_NOT_FOUND;

	if (row->missing_title)
		return NB_OK;

	*title = orm_text_copy(row->title);
	return *title ? NB_OK : NB_ERR_NOMEM;
}

int store_session_title_set_once(struct session_store *store, const char *session_id,
				 const char *user_id, const char *title)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	int64_t runtime_id = 0;
	if (!store || !session_id || !user_id || !title || !*title)
		return NB_ERR_INVAL;

	int rc = store_session_resolve(store, session_id, user_id, &runtime_id);
	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_session_owner, 0), orm_string(session_id)),
		norm_eq(norm_col(&orm_fcgi_session_owner, 1), orm_string(user_id)),
		norm_is_null(norm_col(&orm_fcgi_session_owner, 3)),
	};
	const struct norm_assignment change = {.column = norm_col(&orm_fcgi_session_owner, 3),
					       .value = orm_string(title)};
	return rc ? rc
		  : orm_update_rows(&scope, &orm_fcgi_session_owner, &change, 1,
				    norm_and(predicates, 3), NULL);
}

int store_session_mappings(struct session_store *store, const char *user_id, int limit, int offset,
			   char **json)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	cJSON *array NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!store || !user_id || !json || *json || limit < 1 || limit > 201 || offset < 0)
		return NB_ERR_INVAL;

	if (!array)
		return NB_ERR_NOMEM;

	const struct norm_order order = {.column = norm_col(&orm_fcgi_session_owner, 2),
					 .direction = NORM_DESC};
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_session_owner, 1), orm_string(user_id)),
		.order = &order,
		.order_count = 1,
		.has_limit = true,
		.limit = (uint64_t)limit,
		.offset = (uint64_t)offset,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_session_owner, &query, &rows);

	if (rc)
		return rc;

	for (size_t i = 0; i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_session_owner_row *row = norm_rows_at(rows, i);
		cJSON *item = cJSON_CreateObject();
		if (!item)
			return NB_ERR_NOMEM;

		cJSON_AddStringToObject(item, "id", row->session_id.ptr);
		cJSON_AddNumberToObject(item, "runtime_id", (double)row->runtime_id);
		cJSON_AddItemToArray(array, item);
	}

	*json = cJSON_PrintUnformatted(array);
	return *json ? NB_OK : NB_ERR_NOMEM;
}

static int forget_write(struct session_store *store, const char *session_id, const char *user_id)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *artifacts NB_CLEANUP(orm_rows_cleanup) = NULL;
	int64_t runtime_id;
	int rc = store_session_resolve(store, session_id, user_id, &runtime_id);
	if (rc)
		return rc;

	rc = orm_scope_begin(&store->db, &scope);
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_artifacts, 2), orm_string(session_id))};
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_artifacts, &query, &artifacts);

	for (size_t i = 0; !rc && i < norm_rows_count(artifacts); i++) {
		const struct orm_fcgi_artifacts_row *row = norm_rows_at(artifacts, i);
		rc = orm_fcgi_storage_add(&scope, user_id, -row->size_bytes);
	}

	if (!rc)
		rc = orm_fcgi_shares_forget(&scope, user_id, session_id);

	static const struct {
		const struct norm_model *model;
		size_t session;
	} tables[] = {
		{&orm_fcgi_session_upload, 0},
		{&orm_fcgi_artifacts, 2},      {&orm_fcgi_canvas_nodes, 1},
		{&orm_fcgi_canvas_command, 1}, {&orm_fcgi_canvas_resource, 1},
		{&orm_fcgi_canvas_lane, 1},    {&orm_fcgi_response_feedback, 1},
		{&orm_fcgi_canvas_operation, 1}, {&orm_fcgi_session_owner, 0},
	};
	for (size_t i = 0; !rc && i < NB_ARRAY_SIZE(tables); i++)
		rc = orm_delete_rows(&scope, tables[i].model,
				     norm_eq(norm_col(tables[i].model, tables[i].session),
					     orm_string(session_id)),
				     NULL);

	return rc;
}

int store_session_forget(struct session_store *store, const char *session_id, const char *user_id)
{
	if (!store || !session_id || !user_id)
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(store, forget_write(store, session_id, user_id));
}
