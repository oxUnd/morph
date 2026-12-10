#include "persistence/orm/fcgi_shares.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_quota.h"
#include "persistence/orm/fcgi_quota_internal.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include <nb/random.h>
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>

void fcgi_share_cleanup(struct fcgi_share *share)
{
	free(share->document);
	memset(share, 0, sizeof(*share));
}

static int share_id_valid(const char *id)
{
	if (!id || strlen(id) != FCGI_SHARE_ID_CAPACITY - 1 || strncmp(id, "shr_", 4))
		return 0;

	for (const char *cursor = id + 4; *cursor; cursor++) {
		if (!strchr("0123456789abcdef", *cursor))
			return 0;
	}

	return 1;
}

static int share_select(struct session_store *store, struct norm_expr where, struct fcgi_share *out,
			char user[64], char session[64], int include_document)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const size_t metadata[] = {0, 6};
	const struct norm_select_query query = {
		.where = where,
		.fields = include_document ? NULL : metadata,
		.field_count = include_document ? 0 : NB_ARRAY_SIZE(metadata),
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, &orm_fcgi_share, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_share_row *row = norm_rows_at(rows, 0);
	if (!row)
		return NB_ERR_NOT_FOUND;

	rc = nb_str_copy_to(row->id, out->id, sizeof(out->id));
	if (!rc && user)
		rc = nb_str_copy_to(row->user_id, user, 64);

	if (!rc && session)
		rc = nb_str_copy_to(row->session_id, session, 64);

	if (rc)
		return rc;

	out->created_at = row->created_at;
	if (!include_document)
		return NB_OK;

	out->document = orm_text_copy(row->document_json);
	return out->document ? NB_OK : NB_ERR_NOMEM;
}

int store_share_get_owned(struct session_store *store, const char *user, const char *session,
			  const char *response, struct fcgi_share *out)
{
	if (!store || !user || !session || !response || !out || out->document)
		return NB_ERR_INVAL;

	int64_t runtime_id = 0;
	int rc = store_session_resolve(store, session, user, &runtime_id);
	if (rc)
		return rc;

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_share, 1), orm_string(user)),
		norm_eq(norm_col(&orm_fcgi_share, 2), orm_string(session)),
		norm_eq(norm_col(&orm_fcgi_share, 3), orm_string(response)),
	};
	return share_select(store, norm_and(predicates, NB_ARRAY_SIZE(predicates)), out, NULL, NULL,
			    0);
}

int store_share_get_public(struct session_store *store, const char *id, struct fcgi_share *out)
{
	if (!store || !out || out->document)
		return NB_ERR_INVAL;

	if (!share_id_valid(id))
		return NB_ERR_NOT_FOUND;

	struct fcgi_share result NB_CLEANUP(fcgi_share_cleanup) = {0};
	char user[64], session[64];
	int rc = share_select(store, norm_eq(norm_col(&orm_fcgi_share, 0), orm_string(id)), &result,
			      user, session, 1);
	struct fcgi_user active = {0};
	if (!rc)
		rc = store_user_get_active(store, user, &active);

	if (!rc && !store_session_owned_by(store, session, user))
		rc = NB_ERR_NOT_FOUND;

	if (rc)
		return rc;

	*out = result;
	result.document = NULL;
	return NB_OK;
}

static int share_insert(struct session_store *store, const char *user, const char *session,
			const char *response, const char *document, const char *id)
{
	int64_t runtime_id = 0;
	int rc = store_session_resolve(store, session, user, &runtime_id);
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	const struct orm_fcgi_share_row row = {
		.id = nb_str_from_cstr(id),
		.user_id = nb_str_from_cstr(user),
		.session_id = nb_str_from_cstr(session),
		.response_id = nb_str_from_cstr(response),
		.document_json = nb_str_from_cstr(document),
		.size_bytes = (int64_t)strlen(document),
		.created_at = fcgi_store_now(),
	};
	return rc ? rc : orm_insert_row(&scope, &orm_fcgi_share, &row, NULL, NULL);
}

int store_share_create(struct session_store *store, const char *user, const char *session,
		       const char *response, const char *document, struct fcgi_share *out)
{
	if (!store || !user || !session || !response || !*response || strlen(response) >= 96 ||
	    !document || !*document || !out || out->document)
		return NB_ERR_INVAL;

	size_t bytes = strlen(document);
	if (bytes > FCGI_SHARE_DOCUMENT_MAX)
		return NB_ERR_TOO_BIG;

	int rc = store_share_get_owned(store, user, session, response, out);
	if (rc != NB_ERR_NOT_FOUND)
		return rc;

	int64_t runtime_id = 0;
	rc = store_session_resolve(store, session, user, &runtime_id);
	if (rc)
		return rc;

	nb_buf id NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_append_cstr(&id, "shr_"))
		return NB_ERR_NOMEM;

	rc = nb_random_hex(&id, 32, NULL);
	int64_t reserved = 0;
	if (!rc)
		rc = store_quota_reserve_storage(store, user, (int64_t)bytes, (int64_t)bytes,
						 &reserved);

	if (rc)
		return rc;

	rc = fcgi_store_transaction_begin(store);
	if (!rc)
		rc = fcgi_store_transaction_end(store, share_insert(store, user, session, response,
								    document, nb_buf_cstr(&id)));

	if (rc) {
		int release = store_quota_release_storage(store, user, reserved);
		if (release)
			return release;

		struct fcgi_share existing NB_CLEANUP(fcgi_share_cleanup) = {0};
		if (!store_share_get_owned(store, user, session, response, &existing)) {
			*out = existing;
			existing.document = NULL;
			return NB_OK;
		}

		return rc;
	}

	return store_share_get_owned(store, user, session, response, out);
}

static int shares_delete(struct orm_scope *scope, const char *user, struct norm_expr where)
{
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const size_t selected[] = {5};
	const struct norm_select_query query = {
		.where = where,
		.fields = selected,
		.field_count = NB_ARRAY_SIZE(selected),
	};
	int rc = orm_select_rows(scope, &orm_fcgi_share, &query, &rows);
	for (size_t index = 0; !rc && index < norm_rows_count(rows); index++) {
		const struct orm_fcgi_share_row *row = norm_rows_at(rows, index);
		rc = orm_fcgi_storage_add(scope, user, -row->size_bytes);
	}

	return rc ? rc : orm_delete_rows(scope, &orm_fcgi_share, where, NULL);
}

int orm_fcgi_shares_forget(struct orm_scope *scope, const char *user, const char *session)
{
	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_share, 1), orm_string(user)),
		norm_eq(norm_col(&orm_fcgi_share, 2), orm_string(session)),
	};
	return shares_delete(scope, user, norm_and(predicates, NB_ARRAY_SIZE(predicates)));
}

static int share_revoke_write(struct session_store *store, const char *user, const char *session,
			      const char *response)
{
	int64_t runtime_id = 0;
	int rc = store_session_resolve(store, session, user, &runtime_id);
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_share, 1), orm_string(user)),
		norm_eq(norm_col(&orm_fcgi_share, 2), orm_string(session)),
		norm_eq(norm_col(&orm_fcgi_share, 3), orm_string(response)),
	};
	return rc ? rc
		  : shares_delete(&scope, user, norm_and(predicates, NB_ARRAY_SIZE(predicates)));
}

int store_share_revoke(struct session_store *store, const char *user, const char *session,
		       const char *response)
{
	if (!store || !user || !session || !response)
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(store,
					       share_revoke_write(store, user, session, response));
}
