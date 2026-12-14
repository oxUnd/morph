#ifndef MORPH_RUNTIME_CONTEXT_OWNER_H
#define MORPH_RUNTIME_CONTEXT_OWNER_H

#include "agent/plan.h"
#include "agent/react.h"
#include "agent/agent_control.h"
#include "agent/tool_context.h"
#include "config/config.h"
#include "config/models.h"
#include "persistence/orm/database.h"
#include "mcp/mcp.h"
#include "models/llm.h"
#include "runtime/bootstrap.h"
#include "runtime/context.h"
#include "runtime/hooks.h"
#include "runtime/engine.h"
#include "runtime/turn_scope.h"
#include "session.h"
#include "skill/skill.h"

#include <limits.h>
#include <nb/thread.h>
#include <stddef.h>

#define RUNTIME_PLAN_SESSION_CACHE_MAX 32

struct nb_log;

enum runtime_agent_phase {
	RUNTIME_AGENTS_IDLE,
	RUNTIME_AGENTS_RUNNING,
	RUNTIME_AGENTS_FINISHING,
	RUNTIME_AGENTS_CLOSING,
};

struct runtime_context {
	struct tool_concurrency *concurrency;
	int (*mutation_begin)(void *user_data, const char *tool);
	void *mutation_user_data;
	char *approval_objective;
	nb_mutex *approval_objective_lock;
	struct nb_log *logger;
	struct model_usage_sink usage_sink;
	struct hook_manager hooks;
	struct config config;
	struct db database;
	struct session current_session;
	struct tool_registry tools;
	struct plan_registry plans;
	struct runtime_plan_session plan_sessions[RUNTIME_PLAN_SESSION_CACHE_MAX];
	int64_t active_plan_session_id;
	int64_t active_skill_session_id;
	struct skill_registry skill_storage;
	struct skill_registry *skills;
	struct react_context *react;
	struct tokenizer *tokenizer;
	struct model *llm;
	struct model *memory_llm;
	struct model *vision_llm;
	struct model *img_llm;
	struct model *vid_llm;
	struct model *audio_llm;
	char model_keys[CONFIG_MODEL_KIND_COUNT][CONFIG_MODEL_KEY_MAX];
	unsigned unavailable_model_keys;
	int64_t model_keys_session;
	int model_choices_ready;
	struct mcp_registry mcp;
	struct tool_context *tctx;
	struct agent_control *agents;
	struct runtime_engine engine;
	struct runtime_turn_scope turn_scope;
	struct tool_checkpoint_context checkpoint;
	struct memory_options memory_options;
	nb_mutex *execution_lock;
	nb_mutex *agent_interaction_lock;
	enum runtime_agent_phase agent_phase;
	int64_t agent_actor_session_id;
	int agent_restrict_memory_to_user;
	char agent_user_id[64];
	char agent_credit_session_id[64];
	nb_mutex *tool_registry_lock;
	int execution_lock_ready;
	char config_path[PATH_MAX];
	char workdir[PATH_MAX];
};

void runtime_context_init_empty(struct runtime_context *ctx);
int runtime_context_init_lock(struct runtime_context *ctx);
void runtime_context_cleanup_lock(struct runtime_context *ctx);
void runtime_context_configure_engine(struct runtime_context *ctx);
struct runtime_models runtime_context_models_borrow(struct runtime_context *ctx);
void runtime_context_update_models(struct runtime_context *ctx,
				   const struct runtime_models *models);
void runtime_context_select_plan_session(struct runtime_context *ctx, int64_t session_id);
void runtime_context_forget_plan_session(struct runtime_context *ctx, int64_t session_id);
int runtime_context_update_tool_runtime_context(struct runtime_context *ctx, int64_t session_id);
struct memory_options runtime_context_memory_options_borrow(const struct runtime_context *ctx);
void runtime_context_credit_session_key(struct runtime_context *ctx, char *buf, size_t buf_size);
int runtime_context_prepare_turn(struct runtime_context *ctx, const struct runtime_request *request,
				 void *usage_user_data);
void runtime_context_finish_turn(struct runtime_context *ctx);
struct runtime_shutdown_resources runtime_context_shutdown_resources(struct runtime_context *ctx,
								     int free_skill_registry);

#endif
