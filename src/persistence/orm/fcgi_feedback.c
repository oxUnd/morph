#include "persistence/orm/fcgi_feedback.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "cJSON.h"
#include <string.h>

static bool valid_identity(const char *value, size_t capacity)
{
	return value && *value && strlen(value) < capacity;
}

static int feedback_write(struct session_store *store, const char *user, const char *session,
			  const char *response, int64_t sequence, const char *turn,
			  const char *rating)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	int64_t runtime_id = 0;
	int rc = store_session_resolve(store, session, user, &runtime_id);
	if (!rc)
		rc = orm_scope_begin(&store->db, &scope);

	if (rc)
		return rc;

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_response_feedback, 0), orm_string(user)),
		norm_eq(norm_col(&orm_fcgi_response_feedback, 1), orm_string(session)),
		norm_eq(norm_col(&orm_fcgi_response_feedback, 2), orm_string(response)),
	};
	if (!rating)
		return orm_delete_rows(&scope, &orm_fcgi_response_feedback,
				       norm_and(predicates, NB_ARRAY_SIZE(predicates)), NULL);

	int64_t now = fcgi_store_now();
	const struct orm_fcgi_response_feedback_row row = {
		.user_id = nb_str_from_cstr(user),
		.session_id = nb_str_from_cstr(session),
		.response_id = nb_str_from_cstr(response),
		.message_sequence = sequence,
		.turn_id = nb_str_from_cstr(turn),
		.rating = nb_str_from_cstr(rating),
		.created_at = now,
		.updated_at = now,
	};
	const size_t keys[] = {0, 1, 2};
	const struct norm_assignment changes[] = {
		{.column = norm_col(&orm_fcgi_response_feedback, 5), .value = orm_string(rating)},
		{.column = norm_col(&orm_fcgi_response_feedback, 7), .value = norm_i64(now)},
	};
	const struct norm_conflict conflict = {.action = NORM_CONFLICT_UPDATE,
					       .fields = keys,
					       .field_count = NB_ARRAY_SIZE(keys),
					       .set = changes,
					       .set_count = NB_ARRAY_SIZE(changes)};
	const struct norm_insert_options options = {.conflict = &conflict};
	return orm_insert_row(&scope, &orm_fcgi_response_feedback, &row, &options, NULL);
}

int store_response_feedback_set(struct session_store *store, const char *user, const char *session,
				const char *response, int64_t sequence, const char *turn,
				const char *rating)
{
	if (!store || !valid_identity(user, 64) || !valid_identity(session, 64) ||
	    !valid_identity(response, FCGI_RESPONSE_FEEDBACK_ID_CAPACITY) || sequence <= 0 ||
	    !turn || strlen(turn) >= 64 ||
	    (rating && strcmp(rating, "up") && strcmp(rating, "down")))
		return NB_ERR_INVAL;

	int rc = fcgi_store_transaction_begin(store);
	return rc ? rc
		  : fcgi_store_transaction_end(store, feedback_write(store, user, session, response,
								     sequence, turn, rating));
}

int store_response_feedback_list(struct session_store *store, const char *user, const char *session,
				 const char *const *responses, size_t count, char **json)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (!store || !valid_identity(user, 64) || !valid_identity(session, 64) ||
	    count > FCGI_RESPONSE_FEEDBACK_PAGE_MAX || (count && !responses) || !json || *json)
		return NB_ERR_INVAL;

	struct norm_value values[FCGI_RESPONSE_FEEDBACK_PAGE_MAX] = {0};
	for (size_t i = 0; i < count; i++) {
		if (!valid_identity(responses[i], FCGI_RESPONSE_FEEDBACK_ID_CAPACITY))
			return NB_ERR_INVAL;

		values[i] = orm_string(responses[i]);
	}

	int64_t runtime_id = 0;
	int rc = store_session_resolve(store, session, user, &runtime_id);
	if (rc)
		return rc;

	result = cJSON_CreateObject();
	if (!result)
		return NB_ERR_NOMEM;

	const struct norm_expr predicates[] = {
		norm_eq(norm_col(&orm_fcgi_response_feedback, 0), orm_string(user)),
		norm_eq(norm_col(&orm_fcgi_response_feedback, 1), orm_string(session)),
		norm_in(norm_col(&orm_fcgi_response_feedback, 2), values, count),
	};
	const struct norm_select_query query = {.where = norm_and(predicates, 3)};
	if (count)
		rc = orm_scope_begin(&store->db, &scope);

	if (!rc && count)
		rc = orm_select_rows(&scope, &orm_fcgi_response_feedback, &query, &rows);

	if (rc)
		return rc;

	for (size_t i = 0; i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_response_feedback_row *row = norm_rows_at(rows, i);
		if (!cJSON_AddStringToObject(result, row->response_id.ptr, row->rating.ptr))
			return NB_ERR_NOMEM;
	}

	*json = cJSON_PrintUnformatted(result);
	return *json ? NB_OK : NB_ERR_NOMEM;
}
