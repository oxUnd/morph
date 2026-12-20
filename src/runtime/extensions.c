#include "runtime/extensions.h"
#include "permission/context.h"
#include <nb/str.h>
#include <nb/utf8.h>
#include <limits.h>
#include <nb/err.h>
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/toml.h>

#ifdef MORPH_NO_SHELL

#include <errno.h>

int runtime_extensions_load(struct runtime_context *ctx, const char *front_name)
{
	(void)ctx;
	(void)front_name;
	return NB_ERR_UNSUPPORTED;
}

#else

#include "runtime/context_owner.h"
#include "runtime/extension_host.h"
#include "agent/guardrail.h"
#include "ext/ext.h"
#include "agent/tool_runtime.h"
#include <nb/file.h>
#include "permission/context.h"
#include "sandbox/permission.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void runtime_ext_destroy(void *user_data)
{
	struct ext *extension = user_data;

	if (!extension)
		return;
	ext_unload(extension);
	free(extension);
}

static void runtime_ext_move(struct ext *destination, struct ext *source)
{
	*destination = *source;
	memset(source, 0, sizeof(*source));
}

static void runtime_register_guardrail_extension(struct runtime_context *ctx, struct ext *extension,
						 const char *path)
{
	nb_buf entry_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int entry_path_status = NB_OK;

	enum guardrail_hook hook = GUARDRAIL_HOOK_OUTPUT;
	struct guardrail_rule *rule;
	char entry[PATH_MAX];

	if (strcmp(extension->manifest.hook, "input") == 0)
		hook = GUARDRAIL_HOOK_INPUT;
	else if (strcmp(extension->manifest.hook, "tool_input") == 0)
		hook = GUARDRAIL_HOOK_TOOL_INPUT;
	else if (strcmp(extension->manifest.hook, "tool_output") == 0)
		hook = GUARDRAIL_HOOK_TOOL_OUTPUT;
	guardrail_rule_register(&ctx->react->guardrail, extension->manifest.name, hook,
				GUARDRAIL_RULE_EXT, NULL, extension->manifest.description, NULL,
				extension->manifest.action_text[0] ? extension->manifest.action_text
								   : NULL);
	rule = guardrail_rule_borrow(&ctx->react->guardrail, extension->manifest.name);
	if (!rule || ((entry_path_status = nb_path_concat(&entry_path_buffer, path,
							  extension->manifest.entry)) != NB_OK
			      ? entry_path_status
		      : (entry_path_status = nb_str_copy_to(nb_buf_str(&entry_path_buffer), entry,
							    sizeof(entry))) == NB_ERR_RANGE
			      ? NB_ERR_NAME_TOO_LONG
			      : entry_path_status) != 0)
		return;
	(void)nb_str_copy_to(
		nb_str_from_parts(entry, nb_utf8_clamp_bytes(entry, sizeof(rule->ext_entry) - 1)),
		rule->ext_entry, (sizeof(rule->ext_entry) - 1) + 1);
	if (strcmp(extension->manifest.type, "so") == 0) {
		rule->ext_type = GUARDRAIL_EXT_SO;
		(void)guardrail_ext_so_load(ctx ? ctx->logger : NULL, rule);
	} else {
		rule->ext_type = GUARDRAIL_EXT_EXEC;
		guardrail_environment_cleanup(rule);
		rule->environment = extension->environment;
		rule->manifest_all = !!(extension->manifest.permissions & EXT_PERM_ENV);
		rule->allowed_env = extension->manifest.allowed_env;
		rule->allowed_env_count = extension->manifest.allowed_env_count;
		extension->manifest.allowed_env = NULL;
		extension->manifest.allowed_env_count = 0;
	}
}

int runtime_extensions_load(struct runtime_context *ctx, const char *front_name)
{
	int directory_scan_status = NB_OK;

	nb_buf extension_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int manifest_path_status = NB_OK;

	char directory[PATH_MAX] = {0};
	nb_dir_listing names NB_CLEANUP(nb_dir_listing_destroy) = {0};
	nb_toml *configured NB_CLEANUP(nb_toml_cleanup) = NULL;
	char *expanded;
	int count = 0;
	int rc;

	if (!ctx)
		return NB_ERR_INVAL;

	if (ctx->config.ext.plugins_toml[0]) {
		nb_err error = {0};
		configured = nb_toml_parse(nb_str_from_cstr(ctx->config.ext.plugins_toml), &error);
		if (!configured)
			return error.code;
	}

	const nb_toml_value *plugins = nb_toml_table_get_cstr(nb_toml_root(configured), "plugins");
	expanded = (nb_path_expand(&extension_dir_buffer,
				   ctx->config.ext.dir[0] ? ctx->config.ext.dir : "~/.morph/exts",
				   NULL) == NB_OK
			    ? strdup(nb_buf_cstr(&extension_dir_buffer))
			    : NULL);
	(void)nb_str_copy_to(nb_str_from_parts(expanded ? expanded : "exts",
					       nb_utf8_clamp_bytes(expanded ? expanded : "exts",
								   sizeof(directory) - 1)),
			     directory, (sizeof(directory) - 1) + 1);
	free(expanded);
	if (!nb_file_exists(directory))
		(void)nb_file_mkdir(directory, true, NULL);
	rc = ((directory_scan_status = nb_dir_scan(
		       directory, NB_DIR_SCAN_DIRS | NB_DIR_SCAN_HIDDEN | NB_DIR_SCAN_FOLLOW_LINKS,
		       &names, NULL)) != NB_OK
		      ? directory_scan_status
	      : names.names.len > INT_MAX ? NB_ERR_RANGE
					  : (count = (int)names.names.len, NB_OK));
	if (rc != 0)
		return rc;
	for (int i = 0; i < count; i++) {
		char path[PATH_MAX];
		struct ext loaded = {0};
		struct ext *owned;
		struct tool_spec spec;

		if (nb_dir_listing_name(&names, (size_t)(i))[0] == '.' ||
		    ((manifest_path_status =
			      nb_path_concat(&manifest_path_buffer, directory,
					     nb_dir_listing_name(&names, (size_t)(i)))) != NB_OK
			     ? manifest_path_status
		     : (manifest_path_status = nb_str_copy_to(nb_buf_str(&manifest_path_buffer),
							      path, sizeof(path))) == NB_ERR_RANGE
			     ? NB_ERR_NAME_TOO_LONG
			     : manifest_path_status) != 0)
			continue;
		memset(&loaded, 0, sizeof(loaded));
		if (ext_load_configured(ctx->logger, &loaded, path, plugins) != 0 || !loaded.enabled) {
			ext_unload(&loaded);
			continue;
		}
		if (front_name && front_name[0] &&
		    !ext_manifest_supports_front(&loaded.manifest, front_name)) {
			ext_unload(&loaded);
			continue;
		}
		loaded.environment = tool_context_environment_borrow(ctx->tctx);
		if (loaded.manifest.purpose == EXT_PURPOSE_GUARDRAIL) {
			runtime_register_guardrail_extension(ctx, &loaded, path);
			ext_unload(&loaded);
			continue;
		}
		owned = malloc(sizeof(*owned));
		if (!owned) {
			ext_unload(&loaded);
			rc = NB_ERR_NOMEM;
			break;
		}
		runtime_ext_move(owned, &loaded);
		memset(&spec, 0, sizeof(spec));
		spec.origin = TOOL_ORIGIN_EXT;
		spec.name = owned->manifest.name;
		spec.description = owned->manifest.description;
		spec.input_schema = owned->manifest.input_schema;
		spec.output_schema = owned->manifest.output_schema;
		spec.exec = runtime_extension_exec;
		if (owned->manifest.video_transform)
			spec.validate_call = runtime_video_validate;

		spec.concurrency = owned->manifest.concurrency;
		spec.flags = TOOL_FLAG_INTERNAL_APPROVAL;
		if (owned->manifest.idle_timeout_seconds)
			spec.flags |= TOOL_FLAG_OWNS_TIMEOUT;

		/* Output-only transforms use a per-call media directory. Extensions
		 * with general write grants still require a writable workspace. */
		if (owned->manifest.video_transform &&
		    !(owned->manifest.permissions & EXT_PERM_FILESYS))
			spec.flags |= TOOL_FLAG_MEDIA | TOOL_FLAG_MANAGED_STATE;

		spec.user_data = owned;
		spec.user_data_destroy = runtime_ext_destroy;
		if (tool_register_take(&ctx->tools, &spec) != 0)
			runtime_ext_destroy(owned);
	}
	nb_dir_listing_destroy(&names);
	return rc;
}

#endif
