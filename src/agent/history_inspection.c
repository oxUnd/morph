#include "history_internal.h"
#include "persistence/orm/history_store.h"

#include "prompt_context.h"
#include "react.h"
#include "tokenizer.h"
#include <nb/cleanup.h>
#include <nb/buf.h>
#include "errors.h"
#include <nb/log.h>
#include <nb/utf8.h>
#include <errno.h>
#include <limits.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "http/request.h"

static int history_result_exists(const struct model_history_item *items, const char *local_id,
				 const char *provider_id)
{
	for (const struct model_history_item *item = items; item; item = item->next) {
		if (!item->active || strcmp(item->kind, "tool_result") != 0)
			continue;
		if (local_id && local_id[0] && item->tool_call_id && item->tool_call_id[0]) {
			if (strcmp(local_id, item->tool_call_id) == 0)
				return 1;
			continue;
		}
		if (provider_id && item->provider_call_id &&
		    strcmp(provider_id, item->provider_call_id) == 0)
			return 1;
	}
	return 0;
}

static int history_prepare_interrupted(struct history_edit *edit)
{
	const char *interrupted = "tool error: previous execution was interrupted before a result "
				  "was recorded";
	for (struct model_history_item *item = edit->items; item; item = item->next) {
		if (!item->active || strcmp(item->kind, "assistant_tool_calls") || !item->payload_json)
			continue;

		cJSON *root NB_CLEANUP(cJSON_DeleteOwner) =
			cJSON_ParseWithOpts(item->payload_json, NULL, 1);
		cJSON *calls = root ? cJSON_GetObjectItem(root, "calls") : NULL;
		if (!cJSON_IsArray(calls))
			continue;

		for (int i = 0; i < cJSON_GetArraySize(calls); i++) {
			cJSON *call = cJSON_GetArrayItem(calls, i);
			cJSON *local = cJSON_GetObjectItem(call, "tool_call_id");
			cJSON *provider = cJSON_GetObjectItem(call, "provider_call_id");
			cJSON *name = cJSON_GetObjectItem(call, "name");
			const char *input;
			enum tool_input_kind input_kind;
			if (!cJSON_IsString(local) || !cJSON_IsString(provider) || !cJSON_IsString(name) ||
			    !history_tool_input_borrow(call, &input_kind, &input) ||
			    history_result_exists(edit->items, local->valuestring, provider->valuestring))
				continue;

			nb_buf key NB_CLEANUP(nb_buf_cleanup) = {0};
			if (!nb_buf_printf(&key, "result:%s", local->valuestring))
				return NB_ERR_NOMEM;

			const struct model_history_insert repair = {
				.session_id = edit->session_id,
				.turn_id = item->turn_id,
				.kind = "tool_result",
				.role = "tool",
				.content = interrupted,
				.payload_json = "{\"status\":\"interrupted\"}",
				.tool_call_id = local->valuestring,
				.provider_call_id = provider->valuestring,
				.tool_name = name->valuestring,
				.idempotency_key = nb_buf_cstr(&key),
				.token_count = tokenizer_estimate_tokens(interrupted),
				.active = 1,
			};
			int rc = history_edit_append(edit, &repair);
			if (rc != NB_OK)
				return rc;
		}
	}

	return NB_OK;
}

int agent_history_repair_interrupted(struct db *db, int64_t session_id)
{
	struct history_edit edit NB_CLEANUP(history_edit_cleanup) = {0};
	int rc = history_store_edit_copy(db, session_id, &edit);
	if (rc == NB_OK)
		rc = history_prepare_interrupted(&edit);

	return rc == NB_OK ? history_store_edit_commit(db, &edit) : rc;
}

static int history_call_exists(const struct model_history_item *items, const char *local_id,
			       const char *provider_id)
{
	for (const struct model_history_item *item = items; item; item = item->next) {
		cJSON *root;
		cJSON *calls;
		int found = 0;

		if (!item->active || strcmp(item->kind, "assistant_tool_calls") != 0 ||
		    !item->payload_json)
			continue;
		root = cJSON_ParseWithOpts(item->payload_json, NULL, 1);
		calls = root ? cJSON_GetObjectItem(root, "calls") : NULL;
		if (cJSON_IsArray(calls)) {
			for (int i = 0; i < cJSON_GetArraySize(calls); i++) {
				cJSON *call = cJSON_GetArrayItem(calls, i);
				cJSON *local = cJSON_GetObjectItem(call, "tool_call_id");
				cJSON *provider = cJSON_GetObjectItem(call, "provider_call_id");
				cJSON *name = cJSON_GetObjectItem(call, "name");
				const char *input;
				enum tool_input_kind input_kind;

				if (!cJSON_IsString(local) || !cJSON_IsString(provider) ||
				    !cJSON_IsString(name) ||
				    !history_tool_input_borrow(call, &input_kind, &input))
					continue;
				if (local_id && local_id[0] && local->valuestring[0]) {
					if (strcmp(local_id, local->valuestring) == 0)
						found = 1;
				} else if (provider_id &&
					   strcmp(provider_id, provider->valuestring) == 0) {
					found = 1;
				}
				if (found)
					break;
			}
		}
		cJSON_Delete(root);
		if (found)
			return 1;
	}
	return 0;
}

int agent_history_diagnose(const struct model_history_item *items, struct tokenizer *tokenizer,
			   struct agent_history_diagnostic *diagnostic)
{
	const struct model_history_item *item;

	if (!diagnostic)
		return NB_ERR_INVAL;
	memset(diagnostic, 0, sizeof(*diagnostic));
	for (item = items; item; item = item->next) {
		const char *token_text = item->content;

		if (!item->active)
			continue;
		diagnostic->active_items++;
		if (strcmp(item->kind, "assistant_tool_calls") == 0) {
			cJSON *root = item->payload_json
					      ? cJSON_ParseWithOpts(item->payload_json, NULL, 1)
					      : NULL;
			cJSON *calls = root ? cJSON_GetObjectItem(root, "calls") : NULL;

			token_text = item->payload_json;
			if (!cJSON_IsArray(calls)) {
				diagnostic->invalid_payloads++;
			} else {
				for (int i = 0; i < cJSON_GetArraySize(calls); i++) {
					cJSON *call = cJSON_GetArrayItem(calls, i);
					cJSON *local = cJSON_GetObjectItem(call, "tool_call_id");
					cJSON *provider =
						cJSON_GetObjectItem(call, "provider_call_id");
					cJSON *name = cJSON_GetObjectItem(call, "name");
					const char *input;
					enum tool_input_kind input_kind;

					if (!cJSON_IsString(local) || !cJSON_IsString(provider) ||
					    !cJSON_IsString(name) ||
					    !history_tool_input_borrow(call, &input_kind, &input)) {
						diagnostic->invalid_payloads++;
						continue;
					}
					if (!history_result_exists(items, local->valuestring,
								   provider->valuestring))
						diagnostic->dangling_calls++;
				}
			}
			cJSON_Delete(root);
		} else if (strcmp(item->kind, "tool_result") == 0 &&
			   !history_call_exists(items, item->tool_call_id,
						item->provider_call_id)) {
			diagnostic->orphan_results++;
		}
		int tokens = history_item_tokens(item, tokenizer, token_text);

		if (tokens < 0)
			return tokens;
		if (tokens != item->token_count)
			diagnostic->token_mismatches++;
	}
	return 0;
}

int agent_history_repair(struct db *db, int64_t session_id, struct tokenizer *tokenizer,
			 struct agent_history_diagnostic *before, int *changed)
{
	struct history_edit edit NB_CLEANUP(history_edit_cleanup) = {0};
	struct agent_history_diagnostic local = {0};
	int rc = history_store_edit_copy(db, session_id, &edit);
	if (rc != NB_OK)
		return rc;

	rc = agent_history_diagnose(edit.items, tokenizer, before ? before : &local);
	if (rc != NB_OK)
		return rc;

	int changes = before ? before->dangling_calls : local.dangling_calls;
	/* Legacy answers prove a response was delivered, not task success. */
	rc = history_prepare_turn_outcomes(&edit, NULL, "answered", 0, tokenizer, &changes);
	if (rc == NB_OK)
		rc = history_prepare_interrupted(&edit);

	if (rc != NB_OK)
		return rc;

	for (struct model_history_item *item = edit.items; item; item = item->next) {
		if (!item->active)
			continue;

		const char *token_text = item->content;
		int active = strcmp(item->kind, "background_receipt") == 0
			? agent_history_item_replayable(item) : 1;
		if (!strcmp(item->kind, "assistant_tool_calls")) {
			cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = item->payload_json
				? cJSON_ParseWithOpts(item->payload_json, NULL, 1) : NULL;
			cJSON *calls = root ? cJSON_GetObjectItem(root, "calls") : NULL;
			token_text = item->payload_json;
			if (!cJSON_IsArray(calls) || cJSON_GetArraySize(calls) <= 0) {
				active = 0;
			} else {
				for (int i = 0; i < cJSON_GetArraySize(calls); i++) {
					cJSON *call = cJSON_GetArrayItem(calls, i);
					const char *input;
					enum tool_input_kind input_kind;
					if (!cJSON_IsString(cJSON_GetObjectItem(call, "tool_call_id")) ||
					    !cJSON_IsString(cJSON_GetObjectItem(call, "provider_call_id")) ||
					    !cJSON_IsString(cJSON_GetObjectItem(call, "name")) ||
					    !history_tool_input_borrow(call, &input_kind, &input)) {
						active = 0;
						break;
					}
				}
			}
		} else if (!strcmp(item->kind, "tool_result") &&
			   !history_call_exists(edit.items, item->tool_call_id, item->provider_call_id)) {
			active = 0;
			nb_log_write(db->logger, NB_LOG_WARN,
				"deactivating orphan history tool result %lld", (long long)item->id);
		}

		int tokens = history_item_tokens(item, tokenizer, token_text);
		if (tokens < 0)
			return tokens;

		if (active != item->active || tokens != item->token_count) {
			item->active = active;
			item->token_count = tokens;
			changes++;
		}
	}

	for (struct model_history_item *item = edit.items; item; item = item->next) {
		if (!item->active || strcmp(item->kind, "tool_result") ||
		    history_call_exists(edit.items, item->tool_call_id, item->provider_call_id))
			continue;

		nb_log_write(db->logger, NB_LOG_WARN,
			"deactivating orphan history tool result %lld", (long long)item->id);
		item->active = 0;
		changes++;
	}

	rc = history_store_edit_commit(db, &edit);
	if (rc == NB_OK && changed)
		*changed = changes;

	return rc;
}
