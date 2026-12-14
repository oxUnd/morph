#include "persistence/orm/fcgi_canvas_operation.h"
#include "persistence/orm/fcgi_canvas_internal.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/str.h>
#include <nb/utf8.h>

#define CANVAS_OPERATION_LIMIT 256U
#define CANVAS_DELTA_LIMIT (512U * 1024U)
#define CANVAS_JOURNAL_BYTES (8U * 1024U * 1024U)
#define CANVAS_MAX_SEQUENCE INT64_C(9007199254740991)

enum operation_column {
	OP_KEY,
	OP_SESSION,
	OP_ACTOR,
	OP_SEQUENCE,
	OP_REQUEST,
	OP_BASE,
	OP_REVISION,
	OP_DELTA,
	OP_BYTES
};

int orm_fcgi_canvas_sequence(struct session_store *store, const char *session, int64_t *out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const struct norm_model *model = &orm_fcgi_canvas_operation;
	const size_t columns[] = {OP_SEQUENCE};
	const struct norm_order order = {
		.column = norm_col(model, OP_SEQUENCE),
		.direction = NORM_DESC,
	};
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(model, OP_SESSION), orm_string(session)),
		.fields = columns,
		.field_count = NB_ARRAY_SIZE(columns),
		.order = &order,
		.order_count = 1,
		.has_limit = true,
		.limit = 1,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, model, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_canvas_operation_row *last = norm_rows_at(rows, 0);
	*out = last ? last->sequence : 0;
	return NB_OK;
}

/* The materialized board is the checkpoint. Keep a contiguous replay suffix,
 * measuring only sizes and sequence numbers while the write transaction is held. */
static int operation_prune(struct orm_scope *scope, nb_str session)
{
	const struct norm_model *model = &orm_fcgi_canvas_operation;
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	const size_t columns[] = {OP_SEQUENCE, OP_BYTES};
	const struct norm_order order = {
		.column = norm_col(model, OP_SEQUENCE),
		.direction = NORM_DESC,
	};
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(model, OP_SESSION), norm_text(session)),
		.fields = columns,
		.field_count = NB_ARRAY_SIZE(columns),
		.order = &order,
		.order_count = 1,
		.has_limit = true,
		.limit = CANVAS_OPERATION_LIMIT + 1,
	};
	int rc = orm_select_rows(scope, model, &query, &rows);
	if (rc)
		return rc;

	int64_t bytes = 0;
	for (size_t i = 0; i < norm_rows_count(rows); i++) {
		const struct orm_fcgi_canvas_operation_row *row = norm_rows_at(rows, i);
		bytes += row->delta_bytes;
		if (i < CANVAS_OPERATION_LIMIT && bytes <= CANVAS_JOURNAL_BYTES)
			continue;

		const struct norm_expr predicates[] = {
			norm_eq(norm_col(model, OP_SESSION), norm_text(session)),
			norm_le(norm_col(model, OP_SEQUENCE), norm_i64(row->sequence)),
		};
		return orm_delete_rows(scope, model,
				       norm_and(predicates, NB_ARRAY_SIZE(predicates)), NULL);
	}

	return NB_OK;
}

static int operation_write(struct session_store *store, struct orm_fcgi_canvas_operation_row *row,
			   const char *document, struct canvas_operation_ack *ack)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	const char *session = row->session_id.ptr;
	const char *actor = row->actor_id.ptr;
	const struct norm_model *model = &orm_fcgi_canvas_operation;
	const struct norm_select_query query = {
		.where = norm_eq(norm_col(model, OP_KEY), norm_text(row->id)),
	};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc)
		rc = orm_select_rows(&scope, model, &query, &rows);

	if (rc)
		return rc;

	const struct orm_fcgi_canvas_operation_row *prior = norm_rows_at(rows, 0);
	if (prior) {
		rc = canvas_board_get(store, session, actor, &board);
		if (rc)
			return rc;

		if (!strcmp(board.role, "viewer"))
			return NB_ERR_NOT_PERMITTED;

		rc = orm_fcgi_canvas_digest(document, ack->revision);
		if (rc)
			return rc;

		if (!nb_str_eq(prior->base_revision, row->base_revision) ||
		    !nb_str_eq(prior->delta_json, row->delta_json) ||
		    !nb_str_eq_cstr(prior->revision, ack->revision))
			return NB_ERR_AGAIN;

		ack->sequence = prior->sequence;
		ack->replayed = true;
	} else {
		rc = orm_fcgi_canvas_write(store, session, actor, row->base_revision.ptr, document,
					   &board);
		if (!rc)
			rc = orm_fcgi_canvas_sequence(store, session, &row->sequence);

		if (rc)
			return rc;

		if (row->sequence >= CANVAS_MAX_SEQUENCE)
			return NB_ERR_RANGE;

		row->sequence++;
		row->revision = nb_str_from_cstr(board.revision);
		rc = orm_insert_row(&scope, model, row, NULL, NULL);
		if (!rc)
			rc = operation_prune(&scope, row->session_id);

		if (!rc)
			rc = nb_str_copy_to(row->revision, ack->revision, sizeof(ack->revision));

		if (rc)
			return rc;

		ack->sequence = row->sequence;
	}

	return nb_str_copy_to(nb_str_from_cstr(board.id), ack->id, sizeof(ack->id));
}

int canvas_operation_commit(struct session_store *store, const char *session, const char *actor,
			    const char *expected, const cJSON *envelope,
			    struct canvas_operation_ack *out)
{
	const cJSON *board = cJSON_GetObjectItemCaseSensitive(envelope, "document");
	const cJSON *operation = cJSON_GetObjectItemCaseSensitive(envelope, "operation");
	const cJSON *delta = cJSON_GetObjectItemCaseSensitive(operation, "delta");
	const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(operation, "id"));
	if (!store || !session || !actor || !out || !expected || !cJSON_IsObject(board) ||
	    !cJSON_IsObject(operation) || !cJSON_IsObject(delta) || !id || !*id ||
	    strlen(id) > 100 || nb_utf8_validate(nb_str_from_cstr(id), NULL) != NB_UTF8_OK)
		return NB_ERR_INVAL;

	nb_buf key NB_CLEANUP(nb_buf_destroy) = {0};
	char *document NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(board);
	char *changes NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(delta);
	if (!document || !changes || !nb_buf_printf(&key, "%s:%s:%s", session, actor, id))
		return NB_ERR_NOMEM;

	size_t bytes = strlen(changes);
	if (bytes > CANVAS_DELTA_LIMIT || strlen(document) > FCGI_CANVAS_BYTES_LIMIT ||
	    nb_utf8_validate(nb_str_from_parts(changes, bytes), NULL) != NB_UTF8_OK)
		return NB_ERR_INVAL;

	struct orm_fcgi_canvas_operation_row row = {
		.id = nb_buf_str(&key),
		.session_id = nb_str_from_cstr(session),
		.actor_id = nb_str_from_cstr(actor),
		.operation_id = nb_str_from_cstr(id),
		.base_revision = nb_str_from_cstr(expected),
		.delta_json = nb_str_from_parts(changes, bytes),
		.delta_bytes = (int64_t)bytes,
	};
	struct canvas_operation_ack ack = {0};
	int rc = fcgi_store_transaction_begin(store);
	if (!rc)
		rc = fcgi_store_transaction_end(store,
						operation_write(store, &row, document, &ack));

	if (!rc)
		*out = ack;

	return rc;
}

static int operation_read(struct session_store *store, const char *session, int64_t after,
			  struct norm_rows **out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	const struct norm_model *model = &orm_fcgi_canvas_operation;
	const struct norm_expr predicates[] = {
		norm_eq(norm_col(model, OP_SESSION), orm_string(session)),
		norm_gt(norm_col(model, OP_SEQUENCE), norm_i64(after)),
	};
	const struct norm_order order = {
		.column = norm_col(model, OP_SEQUENCE),
		.direction = NORM_ASC,
	};
	const struct norm_select_query query = {
		.where = norm_and(predicates, NB_ARRAY_SIZE(predicates)),
		.order = &order,
		.order_count = 1,
		.has_limit = true,
		.limit = CANVAS_OPERATION_LIMIT,
	};
	int rc = orm_scope_begin(&store->db, &scope);
	return rc ? rc : orm_select_rows(&scope, model, &query, out);
}

static int operation_append(cJSON *items, const struct orm_fcgi_canvas_operation_row *row)
{
	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!item || !cJSON_AddNumberToObject(item, "seq", (double)row->sequence) ||
	    !cJSON_AddStringToObject(item, "id", row->operation_id.ptr) ||
	    !cJSON_AddStringToObject(item, "revision", row->revision.ptr) ||
	    !cJSON_AddStringToObject(item, "base_revision", row->base_revision.ptr) ||
	    !cJSON_AddRawToObject(item, "delta", row->delta_json.ptr) ||
	    !cJSON_AddItemToArray(items, item))
		return NB_ERR_NOMEM;

	item = NULL;
	return NB_OK;
}

int canvas_operation_list(struct session_store *store, const char *session, const char *actor,
			  const char *username, int64_t after, char **out)
{
	if (!store || !session || !actor || !username || after < 0 || after > CANVAS_MAX_SEQUENCE ||
	    !out || *out)
		return NB_ERR_INVAL;

	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	int64_t sequence = 0;
	int rc = orm_write_begin(&store->db, NORM_SQLITE_DEFERRED);
	if (rc)
		return rc;

	rc = canvas_board_get(store, session, actor, &board);
	if (!rc)
		rc = orm_fcgi_canvas_sequence(store, session, &sequence);

	bool reset = after < board.member_since || after > sequence ||
		     sequence - after > CANVAS_OPERATION_LIMIT;
	if (!rc && !reset && after != sequence)
		rc = operation_read(store, session, after, &rows);

	rc = orm_write_finish(&store->db, rc);
	if (rc)
		return rc;

	if (!reset && (int64_t)norm_rows_count(rows) != sequence - after)
		reset = true;

	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = response ? cJSON_AddArrayToObject(response, "items") : NULL;
	if (!items || !cJSON_AddNumberToObject(response, "seq", (double)sequence) ||
	    !cJSON_AddStringToObject(response, "revision", board.revision) ||
	    !cJSON_AddStringToObject(response, "role", board.role) ||
	    !cJSON_AddStringToObject(response, "username", username) ||
	    !cJSON_AddBoolToObject(response, "reset", reset))
		return NB_ERR_NOMEM;

	for (size_t i = 0; !reset && i < norm_rows_count(rows); i++) {
		rc = operation_append(items, norm_rows_at(rows, i));
		if (rc)
			return rc;
	}

	*out = cJSON_PrintUnformatted(response);
	return *out ? NB_OK : NB_ERR_NOMEM;
}
