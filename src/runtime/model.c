#include "models/image_gen.h"
#include "runtime/model.h"

#include <stdlib.h>
#include "runtime/runtime_internal.h"
#include "agent/agent_control.h"
#include "config/edit.h"
#include "config/models.h"
#include "models/configured.h"
#include "models/generation_controls.h"
#include "agent/tokenizer.h"
#include "persistence/orm/runtime_store.h"
#include "persistence/orm/session.h"
#include <nb/cleanup.h>
#include <nb/file.h>
#include "cJSON.h"
#include "errors.h"
#include "credits.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

static int model_catalog_entry(const struct config *config, const char *type,
	const char *key, cJSON *list)
{
	struct config_model_entry entry = {0};
	int rc = config_model_resolve(config, type, key, &entry);
	if (rc != NB_OK)
		return rc;

	struct credit_event usage = {
		.kind = type, .provider = entry.provider, .model = entry.model,
		.image_units = !strcmp(type, "image") ? 1 : 0,
		.video_seconds = !strcmp(type, "video") ? 1 : 0,
	};
	struct credit_charge charge = {0};
	int estimate_rc = credit_calculate(&config->credits, &usage, &charge);
	int quoted = estimate_rc == NB_OK && charge.price_configured &&
		(!strcmp(type, "image") || !strcmp(type, "video"));
	int seed = !strcmp(type, "image") &&
		image_gen_supports_seed(entry.provider,
			entry.adapter, entry.model);
	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *controls NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = model_generation_controls_with_options(type, entry.provider, entry.adapter,
		entry.model, &entry.references, &controls);
	if (rc != NB_OK)
		return rc;

	if (!item || !cJSON_AddItemToObject(item, "controls", controls))
		return NB_ERR_NOMEM;

	controls = NULL;
	if (!item || !cJSON_AddStringToObject(item, "key", key) ||
	    !cJSON_AddStringToObject(item, "model", entry.model) ||
	    !cJSON_AddStringToObject(item, "provider", entry.provider) ||
	    !cJSON_AddStringToObject(item, "adapter", entry.adapter) ||
	    !cJSON_AddBoolToObject(item, "configured", entry.model[0] != '\0') ||
	    !cJSON_AddBoolToObject(item, "seed", seed) ||
	    !(quoted ? cJSON_AddNumberToObject(item, "estimated_cost", charge.estimated_cost)
		     : cJSON_AddNullToObject(item, "estimated_cost")) ||
	    !(quoted ? cJSON_AddNumberToObject(item, "estimated_credits", (double)charge.credits)
		     : cJSON_AddNullToObject(item, "estimated_credits")) ||
	    !cJSON_AddItemToArray(list, item))
		return NB_ERR_NOMEM;

	item = NULL;
	return NB_OK;
}

int runtime_model_catalog_copy(const struct config *config, cJSON **out)
{
	if (!config || !out || *out)
		return NB_ERR_INVAL;

	cJSON *catalog NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!catalog)
		return NB_ERR_NOMEM;

	for (size_t i = 0; i < CONFIG_MODEL_KIND_COUNT; i++) {
		const char *type = config_model_type_name(i);
		cJSON *list = cJSON_AddArrayToObject(catalog, type);
		cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		int rc = config_model_keys_copy(config, type, &keys);
		if (rc == NB_OK)
			rc = list ? model_catalog_entry(config, type, "", list) : NB_ERR_NOMEM;

		const cJSON *key;
		cJSON_ArrayForEach(key, keys) {
			if (rc == NB_OK)
				rc = model_catalog_entry(config, type,
					cJSON_GetStringValue(key), list);
		}

		if (rc != NB_OK)
			return rc;
	}

	*out = catalog;
	catalog = NULL;
	return NB_OK;
}

static void tokenizer_owner_cleanup(struct tokenizer **owner)
{
	tokenizer_destroy(*owner);
	*owner = NULL;
}

static struct model **runtime_model_slot(struct runtime_context *context, int kind)
{
	switch (kind) {
	case CONFIG_MODEL_TEXT: return &context->llm;
	case CONFIG_MODEL_IMAGE: return &context->img_llm;
	case CONFIG_MODEL_VIDEO: return &context->vid_llm;
	case CONFIG_MODEL_AUDIO: return &context->audio_llm;
	default: return NULL;
	}
}

static struct config_model_entry *runtime_model_config_slot(struct runtime_context *context,
	int kind)
{
	switch (kind) {
	case CONFIG_MODEL_TEXT: return &context->config.models.text;
	case CONFIG_MODEL_IMAGE: return &context->config.models.image;
	case CONFIG_MODEL_VIDEO: return &context->config.models.video;
	case CONFIG_MODEL_AUDIO: return &context->config.models.audio;
	default: return NULL;
	}
}

static int runtime_model_apply_key(struct runtime_context *context, const char *type,
	const char *key, int persist)
{
	int kind = config_model_type_index(type);
	if (!context || kind < 0 || !key || (*key && !config_model_key_valid(key)))
		return NB_ERR_INVAL;

	if (agent_control_active(context->agents, 0))
		return NB_ERR_BUSY;

	struct config_model_entry entry = {0};
	int rc = config_model_resolve(&context->config, type, key, &entry);
	if (rc != NB_OK)
		return rc;

	struct model *selected NB_CLEANUP(model_owner_cleanup) = NULL;
	struct tokenizer *tokenizer NB_CLEANUP(tokenizer_owner_cleanup) = NULL;
	if (entry.model[0] || kind != CONFIG_MODEL_TEXT) {
		rc = model_configured_create(context->logger, type, &entry, &selected);
		if (rc != NB_OK)
			return rc;
	} else if (kind == CONFIG_MODEL_TEXT) {
		return MORPH_ERR_NOT_CONFIGURED;
	}

	if (kind == CONFIG_MODEL_TEXT) {
		tokenizer = tokenizer_create(context->logger, entry.model, selected->context_limit);
		if (!tokenizer)
			return NB_ERR_NOMEM;
	}

	if (persist && context->current_session.id > 0) {
		rc = runtime_store_model_key_put(&context->database, context->current_session.id,
			type, key, kind == CONFIG_MODEL_TEXT ? entry.model : NULL);
		if (rc != NB_OK)
			return rc;
	} else if (kind == CONFIG_MODEL_TEXT && context->current_session.id > 0) {
		rc = session_update_model(&context->database,
			context->current_session.id, entry.model);
		if (rc != NB_OK)
			return rc;
	}

	struct model **slot = runtime_model_slot(context, kind);
	if (selected) {
		selected->request.usage_sink = *slot ? (*slot)->request.usage_sink : &context->usage_sink;
		selected->request.budget_sink = *slot ? (*slot)->request.budget_sink :
			context->llm ? context->llm->request.budget_sink : NULL;
	}

	if (*slot && selected) {
		/* Exchange sole owners; borrowed model addresses remain stable. */
		struct model previous = **slot;
		**slot = *selected;
		*selected = previous;
	} else {
		struct model *previous = *slot;
		*slot = selected;
		selected = previous;
	}

	*runtime_model_config_slot(context, kind) = entry;
	memcpy(context->model_keys[kind], key, strlen(key) + 1);
	context->unavailable_model_keys &= ~(1u << (unsigned)kind);
	if (kind == CONFIG_MODEL_TEXT) {
		/* The controller and ReAct retain the tokenizer address while idle. */
		struct tokenizer previous = *context->tokenizer;
		*context->tokenizer = *tokenizer;
		*tokenizer = previous;
		_Static_assert(sizeof(context->current_session.model) >= sizeof(entry.model),
			"Sessions must hold the full configured model ID");
		memcpy(context->current_session.model, entry.model, strlen(entry.model) + 1);
		context->react->compress.max_context_tokens = context->tokenizer->context_limit;
		agent_control_set_context_limit(context->agents, context->tokenizer->context_limit);
	}

	context->react->tool_models = (struct tool_runtime_models){
		.text = context->llm, .vision = context->vision_llm, .image = context->img_llm,
		.video = context->vid_llm, .audio = context->audio_llm,
	};
	return NB_OK;
}

int runtime_model_select_key(struct runtime *runtime, const char *type, const char *key)
{
	if (!runtime || runtime->context.current_session.id <= 0)
		return NB_ERR_INVAL;

	return runtime_model_apply_key(&runtime->context, type, key, 1);
}

int runtime_model_restore_context(struct runtime_context *context)
{
	if (!context || context->current_session.id <= 0 || !context->react)
		return NB_ERR_INVAL;

	if (context->model_keys_session == context->current_session.id)
		return NB_OK;

	if (!context->model_choices_ready) {
		int rc = runtime_store_init(&context->database);
		if (rc != NB_OK)
			return rc;

		context->model_choices_ready = 1;
	}

	for (size_t i = 0; i < CONFIG_MODEL_KIND_COUNT; i++) {
		char key[CONFIG_MODEL_KEY_MAX] = {0};
		int rc = runtime_store_model_key_copy(&context->database,
			context->current_session.id, config_model_type_name(i), key, sizeof(key));
		if (rc == NB_ERR_NO_DATA) {
			if (!context->model_keys[i][0] &&
			    !(context->unavailable_model_keys & (1u << i)))
				continue;

			rc = NB_OK;
		}

		if (rc != NB_OK)
			return rc;

		rc = runtime_model_apply_key(context, config_model_type_name(i), key, 0);
		if (rc == NB_ERR_NOT_FOUND || rc == NB_ERR_UNSUPPORTED || rc == MORPH_ERR_CONFIG) {
			memcpy(context->model_keys[i], key, strlen(key) + 1);
			context->unavailable_model_keys |= 1u << (unsigned)i;
		} else if (rc != NB_OK) {
			return rc;
		}
	}

	context->model_keys_session = context->current_session.id;
	return NB_OK;
}

int runtime_model_restore_keys(struct runtime *runtime)
{
	return runtime ? runtime_model_restore_context(&runtime->context) : NB_ERR_INVAL;
}

static void model_lock_cleanup(nb_file_lock **lock)
{
	nb_file_lock_release(*lock);
	*lock = NULL;
}

static int model_save_mode(struct runtime *runtime, int ultra)
{
	nb_buf config_contents_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	const char *path = runtime->context.config_path;
	if (!*path)
		return NB_ERR_NOT_FOUND;
	nb_buf lock_path NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = (nb_buf_init(&lock_path),
		  nb_buf_reserve(&lock_path, strlen(path) + 6) ? 0 : NB_ERR_NOMEM);
	if (rc == 0)
		rc = (nb_buf_printf(&lock_path, "%s.lock", path) ? 0 : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;
	nb_file_lock *lock NB_CLEANUP(model_lock_cleanup) = NULL;
	rc = nb_file_lock_acquire(nb_buf_cstr(&lock_path), true, false, &lock, NULL);
	if (rc != NB_OK)
		return rc;
	rc = nb_file_read_all(path, &config_contents_buffer, 0, NULL);
	if (rc != NB_OK)
		return rc;
	char *after NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = config_text_merge_copy(nb_buf_cstr(&config_contents_buffer),
				    ultra ? "[agents]\nmulti_agent_mode = \"proactive\"\n"
					  : "[agents]\nmulti_agent_mode = \"explicit\"\n",
				    &after);
	struct config_validation_error error = {0};
	if (rc == 0)
		rc = config_validate_text(after, &error);
	if (rc == 0)
		rc = nb_file_write_all_atomic(
			path, after, strlen(after),
			&(nb_file_write_options){.new_file_mode = 0600, .sync_dir = true}, NULL);
	return rc;
}

int runtime_model_get_ultra(struct runtime *runtime, int *ultra)
{
	if (!runtime || !ultra)
		return NB_ERR_INVAL;
	struct runtime_context *ctx = &runtime->context;
	if (nb_mutex_trylock(ctx->execution_lock) != 0)
		return NB_ERR_BUSY;
	*ultra = 0;
	if (ctx->agents && ctx->config.agents.enabled) {
		const char *mode = ctx->config.agents.multi_agent_mode;
		*ultra = !strcmp(mode, "proactive");
		if (!strcmp(mode, "auto")) {
			cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_Parse(ctx->llm ? ctx->llm->extra_body_json : "{}");
			const char *effort = cJSON_GetStringValue(
				cJSON_GetObjectItemCaseSensitive(extra, "reasoning_effort"));
			if (!effort)
				effort = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
					cJSON_GetObjectItemCaseSensitive(extra, "reasoning"),
					"effort"));
			*ultra = effort && !strcmp(effort, "ultra");
		}
	}
	nb_mutex_unlock(ctx->execution_lock);
	return 0;
}

int runtime_model_set_ultra(struct runtime *runtime, int ultra)
{
	if (!runtime || (ultra != 0 && ultra != 1))
		return NB_ERR_INVAL;
	struct runtime_context *ctx = &runtime->context;
	if (nb_mutex_trylock(ctx->execution_lock) != 0)
		return NB_ERR_BUSY;
	int rc = 0;
	if (ultra && (!ctx->agents || !ctx->config.agents.enabled))
		rc = NB_ERR_UNSUPPORTED;
	if (rc == 0 && agent_control_active(ctx->agents, 0))
		rc = NB_ERR_BUSY;
	if (rc == 0)
		rc = model_save_mode(runtime, ultra);
	if (rc == 0) {
		strcpy(ctx->config.agents.multi_agent_mode, ultra ? "proactive" : "explicit");
		agent_control_set_proactive(ctx->agents, ultra);
	}
	nb_mutex_unlock(ctx->execution_lock);
	return rc;
}
