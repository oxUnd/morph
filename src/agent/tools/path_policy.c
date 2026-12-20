#include "path_policy.h"
#include "agent/tool_context.h"
#include "permission/trusted_paths.h"
#include <nb/cleanup.h>
#include <stdlib.h>
#include <sys/stat.h>

int tool_terminal_available(void)
{
	struct stat st;

	return lstat(TOOL_TERMINAL_PATH, &st) == 0 && S_ISCHR(st.st_mode);
}

/* Shared with file tools and inherited by children through the permission snapshot. */
int tool_path_policy_init(struct tool_context *tctx)
{
	struct permission_temporary_paths temporary
		NB_CLEANUP(permission_temporary_paths_cleanup) = {0};

	if (!tctx)
		return NB_OK;

	int rc = permission_temporary_paths_collect(&temporary, getenv("TMPDIR"), getenv("HOME"));
	if (rc != NB_OK)
		return rc;

	for (size_t i = 0; i < temporary.count; i++) {
		rc = tool_context_add_builtin_directory(tctx, nb_buf_cstr(&temporary.roots[i]));
		if (rc != NB_OK)
			return rc;
	}

	if (!tool_terminal_available())
		return NB_OK;

	rc = tool_context_add_builtin_path(tctx, TOOL_PATH_READ, TOOL_TERMINAL_PATH);
	if (rc != NB_OK)
		return rc;

	return tool_context_add_builtin_path(tctx, TOOL_PATH_WRITE, TOOL_TERMINAL_PATH);
}

