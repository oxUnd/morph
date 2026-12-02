#include "history.h"
#include "persistence/orm/business_store.h"
#include "persistence/orm/agent_store.h"
#include "history_internal.h"

#include "prompt_context.h"
#include "react.h"
#include "tokenizer.h"
#include <nb/cleanup.h>
#include <nb/buf.h>
#include "errors.h"
#include "cJSON.h"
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

int agent_history_record_request(struct react_context *ctx, const struct model *model,
				 const char *system_prompt, const struct chat_message *messages,
				 int count, const struct tool_desc *tools, int tool_count)
{
	cJSON *input = NULL;
	char *json;
	char *safe;
	int rc;

	if (!ctx || !model)
		return NB_ERR_INVAL;
	if (!ctx->history_enabled || !ctx->history_db || ctx->history_session_id <= 0)
		return 0;
	rc = model_input_snapshot_create(model, system_prompt, messages, count, tools, tool_count,
					 &input);
	if (rc != 0)
		return rc;
	json = cJSON_PrintUnformatted(input);
	cJSON_Delete(input);
	if (!json)
		return NB_ERR_NOMEM;
	safe = history_redacted_json_create(ctx, json);
	free(json);
	if (!safe)
		return NB_ERR_NOMEM;
	rc = request_snapshot_store_put(ctx->history_db, ctx->history_session_id, ctx->turn_id,
					model->provider, model->model_id, safe);
	free(safe);
	return rc;
}

void history_prepared_record_cleanup(struct history_prepared_record *record)
{
	free(record->content);
	free(record->payload);
	free(record->key);
	memset(record, 0, sizeof(*record));
}

static int history_prepare_record(struct react_context *ctx,
	const struct model_history_insert *insert, struct history_prepared_record *record)
{
	if (!record || record->content || record->payload || record->key)
		return NB_ERR_INVAL;

	record->content = strcmp(insert->kind, "tool_result") == 0
		? (insert->content ? strdup(insert->content) : NULL)
		: history_redacted_text_create(ctx, insert->content);
	record->payload = history_redacted_json_create(ctx, insert->payload_json);
	if ((insert->content && !record->content) || (insert->payload_json && !record->payload))
		return NB_ERR_NOMEM;

	record->item = *insert;
	record->item.content = record->content;
	record->item.payload_json = record->payload;
	if (insert->idempotency_key) {
		record->key = strdup(insert->idempotency_key);
		if (!record->key)
			return NB_ERR_NOMEM;

		record->item.idempotency_key = record->key;
	}

	int64_t tokens = tokenizer_count(ctx->tokenizer, record->content);
	if (strcmp(insert->kind, "assistant_message") == 0 ||
	    strcmp(insert->kind, "assistant_tool_calls") == 0)
		tokens += tokenizer_count(ctx->tokenizer, record->payload);

	if (strcmp(insert->kind, "user_message") == 0 && record->payload) {
		struct model_history_item item = {
			.content = record->content, .payload_json = record->payload};
		char *rendered NB_CLEANUP(nb_charp_cleanup) = history_user_content_create(&item);
		if (!rendered)
			return NB_ERR_NOMEM;

		tokens = tokenizer_count(ctx->tokenizer, rendered);
	}

	record->item.token_count = tokens > INT_MAX ? INT_MAX : (int)tokens;
	return NB_OK;
}

static int history_store_delivery(struct react_context *ctx,
				  const struct model_history_insert *insert,
				  const struct store_agent_delivery *delivery)
{
	struct history_prepared_record record NB_CLEANUP(history_prepared_record_cleanup) = {0};
	if (!ctx || !ctx->history_db || ctx->history_session_id <= 0 || !ctx->history_enabled)
		return delivery && ctx
			     ? agent_store_mail_deliver(ctx->history_db ? ctx->history_db
								 : ctx->tool_runtime.db,
						 delivery, NULL) : 0;

	int rc = history_prepare_record(ctx, insert, &record);
	if (rc == NB_OK)
		rc = delivery ? agent_store_mail_deliver(ctx->history_db, delivery, &record.item)
			      : model_history_add(ctx->history_db, &record.item, NULL);

	if (rc != NB_OK && ctx->history_error == NB_OK)
		ctx->history_error = rc;

	return rc;
}

static int history_store(struct react_context *ctx, const struct model_history_insert *insert)
{
	return history_store_delivery(ctx, insert, NULL);
}

int history_prepare_user(struct react_context *ctx, const char *content,
			  struct history_prepared_record *record)
{
	char key[160];
	struct model_history_insert item = {
		.session_id = ctx->history_session_id,
		.turn_id = ctx->turn_id,
		.kind = "user_message",
		.role = "user",
		.content = content ? content : "",
		.active = 1,
	};
	snprintf(key, sizeof(key), "turn:%s:user", ctx->turn_id[0] ? ctx->turn_id : "unknown");
	item.idempotency_key = key;
	return history_prepare_record(ctx, &item, record);
}

int agent_history_record_user(struct react_context *ctx, const char *content)
{
	struct history_prepared_record record NB_CLEANUP(history_prepared_record_cleanup) = {0};
	if (!ctx || !ctx->history_enabled || !ctx->history_db || ctx->history_session_id <= 0)
		return NB_OK;

	int rc = history_prepare_user(ctx, content, &record);
	if (rc == NB_OK)
		rc = model_history_add(ctx->history_db, &record.item, NULL);

	if (rc != NB_OK && ctx->history_error == NB_OK)
		ctx->history_error = rc;

	return rc;
}

static int history_record_user_addition(struct react_context *ctx, const char *content,
					 int sequence, const char *payload_json,
					 const struct store_agent_delivery *delivery)
{
	char key[192];
	struct model_history_insert item = {
		.session_id = ctx ? ctx->history_session_id : 0,
		.turn_id = ctx ? ctx->turn_id : NULL,
		.kind = "user_message",
		.role = "user",
		.content = content ? content : "",
		.token_count = ctx && ctx->tokenizer
				       ? tokenizer_count(ctx->tokenizer, content ? content : "")
				       : 0,
		.active = 1,
	};

	if (sequence <= 0)
		return NB_ERR_INVAL;

	item.payload_json = payload_json;
	snprintf(key, sizeof(key), "turn:%s:user:steer:%d",
		 ctx && ctx->turn_id[0] ? ctx->turn_id : "unknown", sequence);
	item.idempotency_key = key;
	return history_store_delivery(ctx, &item, delivery);
}

int agent_history_record_user_steer(struct react_context *ctx, const char *content, int sequence)
{
	return history_record_user_addition(ctx, content, sequence, "{\"source\":\"user\"}", NULL);
}

int agent_history_record_agent_mail(struct react_context *ctx, const char *content, int sequence)
{
	return history_record_user_addition(ctx, content, sequence,
		"{\"source\":\"agent_mail\"}", NULL);
}

int agent_history_deliver_mail(struct react_context *ctx, const char *content, int sequence,
			      int64_t root_session_id, int64_t cursor)
{
	const struct store_agent_delivery delivery = {
		.root_session_id = root_session_id,
		.recipient = ctx && ctx->agent_id[0] ? ctx->agent_id : "/root",
		.cursor = cursor,
	};
	return history_record_user_addition(ctx, content, sequence,
		"{\"source\":\"agent_mail\"}", &delivery);
}

static int history_xml_append(nb_buf *text, const char *value)
{
	for (const char *at = value; *at; at++) {
		const char *escaped = *at == '&'    ? "&amp;"
				      : *at == '<'  ? "&lt;"
				      : *at == '>'  ? "&gt;"
				      : *at == '"'  ? "&quot;"
				      : *at == '\'' ? "&apos;"
						    : NULL;
		int rc = escaped ? (nb_buf_append_cstr(text, escaped) ? 0 : NB_ERR_NOMEM)
				 : (nb_buf_append_char(text, *at) ? 0 : NB_ERR_NOMEM);

		if (rc != 0)
			return rc;
	}
	return 0;
}

char *agent_history_hook_prompt_create(const char *content, const char *hook_run_id)
{
	nb_buf text NB_CLEANUP(nb_buf_cleanup) = {0};

	if (!content || !hook_run_id || !*hook_run_id)
		return NULL;
	int rc = (nb_buf_init(&text), nb_buf_reserve(&text, 256) ? 0 : NB_ERR_NOMEM);

	if (rc == 0)
		rc = (nb_buf_append_cstr(&text, "<hook_prompt hook_run_id=\"") ? 0 : NB_ERR_NOMEM);
	if (rc == 0)
		rc = history_xml_append(&text, hook_run_id);
	if (rc == 0)
		rc = (nb_buf_append_cstr(&text, "\">") ? 0 : NB_ERR_NOMEM);
	if (rc == 0)
		rc = history_xml_append(&text, content);
	if (rc == 0)
		rc = (nb_buf_append_cstr(&text, "</hook_prompt>") ? 0 : NB_ERR_NOMEM);
	return rc == 0 ? (nb_buf_ok(&text) ? strdup(nb_buf_cstr(&text)) : NULL) : NULL;
}

int agent_history_record_hook_prompt(struct react_context *ctx, const char *content,
				     const char *hook_run_id, int sequence)
{
	char key[192];
	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	struct model_history_insert item = {
		.session_id = ctx ? ctx->history_session_id : 0,
		.turn_id = ctx ? ctx->turn_id : NULL,
		.kind = "user_message",
		.role = "user",
		.content = content,
		.active = 1,
	};

	if (!content || !hook_run_id || !*hook_run_id || sequence <= 0)
		return NB_ERR_INVAL;
	payload = cJSON_CreateObject();
	if (!payload || !cJSON_AddStringToObject(payload, "source", "hook") ||
	    !cJSON_AddStringToObject(payload, "hook_event_name", "Stop") ||
	    !cJSON_AddStringToObject(payload, "hook_run_id", hook_run_id))
		return NB_ERR_NOMEM;
	json = cJSON_PrintUnformatted(payload);
	if (!json)
		return NB_ERR_NOMEM;
	item.payload_json = json;
	snprintf(key, sizeof(key), "turn:%s:user:hook:%d",
		 ctx && ctx->turn_id[0] ? ctx->turn_id : "unknown", sequence);
	item.idempotency_key = key;
	return history_store(ctx, &item);
}

int history_prepare_assistant(struct react_context *ctx, const char *content,
			       struct history_prepared_record *record)
{
	char key[160];
	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = NULL;
	struct model_history_insert item = {
		.session_id = ctx->history_session_id,
		.turn_id = ctx->turn_id,
		.kind = "assistant_message",
		.role = "assistant",
		.content = content ? content : "",
		.active = 1,
	};
	snprintf(key, sizeof(key), "turn:%s:assistant", ctx->turn_id[0] ? ctx->turn_id : "unknown");
	if (ctx->hook_continuation_count > 0)
		snprintf(key, sizeof(key), "turn:%s:assistant:hook:%d", ctx->turn_id,
			ctx->hook_continuation_count);

	item.idempotency_key = key;
	if (ctx->final_reasoning_content) {
		payload = cJSON_CreateObject();
		if (!payload || !cJSON_AddStringToObject(payload, "reasoning_content",
			ctx->final_reasoning_content))
			return NB_ERR_NOMEM;

		json = cJSON_PrintUnformatted(payload);
		if (!json)
			return NB_ERR_NOMEM;

		item.payload_json = json;
	}

	return history_prepare_record(ctx, &item, record);
}

int agent_history_record_assistant(struct react_context *ctx, const char *content)
{
	struct history_prepared_record record NB_CLEANUP(history_prepared_record_cleanup) = {0};
	if (!ctx || !ctx->history_enabled || !ctx->history_db || ctx->history_session_id <= 0 ||
	    !content || !content[0])
		return NB_OK;

	int rc = history_prepare_assistant(ctx, content, &record);
	if (rc == NB_OK)
		rc = model_history_add(ctx->history_db, &record.item, NULL);

	if (rc != NB_OK && ctx->history_error == NB_OK)
		ctx->history_error = rc;

	return rc;
}

static int history_user_has_answer(const struct model_history_item *user,
				    const struct model_history_item *items)
{
	for (const struct model_history_item *item = items; item; item = item->next) {
		if (!strcmp(item->kind, "assistant_message") && item->turn_id && user->turn_id &&
		    !strcmp(item->turn_id, user->turn_id) && item->sequence_no > user->sequence_no)
			return 1;
	}

	return 0;
}

int history_prepare_turn_outcomes(struct history_edit *edit, const char *turn_id,
	const char *status, int error_code, struct tokenizer *tokenizer, int *changed)
{
	for (struct model_history_item *item = edit->items; item; item = item->next) {
		if (strcmp(item->kind, "user_message") ||
		    (turn_id ? !item->turn_id || strcmp(item->turn_id, turn_id)
			     : !item->active || !history_user_has_answer(item, edit->items)))
			continue;

		cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) = item->payload_json
			? cJSON_Parse(item->payload_json) : cJSON_CreateObject();
		cJSON *outcome NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!turn_id && cJSON_HasObjectItem(payload, "turn_outcome"))
			continue;

		if (item->payload_json && !cJSON_IsObject(payload))
			return NB_ERR_PARSE;

		if (!payload || !outcome || !cJSON_AddStringToObject(outcome, "status", status) ||
		    !cJSON_AddBoolToObject(outcome, "finished", 1) ||
		    !cJSON_AddNumberToObject(outcome, "error_code", error_code))
			return NB_ERR_NOMEM;

		cJSON_DeleteItemFromObjectCaseSensitive(payload, "turn_outcome");
		if (!cJSON_AddItemToObject(payload, "turn_outcome", outcome))
			return NB_ERR_NOMEM;

		outcome = NULL;
		char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(payload);
		if (!json)
			return NB_ERR_NOMEM;

		free(item->payload_json);
		item->payload_json = strdup(json);
		if (!item->payload_json)
			return NB_ERR_NOMEM;

		char *rendered NB_CLEANUP(nb_charp_cleanup) = history_user_content_create(item);
		if (!rendered)
			return NB_ERR_NOMEM;

		item->token_count = tokenizer_count(tokenizer, rendered);
		if (changed)
			(*changed)++;
	}

	return NB_OK;
}

int history_store_turn_outcomes(struct db *db, int64_t session_id, const char *turn_id,
	const char *status, int error_code, struct tokenizer *tokenizer, int *changed)
{
	struct history_edit edit NB_CLEANUP(history_edit_cleanup) = {0};
	int changes = 0;
	int rc = history_store_edit_copy(db, session_id, &edit);
	if (rc == NB_OK)
		rc = history_prepare_turn_outcomes(&edit, turn_id, status, error_code, tokenizer,
			&changes);

	if (rc == NB_OK)
		rc = history_store_edit_commit(db, &edit);

	if (rc == NB_OK && changed)
		*changed += changes;

	return rc;
}

int agent_history_record_turn_outcome(struct react_context *ctx)
{
	const char *status;

	if (!ctx || !ctx->history_enabled || !ctx->history_db || !ctx->turn_id[0])
		return 0;
	status = react_outcome_name(ctx->outcome);
	if (ctx->outcome == REACT_OUTCOME_NONE)
		status = ctx->state == REACT_STATE_DONE ? "success" : "interrupted";
	return history_store_turn_outcomes(ctx->history_db, ctx->history_session_id, ctx->turn_id,
					   status, ctx->last_error_code, ctx->tokenizer, NULL);
}

int agent_history_record_tool_calls(struct react_context *ctx, const char *content,
				    const char *reasoning_content, const struct tool_call *calls,
				    int call_count)
{
	struct model_history_insert item = {0};
	nb_buf key NB_CLEANUP(nb_buf_cleanup) = {0};
	cJSON *array;
	cJSON *root;
	char *json;
	int rc;

	if (!ctx || !calls || call_count <= 0)
		return NB_ERR_INVAL;
	root = cJSON_CreateObject();
	array = cJSON_CreateArray();
	if (!root || !array) {
		cJSON_Delete(root);
		cJSON_Delete(array);
		return NB_ERR_NOMEM;
	}
	cJSON_AddItemToObject(root, "calls", array);
	if (reasoning_content)
		cJSON_AddStringToObject(root, "reasoning_content", reasoning_content);
	for (int i = 0; i < call_count; i++) {
		cJSON *call = cJSON_CreateObject();
		char *arguments = NULL;

		if (!call) {
			cJSON_Delete(root);
			return NB_ERR_NOMEM;
		}
		cJSON_AddStringToObject(call, "tool_call_id", calls[i].tool_call_id);
		cJSON_AddStringToObject(call, "provider_call_id", calls[i].id);
		cJSON_AddStringToObject(call, "name", calls[i].name);
		if (calls[i].input_kind == TOOL_INPUT_TEXT) {
			cJSON_AddStringToObject(call, "input_kind", "text");
			cJSON_AddStringToObject(call, "input",
						calls[i].arguments ? calls[i].arguments : "");
		} else {
			rc = agent_history_tool_arguments_copy(calls[i].arguments, &arguments);
			if (rc != 0) {
				cJSON_Delete(call);
				cJSON_Delete(root);
				return rc;
			}
			cJSON_AddStringToObject(call, "input_kind", "json");
			cJSON_AddStringToObject(call, "arguments", arguments);
		}
		free(arguments);
		cJSON_AddItemToArray(array, call);
	}
	json = cJSON_PrintUnformatted(root);
	cJSON_Delete(root);
	if (!json)
		return NB_ERR_NOMEM;
	item.session_id = ctx->history_session_id;
	item.turn_id = ctx->turn_id;
	item.kind = "assistant_tool_calls";
	item.role = "assistant";
	item.content = content;
	item.payload_json = json;
	rc = (nb_buf_printf(&key, "calls:%s", calls[0].tool_call_id ? calls[0].tool_call_id : "")
		      ? 0
		      : NB_ERR_NOMEM);
	if (rc != 0) {
		free(json);
		return rc;
	}
	item.idempotency_key = nb_buf_cstr(&key);
	item.token_count = tokenizer_count(ctx->tokenizer, json);
	item.active = 1;
	rc = history_store(ctx, &item);
	free(json);
	return rc;
}

/* Keep useful head/tail context, then verify the whole stored string, including
 * its marker, with the same tokenizer used for the active request. */
int agent_history_record_tool_result_ex(struct react_context *ctx, const char *tool_call_id,
					const char *provider_call_id, const char *tool_name,
					const char *content, int error_code,
					const struct tool_artifact_list *artifacts,
					const cJSON *tool_meta)
{
	struct model_history_insert item = {0};
	nb_buf key NB_CLEANUP(nb_buf_cleanup) = {0};
	cJSON *metadata;
	char *payload = NULL;
	char *stored = NULL;
	int truncated = 0;
	int rc;

	if (!ctx)
		return NB_ERR_INVAL;
	rc = agent_history_tool_content_copy(ctx, content, &stored, &truncated);
	if (rc != 0)
		return rc;
	item.session_id = ctx->history_session_id;
	item.turn_id = ctx->turn_id;
	item.kind = "tool_result";
	item.role = "tool";
	item.content = stored;
	item.tool_call_id = tool_call_id;
	item.provider_call_id = provider_call_id;
	item.tool_name = tool_name;
	rc = (nb_buf_printf(&key, "result:%s", tool_call_id ? tool_call_id : "unknown")
		      ? 0
		      : NB_ERR_NOMEM);
	if (rc != 0) {
		free(stored);
		return rc;
	}
	item.idempotency_key = nb_buf_cstr(&key);
	metadata = cJSON_CreateObject();
	if (!metadata) {
		free(stored);
		return NB_ERR_NOMEM;
	}
	cJSON_AddStringToObject(metadata, "status",
				error_code == NB_ERR_TIMEOUT	 ? "timed_out"
				: error_code == NB_ERR_CANCELLED ? "cancelled"
				: error_code < 0		 ? "failed"
								 : "completed");
	cJSON_AddNumberToObject(metadata, "error_code", error_code);
	cJSON_AddStringToObject(metadata, "tool_call_id", tool_call_id ? tool_call_id : "");
	cJSON_AddStringToObject(metadata, "provider_call_id",
				provider_call_id ? provider_call_id : "");
	cJSON_AddStringToObject(metadata, "tool_name", tool_name ? tool_name : "");
	cJSON_AddStringToObject(metadata, "content", stored);
	{
		char *original = strdup(content ? content : "");
		char *redacted;

		if (!original) {
			cJSON_Delete(metadata);
			free(stored);
			return NB_ERR_NOMEM;
		}
		nb_utf8_sanitize_inplace(original);
		redacted = history_redacted_json_create(ctx, original);
		free(original);
		if (!redacted || !cJSON_AddStringToObject(metadata, "original_content", redacted)) {
			free(redacted);
			cJSON_Delete(metadata);
			free(stored);
			return NB_ERR_NOMEM;
		}
		free(redacted);
	}
	if (artifacts && artifacts->count > 0) {
		cJSON *artifact_json = tool_artifact_list_json_create(artifacts);

		if (artifact_json)
			cJSON_AddItemToObject(metadata, "artifacts", artifact_json);
	}
	if (tool_meta)
		cJSON_AddItemToObject(metadata, "tool_meta", cJSON_Duplicate(tool_meta, 1));
	{
		cJSON *storage = cJSON_CreateObject();

		if (storage) {
			cJSON_AddBoolToObject(storage, "truncated", truncated);
			cJSON_AddNumberToObject(storage, "original_bytes",
						content ? (double)strlen(content) : 0.0);
			cJSON_AddNumberToObject(storage, "stored_bytes", (double)strlen(stored));
			cJSON_AddItemToObject(metadata, "storage", storage);
		}
	}
	payload = cJSON_PrintUnformatted(metadata);
	cJSON_Delete(metadata);
	if (!payload) {
		free(stored);
		return NB_ERR_NOMEM;
	}
	item.payload_json = payload;
	item.token_count = tokenizer_count(ctx->tokenizer, stored);
	item.truncated = truncated;
	item.active = 1;
	rc = history_store(ctx, &item);
	free(payload);
	free(stored);
	return rc;
}

int agent_history_record_tool_result(struct react_context *ctx, const char *tool_call_id,
				     const char *provider_call_id, const char *tool_name,
				     const char *content, int error_code)
{
	return agent_history_record_tool_result_ex(ctx, tool_call_id, provider_call_id, tool_name,
						   content, error_code, NULL, NULL);
}

int agent_history_record_receipt(struct react_context *ctx, const char *name, const char *phase,
				 const char *message, const char *task, int count, int error_code)
{
	struct model_history_insert item = {0};
	nb_buf text NB_CLEANUP(nb_buf_cleanup) = {0};
	cJSON *payload;
	char *json;
	char key[320];
	int rc;

	if (!ctx)
		return NB_ERR_INVAL;
	/* Memory maintenance is UI/log telemetry, not conversation evidence. */
	if (task && strcmp(task, "memory_consolidation") == 0)
		return 0;
	if (!ctx->history_enabled || !ctx->history_db)
		return 0;
	rc = (nb_buf_init(&text), nb_buf_reserve(&text, 256) ? 0 : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;
	rc = (nb_buf_printf(&text, "[Background receipt] %s: %s",
			    task ? task : (name ? name : "task"),
			    message ? message : (phase ? phase : "updated"))
		      ? 0
		      : NB_ERR_NOMEM);
	if (rc != 0) {
		nb_buf_cleanup(&text);
		return rc;
	}
	payload = cJSON_CreateObject();
	if (!payload) {
		nb_buf_cleanup(&text);
		return NB_ERR_NOMEM;
	}
	cJSON_AddStringToObject(payload, "name", name ? name : "");
	cJSON_AddStringToObject(payload, "phase", phase ? phase : "");
	cJSON_AddStringToObject(payload, "task", task ? task : "");
	cJSON_AddNumberToObject(payload, "count", count);
	cJSON_AddNumberToObject(payload, "error_code", error_code);
	json = cJSON_PrintUnformatted(payload);
	cJSON_Delete(payload);
	if (!json) {
		nb_buf_cleanup(&text);
		return NB_ERR_NOMEM;
	}
	snprintf(key, sizeof(key), "receipt:%s:%s:%s:%d",
		 ctx->turn_id[0] ? ctx->turn_id : "unknown", name ? name : "", phase ? phase : "",
		 count);
	item.session_id = ctx->history_session_id;
	item.turn_id = ctx->turn_id;
	item.kind = "background_receipt";
	item.role = "system";
	item.content = nb_buf_cstr(&text);
	item.payload_json = json;
	item.idempotency_key = key;
	item.token_count = tokenizer_count(ctx->tokenizer, item.content);
	item.active = 1;
	rc = history_store(ctx, &item);
	free(json);
	nb_buf_cleanup(&text);
	return rc;
}
