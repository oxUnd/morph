#ifndef MORPH_PERMISSION_CONTEXT_H
#define MORPH_PERMISSION_CONTEXT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <limits.h>
#include <stddef.h>
#include <nb/vec.h>
#include <nb/cleanup.h>

#define TOOL_CONTEXT_OUTPUT_DIR_MAX PATH_MAX
#define TOOL_CONTEXT_ALLOW_MAX 32
#define TOOL_CONTEXT_ALLOW_PATH_MAX PATH_MAX
#define TOOL_CONTEXT_ACTION_MAX 1024
#define TOOL_CONTEXT_ENV_NAME_MAX 128
#define TOOL_CONTEXT_CLI_NAME_MAX 256

#include "permission/permission.h"
#include "permission/environment.h"

struct db;

struct tool_context;

/* Set during bootstrap before publishing tools. Immutable until context destruction. */
void tool_context_set_environment(struct tool_context *context,
				  const struct permission_environment *policy);
const struct permission_environment *tool_context_environment_borrow(const struct tool_context *ctx);

struct tool_path_snapshot {
	char **paths;
	int count;
};

struct tool_permission_snapshot {
	struct permission_policy policy;
	struct nb_log *logger;
	char *workdir;
	char *output_dir;
	struct tool_path_snapshot read;
	struct tool_path_snapshot write;
	struct tool_path_snapshot remove;
};

/* The snapshot owns every copied string until cleanup. Output starts empty. */
void tool_permission_snapshot_cleanup(struct tool_permission_snapshot *snapshot);
int tool_context_permission_snapshot_create(const struct tool_context *tctx, const char *principal,
					    struct tool_permission_snapshot *snapshot);

int tool_context_review(struct tool_context *tctx, const struct tool_operation *op,
	enum tool_operation_verdict *verdict);
int tool_context_set_permission_policy(struct tool_context *tctx,
	const struct permission_policy *policy);
int tool_context_get_permission_policy(const struct tool_context *tctx,
				       struct permission_policy *policy);
/* Callback/userdata are borrowed; their owner keeps them alive through every
 * in-flight review, including reviews started before adapter replacement. */
void tool_context_operation_approval_borrow(struct tool_context *tctx,
					    tool_operation_approval_fn *callback, void **user_data);
void tool_context_set_review_adapters(struct tool_context *tctx, permission_review_fn user_review,
				      void *user_data, permission_review_fn model_review,
				      void *model_data);
void tool_context_reset_denials(struct tool_context *tctx);
struct tool_context *tool_context_create(struct nb_log *logger, const char *workdir,
					 const char *output_dir);
void tool_context_destroy(struct tool_context *tctx);
/* Work/output directory strings belong to context and survive until destroy.
 * The grant-project-root view also expires when the grant store is rebound. */
const char *tool_context_workdir_borrow(const struct tool_context *tctx);
const char *tool_context_output_dir_borrow(const struct tool_context *tctx);
const char *tool_context_grant_project_root_borrow(const struct tool_context *tctx);
/* The external logger owner must outlive the context and its workers. */
struct nb_log *tool_context_logger_borrow(const struct tool_context *tctx);
void tool_context_set_default_timeout(struct tool_context *tctx, int seconds);
int tool_context_default_timeout(const struct tool_context *tctx);
/* Built-in policy paths are independent of bounded user approval grants. */
int tool_context_add_builtin_path(struct tool_context *tctx,
				 enum tool_path_op op, const char *path);
/* Register a trusted directory for all path operations without creating it. */
int tool_context_add_builtin_directory(struct tool_context *tctx, const char *path);
int tool_context_authorize_path(struct tool_context *tctx,
				enum tool_path_op op, const char *path,
				char *resolved, size_t resolved_size);
int tool_context_check_operation(struct tool_context *tctx,
				 const struct tool_operation *op);
int tool_context_check_operation_verdict(
	struct tool_context *tctx, const struct tool_operation *op,
	enum tool_operation_verdict *verdict);
void tool_context_set_operation_approval(struct tool_context *tctx,
					 tool_operation_approval_fn fn,
					 void *user_data);
int tool_context_set_grant_store(struct tool_context *tctx, struct db *db,
				 const char *project_root);
int tool_context_reload_persistent_grants(struct tool_context *tctx);
void tool_context_add_read_allowed_dir(struct tool_context *tctx,
				       const char *dir);
void tool_context_add_write_allowed_dir(struct tool_context *tctx,
					const char *dir);
int tool_context_allow_command_pattern(struct tool_context *tctx,
				       const char *pattern);
int tool_context_allow_command_scope(struct tool_context *tctx,
				     const char *path);
int tool_context_command_name(const char *command, char *out,
			      size_t out_size);
int tool_context_command_principal(const char *command, char *out,
				   size_t out_size);
int tool_context_grant_write_access(
	struct tool_context *tctx, const char *principal, const char *path,
	int allow_missing, enum tool_operation_verdict verdict,
	char *resolved, size_t resolved_size);
int tool_context_request_write_access(struct tool_context *tctx,
				      const char *principal,
				      const char *command,
				      const char *path,
				      char *resolved,
				      size_t resolved_size);
int tool_context_add_exec_profile_path(struct tool_context *tctx,
				       enum tool_path_op op,
				       const char *path);
int tool_context_request_delete_access(struct tool_context *tctx,
				       const char *principal,
				       const char *command,
				       const char *path,
				       char *resolved,
				       size_t resolved_size);
/* Directory batches preserve independent read/write/delete grants. */
const char *tool_path_access_name(unsigned int access);
int tool_context_resolve_directory_access(const char *path, unsigned int access,
	char *resolved, size_t resolved_size);
int tool_context_request_directory_access(struct tool_context *tctx,
	const struct tool_directory_access_request *request,
	char *resolved, size_t resolved_size);
/* Use principal "*" for directory grants shared by tools and commands. */
int tool_context_request_scoped_access(struct tool_context *tctx,
				       enum tool_path_op operation,
				       const char *principal,
				       const char *command, const char *path,
				       int session_scope,
				       char *resolved, size_t resolved_size);
void tool_context_clear_turn_grants(struct tool_context *tctx);

#ifdef __cplusplus
}
#endif

#endif
