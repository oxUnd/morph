#include "history_store.h"
#include "internal.h"
#include "history_models.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static void history_list_cleanup(struct model_history_item **owner)
{
	model_history_free_list(*owner);
	*owner = NULL;
}

void history_compaction_selection_cleanup(struct history_compaction_selection *selection)
{
	history_list_cleanup(&selection->items);
	nb_vec_destroy(&selection->preserved);
	selection->cutoff = 0;
}

int history_store_compaction_select(struct db *db, int64_t session_id, int user_tokens,
				    int recent_tokens, int rounds,
				    struct history_compaction_selection *selection)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct history_compaction_selection prepared
		NB_CLEANUP(history_compaction_selection_cleanup) = {0};
	if (!selection)
		return NB_ERR_INVAL;

	if (selection->items || selection->preserved.data || selection->cutoff)
		return NB_ERR_EXISTS;

	int rc = orm_scope_begin(db, &scope);
	if (rc == 0)
		rc = orm_savepoint_begin(&scope, "history_selection");

	if (rc != 0)
		return rc;

	rc = model_history_select_retained(db, session_id, user_tokens, recent_tokens, rounds,
					  &prepared.preserved);
	if (rc == 0)
		rc = history_store_last_sequence(db, session_id, &prepared.cutoff);

	int count = 0;
	if (rc == 0) {
		prepared.items = model_history_list(db, session_id, 0, &count);
		if (count < 0)
			rc = NB_ERR_IO;
	}

	rc = orm_savepoint_finish(&scope, "history_selection", rc);
	if (rc == 0) {
		*selection = prepared;
		memset(&prepared, 0, sizeof(prepared));
	}

	return rc;
}

int history_store_compaction_preview(const struct history_compaction_request *request,
				     struct model_history_item **items, int *count)
{
	struct model_history_item *candidate NB_CLEANUP(history_list_cleanup) = NULL;
	struct model_history_item **tail = &candidate;
	if (!request || !request->selection || !request->summary || !request->summary[0] ||
	    request->session_id <= 0 || request->summary_tokens < 0 || !items || !count ||
	    request->selection->cutoff < 0 || request->selection->cutoff == INT64_MAX)
		return NB_ERR_INVAL;

	if (*items)
		return NB_ERR_EXISTS;

	int kept = 0;
	for (const struct model_history_item *item = request->selection->items; item;
	     item = item->next) {
		int retained = 0;
		for (size_t i = 0; i < request->selection->preserved.len; i++) {
			const int64_t *id = nb_vec_at(&request->selection->preserved, i);
			retained |= item->id == *id;
		}

		if (!retained)
			continue;

		int rc = orm_history_item_clone(item, tail);
		if (rc != 0)
			return rc;

		(*tail)->active = 1;
		tail = &(*tail)->next;
		kept++;
	}

	const struct model_history_item summary = {
		.session_id = request->session_id,
		.sequence_no = request->selection->cutoff + 1,
		.turn_id = (char *)request->turn_id,
		.kind = "compaction_summary",
		.role = "system",
		.content = (char *)request->summary,
		.token_count = request->summary_tokens,
		.active = 1,
	};
	int rc = orm_history_item_clone(&summary, tail);
	if (rc != 0)
		return rc;

	*items = candidate;
	candidate = NULL;
	*count = kept + 1;
	return 0;
}

int history_store_compaction_commit(struct db *db,
				    const struct history_compaction_request *request,
				    struct model_history_item **items, int *count)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct model_history_item *current NB_CLEANUP(history_list_cleanup) = NULL;
	struct model_history_item *committed NB_CLEANUP(history_list_cleanup) = NULL;
	if (!request || !request->selection || !items || !count ||
	    (request->source_count && !request->source_ids))
		return NB_ERR_INVAL;

	if (*items)
		return NB_ERR_EXISTS;

	int rc = orm_scope_begin(db, &scope);
	if (rc == 0)
		rc = orm_savepoint_begin(&scope, "history_replay");

	if (rc != 0)
		return rc;

	int actual_count = 0;
	current = model_history_list(db, request->session_id, 0, &actual_count);
	rc = actual_count < 0 ? NB_ERR_IO
	     : orm_history_items_equal(current, request->selection->items) ? 0 : NB_ERR_AGAIN;
	int64_t summary_id = 0;
	if (rc == 0)
		rc = model_history_compact_selected(db, request->session_id, request->turn_id,
			request->summary, request->summary_tokens, request->input_tokens,
			request->trigger_kind, &summary_id, &request->selection->preserved,
			request->selection->cutoff);

	if (rc == 0 && request->source_count)
		rc = history_store_add_summary_sources(db, summary_id, request->source_ids,
						       request->source_count);

	if (rc == 0) {
		committed = model_history_list(db, request->session_id, 1, &actual_count);
		if (actual_count < 0)
			rc = NB_ERR_IO;
	}

	rc = orm_savepoint_finish(&scope, "history_replay", rc);
	if (rc == 0) {
		*items = committed;
		committed = NULL;
		*count = actual_count;
	}

	return rc;
}
