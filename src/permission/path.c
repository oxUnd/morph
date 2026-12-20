#include "path.h"
#include <nb/cleanup.h>
#include "context.h"
#include "errors.h"
#include <nb/file.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int permission_path_resolve_absolute(const char *path, char *resolved, size_t size)
{
	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
	if (!path || !*path || !resolved || !size || !nb_path_is_absolute(path))
		return NB_ERR_INVAL;
	if (strlen(path) >= PATH_MAX)
		return NB_ERR_NAME_TOO_LONG;
	int rc = nb_path_canonical_missing(&canonical, path, NULL);
	if (rc != NB_OK)
		return rc;
	rc = nb_str_copy_to(nb_buf_str(&canonical), resolved, size);
	return rc == NB_ERR_RANGE ? NB_ERR_NAME_TOO_LONG : rc;
}

const char *tool_path_access_name(unsigned int access)
{
	static const char *const names[] = {
		"",	  "read",	 "write",	 "read/write",
		"delete", "read/delete", "write/delete", "read/write/delete",
	};

	return access <= TOOL_PATH_ACCESS_ALL ? names[access] : "";
}

int tool_context_resolve_directory_access(const char *path, unsigned int access, char *resolved,
					  size_t resolved_size)
{
	if (!access || (access & ~(unsigned int)TOOL_PATH_ACCESS_ALL))
		return NB_ERR_INVAL;

	return permission_path_resolve_directory(path, (access & TOOL_PATH_ACCESS_WRITE) != 0,
						resolved, resolved_size);
}

int permission_path_resolve_directory(const char *path, int allow_missing, char *resolved,
				      size_t resolved_size)
{
	nb_buf expanded NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
	struct stat st;

	if (!path || !*path || !resolved || !resolved_size)
		return NB_ERR_INVAL;

	int rc = nb_path_expand(&expanded, path, NULL);
	if (rc != NB_OK)
		return rc;

	if (!nb_path_is_absolute(nb_buf_cstr(&expanded)))
		return NB_ERR_INVAL;

	if (expanded.len >= PATH_MAX)
		return NB_ERR_NAME_TOO_LONG;

	rc = nb_path_canonical_missing(&canonical, nb_buf_cstr(&expanded), NULL);
	if (rc != NB_OK)
		return rc;

	if (stat(nb_buf_cstr(&canonical), &st) != 0) {
		int error = errno;
		if (error != ENOENT || !allow_missing)
			return nb_status_from_errno(error, NULL);
	} else if (!S_ISDIR(st.st_mode)) {
		return NB_ERR_NOT_DIR;
	}

	if (canonical.len >= resolved_size)
		return NB_ERR_NAME_TOO_LONG;

	memcpy(resolved, nb_buf_cstr(&canonical), canonical.len + 1);
	return NB_OK;
}
