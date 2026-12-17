#include "persistence/orm/fcgi_uploads.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "cJSON.h"

static int record_upload(struct session_store *store, const char *user, const char *session,
			 const struct session_upload *upload)
{
	int64_t runtime_id = 0;
	int rc = store_session_resolve(store, session, user, &runtime_id);
	if (rc)
		return rc;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	rc = orm_scope_begin(&store->db, &scope);
	const struct orm_fcgi_session_upload_row row = {
		.session_id = nb_str_from_cstr(session),
		.user_id = nb_str_from_cstr(user),
		.root = nb_str_from_cstr(upload->root),
		.path = nb_str_from_cstr(upload->path),
		.file_id = nb_str_from_cstr(upload->file_id),
		.created_at = upload->created_at > 0 ? upload->created_at : fcgi_store_now(),
	};
	const struct norm_conflict ignore = {.action = NORM_CONFLICT_NOTHING};
	const struct norm_insert_options options = {.conflict = &ignore};
	return rc ? rc : orm_insert_row(&scope, &orm_fcgi_session_upload, &row, &options, NULL);
}

int store_session_upload(struct session_store *store, const char *user, const char *session,
			 const struct session_upload *upload)
{
	if (!store || !user || !session || !upload || !upload->root || !upload->path ||
	    !*upload->path || !upload->file_id || !*upload->file_id ||
	    (strcmp(upload->root, "workspace") && strcmp(upload->root, "output")))
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	if (rc)
		return rc;

	return fcgi_store_transaction_end(store, record_upload(store, user, session, upload));
}

int store_upload_cursor(struct session_store *store, const char *user, const char *session,
			int64_t *before)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_model *model = &orm_fcgi_session_owner;
	const struct norm_expr where[] = {
		norm_eq(norm_col(model, 0), orm_string(session)),
		norm_eq(norm_col(model, 1), orm_string(user)),
	};
	const struct norm_select_query query = {.where = norm_and(where, NB_ARRAY_SIZE(where))};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, model, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_session_owner_row *row = norm_rows_at(rows, 0);
	if (!row)
		return NB_ERR_NOT_FOUND;

	*before = row->missing_uploads_before ? -1 : row->uploads_before;
	return NB_OK;
}

int store_upload_advance(struct session_store *store, const char *user, const char *session,
			 int64_t before, int64_t next)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	const struct norm_model *model = &orm_fcgi_session_owner;
	const struct norm_expr where[] = {
		norm_eq(norm_col(model, 0), orm_string(session)),
		norm_eq(norm_col(model, 1), orm_string(user)),
		before < 0 ? norm_is_null(norm_col(model, 4))
			   : norm_eq(norm_col(model, 4), norm_i64(before)),
	};
	const struct norm_assignment change = {.column = norm_col(model, 4),
					       .value = norm_i64(next)};
	int rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc
		  : orm_update_rows(&scope, model, &change, 1,
				    norm_and(where, NB_ARRAY_SIZE(where)), NULL);
}

static int source_rows(struct orm_scope *scope, const char *user, const char *session,
		       int64_t offset, int limit, bool uploads, struct norm_rows **rows)
{
	const struct norm_model *model = uploads ? &orm_fcgi_session_upload : &orm_fcgi_artifacts;
	const struct norm_expr where[] = {
		norm_eq(norm_col(model, uploads ? 2 : 1), orm_string(user)),
		norm_eq(norm_col(model, uploads ? 0 : 2), orm_string(session)),
	};
	const struct norm_order order[] = {
		{.column = norm_col(model, uploads ? 5 : 9), .direction = NORM_DESC},
		{.column = norm_col(model, uploads ? 1 : 0), .direction = NORM_DESC},
	};
	const struct norm_select_query query = {
		.where = norm_and(where, NB_ARRAY_SIZE(where)),
		.order = order,
		.order_count = NB_ARRAY_SIZE(order),
		.has_limit = true,
		.limit = (uint64_t)limit + 1,
		.offset = (uint64_t)offset,
	};
	return orm_select_rows(scope, model, &query, rows);
}

/* Merge the two ordered sources before applying the picker limit. Advance past
 * stale paths too, so a deleted file cannot trap a caller on the same page. */
int store_mention_page(struct session_store *store, const char *user, const char *session,
		       struct mention_page *page, cJSON *items)
{
	if (page->limit < 1 || page->limit > 50 || page->uploads < 0 || page->artifacts < 0 ||
	    page->uploads > INT64_MAX - page->limit || page->artifacts > INT64_MAX - page->limit)
		return NB_ERR_INVAL;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *uploads NB_CLEANUP(orm_rows_cleanup) = NULL;
	struct norm_rows *artifacts NB_CLEANUP(orm_rows_cleanup) = NULL;
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = source_rows(&scope, user, session, page->uploads, page->limit, true, &uploads);

	if (!rc)
		rc = source_rows(&scope, user, session, page->artifacts, page->limit, false,
				 &artifacts);

	if (rc)
		return rc;

	size_t input = 0, output = 0;
	while (input + output < (size_t)page->limit) {
		const struct orm_fcgi_session_upload_row *upload = norm_rows_at(uploads, input);
		const struct orm_fcgi_artifacts_row *artifact = norm_rows_at(artifacts, output);
		if (!upload && !artifact)
			break;

		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!item)
			return NB_ERR_NOMEM;

		if (upload && (!artifact || upload->created_at >= artifact->created_at)) {
			if (!cJSON_AddStringToObject(item, "root", upload->root.ptr) ||
			    !cJSON_AddStringToObject(item, "path", upload->path.ptr) ||
			    !cJSON_AddStringToObject(item, "file_id", upload->file_id.ptr))
				return NB_ERR_NOMEM;

			input++;
		} else {
			if (!cJSON_AddStringToObject(item, "artifact", artifact->id.ptr))
				return NB_ERR_NOMEM;

			output++;
		}

		if (!cJSON_AddItemToArray(items, item))
			return NB_ERR_NOMEM;

		item = NULL;
	}

	page->uploads += (int64_t)input;
	page->artifacts += (int64_t)output;
	page->more = input < norm_rows_count(uploads) || output < norm_rows_count(artifacts);
	return NB_OK;
}
