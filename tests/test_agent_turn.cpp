#include "errors.h"
#include "persistence/orm/test_fixture.h"
#include <gtest/gtest.h>
#include <nb/err.h>
#include <nb/cleanup.h>
#include <nb/cancel.h>

#include "agent/react.h"
#include "agent/history.h"
#include "agent/tokenizer.h"
#include "agent/turn.h"
#include "persistence/orm/database.h"
#include "persistence/orm/session.h"
#include "persistence/orm/history_store.h"

#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <limits.h>
#include <unistd.h>
#include <string>
#include <memory>
#include <future>
#include <chrono>
#include <utility>
#include <nb/utf8.h>
#include "cJSON.h"

class AgentTurnTest : public ::testing::Test {
protected:
	struct db db;
	struct session sess;
	struct tokenizer *tok;
	struct react_context *react;
	char db_path[PATH_MAX];

	void SetUp() override
	{
		snprintf(db_path, sizeof(db_path), "/tmp/ma_test_agent_turn_%d.db",
			 getpid());
		std::remove(db_path);
		ASSERT_EQ(db_open(NULL, &db, db_path), 0);
		ASSERT_EQ(db_init_schema(&db), 0);
		ASSERT_EQ(session_create(&db, "agent_turn", "gpt-test",
					 &sess), 0);
		tok = tokenizer_create(NULL, "gpt-test", 4096);
		ASSERT_NE(tok, nullptr);
		react = react_context_create(nullptr, tok, nullptr, nullptr);
		ASSERT_NE(react, nullptr);
	}

	void TearDown() override
	{
		react_context_destroy(react);
		tokenizer_destroy(tok);
		db_close(&db);
		std::remove(db_path);
	}
};

static int agent_turn_summary(const char *, void *, char **out)
{
	*out = strdup("old work checkpoint");
	return *out ? 0 : NB_ERR_NOMEM;
}

static void agent_turn_test_messages_cleanup(struct message **messages)
{
	message_free_list(*messages);
	*messages = nullptr;
}

static void agent_turn_test_history_cleanup(struct model_history_item **items)
{
	model_history_free_list(*items);
	*items = nullptr;
}

TEST_F(AgentTurnTest, FailedTurnBeginCannotRollbackACallersTransaction)
{
	ASSERT_EQ(orm_fixture_execute(&db, "BEGIN IMMEDIATE;"), 0);
	ASSERT_EQ(message_add(&db, sess.id, "user", "caller-owned write", 3), 0);
	struct agent_session_runtime runtime{};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input{};
	input.model_input = "new independent turn";
	struct agent_turn turn{};
	EXPECT_EQ(agent_turn_begin(&turn, &runtime, &input), MORPH_ERR_DB);
	EXPECT_FALSE(turn.begun);
	EXPECT_EQ(orm_fixture_transaction_idle(&db), 0);
	ASSERT_EQ(orm_fixture_execute(&db, "COMMIT;"), 0);
	EXPECT_EQ(message_count(&db, sess.id), 1);
}

TEST_F(AgentTurnTest, FailedHistoryRepairCannotRollbackACallersTransaction)
{
	ASSERT_EQ(orm_fixture_execute(&db, "BEGIN IMMEDIATE;"), 0);
	ASSERT_EQ(message_add(&db, sess.id, "user", "caller-owned write", 3), 0);
	EXPECT_EQ(agent_history_repair(&db, sess.id, tok, nullptr, nullptr), MORPH_ERR_DB);
	EXPECT_EQ(orm_fixture_transaction_idle(&db), 0);
	ASSERT_EQ(orm_fixture_execute(&db, "COMMIT;"), 0);
	EXPECT_EQ(message_count(&db, sess.id), 1);
}

TEST_F(AgentTurnTest, LoadsLongTranscriptInOrderWithItsStoredMetadata)
{
	constexpr int rounds = 512;
	ASSERT_EQ(orm_fixture_execute(&db, "BEGIN IMMEDIATE;"), 0);
	for (int round = 0; round < rounds; round++) {
		const std::string turn_id = "saved-" + std::to_string(round);
		const std::string question = "question " + std::to_string(round);
		const std::string answer = "answer " + std::to_string(round);
		ASSERT_EQ(message_add_with_turn_id(&db, sess.id, "user",
			question.c_str(), 7, turn_id.c_str()), 0);
		ASSERT_EQ(message_add_with_turn_id(&db, sess.id, "assistant",
			answer.c_str(), 11, turn_id.c_str()), 0);
	}
	ASSERT_EQ(
		orm_fixture_execute(&db, "UPDATE messages SET compressed=1 WHERE id%3=0; COMMIT;"),
		0);
	struct agent_session_runtime runtime{};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	ASSERT_EQ(agent_session_load_history(&runtime), 0);
	const struct message_list *message = react->messages;
	for (int index = 0; index < rounds * 2; index++) {
		SCOPED_TRACE(index);
		ASSERT_NE(message, nullptr);
		const bool assistant = index % 2 != 0;
		const std::string content = (assistant ? "answer " : "question ") +
			std::to_string(index / 2);
		EXPECT_STREQ(message->role, assistant ? "assistant" : "user");
		EXPECT_STREQ(message->content, content.c_str());
		EXPECT_EQ(message->token_count, assistant ? 11 : 7);
		EXPECT_EQ(message->compressed, (index + 1) % 3 == 0);
		message = message->next;
	}
	EXPECT_EQ(message, nullptr);
	EXPECT_EQ(message_count(&db, sess.id), rounds * 2);
}

TEST_F(AgentTurnTest, FailedHistoryLoadingClearsOldContextWithoutRollingBackCaller)
{
	ASSERT_EQ(message_add_with_turn_id(&db, sess.id, "user", "question", 2, "saved"), 0);
	ASSERT_EQ(message_add_with_turn_id(&db, sess.id, "assistant", "answer", 2, "saved"), 0);
	struct agent_session_runtime runtime{};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	ASSERT_EQ(agent_session_load_history(&runtime), 0);
	ASSERT_NE(react->messages, nullptr);
	ASSERT_NE(react->history_items, nullptr);
	ASSERT_EQ(orm_fixture_execute(&db, "BEGIN IMMEDIATE;"), 0);
	ASSERT_EQ(message_add(&db, sess.id, "user", "caller-owned write", 3), 0);
	EXPECT_EQ(agent_session_load_history(&runtime), MORPH_ERR_DB);
	EXPECT_EQ(react->messages, nullptr);
	EXPECT_EQ(react->history_items, nullptr);
	EXPECT_EQ(orm_fixture_transaction_idle(&db), 0);
	ASSERT_EQ(orm_fixture_execute(&db, "COMMIT;"), 0);
	EXPECT_EQ(message_count(&db, sess.id), 3);
	ASSERT_EQ(agent_session_load_history(&runtime), 0);
	EXPECT_EQ(msg_list_count(react->messages), 3);
}

TEST_F(AgentTurnTest, PersistsExecutionOutcomeWithoutInventingTaskCompletion)
{
	const enum react_outcome outcomes[] = {
		REACT_OUTCOME_SUCCESS, REACT_OUTCOME_CANCELLED,
		REACT_OUTCOME_LLM_ERROR, REACT_OUTCOME_TIMEOUT,
		REACT_OUTCOME_MAX_ITERATIONS,
	};
	for (auto outcome : outcomes) {
		struct agent_session_runtime runtime = {};
		runtime.db = &db;
		runtime.session_id = sess.id;
		runtime.react = react;
		runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
		struct agent_turn_input input = {};
		std::string id = react_outcome_name(outcome);
		input.model_input = "Launch the app";
		input.turn_id = id.c_str();
		struct agent_turn turn;
		ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
		react->outcome = outcome;
		react->last_error_code = outcome == REACT_OUTCOME_SUCCESS ? 0 : NB_ERR_IO;
		react->state = outcome == REACT_OUTCOME_SUCCESS ?
			REACT_STATE_DONE : REACT_STATE_ABORT;
		free(react->final_answer);
		react->final_answer = strdup("Execution result");
		ASSERT_NE(react->final_answer, nullptr);
		ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
		int count = 0;
		auto *items = model_history_list(&db, sess.id, 0, &count);
		const struct model_history_item *request = nullptr;
		for (auto *item = items; item; item = item->next) {
			if (item->turn_id && id == item->turn_id &&
			    strcmp(item->kind, "user_message") == 0)
				request = item;
		}
		ASSERT_NE(request, nullptr);
		cJSON *payload = cJSON_Parse(request->payload_json);
		ASSERT_NE(payload, nullptr);
		cJSON *record = cJSON_GetObjectItem(payload, "turn_outcome");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(record, "status")),
			id.c_str());
		EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(record, "finished")));
		EXPECT_EQ(cJSON_GetObjectItem(record, "error_code")->valueint,
			  outcome == REACT_OUTCOME_SUCCESS ? 0 : NB_ERR_IO);
		EXPECT_EQ(cJSON_GetObjectItem(record, "task_completed"), nullptr);
		cJSON_Delete(payload);
		model_history_free_list(items);
	}
}

TEST_F(AgentTurnTest, OutcomeWriteFailureRollsBackFinalAnswer)
{
	struct agent_session_runtime runtime = {};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input = {};
	input.model_input = "Launch the app";
	input.turn_id = "rollback_outcome";
	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	ASSERT_EQ(orm_fixture_execute(&db, "CREATE TRIGGER fail_outcome BEFORE UPDATE OF "
					   "payload_json ON model_history_items BEGIN "
					   "SELECT RAISE(ABORT, 'injected'); END;"),
		  0);
	react->state = REACT_STATE_DONE;
	react->outcome = REACT_OUTCOME_SUCCESS;
	react->final_answer = strdup("Opened");
	EXPECT_NE(agent_turn_finish(&turn, nullptr), 0);
	/* The pre-model user checkpoint survives; the final answer rolls back. */
	EXPECT_EQ(message_count(&db, sess.id), 1);
	int count = 0;
	auto *items = model_history_list(&db, sess.id, 1, &count);
	ASSERT_EQ(count, 1);
	EXPECT_STREQ(items->kind, "user_message");
	EXPECT_EQ(items->payload_json, nullptr);
	model_history_free_list(items);
}

TEST_F(AgentTurnTest, AbortedTurnWithoutOutcomeIsInterruptedRatherThanSuccessful)
{
	struct agent_session_runtime runtime = {};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input = {};
	input.model_input = "Verify the fix";
	input.turn_id = "unfinished";
	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_NONE;
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
	int count = 0;
	auto *items = model_history_list(&db, sess.id, 0, &count);
	ASSERT_EQ(count, 1);
	ASSERT_NE(items->payload_json, nullptr);
	EXPECT_NE(strstr(items->payload_json, "interrupted"), nullptr);
	EXPECT_EQ(strstr(items->payload_json, "success"), nullptr);
	model_history_free_list(items);
}

TEST_F(AgentTurnTest, NonRetryableFailureKeepsRequestAndBlockerForResume)
{
	struct agent_session_runtime runtime = {};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input = {};
	input.model_input = "Bring Calculator forward";
	input.turn_id = "locked";
	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_TOOL_ERROR;
	react->terminal_tool_error = NB_ERR_IO;
	react->last_error_code = NB_ERR_IO;
	react->final_answer = strdup("The screen is locked. Unlock before continuing.");
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
	int count = 0;
	auto *items = model_history_list(&db, sess.id, 1, &count);
	ASSERT_EQ(count, 2);
	EXPECT_STREQ(items->kind, "user_message");
	ASSERT_NE(items->payload_json, nullptr);
	EXPECT_NE(strstr(items->payload_json, "tool_error"), nullptr);
	EXPECT_EQ(strstr(items->payload_json, "success"), nullptr);
	ASSERT_NE(items->next, nullptr);
	EXPECT_STREQ(items->next->content,
		"The screen is locked. Unlock before continuing.");
	model_history_free_list(items);
}

static int agent_turn_failing_summary(const char *, void *, char **out)
{
	*out = nullptr;
	return NB_ERR_IO;
}

TEST_F(AgentTurnTest, BeginLoadsHistoryAndFinishPersistsTurn)
{
	ASSERT_EQ(message_add(&db, sess.id, "user", "old question", 2), 0);
	struct agent_session_runtime runtime;
	memset(&runtime, 0, sizeof(runtime));
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_DEFAULT_FLAGS & ~AGENT_TURN_SAVE_MEMORY &
			~AGENT_TURN_ASYNC_MEMORY & ~AGENT_TURN_PREPARE_MEMORY_REPLY;

	struct agent_turn_input input;
	memset(&input, 0, sizeof(input));
	input.model_input = "full model prompt";
	input.stored_user_input = "display prompt";
	input.turn_id = "turn_test";

	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	ASSERT_TRUE(turn.begun);
	ASSERT_NE(react->messages, nullptr);
	EXPECT_STREQ(react->messages->content, "old question");

	struct react_step *step =
		static_cast<struct react_step *>(calloc(1, sizeof(*step)));
	ASSERT_NE(step, nullptr);
	step->type = REACT_STEP_FINAL;
	step->content = strdup("done");
	ASSERT_NE(step->content, nullptr);
	react->steps = step;
	react->final_answer = strdup("hello from assistant");
	ASSERT_NE(react->final_answer, nullptr);
	react->state = REACT_STATE_DONE;

	struct agent_turn_result result;
	ASSERT_EQ(agent_turn_finish(&turn, &result), 0);
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), NB_ERR_STATE);
	EXPECT_TRUE(result.trace_saved);
	EXPECT_EQ(result.trace_rc, 0);
	EXPECT_TRUE(result.user_saved);
	EXPECT_TRUE(result.assistant_saved);
	EXPECT_EQ(result.user_rc, 0);
	EXPECT_EQ(result.assistant_rc, 0);
	EXPECT_EQ(result.message_persistence_rc, 0);
	EXPECT_GT(result.user_tokens, 0);
	EXPECT_GT(result.assistant_tokens, 0);

	int count = 0;
	struct message *msgs = message_list(&db, sess.id, &count);
	ASSERT_EQ(count, 3);
	ASSERT_NE(msgs, nullptr);
	EXPECT_STREQ(msgs->role, "user");
	EXPECT_STREQ(msgs->content, "old question");
	ASSERT_NE(msgs->next, nullptr);
	EXPECT_STREQ(msgs->next->role, "user");
	EXPECT_STREQ(msgs->next->content, "display prompt");
	EXPECT_STREQ(msgs->next->turn_id, "turn_test");
	ASSERT_NE(msgs->next->next, nullptr);
	EXPECT_STREQ(msgs->next->next->role, "assistant");
	EXPECT_STREQ(msgs->next->next->content, "hello from assistant");
	EXPECT_STREQ(msgs->next->next->turn_id, "turn_test");
	message_free_list(msgs);

	struct session loaded;
	ASSERT_EQ(session_get_by_id(&db, sess.id, &loaded), 0);
	EXPECT_EQ(loaded.token_used,
		  result.user_tokens + result.assistant_tokens);

	int round_no = 0;
	int aborted = 0;
	char *trace = trace_load_latest(&db, sess.id, &round_no, &aborted);
	ASSERT_NE(trace, nullptr);
	EXPECT_EQ(round_no, 1);
	EXPECT_EQ(aborted, 0);
	EXPECT_NE(strstr(trace, "\"type\":\"Final\""), nullptr);
	free(trace);
}

TEST_F(AgentTurnTest, AssistantFailureKeepsPreModelUserCheckpoint)
{
	ASSERT_EQ(orm_fixture_execute(&db, "CREATE TRIGGER reject_assistant_message "
					   "BEFORE INSERT ON messages WHEN NEW.role = 'assistant' "
					   "BEGIN SELECT RAISE(ABORT, 'reject assistant'); END;"),
		  0);

	struct agent_session_runtime runtime;
	memset(&runtime, 0, sizeof(runtime));
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_DEFAULT_FLAGS & ~AGENT_TURN_SAVE_TRACE &
			~AGENT_TURN_SAVE_MEMORY & ~AGENT_TURN_ASYNC_MEMORY &
			~AGENT_TURN_PREPARE_MEMORY_REPLY;

	struct agent_turn_input input;
	memset(&input, 0, sizeof(input));
	input.model_input = "remember this";

	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	react->final_answer = strdup("answer");
	ASSERT_NE(react->final_answer, nullptr);
	react->state = REACT_STATE_DONE;

	struct agent_turn_result result;
	EXPECT_LT(agent_turn_finish(&turn, &result), 0);
	EXPECT_LT(result.message_persistence_rc, 0);
	EXPECT_FALSE(result.user_saved);
	EXPECT_FALSE(result.assistant_saved);

	int count = 0;
	struct message *messages = message_list(&db, sess.id, &count);
	ASSERT_NE(messages, nullptr);
	ASSERT_EQ(count, 1);
	EXPECT_STREQ(messages->role, "user");
	EXPECT_STREQ(messages->content, "remember this");
	message_free_list(messages);
	struct model_history_item *history =
		model_history_list(&db, sess.id, 1, &count);
	ASSERT_NE(history, nullptr);
	ASSERT_EQ(count, 1);
	EXPECT_STREQ(history->kind, "user_message");
	model_history_free_list(history);
}

TEST_F(AgentTurnTest, FinishDoesNotConsolidateMemoryForAbortedTurn)
{
	struct agent_session_runtime runtime;
	memset(&runtime, 0, sizeof(runtime));
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_DEFAULT_FLAGS & ~AGENT_TURN_ASYNC_MEMORY &
			~AGENT_TURN_PREPARE_MEMORY_REPLY;

	struct agent_turn_input input;
	memset(&input, 0, sizeof(input));
	input.model_input = "failing prompt";

	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);

	struct react_step *step =
		static_cast<struct react_step *>(calloc(1, sizeof(*step)));
	ASSERT_NE(step, nullptr);
	step->type = REACT_STEP_OBSERVATION;
	step->content = strdup("tool error");
	ASSERT_NE(step->content, nullptr);
	react->steps = step;
	react->final_answer = strdup("tool error");
	ASSERT_NE(react->final_answer, nullptr);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_MAX_ITERATIONS;

	struct agent_turn_result result;
	ASSERT_EQ(agent_turn_finish(&turn, &result), 0);
	EXPECT_TRUE(result.trace_saved);
	EXPECT_TRUE(result.user_saved);
	EXPECT_TRUE(result.assistant_saved);
	EXPECT_FALSE(result.memory_queued);
	EXPECT_FALSE(result.memory_ran_inline);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 1);
	EXPECT_EQ(model_history_count(&db, sess.id, 0), 1);

	char *rendered = memory_session_text_create(&db, sess.id, 0);
	ASSERT_NE(rendered, nullptr);
	EXPECT_NE(strstr(rendered,
			 "No long-term memory stored for this session."),
		  nullptr);
	free(rendered);
}

TEST_F(AgentTurnTest, DisabledMemoryDoesNotQueueOrEmitBackgroundStatus)
{
	for (bool configured : {false, true}) {
		struct memory_options options = {};
		struct agent_session_runtime runtime = {};
		int events = 0;

		runtime.db = &db;
		runtime.session_id = sess.id;
		runtime.react = react;
		runtime.memory_options = configured ? &options : nullptr;
		runtime.flags = AGENT_TURN_DEFAULT_FLAGS;
		runtime.background_user_data = &events;
		runtime.background_cb = [](void *data, const char *, const char *,
			const char *, const char *, int, int) {
			++*static_cast<int *>(data);
			return 0;
		};
		struct agent_turn_input input = {};
		input.model_input = "ordinary question";
		struct agent_turn turn = {};
		ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
		react->state = REACT_STATE_DONE;
		react->outcome = REACT_OUTCOME_SUCCESS;
		free(react->final_answer);
		react->final_answer = strdup("answer");
		ASSERT_NE(react->final_answer, nullptr);
		struct agent_turn_result result = {};
		ASSERT_EQ(agent_turn_finish(&turn, &result), 0);
		EXPECT_EQ(events, 0);
		EXPECT_FALSE(result.memory_queued);
		EXPECT_FALSE(result.memory_ran_inline);
	}
}

TEST_F(AgentTurnTest, MemoryRetainsUserCorrectionsAndExcludesHookPrompts)
{
	struct memory_options options = {};
	struct agent_session_runtime runtime = {};
	struct agent_turn_input input = {};
	struct agent_turn turn = {};
	struct agent_turn_result result = {};

	options.enabled = 1;
	options.save_tasks_enabled = 1;
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.memory_options = &options;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES |
		AGENT_TURN_SAVE_MEMORY;
	input.model_input = "USER_REQUEST_SENTINEL";
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	ASSERT_EQ(agent_history_record_user_steer(react, "USER_CORRECTION_SENTINEL", 1), 0);
	for (int i = 1; i <= 5; i++) {
		std::string run_id = "hook-run-" + std::to_string(i);

		ASSERT_EQ(agent_history_record_hook_prompt(react, "HOOK_ONLY_SENTINEL",
			run_id.c_str(), i), 0);
	}
	react->hook_continuation_count = 5;
	react->state = REACT_STATE_DONE;
	react->outcome = REACT_OUTCOME_SUCCESS;
	react->final_answer = strdup("Completed the check.");
	ASSERT_NE(react->final_answer, nullptr);
	ASSERT_EQ(agent_turn_finish(&turn, &result), 0);
	EXPECT_TRUE(result.memory_ran_inline);
	char *memory NB_CLEANUP(nb_charp_cleanup) = memory_session_text_create(&db, sess.id, 0);

	ASSERT_NE(memory, nullptr);
	EXPECT_NE(strstr(memory, "USER_REQUEST_SENTINEL"), nullptr);
	EXPECT_NE(strstr(memory, "USER_CORRECTION_SENTINEL"), nullptr);
	EXPECT_EQ(strstr(memory, "HOOK_ONLY_SENTINEL"), nullptr);
}

TEST_F(AgentTurnTest, FailedTurnKeepsUserWithoutPoisoningNextTurn)
{
	struct agent_session_runtime runtime = {};
	struct agent_turn_input failed_input = {};
	struct agent_turn failed_turn;
	struct tool_call call = {};
	int count = 0;

	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_DEFAULT_FLAGS & ~AGENT_TURN_SAVE_TRACE &
			~AGENT_TURN_SAVE_MEMORY & ~AGENT_TURN_ASYNC_MEMORY &
			~AGENT_TURN_PREPARE_MEMORY_REPLY;
	failed_input.model_input = "run malformed tool";
	failed_input.turn_id = "turn_failed";
	ASSERT_EQ(agent_turn_begin(&failed_turn, &runtime, &failed_input), 0);
	call.id = const_cast<char *>("provider_failed");
	call.tool_call_id = const_cast<char *>("local_failed");
	call.name = const_cast<char *>("exec");
	call.arguments = const_cast<char *>("{not-json");
	ASSERT_EQ(agent_history_record_tool_calls(react, nullptr, nullptr,
		&call, 1), 0);
	ASSERT_EQ(agent_history_record_tool_result(react, "local_failed", "provider_failed", "exec",
						   "invalid arguments", NB_ERR_INVAL),
		  0);
	react->final_answer = strdup(
		"LLM repeatedly returned an empty response.");
	ASSERT_NE(react->final_answer, nullptr);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_LLM_ERROR;
	ASSERT_EQ(agent_turn_finish(&failed_turn, nullptr), 0);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 1);
	EXPECT_EQ(model_history_count(&db, sess.id, 0), 3);

	struct message *transcript NB_CLEANUP(agent_turn_test_messages_cleanup) =
		message_list(&db, sess.id, &count);
	ASSERT_EQ(count, 2);
	ASSERT_NE(transcript, nullptr);
	EXPECT_STREQ(transcript->role, "user");
	ASSERT_NE(transcript->next, nullptr);
	EXPECT_STREQ(transcript->next->role, "assistant");
	EXPECT_NE(std::strstr(transcript->next->content, "empty response"),
		nullptr);

	struct agent_turn_input next_input = {};
	struct agent_turn next_turn;
	next_input.model_input = "next request";
	next_input.turn_id = "turn_next";
	ASSERT_EQ(agent_turn_begin(&next_turn, &runtime, &next_input), 0);
	struct model_history_item *active =
		model_history_list(&db, sess.id, 1, &count);
	ASSERT_EQ(count, 2);
	ASSERT_NE(active, nullptr);
	EXPECT_STREQ(active->turn_id, "turn_failed");
	EXPECT_STREQ(active->kind, "user_message");
	ASSERT_NE(active->next, nullptr);
	EXPECT_STREQ(active->next->turn_id, "turn_next");
	EXPECT_STREQ(active->next->kind, "user_message");
	model_history_free_list(active);
	free(react->final_answer);
	react->final_answer = strdup("recovered");
	ASSERT_NE(react->final_answer, nullptr);
	react->state = REACT_STATE_DONE;
	react->outcome = REACT_OUTCOME_SUCCESS;
	ASSERT_EQ(agent_turn_finish(&next_turn, nullptr), 0);
	active = model_history_list(&db, sess.id, 1, &count);
	ASSERT_EQ(count, 3);
	ASSERT_NE(active, nullptr);
	EXPECT_STREQ(active->turn_id, "turn_failed");
	ASSERT_NE(active->next, nullptr);
	EXPECT_STREQ(active->next->turn_id, "turn_next");
	ASSERT_NE(active->next->next, nullptr);
	EXPECT_STREQ(active->next->next->kind, "assistant_message");
	EXPECT_STREQ(active->next->next->content, "recovered");
	model_history_free_list(active);
}

TEST_F(AgentTurnTest, CancelledTurnKeepsOriginalRequestAndEverySteeringMessage)
{
	struct agent_session_runtime runtime{};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input{};
	input.model_input = "unfinished model request";
	input.stored_user_input = "visible unfinished request";
	input.turn_id = "cancelled-before-response";
	struct agent_turn turn{};
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	ASSERT_EQ(agent_history_record_user_steer(react, "preserve the visual layout", 1), 0);
	ASSERT_EQ(agent_history_record_user_steer(react, "use component padding", 2), 0);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_CANCELLED;
	react->last_error_code = NB_ERR_CANCELLED;
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 3);
	EXPECT_EQ(message_count(&db, sess.id), 1);

	struct agent_turn_input continuation{};
	continuation.model_input = "continue";
	continuation.turn_id = "continue-cancelled-request";
	struct agent_turn next{};
	ASSERT_EQ(agent_turn_begin(&next, &runtime, &continuation), 0);
	nb_vec messages NB_CLEANUP(agent_chat_messages_cleanup) = {};
	ASSERT_EQ(agent_history_messages_copy(nullptr, react->history_items, &messages), 0);
	ASSERT_EQ(messages.len, 3U);
	const char *expected[] = {
		"unfinished model request", "preserve the visual layout", "use component padding",
	};
	for (size_t index = 0; index < messages.len; index++) {
		const auto *message =
			static_cast<const struct chat_message *>(nb_vec_at(&messages, index));
		SCOPED_TRACE(index);
		EXPECT_STREQ(message->role, "user");
		ASSERT_NE(message->content, nullptr);
		EXPECT_NE(strstr(message->content, expected[index]), nullptr);
		EXPECT_NE(strstr(message->content, "cancelled"), nullptr);
		EXPECT_EQ(message->tool_call_count, 0);
	}
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 4);
	react->state = REACT_STATE_DONE;
	react->outcome = REACT_OUTCOME_SUCCESS;
	react->final_answer = strdup("Finished the interrupted request.");
	ASSERT_NE(react->final_answer, nullptr);
	ASSERT_EQ(agent_turn_finish(&next, nullptr), 0);
	ASSERT_EQ(agent_session_load_history(&runtime), 0);
	ASSERT_EQ(agent_session_load_history(&runtime), 0);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 5);
	int count = 0;
	struct message *transcript NB_CLEANUP(agent_turn_test_messages_cleanup) =
		message_list(&db, sess.id, &count);
	ASSERT_EQ(count, 3);
	ASSERT_NE(transcript, nullptr);
	EXPECT_STREQ(transcript->role, "user");
	EXPECT_STREQ(transcript->content, "visible unfinished request");
	ASSERT_NE(transcript->next, nullptr);
	EXPECT_STREQ(transcript->next->content, "continue");
}

TEST_F(AgentTurnTest, CancelledTurnDoesNotReplayToolsOrPartialFinalDespiteEarlierToolError)
{
	struct agent_session_runtime runtime{};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input{};
	input.model_input = "finish the current implementation";
	input.turn_id = "cancelled-tool-chain";
	struct agent_turn turn{};
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	struct tool_call call{};
	call.id = const_cast<char *>("provider-completed");
	call.tool_call_id = const_cast<char *>("local-completed");
	call.name = const_cast<char *>("exec");
	call.arguments = const_cast<char *>("{\"command\":\"inspect workspace\"}");
	ASSERT_EQ(agent_history_record_tool_calls(react, nullptr, nullptr, &call, 1), 0);
	ASSERT_EQ(agent_history_record_tool_result(react, call.tool_call_id, call.id, call.name,
						   "earlier tool failed", NB_ERR_IO),
		  0);
	ASSERT_EQ(agent_history_record_user_steer(react, "also preserve the box model", 1), 0);
	call.id = const_cast<char *>("provider-pending");
	call.tool_call_id = const_cast<char *>("local-pending");
	ASSERT_EQ(agent_history_record_tool_calls(react, "unfinished tool commentary",
		nullptr, &call, 1), 0);
	react->final_answer = strdup("partial final answer must not be replayed");
	ASSERT_NE(react->final_answer, nullptr);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_CANCELLED;
	react->last_error_code = NB_ERR_CANCELLED;
	react->terminal_tool_error = NB_ERR_IO;
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
	EXPECT_EQ(model_history_count(&db, sess.id, 0), 5);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 2);
	ASSERT_EQ(agent_session_load_history(&runtime), 0);
	struct agent_history_diagnostic diagnostic{};
	ASSERT_EQ(agent_history_diagnose(react->history_items, tok, &diagnostic), 0);
	EXPECT_EQ(diagnostic.dangling_calls, 0);
	EXPECT_EQ(diagnostic.orphan_results, 0);
	nb_vec messages NB_CLEANUP(agent_chat_messages_cleanup) = {};
	ASSERT_EQ(agent_history_messages_copy(nullptr, react->history_items, &messages), 0);
	ASSERT_EQ(messages.len, 2U);
	for (size_t index = 0; index < messages.len; index++) {
		const auto *message =
			static_cast<const struct chat_message *>(nb_vec_at(&messages, index));
		EXPECT_STREQ(message->role, "user");
		ASSERT_NE(message->content, nullptr);
		EXPECT_EQ(strstr(message->content, "partial final answer"), nullptr);
		EXPECT_EQ(strstr(message->content, "unfinished tool commentary"), nullptr);
		EXPECT_EQ(message->tool_call_count, 0);
	}
	int count = 0;
	struct message *transcript NB_CLEANUP(agent_turn_test_messages_cleanup) =
		message_list(&db, sess.id, &count);
	ASSERT_EQ(count, 2);
	ASSERT_NE(transcript, nullptr);
	EXPECT_STREQ(transcript->content, input.model_input);
	ASSERT_NE(transcript->next, nullptr);
	EXPECT_STREQ(transcript->next->content, "partial final answer must not be replayed");
}

TEST_F(AgentTurnTest, CancelledOutcomeWriteFailureRollsBackHistoryDeactivation)
{
	struct agent_session_runtime runtime{};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input{};
	input.model_input = "request saved before cancellation";
	input.turn_id = "cancelled-outcome-rollback";
	struct agent_turn turn{};
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	ASSERT_EQ(agent_history_record_user_steer(react, "preserve this requirement too", 1), 0);
	struct tool_call call{};
	call.id = const_cast<char *>("provider-rollback");
	call.tool_call_id = const_cast<char *>("local-rollback");
	call.name = const_cast<char *>("exec");
	call.arguments = const_cast<char *>("{\"command\":\"inspect\"}");
	ASSERT_EQ(agent_history_record_tool_calls(react, nullptr, nullptr, &call, 1), 0);
	ASSERT_EQ(agent_history_record_tool_result(react, call.tool_call_id, call.id,
		call.name, "tool evidence must survive a failed commit", 0), 0);
	int count = 0;
	struct model_history_item *before NB_CLEANUP(agent_turn_test_history_cleanup) =
		model_history_list(&db, sess.id, 0, &count);
	ASSERT_EQ(count, 4);
	ASSERT_EQ(orm_fixture_execute(
			  &db, "CREATE TRIGGER reject_cancelled_outcome BEFORE UPDATE OF "
			       "payload_json ON model_history_items BEGIN "
			       "SELECT RAISE(ABORT, 'injected cancelled outcome failure'); END;"),
		  0);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_CANCELLED;
	react->last_error_code = NB_ERR_CANCELLED;
	react->final_answer = strdup("partial answer cannot be committed");
	ASSERT_NE(react->final_answer, nullptr);
	struct agent_turn_result result{};
	EXPECT_EQ(agent_turn_finish(&turn, &result), MORPH_ERR_DB);
	EXPECT_EQ(result.message_persistence_rc, MORPH_ERR_DB);
	EXPECT_EQ(orm_fixture_transaction_idle(&db), 1);
	EXPECT_EQ(message_count(&db, sess.id), 1);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 4);
	struct model_history_item *after NB_CLEANUP(agent_turn_test_history_cleanup) =
		model_history_list(&db, sess.id, 0, &count);
	ASSERT_EQ(count, 4);
	for (auto *saved = before, *current = after; saved; saved = saved->next) {
		ASSERT_NE(current, nullptr);
		EXPECT_EQ(current->active, saved->active);
		EXPECT_STREQ(current->kind, saved->kind);
		EXPECT_STREQ(current->content, saved->content);
		EXPECT_STREQ(current->payload_json, saved->payload_json);
		current = current->next;
	}
}

TEST_F(AgentTurnTest, CancelledCompactionOrHookKeepsCheckpointAndExecutedWork)
{
	for (const bool compacted : {false, true}) {
		SCOPED_TRACE(compacted);
		const char *name = compacted ? "cancelled-compaction" : "cancelled-hook";
		ASSERT_EQ(session_create(&db, name, "gpt-test", &sess), 0);
		struct agent_session_runtime runtime{};
		runtime.db = &db;
		runtime.session_id = sess.id;
		runtime.react = react;
		runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
		struct agent_turn_input input{};
		input.model_input = "resume work after a checkpoint";
		input.turn_id = compacted ? "cancelled-compaction" : "cancelled-hook";
		struct agent_turn turn{};
		ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
		struct tool_call call{};
		call.id = const_cast<char *>("provider-checkpoint");
		call.tool_call_id = const_cast<char *>("local-checkpoint");
		call.name = const_cast<char *>("exec");
		call.arguments = const_cast<char *>("{\"command\":\"build\"}");
		ASSERT_EQ(agent_history_record_tool_calls(react, nullptr, nullptr, &call, 1), 0);
		ASSERT_EQ(agent_history_record_tool_result(react, call.tool_call_id, call.id,
			call.name, "completed build at /tmp/checkpoint-output", 0), 0);
		struct model_history_insert summary{};
		summary.session_id = sess.id;
		summary.turn_id = input.turn_id;
		summary.kind = "compaction_summary";
		summary.role = "system";
		summary.content = "Prior context exists only in this checkpoint.";
		summary.active = 1;
		ASSERT_EQ(model_history_add(&db, &summary, nullptr), 0);
		call.id = const_cast<char *>("provider-checkpoint-pending");
		call.tool_call_id = const_cast<char *>("local-checkpoint-pending");
		ASSERT_EQ(agent_history_record_tool_calls(react, nullptr, nullptr, &call, 1), 0);
		react->in_turn_compaction_count = compacted ? 1 : 0;
		react->hook_continuation_count = compacted ? 0 : 1;
		react->state = REACT_STATE_ABORT;
		react->outcome = REACT_OUTCOME_CANCELLED;
		react->last_error_code = NB_ERR_CANCELLED;
		ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
		ASSERT_EQ(agent_session_load_history(&runtime), 0);
		bool found_summary = false;
		bool found_result = false;
		bool found_interrupted = false;
		for (auto *item = react->history_items; item; item = item->next) {
			if (strcmp(item->kind, "compaction_summary") == 0) {
				found_summary = true;
				EXPECT_STREQ(item->content, summary.content);
			}
			if (strcmp(item->kind, "tool_result") == 0) {
				if (strcmp(item->tool_call_id, "local-checkpoint-pending") == 0) {
					found_interrupted = true;
					EXPECT_NE(strstr(item->content, "interrupted"), nullptr);
				} else {
					found_result = true;
					EXPECT_NE(strstr(item->content, "/tmp/checkpoint-output"),
						nullptr);
				}
			}
		}
		EXPECT_TRUE(found_summary);
		EXPECT_TRUE(found_result);
		EXPECT_TRUE(found_interrupted);
		struct agent_history_diagnostic diagnostic{};
		ASSERT_EQ(agent_history_diagnose(react->history_items, tok, &diagnostic), 0);
		EXPECT_EQ(diagnostic.dangling_calls, 0);
		EXPECT_EQ(diagnostic.orphan_results, 0);
	}
}

TEST_F(AgentTurnTest, FailedCompactionKeepsExecutedWorkAndCheckpointOnResume)
{
	struct agent_session_runtime runtime = {};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input = {};
	input.model_input = "finish the video";
	input.turn_id = "failed-compaction";
	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	struct tool_call call = {};
	call.id = const_cast<char *>("provider-write");
	call.tool_call_id = const_cast<char *>("local-write");
	call.name = const_cast<char *>("exec");
	call.arguments = const_cast<char *>("{\"command\":\"render video\"}");
	ASSERT_EQ(agent_history_record_tool_calls(react, nullptr, nullptr, &call, 1), 0);
	ASSERT_EQ(agent_history_record_tool_result(react, "local-write", "provider-write",
		"exec", "Video rendered and verified at /tmp/video.mp4", 0), 0);
	struct model_history_insert checkpoint = {};
	checkpoint.session_id = sess.id;
	checkpoint.turn_id = input.turn_id;
	checkpoint.kind = "compaction_summary";
	checkpoint.role = "system";
	checkpoint.content = "Video rendered; final visual review pending.";
	checkpoint.active = 1;
	ASSERT_EQ(model_history_add(&db, &checkpoint, nullptr), 0);
	react->in_turn_compaction_count = 2;
	react->last_error_code = NB_ERR_PROTOCOL;
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_LLM_ERROR;
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 4);

	struct agent_turn_input continuation = {};
	continuation.model_input = "continue";
	continuation.turn_id = "resume-compaction";
	struct agent_turn next;
	ASSERT_EQ(agent_turn_begin(&next, &runtime, &continuation), 0);
	bool found_result = false;
	bool found_checkpoint = false;
	for (auto *item = react->history_items; item; item = item->next) {
		if (std::strcmp(item->kind, "tool_result") == 0) {
			found_result = true;
			EXPECT_NE(std::strstr(item->content, "/tmp/video.mp4"), nullptr);
		}
		if (std::strcmp(item->kind, "compaction_summary") == 0)
			found_checkpoint = true;
	}
	EXPECT_TRUE(found_result);
	EXPECT_TRUE(found_checkpoint);
	react->state = REACT_STATE_DONE;
	react->outcome = REACT_OUTCOME_SUCCESS;
	ASSERT_EQ(agent_turn_finish(&next, nullptr), 0);
}

TEST_F(AgentTurnTest, MissingConfigurationKeepsCompleteToolHistory)
{
	struct agent_session_runtime runtime = {};
	struct agent_turn_input input = {};
	struct agent_turn turn;
	struct tool_call call = {};
	int count = 0;

	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_DEFAULT_FLAGS & ~AGENT_TURN_SAVE_TRACE &
			~AGENT_TURN_SAVE_MEMORY & ~AGENT_TURN_ASYNC_MEMORY &
			~AGENT_TURN_PREPARE_MEMORY_REPLY;
	input.model_input = "generate an image";
	input.turn_id = "turn_missing_key";
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	call.id = const_cast<char *>("provider_missing_key");
	call.tool_call_id = const_cast<char *>("local_missing_key");
	call.name = const_cast<char *>("img_gen");
	call.arguments = const_cast<char *>("{\"prompt\":\"sunrise\"}");
	ASSERT_EQ(agent_history_record_tool_calls(react, nullptr, nullptr,
		&call, 1), 0);
	ASSERT_EQ(agent_history_record_tool_result(react, "local_missing_key",
		"provider_missing_key", "img_gen", "missing api key",
		MORPH_ERR_NOT_CONFIGURED), 0);
	struct react_step *step = static_cast<struct react_step *>(
		calloc(1, sizeof(*step)));
	ASSERT_NE(step, nullptr);
	step->type = REACT_STEP_OBSERVATION;
	step->content = strdup("missing api key");
	ASSERT_NE(step->content, nullptr);
	step->error_code = MORPH_ERR_NOT_CONFIGURED;
	react->steps = step;
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_LLM_ERROR;
	react->last_error_code = MORPH_ERR_LLM;
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);

	struct model_history_item *active = model_history_list(
		&db, sess.id, 1, &count);
	ASSERT_EQ(count, 3);
	ASSERT_NE(active, nullptr);
	EXPECT_STREQ(active->kind, "user_message");
	ASSERT_NE(active->next, nullptr);
	EXPECT_STREQ(active->next->kind, "assistant_tool_calls");
	ASSERT_NE(active->next->next, nullptr);
	EXPECT_STREQ(active->next->next->kind, "tool_result");
	EXPECT_STREQ(active->next->next->tool_name, "img_gen");
	model_history_free_list(active);
}

TEST_F(AgentTurnTest, BeginCompactsBeforePersistingCurrentUser)
{
	struct model_history_insert old = {};
	old.session_id = sess.id;
	old.turn_id = "turn_old";
	old.kind = "user_message";
	old.role = "user";
	old.content = "old large context";
	old.token_count = 10;
	old.active = 1;
	ASSERT_EQ(model_history_add(&db, &old, nullptr), 0);
	react->compress.max_context_tokens = 2;
	react->compress.summarize_threshold_ratio = 0.5;
	react->compress.compress_target_ratio = 0.5;
	react->compress.compaction_user_message_tokens = 0;
	react->compress.compaction_summary_max_tokens = 10;
	react->compress.summarize = agent_turn_summary;

	struct agent_session_runtime runtime = {};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_DEFAULT_FLAGS & ~AGENT_TURN_SAVE_TRACE &
			~AGENT_TURN_SAVE_MEMORY & ~AGENT_TURN_ASYNC_MEMORY &
			~AGENT_TURN_PREPARE_MEMORY_REPLY;
	struct agent_turn_input input = {};
	input.model_input = "current exact request";
	input.turn_id = "turn_current";
	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);

	int count = 0;
	struct model_history_item *items =
		model_history_list(&db, sess.id, 1, &count);
	ASSERT_EQ(count, 2);
	ASSERT_NE(items, nullptr);
	EXPECT_STREQ(items->kind, "compaction_summary");
	ASSERT_NE(items->next, nullptr);
	EXPECT_STREQ(items->next->kind, "user_message");
	EXPECT_STREQ(items->next->turn_id, "turn_current");
	EXPECT_STREQ(items->next->content, "current exact request");
	model_history_free_list(items);
	react->state = REACT_STATE_ABORT;
	EXPECT_EQ(agent_turn_finish(&turn, nullptr), 0);
}

TEST_F(AgentTurnTest, AssistantReasoningSurvivesHistoryReloadAndReset)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	ASSERT_EQ(react_set_turn_id(react, "reasoning_turn"), 0);
	react->final_reasoning_content = strdup("Original final reasoning");
	ASSERT_NE(react->final_reasoning_content, nullptr);
	ASSERT_EQ(agent_history_record_assistant(react, "Final answer"), 0);
	ASSERT_EQ(agent_history_reload(react), 0);
	nb_vec messages NB_CLEANUP(agent_chat_messages_cleanup) = {};

	ASSERT_EQ((nb_vec_init(&messages, sizeof(struct chat_message)),
		   nb_vec_reserve(&messages, 2) ? 0 : NB_ERR_NOMEM),
		  0);
	ASSERT_EQ(agent_history_messages_copy(NULL, react->history_items, &messages), 0);
	ASSERT_EQ(messages.len, 1U);
	auto *message = static_cast<struct chat_message *>(nb_vec_at(&messages, 0));
	EXPECT_STREQ(message->content, "Final answer");
	EXPECT_STREQ(message->reasoning_content, "Original final reasoning");
	react_reset(react);
	EXPECT_EQ(react->final_reasoning_content, nullptr);
	agent_chat_messages_cleanup(&messages);
}

TEST_F(AgentTurnTest, ChatHistoryPlacesSummaryBeforePreservedUser)
{
	struct model_history_item user = {};
	struct model_history_item summary = {};
	nb_vec messages NB_CLEANUP(agent_chat_messages_cleanup) = {};

	std::strcpy(user.kind, "user_message");
	user.content = const_cast<char *>("exact current request");
	user.next = &summary;
	std::strcpy(summary.kind, "compaction_summary");
	summary.content = const_cast<char *>("earlier context summary");
	ASSERT_EQ((nb_vec_init(&messages, sizeof(struct chat_message)),
		   nb_vec_reserve(&messages, 2) ? 0 : NB_ERR_NOMEM),
		  0);
	ASSERT_EQ(agent_history_messages_copy(NULL, &user, &messages), 0);
	ASSERT_EQ(messages.len, 2U);
	struct chat_message *built = static_cast<struct chat_message *>(((void *)messages.data));
	EXPECT_STREQ(built[0].role, "assistant");
	EXPECT_TRUE(built[0].is_context_summary);
	EXPECT_NE(strstr(built[0].content, "earlier context summary"), nullptr);
	EXPECT_STREQ(built[1].role, "user");
	EXPECT_STREQ(built[1].content, "exact current request");
	agent_chat_messages_cleanup(&messages);
}

TEST_F(AgentTurnTest, InTurnCompactionPreservesHistoryWhenSummaryFails)
{
	struct model_history_insert old = {};

	old.session_id = sess.id;
	old.turn_id = "turn_fallback";
	old.kind = "user_message";
	old.role = "user";
	old.content = "important active context";
	old.token_count = 10;
	old.active = 1;
	ASSERT_EQ(model_history_add(&db, &old, nullptr), 0);
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->compress.max_context_tokens = 100;
	react->compress.max_history_rounds = 2;
	react->compress.compress_target_ratio = 0.5;
	react->compress.compaction_user_message_tokens = 20;
	react->compress.compaction_summary_max_tokens = 20;
	react->compress.summarize = agent_turn_failing_summary;
	ASSERT_EQ(react_set_turn_id(react, "turn_fallback"), 0);
	ASSERT_EQ(agent_history_reload(react), 0);
	EXPECT_EQ(agent_history_compact_with_trigger(react, 1, "in_turn_1"), NB_ERR_IO);

	int count = 0;
	struct model_history_item *items = model_history_list(&db, sess.id, 1,
		&count);
	bool found_fallback = false;
	for (struct model_history_item *item = items; item;
	     item = item->next) {
		if (std::strcmp(item->kind, "compaction_summary") == 0 &&
		    item->content && std::strstr(item->content,
			"could not be summarized"))
			found_fallback = true;
	}
	EXPECT_FALSE(found_fallback);
	EXPECT_EQ(count, 1);
	ASSERT_NE(items, nullptr);
	EXPECT_STREQ(items->content, "important active context");
	model_history_free_list(items);
}

TEST_F(AgentTurnTest, InputPreparationLeavesPreferenceInterpretationToTheModel)
{
	struct memory_options options = {};
	options.enabled = 1;
	options.capture_input_enabled = 1;
	struct agent_session_runtime runtime = {};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.memory_options = &options;
	struct agent_turn_input input = {};
	input.model_input = "以后都用中文回答";
	input.turn_id = "preference-turn";
	struct agent_turn turn;
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	ASSERT_NE(react->memory_reply_text, nullptr);
	EXPECT_NE(strstr(react->memory_reply_text, "memory_preference"), nullptr);
	react->state = REACT_STATE_ABORT;
	react->outcome = REACT_OUTCOME_CANCELLED;
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
	char *effective = preference_render_copy(&db, sess.id, 0);
	ASSERT_NE(effective, nullptr);
	EXPECT_STREQ(effective, "");
	free(effective);
}

TEST_F(AgentTurnTest, CompactionReplayFailureRollsBackDatabaseAndMemory)
{
	struct model_history_insert item = {};
	item.session_id = sess.id;
	item.kind = "assistant_tool_calls";
	item.role = "assistant";
	item.payload_json = "{broken payload";
	item.token_count = 1;
	item.active = 1;
	ASSERT_EQ(model_history_add(&db, &item, nullptr), 0);
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->history_enabled = 1;
	react->compress.max_context_tokens = 10000;
	react->compress.compress_target_ratio = 0.5;
	react->compress.compaction_user_message_tokens = 100;
	react->compress.summarize = agent_turn_summary;
	ASSERT_EQ(agent_history_reload(react), 0);
	auto *original = react->history_items;
	EXPECT_EQ(agent_history_compact(react, 1), NB_ERR_PARSE);
	EXPECT_EQ(react->history_items, original);
	EXPECT_EQ(model_history_compaction_count(&db, sess.id), 0);
	EXPECT_EQ(model_history_count(&db, sess.id, 0), 1);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 1);
	EXPECT_TRUE(orm_fixture_transaction_idle(&db));
}

static int agent_turn_unicode_summary(const char *, void *, char **out)
{
	std::string summary;
	for (int i = 0; i < 300; i++)
		summary += "待验证的构建结果🙂";
	*out = strdup(summary.c_str());
	return *out ? 0 : NB_ERR_NOMEM;
}

TEST_F(AgentTurnTest, OversizedUnicodeCheckpointIsRejectedWithoutTruncation)
{
	struct model_history_insert item = {};
	item.session_id = sess.id;
	item.kind = "user_message";
	item.content = "objective";
	item.token_count = 1;
	item.active = 1;
	ASSERT_EQ(model_history_add(&db, &item, nullptr), 0);
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->history_enabled = 1;
	react->compress.max_context_tokens = 10000;
	react->compress.compress_target_ratio = 0.5;
	react->compress.compaction_summary_max_tokens = 30;
	react->compress.summarize = agent_turn_unicode_summary;
	ASSERT_EQ(agent_history_reload(react), 0);
	EXPECT_EQ(agent_history_compact(react, 1), NB_ERR_PROTOCOL);
	ASSERT_NE(react->history_items, nullptr);
	EXPECT_STREQ(react->history_items->kind, "user_message");
	EXPECT_STREQ(react->history_items->content, "objective");
	EXPECT_EQ(model_history_compaction_count(&db, sess.id), 0);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 1);
}

TEST_F(AgentTurnTest, RestoredAnswerUsesCurrentTokenizerBeforeBudgetSelection)
{
	struct model_history_insert item = {};
	item.session_id = sess.id;
	item.turn_id = "old_answer";
	item.kind = "user_message";
	item.role = "user";
	item.content = "fix";
	item.token_count = 1;
	item.active = 1;
	ASSERT_EQ(model_history_add(&db, &item, nullptr), 0);
	std::string large(4000, 'x');
	item.kind = "assistant_message";
	item.role = "assistant";
	item.content = large.c_str();
	item.active = 0;
	item.token_count = 1;
	ASSERT_EQ(model_history_add(&db, &item, nullptr), 0);
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->history_enabled = 1;
	react->compress.max_context_tokens = 1000;
	react->compress.compress_target_ratio = 0.1;
	react->compress.compaction_user_message_tokens = 100;
	react->compress.compaction_summary_max_tokens = 20;
	react->compress.summarize = agent_turn_summary;
	ASSERT_EQ(agent_history_reload(react), 0);
	ASSERT_EQ(agent_history_compact(react, 1), 1);
	int count = 0;
	auto *items = model_history_list(&db, sess.id, 1, &count);
	ASSERT_EQ(count, 1);
	EXPECT_STREQ(items->kind, "compaction_summary");
	model_history_free_list(items);
}

TEST_F(AgentTurnTest, NormalCompactionUsesConfiguredRecentRounds)
{
	for (int i = 0; i < 3; i++) {
		std::string turn = "turn_" + std::to_string(i);
		struct model_history_insert item = {};
		item.session_id = sess.id;
		item.turn_id = turn.c_str();
		item.kind = "user_message";
		item.role = "user";
		item.content = "request";
		item.token_count = tokenizer_count(tok, item.content);
		item.active = 1;
		ASSERT_EQ(model_history_add(&db, &item, nullptr), 0);
		item.kind = "assistant_message";
		item.role = "assistant";
		item.content = "answered";
		item.token_count = tokenizer_count(tok, item.content);
		ASSERT_EQ(model_history_add(&db, &item, nullptr), 0);
	}
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->history_enabled = 1;
	react->compress.max_context_tokens = 1000;
	react->compress.compress_target_ratio = 0.5;
	react->compress.compaction_user_message_tokens = 0;
	react->compress.max_history_rounds = 2;
	react->compress.summarize = agent_turn_summary;
	ASSERT_EQ(agent_history_reload(react), 0);
	ASSERT_EQ(agent_history_compact(react, 1), 1);
	int users = 0;
	for (auto *it = react->history_items; it; it = it->next) {
		if (strcmp(it->kind, "user_message") == 0) {
			EXPECT_STRNE(it->turn_id, "turn_0");
			users++;
		}
	}
	EXPECT_EQ(users, 2);
}

TEST_F(AgentTurnTest, ToolHistoryKeepsOriginalAndDeduplicatesModelContent)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	const char *input = "{\"ok\":true,\"data\":{\"stdout\":\"hello\","
			    "\"exit_code\":0},\"stdout\":\"hello\",\"exit_code\":0}";
	ASSERT_EQ(agent_history_record_tool_result(react, "dedup", nullptr, "exec", input, 0), 0);
	int count = 0;
	auto *items = model_history_list(&db, sess.id, 1, &count);
	ASSERT_NE(items, nullptr);
	cJSON *model = cJSON_Parse(items->content);
	ASSERT_NE(model, nullptr);
	EXPECT_EQ(cJSON_GetObjectItem(model, "stdout"), nullptr);
	EXPECT_NE(cJSON_GetObjectItem(cJSON_GetObjectItem(model, "data"), "stdout"), nullptr);
	cJSON *payload = cJSON_Parse(items->payload_json);
	ASSERT_NE(payload, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "original_content")), input);
	cJSON_Delete(payload);
	cJSON_Delete(model);
	model_history_free_list(items);
}

TEST_F(AgentTurnTest, PatchPreviewStaysInOriginalEvidenceWithoutExhaustingHistoryBudget)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->history_tool_result_tokens = 512;
	std::string diff;
	for (int i = 0; i < 1200; i++)
		diff += "+int value_" + std::to_string(i) + " = " + std::to_string(i) + ";\n";

	cJSON *source NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(source, nullptr);
	cJSON_AddBoolToObject(source, "ok", 1);
	cJSON *data = cJSON_AddObjectToObject(source, "data");
	ASSERT_NE(data, nullptr);
	cJSON_AddBoolToObject(data, "changed", 1);
	cJSON *checkpoint = cJSON_AddObjectToObject(data, "checkpoint");
	ASSERT_NE(checkpoint, nullptr);
	cJSON_AddNumberToObject(checkpoint, "id", 69);
	cJSON_AddStringToObject(checkpoint, "status", "sealed");
	cJSON *ui = cJSON_AddObjectToObject(source, "ui");
	ASSERT_NE(ui, nullptr);
	cJSON_AddStringToObject(ui, "patch_diff", diff.c_str());
	char *input NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(source);
	ASSERT_NE(input, nullptr);
	ASSERT_GT(tokenizer_count(tok, input), react->history_tool_result_tokens);
	ASSERT_EQ(agent_history_record_tool_result(react, "patch", "provider-patch", "apply_patch",
		input, 0), 0);
	ASSERT_EQ(agent_history_reload(react), 0);
	ASSERT_NE(react->history_items, nullptr);
	const auto *item = react->history_items;
	EXPECT_LE(item->token_count, react->history_tool_result_tokens);
	cJSON *model NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(item->content);
	ASSERT_NE(model, nullptr);
	EXPECT_EQ(cJSON_GetObjectItemCaseSensitive(model, "ui"), nullptr);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(model, "ok")));
	cJSON *receipt = cJSON_GetObjectItemCaseSensitive(model, "data");
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(receipt, "changed")));
	cJSON *saved = cJSON_GetObjectItemCaseSensitive(receipt, "checkpoint");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(saved, "id")), 69);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(saved, "status")),
		"sealed");
	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(item->payload_json);
	ASSERT_NE(payload, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload,
		"original_content")), input);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ui, "patch_diff")),
		diff.c_str());
}

TEST_F(AgentTurnTest, JsonToolTruncationPreservesExecutionControls)
{
	react->history_tool_result_tokens = 100;
	std::string input = "{\"ok\":true,\"data\":{\"stdout\":\"";
	input += std::string(5000, 'x');
	input += "\",\"exit_code\":7,\"session_id\":\"proc_test\"}}";
	char *prepared = nullptr;
	int truncated = 0;
	ASSERT_EQ(agent_history_tool_content_copy(react, input.c_str(), &prepared, &truncated), 0);
	EXPECT_EQ(truncated, 1);
	cJSON *json = cJSON_Parse(prepared);
	ASSERT_NE(json, nullptr);
	cJSON *data = cJSON_GetObjectItem(json, "data");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(data, "exit_code")), 7);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(data, "session_id")), "proc_test");
	EXPECT_LE(tokenizer_count(react->tokenizer, prepared), 100);
	cJSON_Delete(json);
	free(prepared);
}

TEST_F(AgentTurnTest, LargeAgentReportsCannotRemoveRunningAgentsFromModelObservation)
{
	react->history_tool_result_tokens = 512;
	std::string report;
	for (int i = 0; i < 1500; i++)
		report += "verified finding with supporting evidence ";
	std::string input =
		"{\"ok\":true,\"data\":{\"next_cursor\":\"opaque-page-token\",\"agents\":["
		"{\"agent_id\":\"/root/text\",\"status\":\"completed\",\"result\":\"" + report +
		"\"},{\"agent_id\":\"/root/containers\",\"status\":\"running\"},"
		"{\"agent_id\":\"/root/platform\",\"status\":\"completed\",\"result\":\"" + report +
		"\"},{\"agent_id\":\"/root/containers/map\",\"status\":\"running\"},"
		"{\"agent_id\":\"/root/containers/buf\",\"status\":\"running\"}]}}";
	char *prepared NB_CLEANUP(nb_charp_cleanup) = nullptr;
	int truncated = 0;
	ASSERT_EQ(agent_history_tool_content_copy(react, input.c_str(), &prepared, &truncated), 0);
	EXPECT_EQ(truncated, 1);
	EXPECT_LE(tokenizer_count(react->tokenizer, prepared), 512);
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(prepared);
	ASSERT_NE(json, nullptr);
	cJSON *data = cJSON_GetObjectItemCaseSensitive(json, "data");
	cJSON *agents = cJSON_GetObjectItemCaseSensitive(data, "agents");
	ASSERT_EQ(cJSON_GetArraySize(agents), 5);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "next_cursor")),
		     "opaque-page-token");
	const char *ids[] = {"/root/text", "/root/containers", "/root/platform",
			     "/root/containers/map", "/root/containers/buf"};
	for (int i = 0; i < 5; i++) {
		cJSON *entry = cJSON_GetArrayItem(agents, i);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "agent_id")),
			     ids[i]);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "status")),
			     i == 0 || i == 2 ? "completed" : "running");
	}
}

TEST_F(AgentTurnTest, ImpossibleAgentStatusBudgetFailsExplicitlyInsteadOfHidingAgents)
{
	react->history_tool_result_tokens = 8;
	const char *input = "{\"ok\":true,\"data\":{\"agents\":["
		"{\"agent_id\":\"/root/still-running\",\"status\":\"running\"}]}}";
	char *prepared NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(agent_history_tool_content_copy(react, input, &prepared, nullptr),
		  NB_ERR_TOO_BIG);
	EXPECT_EQ(prepared, nullptr);
}

TEST_F(AgentTurnTest, AgentReportPageTruncationAdvancesOnlyPastTheVisibleUtf8Prefix)
{
	react->history_tool_result_tokens = 256;
	std::string report;
	for (int i = 0; i < 1000; i++)
		report += "verified 中文 evidence; ";
	for (bool originally_more : {false, true}) {
		cJSON *source NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON_AddBoolToObject(source, "ok", 1);
		cJSON *data = cJSON_AddObjectToObject(source, "data");
		cJSON *agent = cJSON_AddObjectToObject(data, "agent");
		cJSON_AddStringToObject(agent, "agent_id", "/root/reader");
		cJSON_AddStringToObject(agent, "status", "completed");
		cJSON_AddStringToObject(data, "result", report.c_str());
		cJSON_AddNumberToObject(data, "offset", 12);
		cJSON_AddNumberToObject(data, "total_bytes", static_cast<double>(12 + report.size() +
			(originally_more ? 100 : 0)));
		cJSON_AddBoolToObject(data, "has_more", originally_more);
		if (originally_more)
			cJSON_AddNumberToObject(data, "next_offset", static_cast<double>(12 + report.size()));
		char *input NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(source);
		char *prepared NB_CLEANUP(nb_charp_cleanup) = nullptr;
		ASSERT_EQ(agent_history_tool_content_copy(react, input, &prepared, nullptr), 0);
		EXPECT_LE(tokenizer_count(react->tokenizer, prepared), 256);
		cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(prepared);
		cJSON *page = cJSON_GetObjectItemCaseSensitive(json, "data");
		const char *visible = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(page, "result"));
		ASSERT_NE(visible, nullptr);
		EXPECT_GT(strlen(visible), 0u);
		EXPECT_EQ(report.compare(0, strlen(visible), visible), 0);
		EXPECT_EQ(nb_utf8_validate(nb_str_from_cstr(visible), NULL), NB_UTF8_OK);
		EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(page, "has_more")));
		EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(page, "next_offset")),
			  static_cast<double>(12 + strlen(visible)));
	}
}

TEST_F(AgentTurnTest, GenericJsonTruncationReturnsAnExplicitPreview)
{
	react->history_tool_result_tokens = 100;
	std::string input = "[\"" + std::string(5000, 'x') + "\"]";
	char *prepared = nullptr;
	int truncated = 0;
	ASSERT_EQ(agent_history_tool_content_copy(react, input.c_str(), &prepared, &truncated), 0);
	cJSON *json = cJSON_Parse(prepared);
	ASSERT_NE(json, nullptr);
	EXPECT_EQ(truncated, 1);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(json, "history_truncated")));
	EXPECT_EQ(cJSON_GetObjectItem(json, "ok"), nullptr);
	EXPECT_LE(tokenizer_count(react->tokenizer, prepared), 100);
	cJSON_Delete(json);
	free(prepared);
}

TEST_F(AgentTurnTest, RepeatedCompactionSummarizesOldFactsAndKeepsRecentExchanges)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->compress.max_context_tokens = 1000;
	react->compress.compress_target_ratio = .5;
	react->compress.compaction_summary_max_tokens = 100;
	react->compress.compaction_user_message_tokens = 80;
	ASSERT_EQ(react_set_turn_id(react, "long-running-task"), 0);
	ASSERT_EQ(agent_history_record_user(react, "Render the video and verify it"), 0);
	auto add_group = [&](const char *id, const char *command, const char *result,
		const char *reasoning) {
		struct tool_call call = {};
		call.id = const_cast<char *>(id);
		call.tool_call_id = const_cast<char *>(id);
		call.name = const_cast<char *>("exec");
		call.arguments = const_cast<char *>(command);
		EXPECT_EQ(agent_history_record_tool_calls(react, "Visible action", reasoning,
			&call, 1), 0);
		EXPECT_EQ(agent_history_record_tool_result(react, id, id, "exec", result, 0), 0);
	};
	std::string bulky = "OLD_RENDER_EVIDENCE /tmp/video.mp4 ";
	for (int i = 0; i < 1000; i++)
		bulky += "frame passed ";
	add_group("old-render", "{\"command\":\"render\"}", bulky.c_str(),
		"PRIVATE_REASONING_MUST_NOT_ENTER_SUMMARY");
	add_group("recent-review", "{\"command\":\"inspect-current-frame\"}",
		"RECENT_EXACT_RESULT", "RECENT_REASONING");
	std::string captured;
	react->compress.summarize_user_data = &captured;
	react->compress.summarize = [](const char *input, void *data, char **out) -> int {
		*static_cast<std::string *>(data) = input;
		*out = strdup("Video rendered at /tmp/video.mp4; review pending; render passed.");
		return *out ? 0 : NB_ERR_NOMEM;
	};
	ASSERT_EQ(agent_history_reload(react), 0);
	ASSERT_EQ(agent_history_compact(react, 1), 1);
	EXPECT_NE(captured.find("OLD_RENDER_EVIDENCE"), std::string::npos);
	EXPECT_NE(captured.find("Visible action"), std::string::npos);
	EXPECT_EQ(captured.find("PRIVATE_REASONING"), std::string::npos);
	EXPECT_EQ(captured.find("RECENT_EXACT_RESULT"), std::string::npos);
	EXPECT_EQ(captured.find("inspect-current-frame"), std::string::npos);
	bool kept = false;
	for (auto *item = react->history_items; item; item = item->next) {
		if (!std::strcmp(item->kind, "assistant_tool_calls")) {
			kept = true;
			EXPECT_NE(std::strstr(item->payload_json, "RECENT_REASONING"), nullptr);
		}
	}
	EXPECT_TRUE(kept);
	int64_t source_count = -1;
	ASSERT_EQ(
		orm_fixture_integer(
			&db,
			"SELECT count(*) FROM history_summary_sources s JOIN model_history_items m "
			"ON s.source_item_id=m.id WHERE m.tool_call_id='recent-review'",
			&source_count),
		0);
	EXPECT_EQ(source_count, 0);
	add_group("bulky-review", "{\"command\":\"review\"}", bulky.c_str(), "PRIVATE_REASONING_2");
	add_group("new-review", "{\"command\":\"check-latest\"}", "LATEST_EXACT_RESULT", nullptr);
	ASSERT_EQ(agent_history_reload(react), 0);
	ASSERT_EQ(agent_history_compact(react, 1), 1);
	EXPECT_NE(captured.find("Video rendered at /tmp/video.mp4"), std::string::npos);
	EXPECT_EQ(captured.find("PRIVATE_REASONING"), std::string::npos);
	EXPECT_EQ(captured.find("LATEST_EXACT_RESULT"), std::string::npos);
	EXPECT_EQ(model_history_compaction_count(&db, sess.id), 2);
}

TEST_F(AgentTurnTest, CompactionRejectsHistoryGrowthAfterSnapshotWithoutLosingNewResults)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->compress.max_context_tokens = 1000;
	react->compress.compress_target_ratio = .5;
	ASSERT_EQ(react_set_turn_id(react, "snapshot-test"), 0);
	ASSERT_EQ(agent_history_record_user(react, "original objective"), 0);
	react->compress.summarize_user_data = react;
	react->compress.summarize = [](const char *, void *data, char **out) -> int {
		auto *ctx = static_cast<react_context *>(data);
		EXPECT_TRUE(orm_fixture_transaction_idle(ctx->history_db));
		struct model_history_insert item = {};
		item.session_id = ctx->history_session_id;
		item.kind = "background_receipt";
		item.role = "system";
		item.content = "New tool result arrived during generation";
		item.active = 1;
		EXPECT_EQ(model_history_add(ctx->history_db, &item, nullptr), 0);
		*out = strdup("Earlier objective checkpoint");
		return *out ? 0 : NB_ERR_NOMEM;
	};
	ASSERT_EQ(agent_history_reload(react), 0);
	EXPECT_EQ(agent_history_compact(react, 1), NB_ERR_AGAIN);
	EXPECT_EQ(model_history_count(&db, sess.id, 1), 2);
	EXPECT_EQ(model_history_compaction_count(&db, sess.id), 0);
	EXPECT_TRUE(orm_fixture_transaction_idle(&db));
}

TEST_F(AgentTurnTest, CompactionValidationAllowsConcurrentWritesAndPreservesThemOnFailure)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->compress.max_context_tokens = 1000;
	react->compress.compress_target_ratio = .5;
	react->compress.summarize = agent_turn_summary;
	ASSERT_EQ(react_set_turn_id(react, "concurrent-compaction"), 0);
	ASSERT_EQ(agent_history_record_user(react, "original objective"), 0);
	ASSERT_EQ(agent_history_reload(react), 0);
	struct validation_state {
		struct db *database;
		std::future<int> writer;
		std::future_status status = std::future_status::deferred;
		int64_t created_id = 0;
	} state{&db, {}, std::future_status::deferred, 0};
	auto validate = [](const struct model_history_item *, void *opaque) -> int {
		auto *probe = static_cast<validation_state *>(opaque);
		EXPECT_TRUE(orm_fixture_transaction_idle(probe->database));
		std::promise<void> started;
		auto ready = started.get_future();
		probe->writer = std::async(std::launch::async,
			[probe, signal = std::move(started)]() mutable {
				struct session created{};
				signal.set_value();
				int rc = session_create(probe->database, "outside-compaction", "test",
					&created);
				probe->created_id = created.id;
				return rc;
			});
		ready.wait();
		probe->status = probe->writer.wait_for(std::chrono::seconds(1));
		return NB_ERR_INVAL;
	};
	int rc = agent_history_compact_validated(react, 1, "manual", validate, &state);
	ASSERT_TRUE(state.writer.valid());
	EXPECT_EQ(state.writer.get(), 0);
	EXPECT_EQ(rc, NB_ERR_INVAL);
	EXPECT_EQ(state.status, std::future_status::ready);
	struct session loaded{};
	ASSERT_EQ(session_get_by_id(&db, state.created_id, &loaded), 0);
	EXPECT_STREQ(loaded.name, "outside-compaction");
	EXPECT_EQ(model_history_compaction_count(&db, sess.id), 0);
}

TEST_F(AgentTurnTest, CompactionRejectsHistoryMutationDuringValidation)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->compress.max_context_tokens = 1000;
	react->compress.compress_target_ratio = .5;
	react->compress.summarize = agent_turn_summary;
	ASSERT_EQ(react_set_turn_id(react, "concurrent-validation"), 0);
	ASSERT_EQ(agent_history_record_user(react, "original objective"), 0);
	ASSERT_EQ(agent_history_reload(react), 0);
	struct validation_state {
		struct db *database;
		int64_t item_id;
	} state{&db, react->history_items->id};
	auto validate = [](const struct model_history_item *, void *opaque) -> int {
		auto *probe = static_cast<validation_state *>(opaque);
		EXPECT_TRUE(orm_fixture_transaction_idle(probe->database));
		return history_store_update_item(probe->database, probe->item_id, 1, 123);
	};
	EXPECT_EQ(agent_history_compact_validated(react, 1, "manual", validate, &state),
		  NB_ERR_AGAIN);
	EXPECT_EQ(model_history_compaction_count(&db, sess.id), 0);
	int count = 0;
	struct model_history_item *items NB_CLEANUP(agent_turn_test_history_cleanup) =
		model_history_list(&db, sess.id, 1, &count);
	ASSERT_NE(items, nullptr);
	EXPECT_EQ(count, 1);
	EXPECT_STREQ(items->content, "original objective");
	EXPECT_EQ(items->token_count, 123);
}

TEST_F(AgentTurnTest, OversizedCheckpointIsRewrittenWithoutLosingVerification)
{
	react->history_enabled = 1;
	react->history_db = &db;
	react->history_session_id = sess.id;
	react->compress.max_context_tokens = 1000;
	react->compress.compress_target_ratio = .5;
	react->compress.compaction_summary_max_tokens = 100;
	ASSERT_EQ(react_set_turn_id(react, "rewrite-test"), 0);
	ASSERT_EQ(agent_history_record_user(react, "original objective"), 0);
	int attempts = 0;
	react->compress.summarize_user_data = &attempts;
	react->compress.summarize = [](const char *input, void *data, char **out) -> int {
		if (++*static_cast<int *>(data) == 1) {
			std::string large;
			for (int i = 0; i < 1000; i++)
				large += "completed work ";
			large += "Verification: build passed; visual review pending";
			*out = strdup(large.c_str());
		} else {
			EXPECT_NE(std::strstr(input, "at most 50 tokens"), nullptr);
			*out = strdup("Completed: rendered. Pending: visual review. Verification: build passed.");
		}
		return *out ? 0 : NB_ERR_NOMEM;
	};
	ASSERT_EQ(agent_history_reload(react), 0);
	ASSERT_EQ(agent_history_compact(react, 1), 1);
	EXPECT_EQ(attempts, 2);
	ASSERT_NE(react->history_items, nullptr);
	EXPECT_NE(std::strstr(react->history_items->content, "Verification: build passed."), nullptr);
}

TEST_F(AgentTurnTest, AssistantRenderingPrecedesTransactionAndNullRenderKeepsOriginalAnswer)
{
	for (bool fallback : {false, true}) {
		react_reset(react);
		struct render_state {
			struct db *database;
			bool fallback;
			int calls;
		} state{&db, fallback, 0};
		struct agent_session_runtime runtime{};
		runtime.db = &db;
		runtime.session_id = sess.id;
		runtime.react = react;
		runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
		runtime.render_user_data = &state;
		runtime.render_assistant = [](const char *, void *data) -> char * {
			auto *render = static_cast<render_state *>(data);
			render->calls++;
			EXPECT_TRUE(orm_fixture_transaction_idle(render->database));
			EXPECT_EQ(orm_fixture_execute(
					  render->database,
					  "SAVEPOINT render_probe; RELEASE render_probe;"),
				  0);
			return render->fallback ? nullptr : strdup("rendered answer");
		};
		struct agent_turn_input input{};
		input.model_input = "Preserve renderer and persistence boundaries";
		input.turn_id = fallback ? "render_fallback" : "render_ready";
		struct agent_turn turn{};
		ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
		react->outcome = REACT_OUTCOME_SUCCESS;
		react->state = REACT_STATE_DONE;
		react->final_answer = strdup("original answer");
		ASSERT_NE(react->final_answer, nullptr);
		struct agent_turn_result result{};
		ASSERT_EQ(agent_turn_finish(&turn, &result), 0);
		EXPECT_EQ(state.calls, 1);
		EXPECT_TRUE(result.user_saved);
		EXPECT_TRUE(result.assistant_saved);
		int count = 0;
		std::unique_ptr<message, decltype(&message_free_list)> messages(
			message_list(&db, sess.id, &count), message_free_list);
		ASSERT_NE(messages, nullptr);
		const struct message *last = messages.get();
		while (last->next)
			last = last->next;
		EXPECT_STREQ(last->role, "assistant");
		EXPECT_STREQ(last->content, fallback ? "original answer" : "rendered answer");
	}
}

TEST_F(AgentTurnTest, MailProvenanceSurvivesCompletionAndRemainsModelVisible)
{
	struct agent_session_runtime runtime{};
	runtime.db = &db;
	runtime.session_id = sess.id;
	runtime.react = react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY | AGENT_TURN_SAVE_MESSAGES;
	struct agent_turn_input input{};
	input.model_input = "Review the work";
	input.turn_id = "mail-provenance";
	struct agent_turn turn{};
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	ASSERT_EQ(agent_history_record_agent_mail(react, "Worker report", 1), 0);
	ASSERT_EQ(agent_history_record_user_steer(react, "User correction", 2), 0);
	react->state = REACT_STATE_DONE;
	react->outcome = REACT_OUTCOME_SUCCESS;
	ASSERT_EQ(agent_turn_finish(&turn, nullptr), 0);
	int count = 0;
	struct model_history_item *items NB_CLEANUP(agent_turn_test_history_cleanup) =
		model_history_list(&db, sess.id, 1, &count);
	ASSERT_NE(items, nullptr);
	ASSERT_NE(items->next, nullptr);
	auto *mail = items->next;
	EXPECT_STREQ(mail->role, "user");
	EXPECT_STREQ(mail->kind, "user_message");
	EXPECT_STREQ(mail->content, "Worker report");
	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(mail->payload_json);
	ASSERT_NE(metadata, nullptr);
	EXPECT_STREQ(cJSON_GetObjectItem(metadata, "source")->valuestring, "agent_mail");
	EXPECT_NE(cJSON_GetObjectItem(metadata, "turn_outcome"), nullptr);
	ASSERT_NE(mail->next, nullptr);
	cJSON *user NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(mail->next->payload_json);
	ASSERT_NE(user, nullptr);
	EXPECT_STREQ(cJSON_GetObjectItem(user, "source")->valuestring, "user");
}

TEST_F(AgentTurnTest, CheckedTurnCommitRejectsConcurrentHistoryEditsAndAppends)
{
	struct model_history_insert original{};
	original.session_id = sess.id;
	original.turn_id = "checked-turn";
	original.kind = "user_message";
	original.role = "user";
	original.content = "Preserve the concurrent writer";
	original.active = 1;
	ASSERT_EQ(model_history_add(&db, &original, nullptr), NB_OK);
	for (bool append : {false, true}) {
		SCOPED_TRACE(append);
		struct history_edit edit NB_CLEANUP(history_edit_cleanup) = {};
		ASSERT_EQ(history_store_edit_copy(&db, sess.id, &edit), NB_OK);
		ASSERT_NE(edit.items, nullptr);
		edit.items->active = 0;
		edit.items->token_count = 77;
		struct model_history_insert prepared{};
		prepared.session_id = sess.id;
		prepared.kind = "assistant_message";
		prepared.role = "assistant";
		prepared.content = "Stale proposal must not persist";
		prepared.active = 1;
		ASSERT_EQ(history_edit_append(&edit, &prepared), NB_OK);
		const struct history_turn_message message{
			"assistant", "Stale visible message must not persist", 99};
		struct history_turn_write write{};
		write.session_id = sess.id;
		write.turn_id = "checked-turn";
		write.messages = &message;
		write.message_count = 1;
		write.update_tokens = true;
		write.edit = &edit;
		if (append) {
			struct model_history_insert concurrent{};
			concurrent.session_id = sess.id;
			concurrent.kind = "background_receipt";
			concurrent.role = "system";
			concurrent.content = "Concurrent result";
			concurrent.active = 1;
			ASSERT_EQ(model_history_add(&db, &concurrent, nullptr), NB_OK);
		} else {
			ASSERT_EQ(history_store_update_item(&db, edit.items->id, 1, 321), NB_OK);
		}

		EXPECT_EQ(history_store_turn_commit(&db, &write, nullptr), NB_ERR_AGAIN);
		EXPECT_TRUE(orm_fixture_transaction_idle(&db));
		EXPECT_EQ(message_count(&db, sess.id), 0);
		struct session stored{};
		ASSERT_EQ(session_get_by_id(&db, sess.id, &stored), NB_OK);
		EXPECT_EQ(stored.token_used, 0);
		int count = 0;
		struct model_history_item *items NB_CLEANUP(agent_turn_test_history_cleanup) =
			model_history_list(&db, sess.id, 0, &count);
		ASSERT_NE(items, nullptr);
		EXPECT_EQ(count, append ? 2 : 1);
		EXPECT_EQ(items->active, 1);
		EXPECT_EQ(items->token_count, 321);
		if (append) {
			ASSERT_NE(items->next, nullptr);
			EXPECT_STREQ(items->next->content, "Concurrent result");
		}
	}
}

TEST_F(AgentTurnTest, CheckedTurnCommitRollsBackHistoryMessagesAndTokenTotalsTogether)
{
	struct model_history_insert original{};
	original.session_id = sess.id;
	original.kind = "user_message";
	original.role = "user";
	original.content = "Original history";
	original.active = 1;
	ASSERT_EQ(model_history_add(&db, &original, nullptr), NB_OK);
	struct history_edit edit NB_CLEANUP(history_edit_cleanup) = {};
	ASSERT_EQ(history_store_edit_copy(&db, sess.id, &edit), NB_OK);
	edit.items->active = 0;
	edit.items->token_count = 77;
	struct model_history_insert prepared{};
	prepared.session_id = sess.id;
	prepared.kind = "assistant_message";
	prepared.role = "assistant";
	prepared.content = "Rolled back answer";
	prepared.active = 1;
	ASSERT_EQ(history_edit_append(&edit, &prepared), NB_OK);
	ASSERT_EQ(orm_fixture_execute(&db,
		"CREATE TRIGGER reject_checked_answer BEFORE INSERT ON messages "
		"WHEN NEW.role='assistant' BEGIN SELECT RAISE(ABORT,'reject answer'); END;"), NB_OK);
	const struct history_turn_message messages[] = {
		{"user", "Rolled back input", 11}, {"assistant", "Rolled back answer", 13}};
	struct history_turn_write write{};
	write.session_id = sess.id;
	write.turn_id = "rollback-turn";
	write.messages = messages;
	write.message_count = 2;
	write.update_tokens = true;
	write.edit = &edit;
	EXPECT_EQ(history_store_turn_commit(&db, &write, nullptr), MORPH_ERR_DB);
	EXPECT_TRUE(orm_fixture_transaction_idle(&db));
	EXPECT_EQ(message_count(&db, sess.id), 0);
	struct session stored{};
	ASSERT_EQ(session_get_by_id(&db, sess.id, &stored), NB_OK);
	EXPECT_EQ(stored.token_used, 0);
	int count = 0;
	struct model_history_item *items NB_CLEANUP(agent_turn_test_history_cleanup) =
		model_history_list(&db, sess.id, 0, &count);
	ASSERT_NE(items, nullptr);
	EXPECT_EQ(count, 1);
	EXPECT_EQ(items->active, 1);
	EXPECT_EQ(items->token_count, 0);
}

TEST_F(AgentTurnTest, HistoryPreparationPreservesCancellationAndEmptyOutputOwnership)
{
	nb_cancel token{};
	nb_cancel_request(&token);
	ASSERT_EQ(db_set_cancel(&db, &token), NB_OK);
	auto clear = [](struct db *owner) { EXPECT_EQ(db_set_cancel(owner, nullptr), NB_OK); };
	std::unique_ptr<struct db, decltype(clear)> cancelled(&db, clear);
	struct history_edit edit NB_CLEANUP(history_edit_cleanup) = {};
	EXPECT_EQ(history_store_edit_copy(&db, sess.id, &edit), NB_ERR_CANCELLED);
	EXPECT_EQ(edit.expected, nullptr);
	EXPECT_EQ(edit.items, nullptr);
	EXPECT_EQ(edit.session_id, 0);
	EXPECT_EQ(agent_history_repair(&db, sess.id, tok, nullptr, nullptr), NB_ERR_CANCELLED);
	EXPECT_TRUE(orm_fixture_transaction_idle(&db));
	cancelled.reset();
	ASSERT_EQ(history_store_edit_copy(&db, sess.id, &edit), NB_OK);
	EXPECT_EQ(edit.session_id, sess.id);
	EXPECT_EQ(edit.expected, nullptr);
	EXPECT_EQ(edit.items, nullptr);
}
