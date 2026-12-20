#ifndef CONFIG_H
#define CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

#include "models/reference_limits.h"
#include <limits.h>
#include "permission/permission.h"
#include "permission/environment.h"
#include "tool_concurrency_spec.h"


#define CONFIG_HOOKS_JSON_MAX 65536
#define EXEC_MAX_WAIT_MS_DEFAULT 600000

#define CONFIG_MAX_KEY_LEN 256
#define CONFIG_MAX_VAL_LEN 2048
#define CONFIG_MODEL_ALIASES_MAX 32
#define CONFIG_MODEL_KEY_MAX 64
#define CONFIG_MODEL_OPTIONS_TOML_MAX 65536
#ifndef MORPH_MODEL_EXTRA_BODY_MAX
#define MORPH_MODEL_EXTRA_BODY_MAX 8192
#endif

struct nb_log;

struct db_options;

struct config_database {
	char driver[16];
	char url_env[64];
	char tls_mode[16];
	char ca_file[PATH_MAX];
	char cert_file[PATH_MAX];
	char key_file[PATH_MAX];
	int connect_timeout_ms;
	int query_timeout_ms;
};

struct config_general {
	int auto_recap;
	char default_session[256];
	char output_dir[PATH_MAX];
	char log_level[16];
	char log_file[PATH_MAX];
};

struct config_model_entry {
	char provider[64];
	char adapter[64];
	char model[128];
	char api_base[256];
	char api_key_env[64];
	char api_key[256];
	char extra_body_json[MORPH_MODEL_EXTRA_BODY_MAX];
	int context_limit;
	int max_tokens;
	int timeout_seconds;
	int retry_count;
	int connect_timeout_seconds;
	int idle_timeout_seconds;
	struct reference_options references;
	int poll_interval_seconds;
	int poll_idle_timeout_seconds;
	int poll_timeout_seconds;
};

struct config_models {
	struct config_model_entry approval;
	struct config_model_entry text;
	struct config_model_entry vision;
	struct config_model_entry image;
	struct config_model_entry video;
	struct config_model_entry audio;
	/* Owned inline snapshot preserves ordinary config value-copy semantics. */
	char options_toml[CONFIG_MODEL_OPTIONS_TOML_MAX];
};

#define CREDIT_PRICE_MAX 32
#define CREDIT_KIND_MAX 32

struct config_credit_price {
	char provider[64];
	char model[128];
	char kind[CREDIT_KIND_MAX];
	double input_per_million;
	double cached_input_per_million;
	int cached_input_price_configured;
	double output_per_million;
	double image_unit_per_million;
	double video_second_per_million;
};

struct config_credits {
	int daily_limit;
	char currency[8];
	double cost_to_credit_coef;
	double input_token_credit_coef;
	double output_token_credit_coef;
	double image_unit_credit_coef;
	double video_second_credit_coef;
	struct config_credit_price prices[CREDIT_PRICE_MAX];
	int price_count;
};

#define DISABLED_TOOLS_MAX 32
#define DISABLED_TOOL_NAME_MAX 64
#define READONLY_TOOLS_MAX 32
#define READONLY_TOOL_NAME_MAX 64
#define HITL_TOOLS_MAX 32
#define HITL_TOOL_NAME_MAX 64
#define PERMISSION_PATH_MAX 32
#define PERMISSION_PATH_LEN PATH_MAX
#define PERMISSION_PROFILE_MAX 8
#define PERMISSION_PROFILE_NAME_MAX 64
#define GUARDRAIL_DISABLED_RULES_MAX 16
#define GUARDRAIL_LLM_RULES_MAX 8
#define GUARDRAIL_EXT_RULES_MAX 8
#define CFG_GR_NAME_MAX 64
#define CFG_GR_DESC_MAX 1024
#define CFG_GR_ACTION_MAX 512
#define CFG_GR_EXT_ENTRY_MAX PATH_MAX

struct config_guardrail_llm_rule {
	char on_error[16];
	char on_failure[16];
	char name[CFG_GR_NAME_MAX];
	char hook[32];
	char description[CFG_GR_DESC_MAX];
	char action_text[CFG_GR_ACTION_MAX];
};

struct config_guardrail_ext_rule {
	char on_error[16];
	char on_failure[16];
	char name[CFG_GR_NAME_MAX];
	char hook[32];
	char ext_type[8];
	char ext_entry[CFG_GR_EXT_ENTRY_MAX];
	char action_text[CFG_GR_ACTION_MAX];
};

struct config_permission_profile {
	char name[PERMISSION_PROFILE_NAME_MAX];
	char workspace_roots[PERMISSION_PATH_MAX][PERMISSION_PATH_LEN];
	int workspace_roots_count;
	char write_paths[PERMISSION_PATH_MAX][PERMISSION_PATH_LEN];
	int write_paths_count;
	char delete_paths[PERMISSION_PATH_MAX][PERMISSION_PATH_LEN];
	int delete_paths_count;
};

struct config_react {
	int max_iterations;
	int tool_timeout_seconds;
	int tool_max_retries;
	int guardrail_enabled;
	int guardrail_max_retries;
	int guardrail_max_empty_rounds;
	int guardrail_timeout_seconds;
	int guardrail_max_check_tokens;
	int guardrail_max_llm_checks;
	char guardrail_disabled_rules[GUARDRAIL_DISABLED_RULES_MAX][CFG_GR_NAME_MAX];
	int guardrail_disabled_rule_count;
	struct config_guardrail_llm_rule guardrail_llm_rules[GUARDRAIL_LLM_RULES_MAX];
	int guardrail_llm_rule_count;
	struct config_guardrail_ext_rule guardrail_ext_rules[GUARDRAIL_EXT_RULES_MAX];
	int guardrail_ext_rule_count;
	char guardrail_llm_model[128];
	char disabled_tools[DISABLED_TOOLS_MAX][DISABLED_TOOL_NAME_MAX];
	int disabled_tools_count;
	char readonly_tools[READONLY_TOOLS_MAX][READONLY_TOOL_NAME_MAX];
	int readonly_tools_count;
	int hitl_enabled;
	char hitl_tools[HITL_TOOLS_MAX][HITL_TOOL_NAME_MAX];
	int hitl_tools_count;
	int hitl_auto_approve_readonly;
	int hitl_auto_approve_media;
	int request_permissions_enabled;
	char permission_active_profile[PERMISSION_PROFILE_NAME_MAX];
	struct config_permission_profile
		permission_profiles[PERMISSION_PROFILE_MAX];
	int permission_profile_count;
};

struct config_exec {
	char shell[PATH_MAX];
	int default_timeout_ms;
	int yield_time_ms;
	int max_wait_ms;
	int max_inline_output;
	int max_session_output;
	int kill_grace_ms;
	int network;
	int allow_host_execution;
};

struct config_context {
	int project_doc_max_bytes;
	double summarize_threshold_ratio;
	double compress_target_ratio;
	int in_turn_compaction;
	int protocol_reserve_tokens;
	int keep_recent_rounds;
	int tool_result_max_tokens;
	int compaction_user_message_tokens;
	int compaction_summary_max_tokens;
	char compaction_prompt_file[PATH_MAX];
	int compaction_warning_count;
};

struct config_memory {
	int enabled;
	int capture_input_enabled;
	int save_tasks_enabled;
	int learn_from_chats_enabled;
	int max_facts;
	int max_past_tasks;
	int max_tips;
	int max_reply_chars;
};

struct config_render {
	char prefer_image_protocol[16];
	char mpv_args[256];
};

#define CONFIG_EXT_PLUGINS_TOML_MAX 65536

struct config_ext {
	char dir[PATH_MAX];
	int default_max_memory_mb;
	int default_max_cpu_seconds;
	/* Serialized typed settings preserve the value semantics of config copies. */
	char plugins_toml[CONFIG_EXT_PLUGINS_TOML_MAX];
};

struct config_prompt {
	char mode[16];
	char system_prompt_file[PATH_MAX];
	char system_prompt_dir[PATH_MAX];
};

struct config_skill {
	char dir[PATH_MAX];
};

#define SYNC_INCLUDE_MAX 16
#define SYNC_INCLUDE_LEN_MAX PATH_MAX

struct config_sync {
	int enabled;
	char dir[PATH_MAX];
	int interval_seconds;
	int retention_days;
	char include[SYNC_INCLUDE_MAX][SYNC_INCLUDE_LEN_MAX];
	int include_count;
};

#define MCP_SERVER_MAX 32
#define MCP_SERVER_NAME_MAX 64
#define MCP_CMD_ARGS_MAX 32
#define MCP_CMD_ARG_LEN_MAX 256
#define MCP_ENV_MAX 16
#define MCP_ENV_VAL_MAX PATH_MAX

struct config_mcp_server {
	char name[MCP_SERVER_NAME_MAX];
	char transport[16];
	/* stdio */
	char command[256];
	char args[MCP_CMD_ARGS_MAX][MCP_CMD_ARG_LEN_MAX];
	int args_count;
	char env_keys[MCP_ENV_MAX][64];
	char env_vals[MCP_ENV_MAX][MCP_ENV_VAL_MAX];
	int env_count;
	char env_vars[MCP_ENV_MAX][64];
	int env_vars_count;
	/* http */
	char http_url[PATH_MAX];
	char http_auth_token_env[64];
	/* Empty or "auto" probes; a version pins its adapter without downgrade. */
	char protocol_version[32];
	/* startup */
	int auto_connect;
	int connect_timeout;
};

struct config_mcp {
	struct config_mcp_server servers[MCP_SERVER_MAX];
	int server_count;
};

struct config_dynamic_tools {
	int enabled;
	char runtime[16];
	char session_dir[PATH_MAX];
	char persistent_dir[PATH_MAX];
	char default_lifetime[16];
	int create_requires_approval;
	int promote_requires_approval;
	int max_source_bytes;
	int default_timeout_seconds;
	int default_max_output_bytes;
};

#define ROLLOUT_BUDGET_REMINDER_MAX 32

struct config_rollout_budget {
	int enabled;
	int limit_tokens;
	int reminder_at_remaining_tokens[ROLLOUT_BUDGET_REMINDER_MAX];
	int reminder_count;
	double prefill_token_weight;
	double sampling_token_weight;
};

struct config_agents {
	int enabled;
	int max_threads;
	int max_depth;
	int task_timeout_seconds;
	int finalize_wait_seconds;
	int finalize_grace_seconds;
	struct config_rollout_budget rollout_budget;
	char child_shell[16];
	char multi_agent_mode[32];
};

#define CONFIG_CONCURRENCY_GROUPS_MAX 32
#define CONFIG_CONCURRENCY_TOOLS_MAX 32
#define CONFIG_CONCURRENCY_TOOL_NAME_MAX 512

struct config_concurrency_group {
	char name[TOOL_CONCURRENCY_GROUP_MAX];
	int max_concurrency;
	int max_queue_size;
	int queue_timeout_seconds;
	int host;
};

struct config_concurrency_tool {
	char name[CONFIG_CONCURRENCY_TOOL_NAME_MAX];
	char group[TOOL_CONCURRENCY_GROUP_MAX];
	int max_concurrency;
};

struct config_concurrency {
	int group_count;
	int tool_count;
	struct config_concurrency_group groups[CONFIG_CONCURRENCY_GROUPS_MAX];
	struct config_concurrency_tool tools[CONFIG_CONCURRENCY_TOOLS_MAX];
};

struct config {
	struct permission_environment environment;
	struct permission_policy permissions;
	int permissions_explicit;
	struct nb_log *logger;
	int hooks_enabled;
	char hooks_json[CONFIG_HOOKS_JSON_MAX];
	struct config_general general;
	struct config_database database;
	struct config_models models;
	struct config_credits credits;
	struct config_exec exec;
	struct config_react react;
	struct config_context context;
	struct config_memory memory;
	struct config_render render;
	struct config_ext ext;
	struct config_prompt prompt;
	struct config_skill skill;
	struct config_sync sync;
	struct config_mcp mcp;
	struct config_dynamic_tools dynamic_tools;
	struct config_agents agents;
	struct config_concurrency concurrency;
};

enum config_validation_code {
	CONFIG_VALIDATION_NONE = 0,
	CONFIG_VALIDATION_SYNTAX,
	CONFIG_VALIDATION_UNKNOWN_KEY,
	CONFIG_VALIDATION_TYPE,
	CONFIG_VALIDATION_RANGE,
	CONFIG_VALIDATION_VALUE,
	CONFIG_VALIDATION_REQUIRED,
	CONFIG_VALIDATION_CONFLICT,
	CONFIG_VALIDATION_LIMIT,
	CONFIG_VALIDATION_BUDGET
};

struct config_validation_error {
	enum config_validation_code code;
	int line;
	int column;
	char path[CONFIG_MAX_KEY_LEN];
	char message[256];
};

/* A diagnostic may refer to a secondary configuration source such as hooks.json. */
struct config_file_error {
	char file[PATH_MAX];
	struct config_validation_error detail;
};

typedef void (*config_validation_warning_fn)(
	const struct config_validation_error *warning, void *user_data);

int config_database_options(const struct config_database *config, const char *path,
			    struct db_options *out);
int config_load(struct nb_log *logger, struct config *cfg, const char *path);

/* Validate without applying configuration. Returns 0 or a negative error. */
int config_validate_text(const char *text, struct config_validation_error *error);
int config_validate_file(const char *path, struct config_validation_error *error);
int config_validate_text_with_warnings(const char *text,
	struct config_validation_error *error,
	config_validation_warning_fn warning_fn, void *warning_user_data);
int config_validate_file_with_warnings(const char *path,
	struct config_validation_error *error,
	config_validation_warning_fn warning_fn, void *warning_user_data);
/* Returns a malloc-owned semantic inventory as JSON; the caller must free it. */
char *config_describe_text_copy(const char *text, struct config_validation_error *error);
int config_protect_environment(const struct config *cfg, struct permission_environment *env);
void config_set_defaults(struct nb_log *logger, struct config *cfg);
void config_print(const struct config *cfg);

#ifdef __cplusplus
}
#endif

#endif
