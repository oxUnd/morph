#include "history_store.h"
#include "history_models.h"
#include "internal.h"
#include "errors.h"

static void history_edit_list_cleanup(struct model_history_item **owner)
{
	model_history_free_list(*owner);
	*owner = NULL;
}

void history_edit_cleanup(struct history_edit *edit)
{
	history_edit_list_cleanup(&edit->expected);
	history_edit_list_cleanup(&edit->items);
	edit->session_id = 0;
}

int history_store_edit_copy(struct db *db, int64_t session_id, struct history_edit *edit)
{
	struct history_edit prepared NB_CLEANUP(history_edit_cleanup) = {0};
	if (!edit || session_id <= 0)
		return NB_ERR_INVAL;

	if (edit->expected || edit->items || edit->session_id)
		return NB_ERR_EXISTS;

	int count = 0;
	prepared.session_id = session_id;
	int rc = model_history_list_copy(db, session_id, 0, &prepared.expected, &count);
	if (rc != NB_OK)
		return rc;

	struct model_history_item **tail = &prepared.items;
	for (const struct model_history_item *item = prepared.expected; item; item = item->next) {
		rc = orm_history_item_clone(item, tail);
		if (rc != NB_OK)
			return rc;

		tail = &(*tail)->next;
	}

	*edit = prepared;
	memset(&prepared, 0, sizeof(prepared));
	return NB_OK;
}

int history_edit_append(struct history_edit *edit, const struct model_history_insert *item)
{
	if (!edit || !item || item->session_id != edit->session_id || !item->kind || !item->role)
		return NB_ERR_INVAL;

	struct model_history_item source = {
		.session_id = item->session_id,
		.turn_id = (char *)item->turn_id,
		.content = (char *)item->content,
		.payload_json = (char *)item->payload_json,
		.tool_call_id = (char *)item->tool_call_id,
		.provider_call_id = (char *)item->provider_call_id,
		.tool_name = (char *)item->tool_name,
		.idempotency_key = (char *)item->idempotency_key,
		.token_count = item->token_count,
		.truncated = item->truncated,
		.active = item->active,
	};
	if (nb_str_copy_to(nb_str_from_cstr(item->kind), source.kind, sizeof(source.kind)) != NB_OK ||
	    nb_str_copy_to(nb_str_from_cstr(item->role), source.role, sizeof(source.role)) != NB_OK)
		return NB_ERR_RANGE;

	struct model_history_item **tail = &edit->items;
	while (*tail)
		tail = &(*tail)->next;

	return orm_history_item_clone(&source, tail);
}

static int history_edit_validate(const struct history_edit *edit)
{
	const struct model_history_item *item = edit->items;
	for (const struct model_history_item *expected = edit->expected; expected;
	     expected = expected->next) {
		if (!item || !orm_history_item_identity_equal(expected, item))
			return NB_ERR_INVAL;

		item = item->next;
	}

	for (; item; item = item->next) {
		if (item->id || item->sequence_no || item->session_id != edit->session_id)
			return NB_ERR_INVAL;
	}

	return NB_OK;
}

static int history_edit_apply(struct orm_scope *scope, const struct history_edit *edit)
{
	const struct model_history_item *expected = edit->expected;
	for (const struct model_history_item *item = edit->items; item; item = item->next) {
		int rc;
		if (expected) {
			bool same_payload = item->payload_json && expected->payload_json
				? !strcmp(item->payload_json, expected->payload_json)
				: item->payload_json == expected->payload_json;
			if (same_payload && item->active == expected->active &&
			    item->token_count == expected->token_count) {
				expected = expected->next;
				continue;
			}

			const struct norm_assignment changes[] = {
				{.column = norm_col(&history_model, HIST_ACTIVE),
				 .value = norm_i32(item->active)},
				{.column = norm_col(&history_model, HIST_TOKEN_COUNT),
				 .value = norm_i32(item->token_count)},
				{.column = norm_col(&history_model, HIST_PAYLOAD_JSON),
				 .value = item->payload_json ? orm_string(item->payload_json)
							    : norm_null()},
			};
			rc = orm_update_rows(scope, &history_model, changes, NB_ARRAY_SIZE(changes),
				norm_eq(norm_col(&history_model, HIST_ID), norm_i64(item->id)), NULL);
			expected = expected->next;
		} else {
			const struct model_history_insert append = {
				.session_id = item->session_id, .turn_id = item->turn_id,
				.kind = item->kind, .role = item->role, .content = item->content,
				.payload_json = item->payload_json, .tool_call_id = item->tool_call_id,
				.provider_call_id = item->provider_call_id, .tool_name = item->tool_name,
				.idempotency_key = item->idempotency_key, .token_count = item->token_count,
				.truncated = item->truncated, .active = item->active,
			};
			rc = model_history_add((struct db *)scope->database, &append, NULL);
		}

		if (rc != NB_OK)
			return rc;
	}

	return NB_OK;
}

static int history_edit_commit_scoped(struct orm_scope *scope, const struct history_edit *edit)
{
	struct model_history_item *current NB_CLEANUP(history_edit_list_cleanup) = NULL;
	int rc = history_edit_validate(edit);
	if (rc != NB_OK)
		return rc;

	int count = 0;
	rc = model_history_list_copy((struct db *)scope->database, edit->session_id, 0,
		&current, &count);
	if (rc == NB_OK && !orm_history_items_equal(current, edit->expected))
		rc = NB_ERR_AGAIN;

	if (rc == NB_OK)
		rc = history_edit_apply(scope, edit);

	return rc;
}

static int history_transaction_finish(struct orm_scope *scope, int status)
{
	if (status == NB_OK)
		status = orm_transaction_commit(scope);

	if (status != NB_OK && norm_tx_get_state(scope->connection) != NORM_TX_IDLE)
		orm_transaction_rollback(scope);

	return status;
}

int history_store_edit_commit(struct db *db, const struct history_edit *edit)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	if (!edit || edit->session_id <= 0)
		return NB_ERR_INVAL;

	int rc = orm_scope_begin(db, &scope);
	if (rc == NB_OK)
		rc = orm_transaction_begin(&scope, NORM_SQLITE_IMMEDIATE);

	if (rc != NB_OK)
		return rc == NB_ERR_STATE ? MORPH_ERR_DB : rc;

	rc = history_edit_commit_scoped(&scope, edit);
	return history_transaction_finish(&scope, rc);
}

int history_store_turn_commit(struct db *db, const struct history_turn_write *write,
			      struct history_turn_result *result)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	if (!write || write->session_id <= 0 || (write->message_count && !write->messages) ||
	    (write->edit && write->edit->session_id != write->session_id) ||
	    (write->append && write->append->session_id != write->session_id))
		return NB_ERR_INVAL;

	if (result)
		memset(result, 0, sizeof(*result));

	for (size_t i = 0; i < write->message_count; i++) {
		if (!write->messages[i].role || !write->messages[i].content)
			return NB_ERR_INVAL;
	}

	int rc = orm_scope_begin(db, &scope);
	if (rc == NB_OK)
		rc = orm_transaction_begin(&scope, NORM_SQLITE_IMMEDIATE);

	if (rc != NB_OK)
		return rc == NB_ERR_STATE ? MORPH_ERR_DB : rc;

	if (write->edit)
		rc = history_edit_commit_scoped(&scope, write->edit);

	for (size_t i = 0; rc == NB_OK && i < write->message_count; i++) {
		const struct history_turn_message *message = &write->messages[i];
		rc = write->turn_id && write->turn_id[0]
			? message_add_with_turn_id(db, write->session_id, message->role,
				message->content, message->tokens, write->turn_id)
			: message_add(db, write->session_id, message->role, message->content,
				message->tokens);
		if (rc == NB_OK && write->update_tokens)
			rc = session_update_tokens(db, write->session_id, message->tokens);

		if (result && !strcmp(message->role, "user"))
			result->user_rc = rc;
		else if (result && !strcmp(message->role, "assistant"))
			result->assistant_rc = rc;
	}

	if (rc == NB_OK && write->append)
		rc = model_history_add(db, write->append, NULL);

	return history_transaction_finish(&scope, rc);
}
