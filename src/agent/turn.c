#include "agent/turn.h"
#include "history_internal.h"
#include "persistence/orm/business_store.h"

#include "agent/history.h"
#include "agent/tokenizer.h"
#include "persistence/orm/session.h"
#include <nb/cleanup.h>
#include "errors.h"
#include <nb/random.h>
#include <nb/encoding.h>
#include <nb/buf.h>
#include <nb/utf8.h>
#include "cJSON.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static unsigned turn_flags(const struct agent_session_runtime *runtime)
{
	if (!runtime || runtime->flags == 0)
		return AGENT_TURN_DEFAULT_FLAGS;
	return runtime->flags;
}

static const char *turn_model_input(const struct agent_turn *turn)
{
	return turn->input.model_input ? turn->input.model_input : "";
}

static const char *turn_stored_user_input(const struct agent_turn *turn)
{
	if (turn->input.stored_user_input)
		return turn->input.stored_user_input;
	return turn_model_input(turn);
}

static const char *turn_id_value(const struct agent_turn *turn)
{
	if (turn->input.turn_id && turn->input.turn_id[0])
		return turn->input.turn_id;
	return react_turn_id_borrow(turn->runtime.react);
}

static void turn_set_first_error(int *rc, int err)
{
	if (err < 0 && *rc == 0)
		*rc = (err);
}

static int turn_emit_background(const struct agent_session_runtime *runtime, const char *name,
				const char *phase, const char *message, int error_code)
{
	if (!runtime->background_cb)
		return 0;
	return runtime->background_cb(runtime->background_user_data, name, phase, message,
				      "memory_consolidation", -1, error_code);
}

static int turn_validate_runtime(const struct agent_session_runtime *runtime)
{
	if (!runtime || !db_is_open(runtime->db) || runtime->session_id <= 0 || !runtime->react)
		return NB_ERR_INVAL;
	return 0;
}

static void turn_unbind_history(struct react_context *react)
{
	if (!react)
		return;
	react->history_db = NULL;
	react->history_session_id = 0;
	react->history_enabled = 0;
	react->memory_options = NULL;
}

static void turn_messages_cleanup(struct message **owner)
{
	message_free_list(*owner);
	*owner = NULL;
}

int agent_session_load_history(const struct agent_session_runtime *runtime)
{
	struct message *list NB_CLEANUP(turn_messages_cleanup) = NULL;
	struct message_list *messages NB_CLEANUP(msg_list_clear) = NULL;
	struct message_list **tail = &messages;
	int count = 0;
	int rc;

	rc = turn_validate_runtime(runtime);
	if (rc != 0)
		return rc;

	msg_list_destroy(runtime->react->messages);
	runtime->react->messages = NULL;
	model_history_free_list(runtime->react->history_items);
	runtime->react->history_items = NULL;

	rc = model_history_migrate_messages(runtime->db, runtime->session_id);
	if (rc != 0)
		return rc;
	rc = agent_history_repair(runtime->db, runtime->session_id, runtime->react->tokenizer, NULL,
				  NULL);
	if (rc != 0)
		return rc;
	runtime->react->history_items =
		model_history_list(runtime->db, runtime->session_id, 1, &count);
	if (!runtime->react->history_items && count != 0)
		return MORPH_ERR_DB;

	count = 0;
	list = message_list(runtime->db, runtime->session_id, &count);
	for (const struct message *cur = list; cur; cur = cur->next) {
		struct message_list *m NB_CLEANUP(msg_list_clear) = NULL;

		m = msg_list_create(cur->role, cur->content, cur->token_count);
		if (!m)
			return NB_ERR_NOMEM;
		m->compressed = cur->compressed;
		rc = msg_list_append_take(tail, &m);
		if (rc)
			return rc;
		tail = &(*tail)->next;
	}
	runtime->react->messages = msg_list_steal(&messages);
	return 0;
}

static int turn_prepare_memory_reply(struct agent_turn *turn)
{
	char *reply_memory NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc;

	if (!(turn_flags(&turn->runtime) & AGENT_TURN_PREPARE_MEMORY_REPLY))
		return 0;

	rc = memory_reply_text_create(turn->runtime.db, turn->runtime.session_id,
				      turn_model_input(turn), turn->runtime.memory_options,
				      &reply_memory);
	if (rc != 0)
		return rc;
	rc = react_set_memory_reply_text_copy(turn->runtime.react, reply_memory);
	if (rc == 0 && reply_memory)
		turn->runtime.react->memory_reply_session_id = turn->runtime.session_id;
	return rc;
}

int agent_turn_begin(struct agent_turn *turn, const struct agent_session_runtime *runtime,
		     const struct agent_turn_input *input)
{
	nb_buf turn_id_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int turn_id_status = NB_OK;

	unsigned flags;
	int rc;

	if (!turn || !input || !input->model_input)
		return NB_ERR_INVAL;
	memset(turn, 0, sizeof(*turn));

	rc = turn_validate_runtime(runtime);
	if (rc != 0)
		return rc;

	turn->runtime = *runtime;
	turn->input = *input;
	flags = turn_flags(&turn->runtime);
	turn->runtime.react->history_db = turn->runtime.db;
	turn->runtime.react->history_session_id = turn->runtime.session_id;
	turn->runtime.react->history_enabled = (flags & AGENT_TURN_SAVE_MESSAGES) ? 1 : 0;
	turn->runtime.react->history_error = 0;

	if (flags & AGENT_TURN_LOAD_HISTORY) {
		rc = agent_session_load_history(&turn->runtime);
		if (rc != 0) {
			turn_unbind_history(turn->runtime.react);
			return rc;
		}
	}

	if (turn->input.turn_id && turn->input.turn_id[0]) {
		rc = react_set_turn_id(turn->runtime.react, turn->input.turn_id);
		if (rc != 0) {
			turn_unbind_history(turn->runtime.react);
			return rc;
		}
	} else {
		char turn_id[64];

		rc = ((turn_id_status = ((16) == 0 || (16) > 16 ? NB_ERR_INVAL
					 : !(nb_buf_clear(&turn_id_buffer),
					     nb_buf_append_cstr(&turn_id_buffer, "turn_"))
						 ? NB_ERR_NOMEM
						 : nb_random_hex(&turn_id_buffer, 16, NULL))) !=
				      NB_OK
			      ? turn_id_status
		      : (turn_id_status = nb_str_copy_to(nb_buf_str(&turn_id_buffer), turn_id,
							 sizeof(turn_id))) == NB_ERR_RANGE
			      ? NB_ERR_NO_SPACE
			      : turn_id_status);
		if (rc != 0) {
			turn_unbind_history(turn->runtime.react);
			return rc;
		}
		rc = react_set_turn_id(turn->runtime.react, turn_id);
		if (rc != 0) {
			turn_unbind_history(turn->runtime.react);
			return rc;
		}
	}
	if (turn->runtime.react->history_enabled) {
		rc = agent_history_maybe_compact(turn->runtime.react);
		if (rc < 0) {
			turn_unbind_history(turn->runtime.react);
			return rc;
		}
	}

	if (flags & AGENT_TURN_SAVE_MESSAGES) {
		struct history_prepared_record user
			NB_CLEANUP(history_prepared_record_cleanup) = {0};
		const char *stored = turn_stored_user_input(turn);
		const struct history_turn_message message = {
			.role = "user", .content = stored,
			.tokens = tokenizer_count(turn->runtime.react->tokenizer, stored)};
		rc = history_prepare_user(turn->runtime.react, turn->input.model_input, &user);
		const struct history_turn_write write = {
			.session_id = turn->runtime.session_id,
			.turn_id = turn->runtime.react->turn_id,
			.messages = &message,
			.message_count = flags & AGENT_TURN_NOTIFICATION ? 0 : 1,
			.append = &user.item,
		};
		if (rc == NB_OK)
			rc = history_store_turn_commit(turn->runtime.db, &write, NULL);

		if (rc != NB_OK) {
			turn_unbind_history(turn->runtime.react);
			return rc;
		}
	}

	rc = flags & AGENT_TURN_NOTIFICATION ? 0 :
		memory_accept_input(runtime->db, runtime->session_id, turn_stored_user_input(turn),
			react_turn_id_borrow(runtime->react), runtime->memory_options);
	if (rc == 0)
		rc = turn_prepare_memory_reply(turn);
	if (rc != 0) {
		turn_unbind_history(turn->runtime.react);
		return rc;
	}
	runtime->react->memory_options = runtime->memory_options;

	turn->begun = 1;
	return 0;
}

static int turn_save_trace(struct agent_turn *turn)
{
	cJSON *arr;
	char *json;
	struct react_step *cur;
	int round_no;
	int aborted;
	int rc;

	if (!turn->runtime.react || !turn->runtime.react->steps)
		return 0;

	arr = cJSON_CreateArray();
	if (!arr)
		return NB_ERR_NOMEM;

	cur = turn->runtime.react->steps;
	while (cur) {
		cJSON *obj = cJSON_CreateObject();
		if (!obj) {
			cJSON_Delete(arr);
			return NB_ERR_NOMEM;
		}
		if (!cJSON_AddStringToObject(obj, "type", react_step_type_name(cur->type))) {
			cJSON_Delete(obj);
			cJSON_Delete(arr);
			return NB_ERR_NOMEM;
		}
		if (cur->content && !cJSON_AddStringToObject(obj, "content", cur->content)) {
			cJSON_Delete(obj);
			cJSON_Delete(arr);
			return NB_ERR_NOMEM;
		}
		if (cur->tool_name && !cJSON_AddStringToObject(obj, "tool_name", cur->tool_name)) {
			cJSON_Delete(obj);
			cJSON_Delete(arr);
			return NB_ERR_NOMEM;
		}
		if (cur->tool_args && !cJSON_AddStringToObject(obj, "tool_args", cur->tool_args)) {
			cJSON_Delete(obj);
			cJSON_Delete(arr);
			return NB_ERR_NOMEM;
		}
		if (cur->tool_call_id &&
		    !cJSON_AddStringToObject(obj, "tool_call_id", cur->tool_call_id)) {
			cJSON_Delete(obj);
			cJSON_Delete(arr);
			return NB_ERR_NOMEM;
		}
		if (cur->error_code < 0)
			cJSON_AddNumberToObject(obj, "error_code", cur->error_code);
		if (cur->artifact_count > 0) {
			cJSON *artifacts =
				tool_artifacts_json_create(cur->artifacts, cur->artifact_count);
			if (artifacts)
				cJSON_AddItemToObject(obj, "artifacts", artifacts);
		}
		cJSON_AddItemToArray(arr, obj);
		cur = cur->next;
	}

	json = cJSON_PrintUnformatted(arr);
	cJSON_Delete(arr);
	if (!json)
		return NB_ERR_NOMEM;

	round_no = trace_get_next_round_no(turn->runtime.db, turn->runtime.session_id);
	aborted = turn->runtime.react->state == REACT_STATE_ABORT ? 1 : 0;
	rc = trace_save(turn->runtime.db, turn->runtime.session_id, round_no, json, aborted);
	free(json);
	return rc;
}

static int turn_assistant_text_create(struct agent_turn *turn, char **out)
{
	const char *answer = turn->runtime.react->final_answer;
	if (!answer ||
	    (!(turn_flags(&turn->runtime) & AGENT_TURN_SAVE_EMPTY_ASSISTANT) && !*answer))
		return 0;
	char *rendered NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (turn->runtime.render_assistant)
		rendered = turn->runtime.render_assistant(answer, turn->runtime.render_user_data);
	if (!rendered)
		rendered = strdup(answer);
	if (!rendered)
		return NB_ERR_NOMEM;
	*out = nb_charp_steal(&rendered);
	return 0;
}

static int turn_memory_input_create(struct agent_turn *turn, char **out)
{
	nb_vec records NB_CLEANUP(store_text_records_cleanup) = {0};
	nb_buf input NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = history_user_inputs_store_copy(turn->runtime.db, turn->runtime.session_id,
						turn_id_value(turn), &records);

	if (rc != 0)
		return rc;

	rc = (nb_buf_init(&input), nb_buf_reserve(&input, 2048) ? 0 : NB_ERR_NOMEM);

	if (rc != 0)
		return rc;
	for (size_t i = 0; i < records.len; i++) {
		const char *text = *(char **)nb_vec_at(&records, i);

		if (!text)
			continue;
		size_t length = nb_utf8_clamp_bytes(text, 1800);

		rc = (nb_buf_printf(&input, "User input or correction:\n%.*s%s\n", (int)length,
				    text,
				    text[length] ? " [excerpt; full input remains in history]" : "")
			      ? 0
			      : NB_ERR_NOMEM);
		if (rc != 0)
			return rc;
	}
	if (!input.len)
		rc = (nb_buf_append_cstr(&input, turn_stored_user_input(turn)) ? 0 : NB_ERR_NOMEM);
	if (rc == 0) {
		*out = (nb_buf_ok(&input) ? strdup(nb_buf_cstr(&input)) : NULL);
		if (!*out)
			rc = NB_ERR_NOMEM;
	}
	return rc;
}

static int turn_save_memory(struct agent_turn *turn, struct agent_turn_result *result,
			    const char *assistant_output)
{
	int rc;
	int success;
	struct memory_options background = {0};
	char *memory_input NB_CLEANUP(nb_charp_cleanup) = NULL;

	if (turn->runtime.memory_options)
		background = *turn->runtime.memory_options;
	background.capture_input_enabled = 0;

	if (!background.enabled || !(turn_flags(&turn->runtime) & AGENT_TURN_SAVE_MEMORY))
		return 0;
	success = turn->runtime.react && turn->runtime.react->state == REACT_STATE_DONE &&
		  (turn->runtime.react->outcome == REACT_OUTCOME_SUCCESS ||
		   turn->runtime.react->outcome == REACT_OUTCOME_NONE);
	if (!success || (!background.save_tasks_enabled && !background.learn_from_chats_enabled))
		return 0;
	rc = turn_memory_input_create(turn, &memory_input);
	if (rc != 0)
		return rc;

	if (turn_flags(&turn->runtime) & AGENT_TURN_ASYNC_MEMORY) {
		turn_emit_background(&turn->runtime, "background.started", "begin",
				     "memory update scheduling", 0);
		rc = memory_save_turn_async(
			turn->runtime.db, turn->runtime.session_id, memory_input, assistant_output,
			turn->runtime.react->steps, turn->runtime.react->state == REACT_STATE_DONE,
			&background);
		if (rc == 0) {
			result->memory_queued = 1;
			turn_emit_background(&turn->runtime, "background.ready", "ready",
					     "memory update queued", 0);
			return 0;
		}

		turn_emit_background(&turn->runtime, "background.progress", "progress",
				     "memory update running inline", rc);
	}

	rc = memory_save_turn(turn->runtime.db, turn->runtime.session_id, memory_input,
			      assistant_output, turn->runtime.react->steps,
			      turn->runtime.react->state == REACT_STATE_DONE, &background);
	result->memory_ran_inline = 1;
	result->memory_rc = rc;

	if (turn_flags(&turn->runtime) & AGENT_TURN_ASYNC_MEMORY) {
		turn_emit_background(
			&turn->runtime, rc == 0 ? "background.completed" : "background.failed",
			rc == 0 ? "end" : "failed",
			rc == 0 ? "memory update completed" : "memory update failed", rc);
	}
	return rc;
}

static int turn_model_history_succeeded(const struct agent_turn *turn)
{
	const struct react_context *react;

	if (!turn || !turn->runtime.react)
		return 0;
	react = turn->runtime.react;
	return react->state == REACT_STATE_DONE &&
	       (react->outcome == REACT_OUTCOME_SUCCESS || react->outcome == REACT_OUTCOME_NONE);
}

static int turn_has_error_code(const struct agent_turn *turn, int error_code)
{
	const struct react_context *react;
	const struct react_step *step;

	if (!turn || !turn->runtime.react)
		return 0;
	react = turn->runtime.react;
	if (react->last_error_code == error_code)
		return 1;
	for (step = react->steps; step; step = step->next) {
		if (step->error_code == error_code)
			return 1;
	}
	return 0;
}

static int turn_should_keep_user_history(const struct agent_turn *turn)
{
	const struct react_context *react;

	if (!turn || !turn->runtime.react)
		return 0;
	react = turn->runtime.react;
	return react->outcome == REACT_OUTCOME_CANCELLED ||
	       react->outcome == REACT_OUTCOME_LLM_ERROR ||
	       react->outcome == REACT_OUTCOME_MAX_ITERATIONS || react->terminal_tool_error < 0;
}

static int turn_should_keep_complete_history(const struct agent_turn *turn)
{
	const struct react_context *react;

	if (!turn || !turn->runtime.react)
		return 0;
	react = turn->runtime.react;
	/* A failed checkpoint must not discard work already performed this turn. */
	if (react->in_turn_compaction_count > 0 || react->hook_continuation_count > 0)
		return 1;
	if (!turn_has_error_code(turn, MORPH_ERR_NOT_CONFIGURED))
		return 0;
	return react->outcome == REACT_OUTCOME_LLM_ERROR ||
	       react->outcome == REACT_OUTCOME_MAX_ITERATIONS ||
	       react->outcome == REACT_OUTCOME_TOOL_ERROR ||
	       react->outcome == REACT_OUTCOME_TIMEOUT;
}

static int turn_commit_messages(struct agent_turn *turn, struct agent_turn_result *result,
				 const char *assistant)
{
	struct history_edit edit NB_CLEANUP(history_edit_cleanup) = {0};
	struct history_prepared_record answer NB_CLEANUP(history_prepared_record_cleanup) = {0};
	struct react_context *react = turn->runtime.react;
	struct history_turn_message messages[2] = {0};
	size_t count = 0;
	unsigned flags = turn_flags(&turn->runtime);
	int rc = history_store_edit_copy(turn->runtime.db, turn->runtime.session_id, &edit);
	if (rc != NB_OK)
		return rc;

	if (!turn_model_history_succeeded(turn) && !turn_should_keep_complete_history(turn)) {
		int keep_user = turn_should_keep_user_history(turn);
		for (struct model_history_item *item = edit.items; item; item = item->next) {
			if (item->turn_id && !strcmp(item->turn_id, react->turn_id) &&
			    (!keep_user || strcmp(item->kind, "user_message")))
				item->active = 0;
		}
	}

	const char *input = turn_stored_user_input(turn);
	if ((flags & AGENT_TURN_SAVE_EMPTY_USER) || input[0]) {
		result->user_tokens = tokenizer_count(react->tokenizer, input);
		messages[count++] = (struct history_turn_message){
			.role = "user", .content = input, .tokens = result->user_tokens};
	}

	if (assistant) {
		result->assistant_tokens = tokenizer_count(react->tokenizer, assistant);
		messages[count++] = (struct history_turn_message){
			.role = "assistant", .content = assistant, .tokens = result->assistant_tokens};
	}

	if ((turn_model_history_succeeded(turn) ||
	     (react->outcome != REACT_OUTCOME_CANCELLED && react->terminal_tool_error < 0)) &&
	    react->final_answer && react->final_answer[0]) {
		rc = history_prepare_assistant(react, react->final_answer, &answer);
		if (rc == NB_OK)
			rc = history_edit_append(&edit, &answer.item);
	}

	const char *status = react_outcome_name(react->outcome);
	if (react->outcome == REACT_OUTCOME_NONE)
		status = react->state == REACT_STATE_DONE ? "success" : "interrupted";

	if (rc == NB_OK)
		rc = history_prepare_turn_outcomes(&edit, react->turn_id, status,
			react->last_error_code, react->tokenizer, NULL);

	const struct history_turn_write write = {
		.session_id = turn->runtime.session_id,
		.turn_id = turn_id_value(turn),
		.messages = messages,
		.message_count = count,
		.update_tokens = (flags & AGENT_TURN_UPDATE_TOKENS) != 0,
		.edit = &edit,
	};
	struct history_turn_result saved = {0};
	if (rc == NB_OK)
		rc = history_store_turn_commit(turn->runtime.db, &write, &saved);

	result->user_rc = saved.user_rc;
	result->assistant_rc = saved.assistant_rc;
	if (rc == NB_OK) {
		result->user_saved = (flags & AGENT_TURN_SAVE_EMPTY_USER) || input[0];
		result->assistant_saved = assistant != NULL;
	}

	return rc;
}

int agent_turn_finish(struct agent_turn *turn, struct agent_turn_result *result)
{
	struct agent_turn_result local_result;
	char *assistant_for_memory NB_CLEANUP(nb_charp_cleanup) = NULL;
	const char *memory_answer;
	unsigned flags;
	int rc = 0;
	int step_rc;

	if (!turn || !turn->begun)
		return NB_ERR_INVAL;
	if (turn->finished)
		return NB_ERR_STATE;
	step_rc = turn_validate_runtime(&turn->runtime);
	if (step_rc != 0)
		return step_rc;

	memset(&local_result, 0, sizeof(local_result));
	flags = turn_flags(&turn->runtime);
	local_result.history_loaded = (flags & AGENT_TURN_LOAD_HISTORY) ? 1 : 0;
	local_result.memory_reply_prepared = (flags & AGENT_TURN_PREPARE_MEMORY_REPLY) ? 1 : 0;

	if (flags & AGENT_TURN_SAVE_TRACE) {
		step_rc = turn_save_trace(turn);
		local_result.trace_rc = step_rc;
		if (step_rc == 0)
			local_result.trace_saved = turn->runtime.react->steps ? 1 : 0;
	}
	if (flags & AGENT_TURN_SAVE_MESSAGES) {
		step_rc = turn_assistant_text_create(turn, &assistant_for_memory);
		if (step_rc == NB_OK)
			step_rc = turn_commit_messages(turn, &local_result, assistant_for_memory);

		if (step_rc != 0) {
			local_result.user_saved = 0;
			local_result.assistant_saved = 0;
			local_result.user_tokens = 0;
			local_result.assistant_tokens = 0;
			nb_charp_cleanup(&assistant_for_memory);
			if (local_result.user_rc == 0)
				local_result.user_rc = step_rc;
			if (local_result.assistant_rc == 0)
				local_result.assistant_rc = step_rc;
			local_result.message_persistence_rc = step_rc;
			turn_set_first_error(&rc, step_rc);
		}
	}

	memory_answer =
		assistant_for_memory ? assistant_for_memory : turn->runtime.react->final_answer;
	step_rc = turn_save_memory(turn, &local_result, memory_answer);
	if (step_rc != 0 && local_result.memory_rc == 0)
		local_result.memory_rc = step_rc;

	turn_unbind_history(turn->runtime.react);
	turn->finished = 1;
	if (result)
		*result = local_result;
	return rc;
}
