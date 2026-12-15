#include "persistence/orm/fcgi_file_tags.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include <string.h>

int store_file_tags_copy(struct session_store *store, const char *user, int64_t *revision,
			 char **out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_file_tags, 0), orm_string(user))};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_file_tags, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_file_tags_row *row = norm_rows_at(rows, 0);
	*revision = row ? row->revision : 0;
	*out = row ? orm_text_copy(row->tags) : strdup("[]");
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int store_file_tags_replace(struct session_store *store, const char *user, int64_t revision,
			    const char *tags)
{
	if (strlen(tags) > FCGI_TAG_BYTES)
		return NB_ERR_TOO_BIG;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(&store->db, &scope);
	if (rc)
		return rc;

	const struct norm_model *model = &orm_fcgi_file_tags;
	if (!revision) {
		const struct orm_fcgi_file_tags_row row = {.user_id = nb_str_from_cstr(user),
							   .revision = 1,
							   .tags = nb_str_from_cstr(tags)};
		const struct norm_conflict ignore = {.action = NORM_CONFLICT_NOTHING};
		const struct norm_insert_options options = {.conflict = &ignore};
		struct norm_write_result inserted = {0};
		rc = orm_insert_row(&scope, model, &row, &options, &inserted);
		return rc ? rc : inserted.affected_rows ? NB_OK : NB_ERR_AGAIN;
	}

	const struct norm_expr where[] = {norm_eq(norm_col(model, 0), orm_string(user)),
					  norm_eq(norm_col(model, 1), norm_i64(revision))};
	const struct norm_assignment changes[] = {
		{.column = norm_col(model, 1), .value = norm_i64(revision + 1)},
		{.column = norm_col(model, 2), .value = orm_string(tags)}};
	struct norm_write_result result = {0};
	rc = orm_update_rows(&scope, model, changes, 2, norm_and(where, 2), &result);
	return rc ? rc : result.affected_rows ? NB_OK : NB_ERR_AGAIN;
}

int store_file_state_copy(struct session_store *store, const char *key, int64_t *revision,
			  char **out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_file_state, 0), orm_string(key))};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_file_state, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_file_state_row *row = norm_rows_at(rows, 0);
	*revision = row ? row->revision : 0;
	*out = row ? orm_text_copy(row->document) : strdup("{}");
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int store_file_state_replace(struct session_store *store, const char *key, int64_t revision,
			     const char *document)
{
	if (strlen(document) > FCGI_STATE_BYTES)
		return NB_ERR_TOO_BIG;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(&store->db, &scope);
	if (rc)
		return rc;

	const struct norm_model *model = &orm_fcgi_file_state;
	if (!revision) {
		const struct orm_fcgi_file_state_row row = {.key = nb_str_from_cstr(key),
							    .revision = 1,
							    .document = nb_str_from_cstr(document)};
		const struct norm_conflict ignore = {.action = NORM_CONFLICT_NOTHING};
		const struct norm_insert_options options = {.conflict = &ignore};
		struct norm_write_result inserted = {0};
		rc = orm_insert_row(&scope, model, &row, &options, &inserted);
		return rc ? rc : inserted.affected_rows ? NB_OK : NB_ERR_AGAIN;
	}

	const struct norm_expr where[] = {norm_eq(norm_col(model, 0), orm_string(key)),
					  norm_eq(norm_col(model, 1), norm_i64(revision))};
	const struct norm_assignment changes[] = {
		{.column = norm_col(model, 1), .value = norm_i64(revision + 1)},
		{.column = norm_col(model, 2), .value = orm_string(document)}};
	struct norm_write_result result = {0};
	rc = orm_update_rows(&scope, model, changes, 2, norm_and(where, 2), &result);
	return rc ? rc : result.affected_rows ? NB_OK : NB_ERR_AGAIN;
}
