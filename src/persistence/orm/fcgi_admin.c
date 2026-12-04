#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <string.h>

int store_admin_users_list(struct session_store *store, const char *actor, int limit, int offset,
			   char **out_json)
{
	if (!store || !out_json || *out_json || limit < 1 || limit > 200 || offset < 0)
		return NB_ERR_INVAL;

	if (!store_user_is_admin(store, actor))
		return NB_ERR_NOT_PERMITTED;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_order order = {.column = norm_col(&orm_fcgi_users, 0),
					 .direction = NORM_DESC};
	const struct norm_select_query query = {.order = &order,
						.order_count = 1,
						.has_limit = true,
						.limit = (uint64_t)limit + 1,
						.offset = (uint64_t)offset};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_users, &query, &rows);

	if (rc)
		return rc;

	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = root ? cJSON_AddArrayToObject(root, "items") : NULL;
	if (!items)
		return NB_ERR_NOMEM;

	size_t count = norm_rows_count(rows);
	for (size_t index = 0; index < count && index < (size_t)limit; index++) {
		const struct orm_fcgi_users_row *row = norm_rows_at(rows, index);
		cJSON *item = cJSON_CreateObject();
		if (!item)
			return NB_ERR_NOMEM;

		cJSON_AddItemToArray(items, item);
		cJSON_AddStringToObject(item, "user_id", row->user_id.ptr);
		cJSON_AddStringToObject(item, "username", row->username.ptr);
		cJSON_AddStringToObject(item, "role", row->role.ptr);
		cJSON_AddBoolToObject(item, "disabled", row->disabled != 0);
		cJSON_AddNumberToObject(item, "created_at", (double)row->created_at);
		cJSON_AddNumberToObject(item, "updated_at", (double)row->updated_at);
	}

	cJSON_AddNumberToObject(root, "offset", offset);
	cJSON_AddNumberToObject(root, "limit", limit);
	cJSON_AddBoolToObject(root, "has_more", count > (size_t)limit);
	*out_json = cJSON_PrintUnformatted(root);
	return *out_json ? NB_OK : NB_ERR_NOMEM;
}

static int admin_user_update_write(struct session_store *store, const char *actor,
				   const char *target, const char *role, int disabled)
{
	if (!store_user_is_admin(store, actor))
		return NB_ERR_NOT_PERMITTED;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_users, 1), orm_string(target)),
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_users, &query, &rows);

	const struct orm_fcgi_users_row *row = rc ? NULL : norm_rows_at(rows, 0);
	if (!row)
		return rc ? rc : NB_ERR_NOT_FOUND;

	const char *next_role = role ? role : row->role.ptr;
	int next_disabled = disabled < 0 ? row->disabled != 0 : disabled;
	if (!row->disabled && nb_str_eq(row->role, NB_STR_LIT("admin")) &&
	    (next_disabled || strcmp(next_role, "admin"))) {
		struct norm_rows *admins NB_CLEANUP(orm_rows_cleanup) = NULL;
		const struct norm_expr predicates[] = {
			norm_eq(norm_col(&orm_fcgi_users, 4), orm_string("admin")),
			norm_eq(norm_col(&orm_fcgi_users, 5), norm_i64(0)),
		};
		const struct norm_select_query active = {.where = norm_and(predicates, 2)};
		rc = orm_select_rows(&scope, &orm_fcgi_users, &active, &admins);
		if (rc || norm_rows_count(admins) <= 1)
			return rc ? rc : NB_ERR_BUSY;
	}

	const struct norm_assignment changes[] = {
		{.column = norm_col(&orm_fcgi_users, 4), .value = orm_string(next_role)},
		{.column = norm_col(&orm_fcgi_users, 5), .value = norm_i64(next_disabled)},
		{.column = norm_col(&orm_fcgi_users, 7), .value = norm_i64(fcgi_store_now())},
	};
	if (!rc)
		rc = orm_update_rows(&scope, &orm_fcgi_users, changes, NB_ARRAY_SIZE(changes),
				     query.where, NULL);

	if (!rc && role && !nb_str_eq(row->role, nb_str_from_cstr(role))) {
		const struct norm_assignment profile = {
			.column = norm_col(&orm_fcgi_user_quota, 1),
			.value = orm_string(!strcmp(role, "admin") ? "admin" : "free"),
		};
		rc = orm_update_rows(&scope, &orm_fcgi_user_quota, &profile, 1,
				     norm_eq(norm_col(&orm_fcgi_user_quota, 0), orm_string(target)),
				     NULL);
	}

	if (!rc && next_disabled)
		rc = orm_delete_rows(
			&scope, &orm_fcgi_login_tokens,
			norm_eq(norm_col(&orm_fcgi_login_tokens, 1), orm_string(target)), NULL);

	return rc;
}

int store_admin_user_update(struct session_store *store, const char *actor, const char *target,
			    const char *role, int disabled)
{
	if (!store || !actor || !target ||
	    (role && strcmp(role, "admin") && strcmp(role, "user")) || disabled < -1 ||
	    disabled > 1 || (!role && disabled < 0))
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	if (rc)
		return rc;

	return fcgi_store_transaction_end(
		store, admin_user_update_write(store, actor, target, role, disabled));
}
