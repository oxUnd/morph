#include "persistence/orm/fcgi_tokens.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "sapi/fastcgi/security.h"
#include <nb/hash.h>
#include <nb/encoding.h>
#include <nb/str.h>
#include <string.h>

static int token_hash(const char *token, char hash[65])
{
	if (!token || strlen(token) < 16 || strlen(token) >= 64)
		return NB_ERR_INVAL;

	unsigned char digest[32];
	nb_buf encoded NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_sha256(token, strlen(token), digest);
	int rc = nb_hex_encode(digest, sizeof(digest), false, &encoded, NULL);
	return rc ? rc : nb_str_copy_to(nb_buf_str(&encoded), hash, 65);
}

int login_token_create(struct session_store *store, const char *user_id, const char *username,
		       const char *role, int ttl_hours, char out_token[64])
{
	if (!store || !user_id || !username || !role || !out_token || ttl_hours < 1 ||
	    strlen(user_id) >= 64 || strlen(username) >= 64 || strlen(role) >= 24)
		return NB_ERR_INVAL;

	char token[64] = {0};
	char hash[65] = {0};
	int rc = fcgi_random_id("tok_", token, sizeof(token));
	if (!rc)
		rc = token_hash(token, hash);

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	const struct orm_fcgi_login_tokens_row row = {
		.token_hash = nb_str_from_cstr(hash),
		.user_id = nb_str_from_cstr(user_id),
		.username = nb_str_from_cstr(username),
		.role = nb_str_from_cstr(role),
		.expires_at = fcgi_store_now() + (int64_t)ttl_hours * 3600,
	};
	if (!rc)
		rc = orm_insert_row(&scope, &orm_fcgi_login_tokens, &row, NULL, NULL);

	return rc ? rc : nb_str_copy_to(nb_str_from_cstr(token), out_token, 64);
}

int login_token_verify(struct session_store *store, const char *token, char out_user_id[64],
		       char out_username[64], char out_role[24], int64_t *expires_out)
{
	char hash[65];
	if (!store || token_hash(token, hash))
		return 0;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_login_tokens, 0), orm_string(hash)),
		norm_gt(norm_col(&orm_fcgi_login_tokens, 4), norm_i64(fcgi_store_now())),
	};
	const struct norm_select_query query = {.where = norm_and(predicates, 2)};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_login_tokens, &query, &rows);

	const struct orm_fcgi_login_tokens_row *row = !rc ? norm_rows_at(rows, 0) : NULL;
	if (!row)
		return 0;

	char user[64];
	char username[64];
	char role[24];
	rc = nb_str_copy_to(row->user_id, user, sizeof(user));
	if (!rc)
		rc = nb_str_copy_to(row->username, username, sizeof(username));

	if (!rc)
		rc = nb_str_copy_to(row->role, role, sizeof(role));

	if (rc)
		return 0;

	if (out_user_id)
		memcpy(out_user_id, user, strlen(user) + 1);

	if (out_username)
		memcpy(out_username, username, strlen(username) + 1);

	if (out_role)
		memcpy(out_role, role, strlen(role) + 1);

	if (expires_out)
		*expires_out = row->expires_at;

	return 1;
}

int login_token_revoke(struct session_store *store, const char *token)
{
	char hash[65];
	if (!store || token_hash(token, hash))
		return NB_ERR_INVAL;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc
		  : orm_delete_rows(&scope, &orm_fcgi_login_tokens,
				    norm_eq(norm_col(&orm_fcgi_login_tokens, 0), orm_string(hash)),
				    NULL);
}

int login_token_prune(struct session_store *store)
{
	if (!store)
		return NB_ERR_INVAL;

	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc
		  : orm_delete_rows(&scope, &orm_fcgi_login_tokens,
				    norm_le(norm_col(&orm_fcgi_login_tokens, 4),
					    norm_i64(fcgi_store_now())),
				    NULL);
}
