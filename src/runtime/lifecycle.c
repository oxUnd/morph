#include "runtime/tool_concurrency.h"
#include "runtime/runtime_internal.h"

#include <nb/cleanup.h>
#include "runtime/approval.h"
#include "runtime/client_internal.h"
#include "runtime/bootstrap.h"
#include "runtime/mcp.h"
#include "runtime/session.h"
#include "runtime/turn_scope.h"
#include "runtime/usage.h"
#include "runtime/extensions.h"
#include "runtime/output.h"
#include "agent/history.h"
#include "event/event.h"
#include "errors.h"
#include <nb/file.h>
#include <nb/random.h>
#include <nb/encoding.h>
#include <nb/log.h>
#include <nb/str.h>
#include <nb/utf8.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define RUNTIME_NEW_SESSION_RETRIES 100

static int runtime_create_startup_session(struct runtime_context *ctx,
					  struct session *out)
{
	char name[256];
	time_t now;
	int rc = NB_ERR_EXISTS;

	if (!ctx || !out)
		return NB_ERR_INVAL;
	now = time(NULL);
	for (int i = 0; i < RUNTIME_NEW_SESSION_RETRIES && rc == NB_ERR_EXISTS; i++) {
		if (i == 0) {
			snprintf(name, sizeof(name), "new_%lld",
				 (long long)now);
		} else {
			snprintf(name, sizeof(name), "new_%lld_%d",
				 (long long)now, i);
		}
		rc = runtime_session_create(&ctx->engine, name,
			ctx->config.models.text.model, out);
	}
	if (rc != 0)
		return rc;
	return 0;
}

int runtime_ensure_current_session(struct runtime *runtime)
{
	struct runtime_context *ctx;
	struct session session;
	int rc = 0;

	if (!runtime)
		return NB_ERR_INVAL;
	ctx = &runtime->context;
	if (ctx->current_session.id > 0)
		return 0;
	nb_mutex_lock(ctx->execution_lock);
	if (ctx->current_session.id <= 0) {
		rc = runtime_create_startup_session(ctx, &session);
		if (rc == 0) {
			ctx->current_session = session;
			runtime_context_select_plan_session(ctx, session.id);
			(void)runtime_context_update_tool_runtime_context(ctx,
							 session.id);
			runtime_session_clear_history(ctx->react);
		}
	}
	nb_mutex_unlock(ctx->execution_lock);
	if (rc != 0)
		return rc;
	return 0;
}

static void runtime_emit_startup(struct runtime *runtime, const char *name,
				 const char *phase, const char *message)
{
	(void)morph_event_emit_simple(runtime->options.event_cb,
				     runtime->options.event_user_data,
				     MORPH_EVENT_STARTUP, name, phase,
				     message, NULL);
}

static int runtime_emit_background(void *user_data, const char *name,
				   const char *phase, const char *message,
				   const char *task, int count,
				   int error_code)
{
	struct runtime *runtime = user_data;
	morph_event_cb cb;
	void *event_user_data;
	cJSON *data;
	int rc;

	if (!runtime)
		return NB_ERR_INVAL;
	if (runtime->context.react)
		(void)agent_history_record_receipt(runtime->context.react,
			name, phase, message, task, count, error_code);
	cb = runtime->context.react ? runtime->context.react->event_cb :
		runtime->options.event_cb;
	event_user_data = runtime->context.react ?
		runtime->context.react->event_user_data :
		runtime->options.event_user_data;
	if (!cb)
		return 0;
	data = cJSON_CreateObject();
	if (!data)
		return NB_ERR_NOMEM;
	cJSON_AddStringToObject(data, "task", task ? task : "");
	if (count >= 0)
		cJSON_AddNumberToObject(data, "count", count);
	if (error_code < 0) {
		cJSON_AddNumberToObject(data, "error_code", error_code);
		cJSON_AddStringToObject(
			data, "error",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, error_code));
	}
	rc = morph_event_emit_simple(cb, event_user_data,
				     MORPH_EVENT_BACKGROUND, name, phase,
				     message, data);
	cJSON_Delete(data);
	return rc;
}

static int runtime_sync_source_directory(const struct runtime *runtime,
					 const char *expanded_database,
					 char source[PATH_MAX])
{
	nb_buf database_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int database_path_status = NB_OK;

	char *expanded = NULL;
	char *slash;
	const char *base = runtime->context.config_path;

	if (!base[0]) {
		if (expanded_database) {
			base = expanded_database;
		} else {
			expanded = ((database_path_status = nb_path_expand(&database_path_buffer,
									   runtime->options.db_path,
									   NULL)) == NB_OK
					    ? strdup(nb_buf_cstr(&database_path_buffer))
					    : NULL);
			if (!expanded)
				return database_path_status != NB_OK ? database_path_status
								     : NB_ERR_NOMEM;
			base = expanded;
		}
	}
	if (strlen(base) >= PATH_MAX) {
		free(expanded);
		return NB_ERR_NAME_TOO_LONG;
	}
	(void)nb_str_copy_to(nb_str_from_parts(base, nb_utf8_clamp_bytes(base, PATH_MAX - 1)),
			     source, (PATH_MAX - 1) + 1);
	source[PATH_MAX - 1] = '\0';
	free(expanded);
	slash = strrchr(source, '/');
	if (slash)
		*slash = '\0';
	else
		(void)nb_str_copy_to(nb_str_from_parts(".", nb_utf8_clamp_bytes(".", PATH_MAX - 1)),
				     source, (PATH_MAX - 1) + 1);
	return 0;
}

static int runtime_load_config(struct runtime *runtime, struct config_file_error *error)
{
	nb_buf config_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int config_path_status = NB_OK;
	nb_buf override_output_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int override_output_dir_status = NB_OK;
	nb_buf configured_output_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int configured_output_dir_status = NB_OK;

	struct runtime_context *ctx = &runtime->context;
	char *expanded = NULL;
	char *expanded_output = NULL;
	int rc = 0;

	config_set_defaults(runtime ? runtime->options.logger : NULL, &ctx->config);
	if (runtime->options.config_path && runtime->options.config_path[0]) {
		expanded =
			((config_path_status = nb_path_expand(
				  &config_path_buffer, runtime->options.config_path, NULL)) == NB_OK
				 ? strdup(nb_buf_cstr(&config_path_buffer))
				 : NULL);
		if (!expanded)
			return config_path_status != NB_OK ? config_path_status : NB_ERR_NOMEM;
		(void)nb_str_copy_to(
			nb_str_from_parts(
				expanded,
				nb_utf8_clamp_bytes(expanded, sizeof(ctx->config_path) - 1)),
			ctx->config_path, (sizeof(ctx->config_path) - 1) + 1);
		if (nb_file_exists(expanded)) {
			rc = config_load(runtime ? runtime->options.logger : NULL, &ctx->config,
					 expanded);
			if (rc != 0) {
				snprintf(error->file, sizeof(error->file), "%s", expanded);
				(void)config_validate_file(expanded, &error->detail);
				if (!error->detail.message[0])
					snprintf(error->detail.message,
						 sizeof(error->detail.message), "%s",
						 nb_err_str(morph_error_descriptions(),
							    MORPH_ERROR_COUNT, rc));
				free(expanded);
				return rc;
			}
		}
	}
	if (runtime->options.output_dir_override &&
	    runtime->options.output_dir_override[0]) {
		expanded_output = ((override_output_dir_status = nb_path_expand(
					    &override_output_dir_buffer,
					    runtime->options.output_dir_override, NULL)) == NB_OK
					   ? strdup(nb_buf_cstr(&override_output_dir_buffer))
					   : NULL);
		if (!expanded_output) {
			free(expanded);
			return override_output_dir_status != NB_OK ? override_output_dir_status
								   : NB_ERR_NOMEM;
		}
		(void)nb_str_copy_to(
			nb_str_from_parts(
				expanded_output,
				nb_utf8_clamp_bytes(expanded_output,
						    sizeof(ctx->config.general.output_dir) - 1)),
			ctx->config.general.output_dir,
			(sizeof(ctx->config.general.output_dir) - 1) + 1);
		ctx->config.general.output_dir[
			sizeof(ctx->config.general.output_dir) - 1] = '\0';
	} else if (ctx->config.general.output_dir[0] == '~') {
		expanded_output = ((configured_output_dir_status = nb_path_expand(
					    &configured_output_dir_buffer,
					    ctx->config.general.output_dir, NULL)) == NB_OK
					   ? strdup(nb_buf_cstr(&configured_output_dir_buffer))
					   : NULL);
		if (!expanded_output) {
			free(expanded);
			return configured_output_dir_status != NB_OK ? configured_output_dir_status
								     : NB_ERR_NOMEM;
		}
		(void)nb_str_copy_to(
			nb_str_from_parts(
				expanded_output,
				nb_utf8_clamp_bytes(expanded_output,
						    sizeof(ctx->config.general.output_dir) - 1)),
			ctx->config.general.output_dir,
			(sizeof(ctx->config.general.output_dir) - 1) + 1);
		ctx->config.general.output_dir[
			sizeof(ctx->config.general.output_dir) - 1] = '\0';
	}
	free(expanded);
	free(expanded_output);
	return 0;
}

static int runtime_open_database(struct runtime *runtime)
{
	nb_buf database_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int database_path_status = NB_OK;
	nb_buf morph_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	struct runtime_context *ctx = &runtime->context;
	char source[PATH_MAX];
	char *expanded;
	char *dir;
	int rc;

	if (runtime->options.database) {
		rc = db_open_connection(runtime->options.logger, &ctx->database,
					runtime->options.database);
		runtime->options.database = NULL;
		return rc == NB_OK ? db_init_schema(&ctx->database) : rc;
	}

	struct db_options connection = {0};

	rc = config_database_options(&ctx->config.database, runtime->options.db_path, &connection);
	if (rc != NB_OK)
		return rc;

	if (connection.backend == DB_BACKEND_POSTGRESQL) {
		rc = db_open_options(runtime->options.logger, &ctx->database, &connection);
		return rc == NB_OK ? db_init_schema(&ctx->database) : rc;
	}

	if (!runtime->options.db_path || !runtime->options.db_path[0])
		return NB_ERR_INVAL;
	expanded = ((database_path_status = nb_path_expand(&database_path_buffer,
							   runtime->options.db_path, NULL)) == NB_OK
			    ? strdup(nb_buf_cstr(&database_path_buffer))
			    : NULL);
	if (!expanded)
		return database_path_status != NB_OK ? database_path_status : NB_ERR_NOMEM;
	rc = runtime_sync_source_directory(runtime, expanded, source);
	if (rc == 0)
		rc = morph_sync_recover_db_replacements(runtime ? runtime->options.logger : NULL,
							source);
	if (rc != 0) {
		free(expanded);
		return rc;
	}
	dir = (nb_path_expand(&morph_dir_buffer, "~/.morph", NULL) == NB_OK
		       ? strdup(nb_buf_cstr(&morph_dir_buffer))
		       : NULL);
	if (dir) {
		(void)nb_file_mkdir(dir, true, NULL);
		free(dir);
	}
	rc = db_open(runtime ? runtime->options.logger : NULL, &ctx->database, expanded);
	free(expanded);
	if (rc != 0)
		return rc;
	return db_init_schema(&ctx->database);
}

static int runtime_set_workdir(struct runtime *runtime)
{
	nb_buf canonical_workdir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf expanded_workdir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf startup_workdir_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	struct runtime_context *ctx = &runtime->context;
	char *resolved;
	int rc;

	if (runtime->options.workdir && runtime->options.workdir[0]) {
		resolved = (nb_path_expand(&canonical_workdir_buffer, runtime->options.workdir,
					   NULL) == NB_OK &&
					    nb_path_canonical_missing(
						    &canonical_workdir_buffer,
						    nb_buf_cstr(&canonical_workdir_buffer),
						    NULL) == NB_OK
				    ? strdup(nb_buf_cstr(&canonical_workdir_buffer))
				    : NULL);
		if (!resolved)
			resolved = (nb_path_expand(&expanded_workdir_buffer,
						   runtime->options.workdir, NULL) == NB_OK
					    ? strdup(nb_buf_cstr(&expanded_workdir_buffer))
					    : NULL);
		(void)nb_str_copy_to(
			nb_str_from_parts(
				resolved ? resolved : runtime->options.workdir,
				nb_utf8_clamp_bytes(resolved ? resolved : runtime->options.workdir,
						    sizeof(ctx->workdir) - 1)),
			ctx->workdir, (sizeof(ctx->workdir) - 1) + 1);
		free(resolved);
	} else if (runtime->startup_workdir_ready && runtime->startup_workdir[0]) {
		resolved = (nb_path_expand(&startup_workdir_buffer, runtime->startup_workdir,
					   NULL) == NB_OK &&
					    nb_path_canonical_missing(
						    &startup_workdir_buffer,
						    nb_buf_cstr(&startup_workdir_buffer),
						    NULL) == NB_OK
				    ? strdup(nb_buf_cstr(&startup_workdir_buffer))
				    : NULL);
		(void)nb_str_copy_to(
			nb_str_from_parts(
				resolved ? resolved : runtime->startup_workdir,
				nb_utf8_clamp_bytes(resolved ? resolved : runtime->startup_workdir,
						    sizeof(ctx->workdir) - 1)),
			ctx->workdir, (sizeof(ctx->workdir) - 1) + 1);
		free(resolved);
	} else if (!getcwd(ctx->workdir, sizeof(ctx->workdir))) {
		(void)nb_str_copy_to(
			nb_str_from_parts(".", nb_utf8_clamp_bytes(".", sizeof(ctx->workdir) - 1)),
			ctx->workdir, (sizeof(ctx->workdir) - 1) + 1);
	}
	rc = nb_file_mkdir(ctx->config.general.output_dir, true, NULL);
	if (rc != 0)
		return rc;
	return 0;
}

static void runtime_capture_session_workdir(struct runtime *runtime, const struct session *session)
{
	if (!runtime || !session || !session->workdir[0])
		return;
	if (runtime->options.workdir && runtime->options.workdir[0])
		return;
	(void)nb_str_copy_to(
		nb_str_from_parts(session->workdir,
				  nb_utf8_clamp_bytes(session->workdir,
						      sizeof(runtime->startup_workdir) - 1)),
		runtime->startup_workdir, (sizeof(runtime->startup_workdir) - 1) + 1);
	runtime->startup_workdir_ready = 1;
}

static int runtime_resolve_startup_session(struct runtime *runtime)
{
	struct runtime_context *ctx = &runtime->context;
	const char *session_name;

	if (runtime->options.resume_session_ref && runtime->options.resume_session_ref[0]) {
		struct session selected;
		int rc = runtime_session_find_ref(runtime, runtime->options.resume_session_ref,
						  &selected);

		if (rc != 0)
			return rc;
		ctx->current_session = selected;
		runtime->startup_session_preselected = 1;
		runtime_capture_session_workdir(runtime, &selected);
		return 0;
	}
	session_name = runtime->options.default_session;
	if (!session_name || !session_name[0])
		session_name = ctx->config.general.default_session;
	if (!runtime->options.create_new_session && !runtime->options.restore_recent_session &&
	    session_name && session_name[0]) {
		struct session existing;

		if (session_get_by_name(&ctx->database, session_name, &existing) == 0)
			runtime_capture_session_workdir(runtime, &existing);
	}
	if (runtime->options.restore_recent_session) {
		struct session *sessions = NULL;
		int count = 0;

		if (session_list(&ctx->database, &sessions, &count, 1, NULL) == 0 && count > 0)
			runtime_capture_session_workdir(runtime, &sessions[0]);
		free(sessions);
	}
	return 0;
}

static int runtime_start_components(struct runtime *runtime)
{
	struct runtime_context *ctx = &runtime->context;
	struct runtime_models models;
	struct runtime_bootstrap_profile profile;
	const char *session_name;
	int rc;

	memset(&models, 0, sizeof(models));
	memset(&profile, 0, sizeof(profile));
	profile.owner = runtime;
	runtime_emit_startup(runtime, "startup.models", "begin",
			     "Preparing models...");
	profile.logger = runtime->options.logger;
	profile.config = &ctx->config;
	profile.tools = &ctx->tools;
	profile.models = &models;
	profile.workdir = ctx->workdir;
	profile.event_cb = runtime->options.event_cb;
	profile.event_user_data = runtime->options.event_user_data;
	ctx->logger = runtime->options.logger;
	ctx->tools.logger = ctx->logger;
	ctx->usage_sink.callback = runtime_record_usage;
	ctx->usage_sink.user_data = runtime;
	profile.usage_sink = &ctx->usage_sink;
	profile.process_replica = runtime->options.process_replica;
	profile.hitl_cb = runtime->options.hitl_cb;
	profile.hitl_user_data = runtime->options.hitl_user_data;
	rc = runtime_bootstrap_models(&profile);
	if (rc != 0)
		return rc;
	runtime_context_update_models(ctx, &models);
	if (runtime->options.after_models_cb) {
		rc = runtime->options.after_models_cb(ctx->react,
					      runtime->options.after_models_user_data);
		if (rc != 0)
			return rc;
	}

	ctx->skills = runtime->options.allocate_skill_registry
		? NULL : &ctx->skill_storage;
	memset(&profile, 0, sizeof(profile));
	profile.owner = runtime;
	profile.logger = runtime->options.logger;
	profile.config = &ctx->config;
	profile.db = &ctx->database;
	profile.tools = &ctx->tools;
	profile.tool_context = &ctx->tctx;
	profile.skills = &ctx->skills;
	profile.plans = &ctx->plans;
	profile.models = &models;
	profile.workdir = ctx->workdir;
	profile.config_path = ctx->config_path;
	profile.ask_user_cb = runtime->options.ask_user_cb;
	profile.ask_user_user_data = runtime->options.ask_user_user_data;
	profile.operation_approval_cb = runtime->options.operation_approval_cb;
	profile.operation_approval_user_data =
		runtime->options.operation_approval_user_data;
	profile.platform_tools_cb = runtime->options.platform_tools_cb;
	profile.platform_tools_user_data = runtime->options.platform_tools_user_data;
	profile.task_events = runtime->options.task_events;
	profile.img_annotate_pause_cb = runtime->options.img_annotate_pause_cb;
	profile.img_annotate_resume_cb = runtime->options.img_annotate_resume_cb;
	profile.img_annotate_user_data = runtime->options.img_annotate_user_data;
	profile.enable_exec = runtime->options.enable_exec;
	profile.enable_apply_patch = runtime->options.enable_apply_patch;
	profile.enable_config_validate = runtime->options.enable_config_validate;
	profile.enable_img_annotate = runtime->options.enable_img_annotate;
	profile.enable_shell_exts = runtime->options.enable_shell_exts;
	profile.allocate_skill_registry = runtime->options.allocate_skill_registry;
	runtime_emit_startup(runtime, "startup.tools", "begin",
			     "Loading tools and skills...");
	rc = runtime_bootstrap_tools(&profile);
	if (rc == 0)
		rc = runtime_approval_init(runtime);
	ctx->hooks.permissions = ctx->tctx;
	if (rc == 0)
		rc = runtime_jobs_init(runtime);
	if (rc != 0)
		return rc;
	if (runtime->options.enable_shell_exts) {
		rc = runtime_extensions_load(ctx, runtime->options.front_name);
		if (rc != 0)
			return rc;
	}

	if (runtime->options.enable_multi_agent) {
		memset(&profile, 0, sizeof(profile));
		profile.owner = runtime;
		profile.logger = runtime->options.logger;
		profile.config = &ctx->config;
		profile.db = &ctx->database;
		profile.tools = &ctx->tools;
		profile.models = &models;
		profile.event_cb = runtime->options.event_cb;
		profile.event_user_data = runtime->options.event_user_data;
		profile.enable_multi_agent = 1;
		rc = runtime_bootstrap_agents(&profile, &ctx->agents);
		if (rc != 0)
			return rc;
	}

	runtime_emit_startup(runtime, "startup.mcp", "begin",
			     "Connecting services...");
	if (runtime->client_parent) {
		rc = runtime_mcp_sync_tools(runtime);
		if (rc != 0)
			return rc;
	} else {
		(void)runtime_mcp_init_from_config_controlled(
			runtime->options.logger, &ctx->mcp, &ctx->config.mcp, &ctx->tools,
			runtime->options.auto_connect_mcp &&
				!runtime->options.background_connect_mcp,
			runtime->options.event_cb, runtime->options.event_user_data,
			runtime->startup_interrupt_check, runtime->startup_interrupt_user_data);
		for (int i = 0; i < ctx->mcp.count; i++) {
			ctx->mcp.servers[i]->shutdown_cancel = &runtime->mcp_shutdown;
			ctx->mcp.servers[i]->catalog_cancelled = &ctx->react->cancelled;
		}
	}

	runtime_bootstrap_tool_flags(&ctx->tools, &ctx->config);
	runtime_emit_startup(runtime, "startup.mcp", "end",
			     "Services configured");
	runtime_context_configure_engine(ctx);
	ctx->memory_options = runtime_context_memory_options_borrow(ctx);
	ctx->memory_options.worker = memory_worker_create(runtime ? runtime->options.logger : NULL);
	if (!ctx->memory_options.worker)
		return NB_ERR_NOMEM;
	ctx->engine.memory_options = &ctx->memory_options;
	ctx->engine.prepare_turn = runtime_prepare_turn;
	ctx->engine.finish_turn = runtime_finish_turn;
	ctx->engine.drain_turn = runtime_drain_turn;
	ctx->engine.user_data = runtime;
	ctx->engine.background_cb = runtime_emit_background;
	ctx->engine.background_user_data = runtime;

	session_name = runtime->options.default_session;
	if (!session_name || !session_name[0])
		session_name = ctx->config.general.default_session;
	runtime_emit_startup(runtime, "startup.session", "begin",
		runtime->options.create_new_session ?
		"Waiting for your first message..." :
		"Restoring your session...");
	if (runtime->startup_session_preselected) {
		/* Resolved before tool bootstrap so the session workdir is honored. */
	} else if (runtime->options.create_new_session) {
		memset(&ctx->current_session, 0,
		       sizeof(ctx->current_session));
	} else if (runtime->options.restore_recent_session) {
		struct session *sessions = NULL;
		int count = 0;
		rc = session_list(&ctx->database, &sessions, &count, 1, NULL);
		if (rc == 0 && count > 0) {
			ctx->current_session = sessions[0];
			free(sessions);
			(void)session_update_model(&ctx->database,
				ctx->current_session.id, ctx->config.models.text.model);
		} else {
			free(sessions);
			rc = runtime_session_get_or_create(&ctx->engine, session_name,
				ctx->config.models.text.model, &ctx->current_session, NULL);
			if (rc != 0)
				return rc;
		}
	} else {
		rc = runtime_session_get_or_create(&ctx->engine, session_name,
			ctx->config.models.text.model, &ctx->current_session, NULL);
		if (rc != 0)
			return rc;
	}
	if (ctx->current_session.id > 0) {
		(void)session_ensure_display_id(&ctx->database,
						&ctx->current_session);
		runtime_context_select_plan_session(ctx, ctx->current_session.id);
		(void)runtime_context_update_tool_runtime_context(ctx,
							ctx->current_session.id);
	}
	{
		char session_id[32] = "";
		struct runtime_models dynamic_models = runtime_context_models_borrow(ctx);

		if (ctx->current_session.id > 0) {
			snprintf(session_id, sizeof(session_id), "%lld",
				 (long long)ctx->current_session.id);
		}
		memset(&profile, 0, sizeof(profile));
		profile.logger = runtime->options.logger;
		profile.config = &ctx->config;
		profile.tools = &ctx->tools;
		profile.tool_context = &ctx->tctx;
		profile.models = &dynamic_models;
		(void)runtime_bootstrap_dynamic_tools(&profile, session_id);
	}
	/* Opening a session defers model replay and repair until its first turn. */
	return 0;
}

int runtime_open(const struct runtime_options *options, struct runtime **out)
{
	return runtime_open_controlled(NULL, options, NULL, NULL, out);
}

int runtime_open_controlled(struct runtime *parent, const struct runtime_options *options,
	int (*interrupt_check)(void *), void *interrupt_user_data, struct runtime **out)
{
	struct runtime *runtime;
	int rc;
	struct config_file_error error = {0};

	if (!options || !out)
		return NB_ERR_INVAL;
	if (*out)
		return NB_ERR_EXISTS;
	if (options->startup_error)
		memset(options->startup_error, 0, sizeof(*options->startup_error));
	runtime = calloc(1, sizeof(*runtime));
	if (!runtime)
		return NB_ERR_NOMEM;

	nb_cancel_init(&runtime->mcp_shutdown);
	runtime->options = *options;
	runtime->client_parent = parent;
	runtime->startup_interrupt_check = interrupt_check;
	runtime->startup_interrupt_user_data = interrupt_user_data;
	if (options->task_events) {
		runtime->task_events = *options->task_events;
		runtime->options.task_events = &runtime->task_events;
	} else if (options->event_cb) {
		runtime->task_events.cb = options->event_cb;
		runtime->task_events.user_data = options->event_user_data;
		runtime->options.task_events = &runtime->task_events;
	}
	runtime_context_init_empty(&runtime->context);
	runtime_emit_startup(runtime, "startup.begin", "begin",
			     "Morph startup started");
	runtime_emit_startup(runtime, "startup.config", "begin",
			     "Reading configuration...");
	runtime->context.concurrency = parent ? parent->context.concurrency : options->concurrency;
	rc = runtime_context_init_lock(&runtime->context);
	if (rc == NB_OK && !runtime->context.concurrency)
		rc = tool_concurrency_open(&runtime->context.concurrency);

	if (rc == 0)
		rc = runtime_clients_init(runtime);
	if (rc == 0)
		rc = runtime_checkpoints_init(runtime);
	if (rc == 0)
		rc = runtime_load_config(runtime, &error);
	if (rc == 0) {
		runtime_emit_startup(runtime, "startup.database", "begin",
				     "Opening workspace...");
		rc = runtime_open_database(runtime);
	}
	if (rc == 0)
		rc = runtime_resolve_startup_session(runtime);
	if (rc == 0)
		rc = runtime_set_workdir(runtime);
	if (rc == 0)
		rc = runtime_start_components(runtime);
	if (rc == 0 && interrupt_check && interrupt_check(interrupt_user_data))
		rc = NB_ERR_INTERRUPTED;
	if (rc == 0 && !runtime->options.process_replica && runtime->options.workdir &&
	    runtime->options.workdir[0] &&
	    runtime->context.current_session.id > 0 &&
	    strcmp(runtime->context.current_session.workdir, runtime->context.workdir) != 0) {
		(void)session_update_workdir(&runtime->context.database,
					     runtime->context.current_session.id,
					     runtime->context.workdir);
		(void)nb_str_copy_to(
			nb_str_from_parts(
				runtime->context.workdir,
				nb_utf8_clamp_bytes(
					runtime->context.workdir,
					sizeof(runtime->context.current_session.workdir) - 1)),
			runtime->context.current_session.workdir,
			(sizeof(runtime->context.current_session.workdir) - 1) + 1);
		runtime->context.current_session.workdir[
			sizeof(runtime->context.current_session.workdir) - 1] = '\0';
	}
	if (rc == 0) {
		rc = hook_manager_init(&runtime->context.hooks,
			&runtime->context.database, &runtime->context.config,
			runtime->context.config_path, runtime->context.workdir);
		if (rc != 0)
			error = runtime->context.hooks.error;
	}
	if (rc == 0 && db_backend(&runtime->context.database) == DB_BACKEND_SQLITE) {
		char source[PATH_MAX];
		int cleanup_rc;

		rc = runtime_sync_source_directory(runtime, NULL, source);
		if (rc == 0) {
			cleanup_rc = morph_sync_finalize_db_replacements(
				runtime ? runtime->options.logger : NULL, source);
			if (cleanup_rc != 0) {
				nb_log_write(runtime ? runtime->options.logger : NULL, NB_LOG_WARN,
					     "database restore cleanup deferred: %s",
					     nb_err_str(morph_error_descriptions(),
							MORPH_ERROR_COUNT, cleanup_rc));
			}
		}
	}
	if (rc != 0) {
		cJSON *data = cJSON_CreateObject();

		if (options->startup_error)
			*options->startup_error = error;
		if (data) {
			cJSON_AddNumberToObject(data, "error_code", rc);
			if (error.file[0]) {
				cJSON_AddStringToObject(data, "file", error.file);
				cJSON_AddNumberToObject(data, "line", error.detail.line);
				cJSON_AddNumberToObject(data, "column", error.detail.column);
				cJSON_AddStringToObject(data, "key", error.detail.path);
			}
		}
		(void)morph_event_emit_simple(
			options->event_cb, options->event_user_data, MORPH_EVENT_STARTUP,
			"startup.failed", "failed",
			error.detail.message[0]
				? error.detail.message
				: nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc),
			data);
		cJSON_Delete(data);
		runtime_close(runtime);
		return rc;
	}
	{
		cJSON *hooks = hook_manager_list(&runtime->context.hooks);
		const cJSON *row;
		int pending = 0;
		cJSON_ArrayForEach(row, hooks) {
			const cJSON *state = cJSON_GetObjectItem(row, "state");
			if (cJSON_IsString(state) && strcmp(state->valuestring, "trusted") != 0 &&
			    strcmp(state->valuestring, "off") != 0 && strcmp(state->valuestring, "disabled") != 0)
				pending++;
		}
		if (pending)
			runtime_emit_startup(runtime, "startup.hooks", "ready",
				"Hooks need review or are unsupported; inspect /hooks");
		cJSON_Delete(hooks);
	}
	runtime_emit_startup(runtime, "startup.ready", "ready",
			     "Morph is ready");
	if (!runtime->client_parent && runtime->options.auto_connect_mcp &&
	    runtime->options.background_connect_mcp)
		(void)runtime_mcp_background_start(runtime);
	*out = runtime;
	return 0;
}

void runtime_close(struct runtime *runtime)
{
	struct runtime_shutdown_resources cleanup;

	if (!runtime)
		return;
	nb_cancel_request(&runtime->mcp_shutdown);

	bool owns_concurrency = !runtime->client_parent && !runtime->options.concurrency;
	if (owns_concurrency)
		tool_concurrency_stop(runtime->context.concurrency);

	runtime_clients_shutdown(runtime);

	if (runtime->context.execution_lock_ready) {
		nb_mutex_lock(runtime->context.agent_interaction_lock);
		runtime->context.agent_phase = RUNTIME_AGENTS_CLOSING;
		agent_control_set_interactions_blocked(runtime->context.agents, 1);
		agent_control_cancel(runtime->context.agents);
		nb_mutex_unlock(runtime->context.agent_interaction_lock);
	}
	runtime_mcp_background_stop(runtime);
	runtime_task_worker_stop(&runtime->task_worker);
	runtime_sync_stop_instance(runtime);
	if (runtime->context.execution_lock_ready)
		nb_mutex_lock(runtime->context.execution_lock);
	agent_control_join(runtime->context.agents);
	runtime_title_stop(runtime);
	runtime_recap_stop(runtime);
	if (runtime->context.hooks.ready && runtime->context.hooks.session_id) {
		cJSON *input = cJSON_CreateObject(), *output = NULL;
		cJSON_AddStringToObject(input, "reason", "other");
		runtime->context.hooks.remaining_ms = 1000;
		runtime->context.hooks.event_cb = runtime->options.event_cb;
		runtime->context.hooks.event_user = runtime->options.event_user_data;
		runtime->context.hooks.cancelled = NULL;
		runtime->context.hooks.cancel_token = NULL;
		(void)hook_manager_dispatch(&runtime->context.hooks,
			"SessionEnd", input, &output);
		cJSON_Delete(input);
		cJSON_Delete(output);
	}
	hook_manager_cleanup(&runtime->context.hooks);
	cleanup = runtime_context_shutdown_resources(&runtime->context,
						     runtime->options.allocate_skill_registry);
	cleanup.jobs_owner = &runtime->jobs_owner;
	runtime_bootstrap_cleanup(&cleanup);
	runtime_jobs_cleanup(runtime);
	runtime_checkpoints_cleanup(runtime);
	if (runtime->context.execution_lock_ready)
		nb_mutex_unlock(runtime->context.execution_lock);
	runtime_context_cleanup_lock(&runtime->context);
	if (owns_concurrency)
		tool_concurrency_free(runtime->context.concurrency);

	free(runtime);
}

int runtime_execute_turn(struct runtime *runtime,
			 const struct runtime_request *request,
			 struct runtime_result *result)

{
	nb_buf turn_id_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int turn_id_status = NB_OK;

	struct runtime_request effective;
	char turn_id[64];

	if (!runtime)
		return NB_ERR_INVAL;
	if (!request)
		return NB_ERR_INVAL;
	effective = *request;
	if (!effective.turn_id || !effective.turn_id[0]) {
		int rc = ((turn_id_status = ((16) == 0 || (16) > 16 ? NB_ERR_INVAL
					     : !(nb_buf_clear(&turn_id_buffer),
						 nb_buf_append_cstr(&turn_id_buffer, "turn_"))
						     ? NB_ERR_NOMEM
						     : nb_random_hex(&turn_id_buffer, 16, NULL))) !=
					  NB_OK
				  ? turn_id_status
			  : (turn_id_status = nb_str_copy_to(nb_buf_str(&turn_id_buffer), turn_id,
							     sizeof(turn_id))) == NB_ERR_RANGE
				  ? NB_ERR_NO_SPACE
				  : turn_id_status);

		if (rc != 0)
			return rc;
		effective.turn_id = turn_id;
	}
	if (effective.session_id <= 0 &&
	    runtime->context.current_session.id <= 0) {
		int rc = runtime_ensure_current_session(runtime);

		if (rc != 0)
			return rc;
	}
	if (effective.session_id <= 0)
		effective.session_id = runtime->context.current_session.id;
	if (!effective.memory_options)
		effective.memory_options = &runtime->context.memory_options;
	return runtime_execute(&runtime->context.engine, &effective, result);
}

void runtime_cancel_turn(struct runtime *runtime)
{
	if (runtime) {
		runtime_cancel(&runtime->context.engine);
		agent_control_cancel(runtime->context.agents);
	}
}

void runtime_interrupt_background_wait(struct runtime *runtime)
{
	if (!runtime)
		return;
	struct react_context *react =
		runtime_engine_active_react_borrow(&runtime->context.engine);

	if (react)
		react_interrupt_background_wait(react);
}

void runtime_record_usage(const struct model_usage *usage, void *user_data)
{
	struct runtime *runtime = user_data;
	char session_id[64];

	if (!runtime || !usage || !runtime_model_usage_is_billable(usage))
		return;
	runtime_context_credit_session_key(&runtime->context, session_id,
					   sizeof(session_id));
	(void)runtime_record_model_usage_for_user(
		&runtime->context.database, &runtime->context.config,
		runtime->context.turn_scope.user_id[0]
			? runtime->context.turn_scope.user_id : "local",
		session_id, usage);
	if (runtime->options.usage_observer)
		runtime->options.usage_observer(usage,
						runtime->options.usage_observer_user_data);
}

int runtime_prepare_turn(void *user_data, const struct runtime_request *request)
{
	struct runtime *runtime = user_data;
	struct runtime_context *context = &runtime->context;
	/* Keep human interaction routing open while shared MCP calls finish. */
	if (!runtime->client_parent && !nb_atomic_int_load(&context->react->cancelled)) {
		for (int i = 0; i < context->mcp.count; i++)
			context->mcp.servers[i]->refreshing_catalog = 1;

		int refresh = mcp_refresh_catalog(&context->mcp, &context->tools);
		for (int i = 0; i < context->mcp.count; i++)
			context->mcp.servers[i]->refreshing_catalog = 0;

		if (refresh == NB_ERR_CANCELLED)
			return refresh;

		if (refresh == 0)
			runtime_bootstrap_tool_flags(&context->tools, &context->config);
		else
			nb_log_write(runtime->options.logger, NB_LOG_WARN,
				     "mcp: catalog refresh deferred after error %d", refresh);
	}

	nb_mutex_lock(context->agent_interaction_lock);
	if (context->agent_phase == RUNTIME_AGENTS_CLOSING) {
		nb_mutex_unlock(context->agent_interaction_lock);
		return NB_ERR_CANCELLED;
	}
	context->agent_phase = RUNTIME_AGENTS_RUNNING;
	agent_control_set_interactions_blocked(context->agents, 1);
	int rc = runtime_mcp_sync_tools(runtime);
	if (rc == 0)
		rc = runtime_context_prepare_turn(context, request, user_data);

	if (rc == 0) {
		if (request->session_id == context->current_session.id) {
			context->agent_actor_session_id = request->session_id;
			context->agent_restrict_memory_to_user = request->restrict_memory_to_user;
			snprintf(context->agent_user_id, sizeof(context->agent_user_id), "%s",
				 request->user_id && *request->user_id ? request->user_id
								       : "local");
			runtime_context_credit_session_key(
				context, context->agent_credit_session_id,
				sizeof(context->agent_credit_session_id));
		}
		agent_control_set_interactions_blocked(context->agents, 0);
	}
	nb_mutex_unlock(context->agent_interaction_lock);

	if (rc == 0)
		rc = runtime_checkpoint_begin_turn(runtime, request);
	if (rc == 0)
		runtime_recap_invalidate(runtime);
	if (rc == 0 && request->generate_session_title) {
		int title_rc = runtime_title_start(runtime, request);

		if (title_rc != 0)
			nb_log_write(runtime ? runtime->options.logger : NULL, NB_LOG_DEBUG,
				     "session title skipped: %s",
				     nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT,
						title_rc));
	}
	return rc;
}

void runtime_drain_turn(void *user_data)
{
	struct runtime_context *context = &((struct runtime *)user_data)->context;
	nb_mutex_lock(context->agent_interaction_lock);
	if (context->agent_phase != RUNTIME_AGENTS_CLOSING)
		context->agent_phase = RUNTIME_AGENTS_FINISHING;
	nb_mutex_unlock(context->agent_interaction_lock);
}

int runtime_agent_actor_begin(struct runtime *runtime, struct runtime_agent_actor *actor)
{
	if (!runtime || !actor || !runtime->context.execution_lock_ready)
		return NB_ERR_INVAL;
	struct runtime_context *context = &runtime->context;
	nb_mutex_lock(context->agent_interaction_lock);
	if (context->agent_phase == RUNTIME_AGENTS_CLOSING) {
		nb_mutex_unlock(context->agent_interaction_lock);
		return NB_ERR_CANCELLED;
	}
	int active = context->agent_phase == RUNTIME_AGENTS_RUNNING ||
		     context->agent_phase == RUNTIME_AGENTS_FINISHING;
	int64_t session_id =
		active ? context->turn_scope.memory_session_id : context->current_session.id;
	if (session_id <= 0) {
		nb_mutex_unlock(context->agent_interaction_lock);
		return NB_ERR_STALE;
	}
	if (context->agents) {
		int rc = agent_control_set_parent_session(context->agents, session_id);
		if (rc != 0) {
			nb_mutex_unlock(context->agent_interaction_lock);
			return rc;
		}
	}
	int cached = session_id == context->agent_actor_session_id && session_id > 0;
	const char *user = active   ? context->turn_scope.user_id
			   : cached ? context->agent_user_id
				    : "local";
	snprintf(actor->user_id, sizeof(actor->user_id), "%s", user && *user ? user : "local");
	const char *credit = active   ? context->turn_scope.credit_session_id
			     : cached ? context->agent_credit_session_id
			     : context->current_session.display_id[0]
				     ? context->current_session.display_id
				     : context->current_session.name;
	credit = credit && *credit ? credit : "local";
	(void)nb_str_copy_to(
		nb_str_from_parts(
			credit, nb_utf8_clamp_bytes(credit, sizeof(actor->credit_session_id) - 1)),
		actor->credit_session_id, sizeof(actor->credit_session_id));
	actor->context = (struct tool_runtime_context){
		.mutation_begin = context->mutation_begin,
		.mutation_user_data = context->mutation_user_data,
		.agents = context->agents,
		.permission_context = context->tctx,
		.agent_id = "/root",
		.workdir = context->workdir,
		.db = &context->database,
		.config = &context->config,
		.memory_session_id = session_id,
		.user_id = actor->user_id,
		.credit_session_id = actor->credit_session_id,
		.restrict_memory_to_user =
			active	 ? context->react->tool_runtime.restrict_memory_to_user
			: cached ? context->agent_restrict_memory_to_user
				 : 0,
	};
	tool_concurrency_bind(&actor->context, context->concurrency);
	actor->context.http.logger = context->logger;
	return 0;
}

void runtime_agent_actor_end(struct runtime *runtime)
{
	if (runtime)
		nb_mutex_unlock(runtime->context.agent_interaction_lock);
}

int runtime_agent_session_begin(struct runtime *runtime)
{
	if (!runtime)
		return NB_ERR_INVAL;
	struct runtime_context *context = &runtime->context;
	nb_mutex_lock(context->agent_interaction_lock);
	int rc = context->agent_phase == RUNTIME_AGENTS_CLOSING ? NB_ERR_CANCELLED
		 : agent_control_active(context->agents, 0)	? NB_ERR_BUSY
								: 0;
	if (rc != 0)
		nb_mutex_unlock(context->agent_interaction_lock);
	return rc;
}

void runtime_finish_turn(void *user_data, const struct runtime_request *request,
			 const struct runtime_result *result)
{
	(void)request;
	(void)result;
	runtime_checkpoint_end_turn(user_data);
	struct runtime_context *context = &((struct runtime *)user_data)->context;
	nb_mutex_lock(context->agent_interaction_lock);
	runtime_context_finish_turn(context);
	if (context->agent_phase != RUNTIME_AGENTS_CLOSING)
		context->agent_phase = RUNTIME_AGENTS_IDLE;
	nb_mutex_unlock(context->agent_interaction_lock);
}

const struct config *runtime_config_borrow(const struct runtime *runtime)
{
	return runtime ? &runtime->context.config : NULL;
}

const char *runtime_workdir_borrow(const struct runtime *runtime)
{
	return runtime ? runtime->context.workdir : NULL;
}

const char *runtime_config_path_borrow(const struct runtime *runtime)
{
	return runtime ? runtime->context.config_path : NULL;
}
