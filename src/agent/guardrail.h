#ifndef GUARDRAIL_H
#define GUARDRAIL_H

struct nb_log;
#ifdef __cplusplus
extern "C" {
#endif

#include <nb/cleanup.h>
#include <nb/cancel.h>
#include <limits.h>
#include <stddef.h>

enum guardrail_verdict {
	GUARDRAIL_PASS = 0,
	GUARDRAIL_FAIL = 1,
	GUARDRAIL_ERROR = 2,
};

enum guardrail_hook {
	GUARDRAIL_HOOK_INPUT,
	GUARDRAIL_HOOK_TOOL_OUTPUT,
	GUARDRAIL_HOOK_OUTPUT,
	GUARDRAIL_HOOK_TOOL_INPUT,
};

#define GUARDRAIL_RULES_MAX          32
#define GUARDRAIL_REASON_MAX         512
#define GUARDRAIL_ACTION_MAX         512
#define GUARDRAIL_NAME_MAX           64
#define GUARDRAIL_DESC_MAX           1024
#define GUARDRAIL_EXT_ENTRY_MAX      PATH_MAX

struct react_step;
struct tool_call;
enum guardrail_retry_policy {
	GUARDRAIL_RETRY_UNSPECIFIED,
	GUARDRAIL_RETRY_NEEDS_USER,
	GUARDRAIL_RETRY_NEVER,
	GUARDRAIL_RETRY_BLOCKED,
	GUARDRAIL_RETRY_AFTER_BACKOFF,
};

enum guardrail_retry_policy guardrail_tool_retry_policy(const struct react_step *observation);
struct tool_artifact_list;

struct guardrail_eval_ctx {
	const struct nb_cancel *cancel_token;
	int *check_error; /* Internal per-check error output, borrowed during evaluation. */
	struct nb_log *logger;
	const char *user_input;
	const char *workdir;
	const struct tool_call *pending_calls;
	int pending_call_count;
	int *llm_check_count; /* Borrowed turn-wide counter; NULL for standalone checks. */
	int timeout_seconds;
	const char *tool_name;
	const char *tool_args;
	const char *tool_result;
	int tool_error_code;
	const struct tool_artifact_list *tool_artifacts;
	const char *proposed_answer;
	const struct react_step *steps;
	int empty_round_count;
	int max_empty_rounds;
};

typedef enum guardrail_verdict (*guardrail_rule_fn)(
	const struct guardrail_eval_ctx *ctx,
	char *reason_out,
	size_t reason_cap);

enum guardrail_rule_type {
	GUARDRAIL_RULE_C,
	GUARDRAIL_RULE_LLM,
	GUARDRAIL_RULE_EXT,
};

enum guardrail_ext_type {
	GUARDRAIL_EXT_EXEC = 0,
	GUARDRAIL_EXT_SO   = 1,
};

typedef int (*guardrail_ext_check_fn)(const char *text,
				      const char *rule_name,
				      const char *description,
				      char **result_json);

struct guardrail_rule {
	int block_on_error; /* Zero preserves legacy continue-on-check-error behavior. */
	int stop_on_failure; /* Reject immediately instead of requesting a revision. */
	char name[GUARDRAIL_NAME_MAX];
	enum guardrail_hook hook;
	enum guardrail_rule_type type;
	enum guardrail_ext_type ext_type;
	int enabled;
	guardrail_rule_fn check;
	void *dl_handle;
	guardrail_ext_check_fn ext_check;
	char description[GUARDRAIL_DESC_MAX];
	char ext_entry[GUARDRAIL_EXT_ENTRY_MAX];
	const struct permission_environment *environment;
	char **allowed_env;
	int allowed_env_count;
	int manifest_all;
	char action_text[GUARDRAIL_ACTION_MAX];
};

struct guardrail_result {
	int check_error; /* Negative error when any check could not be completed. */
	int stop;
	enum guardrail_verdict verdict;
	char reason[GUARDRAIL_REASON_MAX];
	const struct guardrail_rule *triggered_rule;
};

struct model;

struct guardrail_config {
	struct nb_log *logger;
	int enabled;
	int max_retries;
	int max_empty_rounds;
	int timeout_seconds;
	int max_check_tokens;
	int max_llm_checks;
	struct guardrail_rule rules[GUARDRAIL_RULES_MAX];
	int rule_count;
	struct model *llm;
};

int guardrail_rule_register(struct guardrail_config *cfg,
			     const char *name,
			     enum guardrail_hook hook,
			     enum guardrail_rule_type type,
			     guardrail_rule_fn check,
			     const char *description,
			     const char *ext_entry,
			     const char *action_text);

int guardrail_ext_so_load(struct nb_log *logger, struct guardrail_rule *rule);
void guardrail_ext_so_unload(struct guardrail_rule *rule);
void guardrail_environment_cleanup(struct guardrail_rule *rule);
int guardrail_environment_copy(struct guardrail_rule *dst, const struct guardrail_rule *src);

int guardrail_rule_disable(struct guardrail_config *cfg, const char *name);
int guardrail_rule_enable(struct guardrail_config *cfg, const char *name);
struct guardrail_rule *guardrail_rule_borrow(struct guardrail_config *cfg, const char *name);

void guardrail_register_builtin_rules(struct guardrail_config *cfg);

struct guardrail_result guardrail_run_hook(const struct guardrail_config *cfg,
					   enum guardrail_hook hook,
					   const struct guardrail_eval_ctx *eval);

void guardrail_set_llm(struct guardrail_config *cfg, struct model *llm);

/* Whitespace-only and placeholder answers do not satisfy final validation. */
int guardrail_answer_is_empty(const char *answer);

#ifdef __cplusplus
}
#endif

#endif
