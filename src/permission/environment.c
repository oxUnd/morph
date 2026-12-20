#include "environment.h"
#include "trusted_paths.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/str.h>
#include <nb/vec.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern char **environ;

static int listed(const char *name, const char *const *list, int count)
{
	for (int i = 0; i < count; i++) {
		if (list[i] && !strcmp(list[i], name))
			return 1;
	}

	return 0;
}

static int core_variable(const char *name)
{
	static const char *const core[] = {
		"PATH", "HOME", "USER", "LOGNAME", "SHELL", "LANG", "TZ", "TMPDIR",
		"PWD", "TERM", "__CF_USER_TEXT_ENCODING"
	};
	return !strncmp(name, "LC_", 3) ||
	       listed(name, core, (int)(sizeof(core) / sizeof(core[0])));
}

static int contains_marker(const char *text, const char *marker)
{
	size_t len = strlen(marker);
	for (; *text; text++) {
		if (!strncasecmp(text, marker, len))
			return 1;
	}

	return 0;
}

static int sensitive_name(const char *name)
{
	static const char *const markers[] = {
		"KEY", "SECRET", "TOKEN", "PASSWORD", "PASSWD", "CREDENTIAL",
		"PRIVATE", "AUTH", "COOKIE", "DATABASE_URL", "CLIENT_ID",
		"CONNECTION_STRING", "DB_URI", "DB_URL", "CLIENT_SECRET", "BEARER",
		"ACCESS_SIGNATURE", "CERTIFICATE"
	};
	for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]); i++) {
		if (contains_marker(name, markers[i]))
			return 1;
	}

	return !strcasecmp(name, "MYSQL_PWD") || !strcasecmp(name, "PASS") ||
	       !strcasecmp(name, "CERT");
}

static int sensitive_value(const char *value)
{
	static const char *const prefixes[] = {
		"sk-", "ghp_", "gho_", "ghs_", "ghu_", "github_pat_", "glpat-",
		"AIza", "AKIA", "ASIA", "xoxb-", "xoxp-", "sk_live_", "rk_live_",
		"Bearer ", "Basic ", "eyJ"
	};
	if (!value)
		return 0;

	if (contains_marker(value, "-----BEGIN ") &&
	    (contains_marker(value, "PRIVATE KEY-----") ||
	     contains_marker(value, "CERTIFICATE-----")))
		return 1;

	for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
		size_t len = strlen(prefixes[i]);
		if (!strncmp(value, prefixes[i], len) && strlen(value + len) >= 10)
			return 1;
	}

	const char *scheme = strstr(value, "://");
	if (!scheme)
		return 0;

	const char *authority = scheme + 3;
	return memchr(authority, '@', strcspn(authority, "/?#")) != NULL;
}

int permission_environment_protected(const struct permission_environment *policy,
				     const char *name)
{
	if (!name || !*name || strchr(name, '='))
		return 1;

	if (!strncasecmp(name, "MORPH_FCGI_", 11) ||
	    (!strncasecmp(name, "MORPH_", 6) && sensitive_name(name)))
		return 1;

	if (policy) {
		for (int i = 0; i < policy->protected_count; i++) {
			if (!strcasecmp(policy->protected_names[i], name))
				return 1;
		}
	}

	return 0;
}

int permission_environment_protect(struct permission_environment *policy, const char *name)
{
	if (!policy)
		return NB_ERR_INVAL;

	if (!name || !*name || permission_environment_protected(policy, name))
		return NB_OK;

	if (policy->protected_count >= ENVIRONMENT_PROTECTED_MAX)
		return NB_ERR_TOO_BIG;

	char *slot = policy->protected_names[policy->protected_count];
	int rc = nb_str_copy_to(nb_str_from_cstr(name), slot, ENVIRONMENT_NAME_SIZE);
	if (rc == NB_OK)
		policy->protected_count++;

	return rc;
}

/* Case-insensitive name globs with only '*' and '?', no shell expansion. */
static int matches_pattern(const char *pattern, const char *name)
{
	const char *star = NULL;
	const char *retry = NULL;
	while (*name) {
		if (*pattern == '*') {
			star = ++pattern;
			retry = name;
		} else if (*pattern == '?' || !strncasecmp(pattern, name, 1)) {
			name++;
			pattern++;
		} else if (star) {
			pattern = star;
			name = ++retry;
		} else {
			return 0;
		}
	}

	while (*pattern == '*')
		pattern++;

	return !*pattern;
}

static int matches_any(const char patterns[][ENVIRONMENT_PATTERN_SIZE], int count,
		       const char *name)
{
	for (int i = 0; i < count; i++) {
		if (matches_pattern(patterns[i], name))
			return 1;
	}

	return 0;
}

int permission_environment_allows(const struct environment_request *request, const char *name,
				  const char *value)
{
	if (!request || permission_environment_protected(request->policy, name))
		return 0;

	const struct permission_environment *policy = request->policy;
	if (policy && matches_any(policy->exclude, policy->exclude_count, name))
		return 0;

	if (!strcmp(name, "TMPDIR") &&
	    !permission_temporary_directory_valid(value, getenv("HOME")))
		return 0;

	switch (request->target) {
	case ENVIRONMENT_HOOK:
		return core_variable(name) && !sensitive_name(name) && !sensitive_value(value);
	case ENVIRONMENT_EXTENSION:
	case ENVIRONMENT_MCP:
		return (core_variable(name) && !sensitive_name(name) && !sensitive_value(value)) ||
		       (request->target == ENVIRONMENT_EXTENSION && request->manifest_all &&
			!request->allowed_count) ||
		       listed(name, request->allowed, request->allowed_count);
	case ENVIRONMENT_COMMAND:
	case ENVIRONMENT_DYNAMIC:
	case ENVIRONMENT_FULL_COMMAND:
		break;
	default:
		return 0;
	}

	/* A non-login shell must not reload parent-selected startup scripts. */
	if (!strcmp(name, "BASH_ENV") || !strcmp(name, "ENV") || !strcmp(name, "ZDOTDIR"))
		return 0;

	if (policy && (policy->inherit == ENVIRONMENT_NONE ||
		       (policy->inherit == ENVIRONMENT_CORE && !core_variable(name)) ||
		       (policy->include_only_count &&
			!matches_any(policy->include_only, policy->include_only_count, name))))
		return 0;

	if (request->target != ENVIRONMENT_FULL_COMMAND &&
	    (!policy || policy->filter_secrets) &&
	    (sensitive_name(name) || sensitive_value(value)))
		return 0;

	return 1;
}

static void environment_names_cleanup(nb_vec *names)
{
	for (size_t i = 0; i < names->len; i++)
		free(*(char **)nb_vec_at(names, i));

	nb_vec_destroy(names);
}

int permission_environment_apply(const struct environment_request *request)
{
	if (!request || request->allowed_count < 0 ||
	    (request->allowed_count && !request->allowed))
		return NB_ERR_INVAL;

	/* Snapshot before unsetenv mutates environ. Fail closed on any error. */
	nb_vec names NB_CLEANUP(environment_names_cleanup) = {0};
	nb_vec_init(&names, sizeof(char *));
	for (char **item = environ; item && *item; item++) {
		const char *eq = strchr(*item, '=');
		if (!eq || eq == *item)
			return NB_ERR_INVAL;

		char *name NB_CLEANUP(nb_charp_cleanup) = strndup(*item, (size_t)(eq - *item));
		if (!name)
			return NB_ERR_NOMEM;

		if (permission_environment_allows(request, name, eq + 1))
			continue;

		char **slot = nb_vec_push(&names);
		if (!slot)
			return NB_ERR_NOMEM;

		*slot = nb_charp_steal(&name);
	}

	for (size_t i = 0; i < names.len; i++) {
		if (unsetenv(*(char **)nb_vec_at(&names, i)) != 0)
			return nb_status_from_errno(errno, NULL);
	}

	return NB_OK;
}
