#ifndef MORPH_PERMISSION_ENVIRONMENT_H
#define MORPH_PERMISSION_ENVIRONMENT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ENVIRONMENT_PATTERN_MAX 32
#define ENVIRONMENT_PATTERN_SIZE 128
#define ENVIRONMENT_PROTECTED_MAX 256
#define ENVIRONMENT_NAME_SIZE 64

enum environment_inherit {
	ENVIRONMENT_ALL,
	ENVIRONMENT_CORE,
	ENVIRONMENT_NONE
};

/* Owned by the runtime. Contains names only, never credential values. */
struct permission_environment {
	enum environment_inherit inherit;
	int filter_secrets;
	int exclude_count;
	int include_only_count;
	char exclude[ENVIRONMENT_PATTERN_MAX][ENVIRONMENT_PATTERN_SIZE];
	char include_only[ENVIRONMENT_PATTERN_MAX][ENVIRONMENT_PATTERN_SIZE];
	int protected_count;
	char protected_names[ENVIRONMENT_PROTECTED_MAX][ENVIRONMENT_NAME_SIZE];
};

enum environment_target {
	ENVIRONMENT_COMMAND,
	ENVIRONMENT_FULL_COMMAND,
	ENVIRONMENT_DYNAMIC,
	ENVIRONMENT_HOOK,
	ENVIRONMENT_MCP,
	ENVIRONMENT_EXTENSION
};

struct environment_request {
	const struct permission_environment *policy;
	enum environment_target target;
	const char *const *allowed;
	int allowed_count;
	int manifest_all;
};

int permission_environment_protect(struct permission_environment *policy, const char *name);
int permission_environment_protected(const struct permission_environment *policy, const char *name);
int permission_environment_allows(const struct environment_request *request, const char *name,
				  const char *value);
/* Only in a private child, before executing any tool code. */
int permission_environment_apply(const struct environment_request *request);

#ifdef __cplusplus
}
#endif

#endif
