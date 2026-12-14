#ifndef MORPH_RUNTIME_H
#define MORPH_RUNTIME_H

#ifdef __cplusplus
extern "C" {
#endif

#include "agent/react.h"
#include <nb/err.h>
#include "agent/history.h"
#include "agent/tool.h"
#include "agent/tool_context.h"
#include "config/config.h"
#include "event/event.h"
#include "models/llm.h"
#include "mcp/mcp.h"
#include "runtime/request.h"
#include "runtime/result.h"
#include "runtime/tasks.h"
#include "runtime/sync.h"
#include "runtime/recap.h"
#include "runtime/services.h"
#include "runtime/model.h"
#include "agent/tools/img_annotate.h"
#include "agent/agent_control.h"
#include "session.h"
#include <stdint.h>

/*
 * Public runtime boundary. A front owns a runtime handle, never the database,
 * agent, model, or tool registry behind it. Platform callbacks are injected at
 * creation time so the same runtime can serve CLI, Android, or another host.
 */
struct nb_log;

struct runtime;

typedef enum hitl_verdict (*runtime_hitl_approval_fn)(
	const char *tool_name, const char *tool_args, void *user_data);
typedef ask_user_callback_fn runtime_ask_user_fn;
typedef enum tool_operation_verdict (*runtime_operation_approval_fn)(
	const struct tool_operation *op, void *user_data);
typedef int (*runtime_platform_tools_fn)(struct tool_registry *tools,
	struct tool_context *tctx, void *user_data);
typedef void (*runtime_usage_observer_fn)(const struct model_usage *usage,
	void *user_data);
typedef int (*runtime_after_models_fn)(struct react_context *react,
	void *user_data);
struct runtime_options {
	struct tool_concurrency *concurrency;
	struct nb_log *logger;
	const char *config_path;
	const char *db_path;
	/* Borrowed during runtime_open; its connection parameters are copied. */
	const struct db_connection_config *database;
	const char *workdir;
	const char *output_dir_override;
	const char *default_session;
	/* Existing session to restore before runtime components start. */
	const char *resume_session_ref;
	const char *front_name;
	morph_event_cb event_cb;
	void *event_user_data;
	runtime_usage_observer_fn usage_observer;
	void *usage_observer_user_data;
	runtime_hitl_approval_fn hitl_cb;
	void *hitl_user_data;
	runtime_ask_user_fn ask_user_cb;
	void *ask_user_user_data;
	runtime_operation_approval_fn operation_approval_cb;
	void *operation_approval_user_data;
	runtime_platform_tools_fn platform_tools_cb;
	void *platform_tools_user_data;
	runtime_after_models_fn after_models_cb;
	void *after_models_user_data;
	struct scheduled_task_event_sink *task_events;
	img_annotate_pause_fn img_annotate_pause_cb;
	img_annotate_resume_fn img_annotate_resume_cb;
	void *img_annotate_user_data;
	int enable_exec;
	int enable_apply_patch;
	int enable_config_validate;
	int enable_img_annotate;
	int enable_shell_exts;
	int enable_multi_agent;
	int allocate_skill_registry;
	int auto_connect_mcp;
	int create_new_session;
	int restore_recent_session;
	int process_replica;
	/* Opt-in: MCP events may arrive on worker threads. Zero keeps sync startup. */
	int background_connect_mcp;
	/* Optional caller-owned output, valid even when runtime_open fails. */
	struct config_file_error *startup_error;
};

struct runtime_permission_grant {
	int64_t id;
	char subject[256];
	char resource_kind[32];
	char resource[PATH_MAX];
	char project_root[PATH_MAX];
	int64_t created_at;
};

/* Owned output slots must be initialized empty. Occupied owners return NB_ERR_EXISTS
 * without losing their resources; failures leave empty slots empty. */
int runtime_open(const struct runtime_options *options,
		 struct runtime **out);
void runtime_close(struct runtime *runtime);

int runtime_execute_turn(struct runtime *runtime,
			 const struct runtime_request *request,
			 struct runtime_result *result);
void runtime_cancel_turn(struct runtime *runtime);
/* End the current wait/turn while retaining its background commands. */
void runtime_interrupt_background_wait(struct runtime *runtime);

/* Process views never acquire the turn lock and are available while working. */
int runtime_process_list(struct runtime *runtime, cJSON **out);
int runtime_process_read(struct runtime *runtime, const char *id, cJSON **out);
int runtime_process_stop(struct runtime *runtime, const char *id);

int runtime_session_current(const struct runtime *runtime,
			    struct session *out);
int runtime_session_current_id(const struct runtime *runtime,
			       int64_t *out);
int runtime_session_select(struct runtime *runtime, const char *name,
			   struct session *out, int *created);
int runtime_session_create_and_select(struct runtime *runtime,
				      const char *name, struct session *out);
int runtime_session_create_detached(struct runtime *runtime, const char *name,
			   struct session *out);
int runtime_session_delete_and_update(struct runtime *runtime, int64_t id);
int runtime_session_rename_and_update(struct runtime *runtime, int64_t id,
				      const char *name);
int runtime_session_list_all(struct runtime *runtime, struct session **out,
			     int *count, int recent_first);
/* Active history tokens used by automatic compaction, excluding billed usage.
 * Returns NB_ERR_NO_DATA for legacy sessions without model history. */
int runtime_session_context_tokens(struct runtime *runtime, int64_t session_id,
				   int64_t *out);
void runtime_session_list_free(struct session *sessions);
int runtime_session_reload_current(struct runtime *runtime);
const char *runtime_session_current_name_borrow(struct runtime *runtime);
struct message *runtime_session_messages_current_copy(struct runtime *runtime, int *count);
void runtime_session_messages_free(struct message *messages);
/* Copy outputs require NULL owner slots; NB_ERR_EXISTS preserves existing owners.
 * Last nonempty assistant answer, including inactive history. Caller frees text.
 * Returns NB_ERR_NO_DATA when absent and NB_ERR_BUSY while a turn owns the session. */
int runtime_session_last_answer_copy(struct runtime *runtime, char **out);
/* Read a session without selecting it. Caller frees the JSON on success. */
/* Latest answered turn, including persisted tool results. Caller owns JSON. */
int runtime_session_share_current(struct runtime *runtime, cJSON **out);
/* The transcript text is owned by the caller and released with cJSON_free(). */
int runtime_session_transcript_json_copy(struct runtime *runtime, int64_t session_id, char **out);
struct model_history_item *runtime_session_model_history_current_copy(struct runtime *runtime,
								      int active_only, int *count);
void runtime_session_model_history_free(struct model_history_item *items);
/* Empty output slots receive independent JSON owners, released with cJSON_Delete().
 * Read-only context inspection returns NB_ERR_BUSY during a turn. */
int runtime_session_history_inspect_copy(struct runtime *runtime, cJSON **out);
int runtime_session_history_entry_input_copy(struct runtime *runtime, int64_t sequence,
					     cJSON **out);
int runtime_session_last_request_copy(struct runtime *runtime, cJSON **out);
int runtime_session_history_diagnose(struct runtime *runtime,
	struct agent_history_diagnostic *diagnostic);
int runtime_session_history_repair(struct runtime *runtime,
	struct agent_history_diagnostic *before, int *changed);

/* Descriptor text is copied; user_data is borrowed and must have no destructor. */
int runtime_register_tool_borrow(struct runtime *runtime, const struct tool_spec *spec);
/* Success consumes and clears spec user_data; failure preserves its owner. */
int runtime_register_tool_take(struct runtime *runtime, struct tool_spec *spec);
int runtime_add_mcp_server(struct runtime *runtime,
			   const struct mcp_server_config *server);
const struct config *runtime_config_borrow(const struct runtime *runtime);
const char *runtime_workdir_borrow(const struct runtime *runtime);
const char *runtime_config_path_borrow(const struct runtime *runtime);
/* Host management only; never register these operations as model tools.
 * An empty output receives independent JSON owned until cJSON_Delete(). */
/* Stable review token for the runtime workspace. */
void runtime_hooks_workspace_token(struct runtime *runtime, char out[65]);
int runtime_hooks_snapshot_copy(struct runtime *runtime, cJSON **out);
int runtime_hooks_manage(struct runtime *runtime, const char *action,
	const char *id, const char *expected_digest);

int runtime_permission_preset(const char *name, struct permission_policy *out);
const char *runtime_permission_preset_name(const struct permission_policy *policy);
int runtime_permission_get_policy(struct runtime *runtime, struct permission_policy *out);
int runtime_permission_set_policy(struct runtime *runtime, const struct permission_policy *policy);

int runtime_permission_list(struct runtime *runtime,
			    struct runtime_permission_grant **out,
			    int *count);
void runtime_permission_list_free(struct runtime_permission_grant *grants);
int runtime_permission_revoke_id(struct runtime *runtime, int64_t id,
				 int *deleted);
int runtime_permission_revoke_subject(struct runtime *runtime,
				      const char *subject, int *deleted);
int runtime_permission_clear(struct runtime *runtime, int all_projects,
				     int *deleted);

int runtime_agent_budget(struct runtime *runtime, struct agent_budget *out);
int runtime_agent_list(struct runtime *runtime,
			   int64_t parent_session_id,
			   struct agent_info **out, int *count);
int runtime_agent_read(struct runtime *runtime, const char *id, struct agent_info **out);
int runtime_agent_activity(struct runtime *runtime, int64_t parent_session_id,
	struct agent_info **out, int *count);
int runtime_agent_subscribe(struct runtime *runtime, const char *id,
	char ***events, int *count, int64_t *sequence);
int runtime_agent_followup(struct runtime *runtime, const char *id, const char *message);
int runtime_agent_interrupt(struct runtime *runtime, const char *id);
int runtime_agent_interrupt_turn(struct runtime *runtime, const char *id, const char *turn);
void runtime_agent_list_free(struct agent_info *tasks,
				 int count);
int runtime_agent_select(struct runtime *runtime, const char *task_id);
int runtime_agent_events(struct runtime *runtime, const char *task_id,
			     char ***events, int *count);
void runtime_agent_events_free(char **events, int count);


#ifdef __cplusplus
}
#endif

#endif
