#ifndef AGENT_HISTORY_H
#define AGENT_HISTORY_H

struct nb_log;
#ifdef __cplusplus
extern "C" {
#endif

#include "models/llm.h"
#include "agent/tool.h"
#include "persistence/orm/session.h"
#include <nb/vec.h>
#include <nb/cleanup.h>

enum agent_history_input_source {
	AGENT_HISTORY_INPUT_USER,
	AGENT_HISTORY_INPUT_AGENT,
	AGENT_HISTORY_INPUT_HOOK,
	AGENT_HISTORY_INPUT_CONTEXT,
};

/* Source metadata wins over strict legacy mailbox-envelope recognition. */
enum agent_history_input_source agent_history_input_source(
	const struct model_history_item *, const cJSON *payload);

struct react_context;
struct tokenizer;

struct agent_history_diagnostic {
	int active_items;
	int dangling_calls;
	int orphan_results;
	int invalid_payloads;
	int token_mismatches;
};

/* Payload eligibility; callers select the active window separately. */
int agent_history_item_replayable(const struct model_history_item *item);

/* Copies into an empty array (zeroed or initialized for chat_message).
 * Failures preserve the empty output; every message field is owned. */
int agent_history_messages_copy(struct nb_log *logger, const struct model_history_item *items,
				nb_vec *messages);
void agent_chat_messages_cleanup(nb_vec *messages);
void agent_chat_messages_move(nb_vec *out, nb_vec *source);
int agent_history_record_request(struct react_context *ctx, const struct model *model,
	const char *system_prompt, const struct chat_message *messages, int count,
	const struct tool_desc *tools, int tool_count);
int agent_history_record_user(struct react_context *ctx, const char *content);
int agent_history_record_user_steer(struct react_context *ctx,
				    const char *content, int sequence);
/* Mail remains model-visible user input, with distinct persisted provenance. */
int agent_history_record_agent_mail(struct react_context *, const char *content, int sequence);
int agent_history_deliver_mail(struct react_context *, const char *content, int sequence,
			      int64_t root_session_id, int64_t cursor);
/* Model-visible XML; raw hook feedback stays in history content and the UI. */
char *agent_history_hook_prompt_create(const char *content, const char *hook_run_id);
int agent_history_record_hook_prompt(struct react_context *ctx, const char *content,
	const char *hook_run_id, int sequence);
int agent_history_record_assistant(struct react_context *ctx,
				   const char *content);
int agent_history_record_turn_outcome(struct react_context *ctx);
int agent_history_record_tool_calls(struct react_context *ctx,
				    const char *content,
				    const char *reasoning_content,
				    const struct tool_call *calls,
				    int call_count);
/* String outputs must be NULL; successful copies are released with free(). */
int agent_history_tool_arguments_copy(const char *arguments, char **normalized);
int agent_history_migrate_legacy_tool_call(struct tool_call *call);
int agent_history_record_tool_result(struct react_context *ctx,
				     const char *tool_call_id,
				     const char *provider_call_id,
				     const char *tool_name,
				     const char *content,
				     int error_code);
int agent_history_record_tool_result_ex(struct react_context *ctx,
	const char *tool_call_id, const char *provider_call_id,
	const char *tool_name, const char *content, int error_code,
	const struct tool_artifact_list *artifacts, const cJSON *tool_meta);
int agent_history_tool_content_copy(struct react_context *ctx, const char *content, char **prepared,
				    int *truncated);
int agent_history_maybe_compact(struct react_context *ctx);
int agent_history_compact(struct react_context *ctx, int force);
int agent_history_compact_with_trigger(struct react_context *ctx, int force,
	const char *trigger_kind);
/* Validate a candidate inside the short commit transaction, after generation. */
typedef int (*history_compaction_validator)(const struct model_history_item *items,
	void *user_data);
int agent_history_compact_validated(struct react_context *ctx, int force,
	const char *trigger_kind, history_compaction_validator validate, void *user_data);
int agent_history_reload(struct react_context *ctx);
int agent_history_repair_interrupted(struct db *db, int64_t session_id);
int agent_history_diagnose(const struct model_history_item *items,
	struct tokenizer *tokenizer, struct agent_history_diagnostic *diagnostic);
int agent_history_repair(struct db *db, int64_t session_id,
	struct tokenizer *tokenizer,
	struct agent_history_diagnostic *before, int *changed);
int agent_history_record_receipt(struct react_context *ctx,
	const char *name, const char *phase, const char *message,
	const char *task, int count, int error_code);

#ifdef __cplusplus
}
#endif

#endif
