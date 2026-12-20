#ifndef EXT_H
#define EXT_H

struct nb_log;
#ifdef __cplusplus
extern "C" {
#endif

#include <limits.h>
#include <nb/err.h>
#include "sandbox/sandbox.h"
#include "agent/tool.h"
#include "ext/context.h"

enum ext_purpose {
	EXT_PURPOSE_TOOL      = 0,
	EXT_PURPOSE_GUARDRAIL = 1,
};

struct ext_manifest {
	struct tool_concurrency_spec concurrency;
	int idle_timeout_seconds;
	int max_execution_seconds;
	char name[64];
	char version[32];
	char description[256];
	char author[64];
	char type[16];
	int exec_context;
	int video_transform;
	int allow_gpu;
	enum ext_purpose purpose;
	char entry[128];
	char **fronts;
	int fronts_count;
	char **categories;
	int categories_count;
	char build_command[512];
	char hook[32];
	char action_text[512];
	unsigned int permissions;
	char **allowed_paths;
	int allowed_paths_count;
	char **allowed_env;
	int allowed_env_count;
	char **allowed_mach_services;
	int allowed_mach_services_count;
	int max_memory_mb;
	int max_cpu_seconds;
	int max_open_files;
	char *input_schema;
	char *output_schema;
	struct nb_toml *settings_owner;
	const struct nb_toml_value *settings;
};

struct ext {
	const struct permission_environment *environment;
	struct nb_log *logger;
	struct ext_manifest manifest;
	char path[PATH_MAX];
	void *dl_handle;
	int (*run)(const char *args_json, char **result_json);
	ext_run_v2_fn run_v2;
	char exec_path[PATH_MAX];
	struct tool_desc tool_desc;
	int enabled;
};

/* ex must have no owned fields or loaded entrypoint. Success creates an owner;
 * failure leaves ex unchanged. Descriptor views borrow ex's own storage. */
int ext_load(struct nb_log *logger, struct ext *ex, const char *dir_path);
/* plugins is the optional ext.plugins table. Disabled packages publish metadata
 * with enabled == 0 without loading code. Other ownership matches ext_load. */
int ext_load_configured(struct nb_log *logger, struct ext *ex, const char *dir_path,
			const struct nb_toml_value *plugins);
int ext_unload(struct ext *ex);
/* Borrows ex/args/callback until return; *result_json must be NULL or NB_ERR_EXISTS
 * leaves it unchanged. Caller frees any returned JSON, including diagnostics on
 * execution failure. Cancellation reaps exec children; native callbacks cooperate. */
int ext_run_bounded(struct ext *ex, const char *args_json, char **result_json,
	int (*cancelled)(void *), void *user, const struct sandbox_config *limits);
/* v2 native calls require a matching context; legacy and exec calls ignore it.
 * The same sandbox/owner/cancellation checks apply to both native entrypoints. */
struct tool_concurrency_permit;
int ext_run_with_permit(struct ext *ex, const struct ext_context *context,
	const char *args_json, char **result_json, int (*cancelled)(void *), void *user,
	const struct sandbox_config *limits, const struct tool_concurrency_permit *permit);
int ext_run_with_context(struct ext *ex, const struct ext_context *context,
	const char *args_json, char **result_json, int (*cancelled)(void *), void *user,
	const struct sandbox_config *limits);
int ext_run_cancelable(struct ext *ex, const char *args_json, char **result_json,
		       int (*cancelled)(void *), void *user);
int ext_run(struct ext *ex, const char *args_json, char **result_json);
int ext_sandbox_config_prepare(const struct ext *ex,
			       struct sandbox_config *config);
void ext_sandbox_config_cleanup(struct sandbox_config *config);
void ext_manifest_cleanup(struct ext_manifest *m);
int ext_manifest_supports_front(const struct ext_manifest *m,
				const char *front);

#ifdef __cplusplus
}
#endif

#endif
