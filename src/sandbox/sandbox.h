#ifndef SANDBOX_H
#define SANDBOX_H

#include <nb/vec.h>
#include "permission/trusted_paths.h"
#include "permission/environment.h"
#include <nb/cleanup.h>

struct nb_log;
#ifdef __cplusplus
extern "C" {
#endif

#define EXT_PERM_NETWORK	(1 << 0)
#define EXT_PERM_FILESYS	(1 << 1)
#define EXT_PERM_EXEC		(1 << 2)
#define EXT_PERM_ENV		(1 << 3)
#define EXT_PERM_PTY		(1 << 4)
#define EXT_PERM_PROCESS_INFO	(1 << 5)
#define EXT_PERM_IPC		(1 << 6)
#define EXT_PERM_TEMP		(1 << 7)

/* These arrays own independently allocated path strings. */
struct sandbox_path_set {
	nb_vec read;
	nb_vec write;
	nb_vec remove;
};

struct sandbox_config {
	const struct permission_environment *environment;
	enum environment_target environment_target;
	/* Public path pointers borrow from this owner after preparation. */
	struct sandbox_path_set owned_paths;
	struct permission_temporary_paths temporary_paths;
	int temporary_paths_ready;
	struct nb_log *logger;
	unsigned int permissions;
	int path_policy_enabled;
	int read_all;
	char **read_paths;
	int read_paths_count;
	char **write_paths;
	int write_paths_count;
	char **delete_paths;
	int delete_paths_count;
	int network_access;
	int process_exec;
	int allow_pty;
	int allow_process_info;
	int allow_ipc;
	int allow_temp;
	int allow_gpu;
	/* Host development services for exec; extensions remain opt-in. */
	int development_runtime;
	char **allowed_paths;
	int allowed_paths_count;
	char **allowed_env;
	int allowed_env_count;
	char **allowed_mach_services;
	int allowed_mach_services_count;
	int max_memory_mb;
	int max_cpu_seconds;
	int max_file_size_mb;
	int max_processes;
	int max_open_files;
};

void sandbox_path_set_cleanup(struct sandbox_path_set *paths);
void sandbox_config_paths_move(struct sandbox_config *config, struct sandbox_path_set *paths);
void sandbox_config_cleanup(struct sandbox_config *config);
/* Capture before child environment filtering. Idempotent; optional temp_dir
 * replaces TMPDIR only for this first snapshot. Config owns every root name. */
int sandbox_prepare_temporary_paths(struct sandbox_config *config, const char *temp_dir);

int sandbox_enter(struct sandbox_config *cfg);
int sandbox_apply_seccomp(struct nb_log *logger, unsigned int permissions);
int sandbox_apply_rlimits(struct nb_log *logger, unsigned int permissions, int max_memory_mb,
			  int max_cpu_seconds, int max_file_size_mb, int max_processes,
			  int max_open_files);
int sandbox_apply_fs(struct nb_log *logger, const char **allowed_paths, int count,
		     unsigned int permissions);
int sandbox_apply_env(struct nb_log *logger, const char *const *allowed_env, int count,
		      unsigned int permissions);

#ifdef __cplusplus
}
#endif

#endif
