#include "runtime/tool_concurrency.h"
#include "runtime/context_owner.h"
#include "runtime/model.h"
#include <nb/cleanup.h>
#include "errors.h"
#include <nb/log.h>
#include <nb/utf8.h>
#include <stdio.h>

#include "runtime/bootstrap.h"
#include "runtime/turn_scope.h"
#include "agent/tools/skill_activate.h"
#include "mcp/mcp.h"

#include <errno.h>
#include <string.h>

void runtime_context_init_empty(struct runtime_context *ctx)
{
	if (!ctx)
		return;
	memset(ctx, 0, sizeof(*ctx));
}

int runtime_context_init_lock(struct runtime_context *ctx)
{
	int rc;

	if (!ctx)
		return NB_ERR_INVAL;
	rc = ((ctx->execution_lock = nb_mutex_new(0)) ? NB_OK : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;
	rc = ((ctx->tool_registry_lock = nb_mutex_new(0)) ? NB_OK : NB_ERR_NOMEM);
	if (rc != 0) {
		(nb_mutex_free(ctx->execution_lock), ctx->execution_lock = NULL);
		return rc;
	}
	rc = ((ctx->approval_objective_lock = nb_mutex_new(0)) ? NB_OK : NB_ERR_NOMEM);
	if (rc != 0) {
		(nb_mutex_free(ctx->tool_registry_lock), ctx->tool_registry_lock = NULL);
		(nb_mutex_free(ctx->execution_lock), ctx->execution_lock = NULL);
		return rc;
	}
	rc = ((ctx->agent_interaction_lock = nb_mutex_new(0)) ? NB_OK : NB_ERR_NOMEM);
	if (rc != 0) {
		(nb_mutex_free(ctx->approval_objective_lock), ctx->approval_objective_lock = NULL);
		(nb_mutex_free(ctx->tool_registry_lock), ctx->tool_registry_lock = NULL);
		(nb_mutex_free(ctx->execution_lock), ctx->execution_lock = NULL);
		return rc;
	}
	ctx->execution_lock_ready = 1;
	return 0;
}

void runtime_context_cleanup_lock(struct runtime_context *ctx)
{
	if (!ctx || !ctx->execution_lock_ready)
		return;
	nb_charp_cleanup(&ctx->approval_objective);
	(nb_mutex_free(ctx->agent_interaction_lock), ctx->agent_interaction_lock = NULL);
	(nb_mutex_free(ctx->approval_objective_lock), ctx->approval_objective_lock = NULL);
	(nb_mutex_free(ctx->tool_registry_lock), ctx->tool_registry_lock = NULL);
	(nb_mutex_free(ctx->execution_lock), ctx->execution_lock = NULL);
	ctx->execution_lock_ready = 0;
}

void runtime_context_configure_engine(struct runtime_context *ctx)
{
	if (!ctx)
		return;
	runtime_engine_configure(&ctx->engine, &ctx->database, ctx->react, ctx->execution_lock);
	ctx->engine.tool_context = ctx->tctx;
	ctx->engine.config = &ctx->config;
	ctx->engine.hooks = &ctx->hooks;
	ctx->engine.turn_scope = &ctx->turn_scope;
}

struct runtime_models runtime_context_models_borrow(struct runtime_context *ctx)
{
	struct runtime_models models;

	memset(&models, 0, sizeof(models));
	if (!ctx)
		return models;
	models.tokenizer = ctx->tokenizer;
	models.react = ctx->react;
	models.text = ctx->llm;
	models.memory_text = ctx->memory_llm;
	models.vision = ctx->vision_llm;
	models.image = ctx->img_llm;
	models.video = ctx->vid_llm;
	models.audio = ctx->audio_llm;
	return models;
}

void runtime_context_update_models(struct runtime_context *ctx, const struct runtime_models *models)
{
	if (!ctx || !models)
		return;
	ctx->tokenizer = models->tokenizer;
	ctx->react = models->react;
	ctx->llm = models->text;
	ctx->memory_llm = models->memory_text;
	ctx->vision_llm = models->vision;
	ctx->img_llm = models->image;
	ctx->vid_llm = models->video;
	ctx->audio_llm = models->audio;
	if (ctx->react) {
		ctx->react->tool_models = (struct tool_runtime_models){
			.text = models->text,
			.vision = models->vision,
			.image = models->image,
			.video = models->video,
			.audio = models->audio,
		};
	}
}

void runtime_context_select_plan_session(struct runtime_context *ctx, int64_t session_id)
{
	if (!ctx)
		return;
	runtime_plan_session_select(ctx->plan_sessions, RUNTIME_PLAN_SESSION_CACHE_MAX,
				    &ctx->active_plan_session_id, &ctx->plans, session_id);
	if (session_id > 0 && plan_registry_bind(&ctx->plans, &ctx->database, session_id) != 0)
		nb_log_write(ctx ? ctx->logger : NULL, NB_LOG_WARN,
			     "cannot restore session plan checkpoint");
}

void runtime_context_forget_plan_session(struct runtime_context *ctx, int64_t session_id)
{
	if (!ctx)
		return;
	runtime_plan_session_forget(ctx->plan_sessions, RUNTIME_PLAN_SESSION_CACHE_MAX,
				    &ctx->active_plan_session_id, &ctx->plans, session_id);
}

int runtime_context_update_tool_runtime_context(struct runtime_context *ctx, int64_t session_id)
{
	struct tool_runtime_context rt;
	int rc;

	if (!ctx || !ctx->react)
		return NB_ERR_INVAL;
	int model_rc = runtime_model_restore_context(ctx);
	if (model_rc != NB_OK)
		return model_rc;

	if (ctx->agents && session_id > 0) {
		rc = agent_control_set_parent_session(ctx->agents, session_id);
		if (rc != 0)
			return rc;
	}
	rc = runtime_tool_context_for_session(&ctx->database, &ctx->config, &ctx->current_session,
					      session_id, &rt);
	if (rc != 0)
		return rc;
	if (ctx->skills && ctx->active_skill_session_id != session_id) {
		rc = skill_restore_session(ctx->skills, &ctx->database, session_id);
		if (rc != 0)
			return rc;
		ctx->active_skill_session_id = session_id;
	}
	tool_concurrency_bind(&rt, ctx->concurrency);
	rt.checkpoint = ctx->checkpoint;
	rt.mutation_begin = ctx->mutation_begin;
	rt.mutation_user_data = ctx->mutation_user_data;
	rt.append_instructions = mcp_tool_instructions_append;
	react_set_tool_runtime_context(ctx->react, &rt);
	return 0;
}

struct memory_options runtime_context_memory_options_borrow(const struct runtime_context *ctx)
{
	struct memory_options opts = runtime_memory_options_from_config(ctx ? &ctx->config : NULL);

	if (ctx) {
		opts.logger = ctx->logger;
		opts.worker = ctx->memory_options.worker;
		opts.llm = ctx->memory_llm;
	}
	return opts;
}

void runtime_context_credit_session_key(struct runtime_context *ctx, char *buf, size_t buf_size)
{
	if (!buf || buf_size == 0)
		return;
	if (!ctx) {
		buf[0] = '\0';
		return;
	}
	runtime_credit_session_key(&ctx->turn_scope, &ctx->current_session, buf, buf_size);
}

int runtime_context_prepare_turn(struct runtime_context *ctx, const struct runtime_request *request,
				 void *usage_user_data)
{
	struct runtime_turn_scope_context scope;

	if (!ctx || !request || request->session_id <= 0)
		return NB_ERR_INVAL;
	int model_rc = runtime_model_restore_context(ctx);
	if (model_rc != NB_OK)
		return model_rc;

	if (ctx->unavailable_model_keys)
		return NB_ERR_NOT_FOUND;

	const char *objective =
		request->stored_user_input ? request->stored_user_input : request->model_input;
	char *objective_copy NB_CLEANUP(nb_charp_cleanup) = strdup(objective ? objective : "");
	if (!objective_copy)
		return NB_ERR_NOMEM;
	nb_mutex_lock(ctx->approval_objective_lock);
	free(ctx->approval_objective);
	ctx->approval_objective = nb_charp_steal(&objective_copy);
	nb_mutex_unlock(ctx->approval_objective_lock);
	tool_context_reset_denials(ctx->tctx);
	if (ctx->agents) {
		int agent_rc = agent_control_set_parent_session(ctx->agents, request->session_id);
		if (agent_rc != 0)
			return agent_rc;
	}
	if (ctx->skills && ctx->active_skill_session_id != request->session_id) {
		int skill_rc = skill_restore_session(ctx->skills, &ctx->database, request->session_id);
		if (skill_rc != 0)
			return skill_rc;
		ctx->active_skill_session_id = request->session_id;
	}

	int mention_rc = skill_select_mentions(ctx->skills, objective);
	if (mention_rc)
		return mention_rc;

	memset(&scope, 0, sizeof(scope));
	scope.db = &ctx->database;
	scope.config = &ctx->config;
	scope.concurrency = ctx->concurrency;
	scope.tools = &ctx->tools;
	scope.react = ctx->react;
	scope.current_session = &ctx->current_session;
	scope.plan_sessions = ctx->plan_sessions;
	scope.plan_session_count = RUNTIME_PLAN_SESSION_CACHE_MAX;
	scope.active_plan_session_id = &ctx->active_plan_session_id;
	scope.active_plans = &ctx->plans;
	scope.usage_user_data = usage_user_data;
	scope.scope = &ctx->turn_scope;
	scope.checkpoint = &ctx->checkpoint;
	return runtime_turn_scope_begin(&scope, request);
}

void runtime_context_finish_turn(struct runtime_context *ctx)
{
	struct runtime_turn_scope_context scope;

	if (!ctx)
		return;
	memset(&scope, 0, sizeof(scope));
	scope.db = &ctx->database;
	scope.config = &ctx->config;
	scope.tools = &ctx->tools;
	scope.react = ctx->react;
	scope.current_session = &ctx->current_session;
	scope.plan_sessions = ctx->plan_sessions;
	scope.plan_session_count = RUNTIME_PLAN_SESSION_CACHE_MAX;
	scope.active_plan_session_id = &ctx->active_plan_session_id;
	scope.active_plans = &ctx->plans;
	scope.scope = &ctx->turn_scope;
	scope.checkpoint = &ctx->checkpoint;
	runtime_turn_scope_finish(&scope);
	skill_select_mentions(ctx->skills, NULL);
	if (ctx->current_session.id > 0) {
		int rc = runtime_context_update_tool_runtime_context(ctx, ctx->current_session.id);
		if (rc != 0)
			nb_log_write(ctx->logger, NB_LOG_WARN,
				     "cannot restore selected session context: %s",
				     nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
	}
}

struct runtime_shutdown_resources runtime_context_shutdown_resources(struct runtime_context *ctx,
								     int free_skill_registry)
{
	struct runtime_shutdown_resources cleanup;

	memset(&cleanup, 0, sizeof(cleanup));
	if (!ctx)
		return cleanup;
	cleanup.memory_worker = &ctx->memory_options.worker;
	cleanup.db = &ctx->database;
	cleanup.tools = &ctx->tools;
	cleanup.tool_context = &ctx->tctx;
	cleanup.skills = &ctx->skills;
	cleanup.mcp = &ctx->mcp;
	cleanup.agents = &ctx->agents;
	cleanup.react = &ctx->react;
	cleanup.tokenizer = &ctx->tokenizer;
	cleanup.text = &ctx->llm;
	cleanup.memory_text = &ctx->memory_llm;
	cleanup.vision = &ctx->vision_llm;
	cleanup.image = &ctx->img_llm;
	cleanup.video = &ctx->vid_llm;
	cleanup.audio = &ctx->audio_llm;
	cleanup.free_skill_registry = free_skill_registry;
	return cleanup;
}
