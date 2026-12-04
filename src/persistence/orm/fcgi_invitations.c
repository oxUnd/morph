#include "persistence/orm/fcgi_accounts_internal.h"
#include "persistence/orm/fcgi_invitations.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "sapi/fastcgi/security.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/hash.h>
#include <nb/encoding.h>
#include <nb/utf8.h>
#include <stdio.h>
#include <string.h>

static int invitation_hash(const char *code, char out[65])
{
	if (!code || strlen(code) != 36 || strncmp(code, "inv_", 4))
		return NB_ERR_NOT_PERMITTED;

	unsigned char digest[NB_SHA256_DIGEST_SIZE];
	nb_buf hex NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_sha256(code, strlen(code), digest);
	int rc = nb_hex_encode(digest, sizeof(digest), false, &hex, NULL);
	return rc ? rc : nb_str_copy_to(nb_buf_str(&hex), out, 65);
}

static cJSON *invitation_json(const struct orm_fcgi_invitation_row *row)
{
	cJSON *json = cJSON_CreateObject();
	if (!json)
		return NULL;

	const char *status = !row->enabled		  ? "disabled"
			     : row->uses >= row->max_uses ? "used"
			     : !row->missing_expires_at && row->expires_at <= fcgi_store_now()
				     ? "expired"
				     : "active";
	cJSON_AddStringToObject(json, "id", row->id.ptr);
	cJSON_AddStringToObject(json, "code_hint", row->code_hint.ptr);
	cJSON_AddStringToObject(json, "label", row->label.ptr);
	cJSON_AddStringToObject(json, "created_by", row->created_by.ptr);
	cJSON_AddStringToObject(json, "status", status);
	cJSON_AddBoolToObject(json, "enabled", row->enabled != 0);
	cJSON_AddNumberToObject(json, "uses", (double)row->uses);
	cJSON_AddNumberToObject(json, "max_uses", (double)row->max_uses);
	cJSON_AddNumberToObject(json, "created_at", (double)row->created_at);
	if (row->missing_expires_at)
		cJSON_AddNullToObject(json, "expires_at");
	else
		cJSON_AddNumberToObject(json, "expires_at", (double)row->expires_at);

	if (row->missing_last_used_at)
		cJSON_AddNullToObject(json, "last_used_at");
	else
		cJSON_AddNumberToObject(json, "last_used_at", (double)row->last_used_at);

	return json;
}

static int invitation_batch_write(struct session_store *store, const char *actor, int count,
				  int64_t max_uses, int64_t expires, const char *label,
				  char **out_json)
{
	if (!store_user_is_admin(store, actor))
		return NB_ERR_NOT_PERMITTED;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = root ? cJSON_AddArrayToObject(root, "items") : NULL;
	if (!items)
		return NB_ERR_NOMEM;

	int rc = orm_scope_begin(&store->db, &scope);
	for (int index = 0; !rc && index < count; index++) {
		char id[64], code[64], hash[65], hint[16];
		rc = fcgi_random_id("invite_", id, sizeof(id));
		if (!rc)
			rc = fcgi_random_id("inv_", code, sizeof(code));

		if (!rc)
			rc = invitation_hash(code, hash);

		if (rc)
			return rc;

		snprintf(hint, sizeof(hint), "%.12s...", code);
		const struct orm_fcgi_invitation_row row = {
			.id = nb_str_from_cstr(id),
			.code_hash = nb_str_from_cstr(hash),
			.code_hint = nb_str_from_cstr(hint),
			.label = nb_str_from_cstr(label),
			.created_by = nb_str_from_cstr(actor),
			.enabled = 1,
			.max_uses = max_uses,
			.expires_at = expires,
			.missing_expires_at = expires == 0,
			.created_at = fcgi_store_now(),
			.missing_last_used_at = true,
		};
		rc = orm_insert_row(&scope, &orm_fcgi_invitation, &row, NULL, NULL);
		cJSON *item = rc ? NULL : invitation_json(&row);
		if (!rc && (!item || !cJSON_AddStringToObject(item, "code", code))) {
			cJSON_Delete(item);
			return NB_ERR_NOMEM;
		}

		if (!rc && !cJSON_AddItemToArray(items, item)) {
			cJSON_Delete(item);
			return NB_ERR_NOMEM;
		}
	}

	if (rc)
		return rc;

	*out_json = cJSON_PrintUnformatted(root);
	return *out_json ? NB_OK : NB_ERR_NOMEM;
}

int store_admin_invites_create(struct session_store *store, const char *actor, int count,
			       int64_t max_uses, int64_t expires, const char *label,
			       char **out_json)
{
	if (!store || !actor || !out_json || *out_json || count < 1 || count > 100 ||
	    max_uses < 1 || max_uses > 1000 || expires < 0 ||
	    (expires && expires <= fcgi_store_now()) || !label || strlen(label) > 120 ||
	    nb_utf8_validate(nb_str_from_cstr(label), NULL) != NB_UTF8_OK)
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	if (rc)
		return rc;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = fcgi_store_transaction_end(store, invitation_batch_write(store, actor, count, max_uses,
								      expires, label, &json));
	if (!rc)
		*out_json = nb_charp_steal(&json);

	return rc;
}

int store_admin_invites_list(struct session_store *store, const char *actor, int limit, int offset,
			     char **out_json)
{
	if (!store || !out_json || *out_json || limit < 1 || limit > 200 || offset < 0)
		return NB_ERR_INVAL;

	if (!store_user_is_admin(store, actor))
		return NB_ERR_NOT_PERMITTED;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_order order[] = {
		{.column = norm_col(&orm_fcgi_invitation, 9), .direction = NORM_DESC},
		{.column = norm_col(&orm_fcgi_invitation, 0), .direction = NORM_ASC},
	};
	const struct norm_select_query query = {.order = order,
						.order_count = 2,
						.has_limit = true,
						.limit = (uint64_t)limit + 1,
						.offset = (uint64_t)offset};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_invitation, &query, &rows);

	if (rc)
		return rc;

	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = root ? cJSON_AddArrayToObject(root, "items") : NULL;
	if (!items)
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < norm_rows_count(rows) && index < (size_t)limit; index++) {
		cJSON *item = invitation_json(norm_rows_at(rows, index));
		if (!item || !cJSON_AddItemToArray(items, item)) {
			cJSON_Delete(item);
			return NB_ERR_NOMEM;
		}
	}

	cJSON_AddNumberToObject(root, "limit", limit);
	cJSON_AddNumberToObject(root, "offset", offset);
	cJSON_AddBoolToObject(root, "has_more", norm_rows_count(rows) > (size_t)limit);
	*out_json = cJSON_PrintUnformatted(root);
	return *out_json ? NB_OK : NB_ERR_NOMEM;
}

static int invitation_enable_write(struct session_store *store, const char *actor, const char *id,
				   int enabled)
{
	if (!store_user_is_admin(store, actor))
		return NB_ERR_NOT_PERMITTED;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(&store->db, &scope);
	struct norm_write_result result = {0};
	const struct norm_assignment change = {
		.column = norm_col(&orm_fcgi_invitation, 5),
		.value = norm_i64(enabled),
	};
	if (!rc)
		rc = orm_update_rows(&scope, &orm_fcgi_invitation, &change, 1,
				     norm_eq(norm_col(&orm_fcgi_invitation, 0), orm_string(id)),
				     &result);

	return rc ? rc : result.affected_rows ? NB_OK : NB_ERR_NOT_FOUND;
}

int store_admin_invite_set_enabled(struct session_store *store, const char *actor, const char *id,
				   int enabled)
{
	if (!store || !actor || !id || (enabled != 0 && enabled != 1))
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(store,
					       invitation_enable_write(store, actor, id, enabled));
}

int orm_fcgi_invitation_consume(struct orm_scope *scope, const char *code, const char *user_id,
				const char *username)
{
	char hash[65];
	int rc = invitation_hash(code, hash);
	if (rc)
		return rc;

	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_invitation, 1), orm_string(hash)),
	};
	rc = orm_select_rows(scope, &orm_fcgi_invitation, &query, &rows);
	const struct orm_fcgi_invitation_row *row = rc ? NULL : norm_rows_at(rows, 0);
	if (!row || !row->enabled || row->uses >= row->max_uses ||
	    (!row->missing_expires_at && row->expires_at <= fcgi_store_now()))
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	const struct norm_assignment changes[] = {
		{.column = norm_col(&orm_fcgi_invitation, 7), .value = norm_i64(row->uses + 1)},
		{.column = norm_col(&orm_fcgi_invitation, 10), .value = norm_i64(fcgi_store_now())},
	};
	rc = orm_update_rows(scope, &orm_fcgi_invitation, changes, NB_ARRAY_SIZE(changes),
			     norm_eq(norm_col(&orm_fcgi_invitation, 0), norm_text(row->id)), NULL);
	const struct orm_fcgi_invitation_use_row use = {
		.user_id = nb_str_from_cstr(user_id),
		.invitation_id = row->id,
		.username = nb_str_from_cstr(username),
		.used_at = fcgi_store_now(),
	};
	return rc ? rc : orm_insert_row(scope, &orm_fcgi_invitation_use, &use, NULL, NULL);
}

int store_admin_invite_uses(struct session_store *store, const char *actor, const char *id,
			    int limit, int offset, char **out_json)
{
	if (!store || !id || !out_json || *out_json || limit < 1 || limit > 200 || offset < 0)
		return NB_ERR_INVAL;

	if (!store_user_is_admin(store, actor))
		return NB_ERR_NOT_PERMITTED;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_order order = {.column = norm_col(&orm_fcgi_invitation_use, 3),
					 .direction = NORM_DESC};
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(&orm_fcgi_invitation_use, 1), orm_string(id)),
		.order = &order,
		.order_count = 1,
		.has_limit = true,
		.limit = (uint64_t)limit + 1,
		.offset = (uint64_t)offset};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_invitation_use, &query, &rows);

	if (rc)
		return rc;

	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = root ? cJSON_AddArrayToObject(root, "items") : NULL;
	if (!items)
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < norm_rows_count(rows) && index < (size_t)limit; index++) {
		const struct orm_fcgi_invitation_use_row *row = norm_rows_at(rows, index);
		cJSON *item = cJSON_CreateObject();
		if (!item)
			return NB_ERR_NOMEM;

		cJSON_AddItemToArray(items, item);
		cJSON_AddStringToObject(item, "user_id", row->user_id.ptr);
		cJSON_AddStringToObject(item, "username", row->username.ptr);
		cJSON_AddNumberToObject(item, "used_at", (double)row->used_at);
	}

	cJSON_AddNumberToObject(root, "offset", offset);
	cJSON_AddNumberToObject(root, "limit", limit);
	cJSON_AddBoolToObject(root, "has_more", norm_rows_count(rows) > (size_t)limit);
	*out_json = cJSON_PrintUnformatted(root);
	return *out_json ? NB_OK : NB_ERR_NOMEM;
}
