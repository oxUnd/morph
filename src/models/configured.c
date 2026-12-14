#include "models/configured.h"
#include "models/llm.h"
#include "models/llm/adapter.h"
#include "models/image_gen.h"
#include "models/video_gen.h"
#include "models/audio_gen.h"
#include "config/config.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <stdlib.h>
#include <string.h>

void model_owner_cleanup(struct model **owner)
{
	model_destroy(*owner);
	*owner = NULL;
}

int model_configured_create(struct nb_log *logger, const char *type,
			    const struct config_model_entry *entry, struct model **out)
{
	if (!entry || !type || !out)
		return NB_ERR_INVAL;

	if (*out)
		return NB_ERR_EXISTS;

	int text = !strcmp(type, "text") || !strcmp(type, "vision");
	if (!text && strcmp(type, "image") && strcmp(type, "video") && strcmp(type, "audio"))
		return NB_ERR_INVAL;

	if (strlen(entry->provider) >= sizeof(((struct model *)0)->provider))
		return NB_ERR_NAME_TOO_LONG;

	if (text && entry->adapter[0] && strcmp(entry->adapter, "openai-responses") &&
	    strcmp(entry->adapter, "openai-chat-compatible") && strcmp(entry->adapter, "deepseek"))
		return NB_ERR_UNSUPPORTED;

	if (entry->model[0] && ((!strcmp(type, "image") &&
	     !image_gen_adapter_supported(entry->provider, entry->adapter)) ||
	    (!strcmp(type, "video") &&
	     !video_gen_adapter_supported(entry->provider, entry->adapter)) ||
	    (!strcmp(type, "audio") &&
	     !audio_gen_adapter_supported(entry->provider, entry->adapter))))
		return NB_ERR_UNSUPPORTED;

	if (entry->context_limit > 0 && entry->max_tokens > entry->context_limit && text)
		return NB_ERR_INVAL;

	const char *key = entry->api_key[0] ? entry->api_key :
		entry->api_key_env[0] ? getenv(entry->api_key_env) : "";
	struct model *model NB_CLEANUP(model_owner_cleanup) =
		model_llm_create(logger, entry->provider, entry->model,
			entry->api_base[0] ? entry->api_base : NULL, key ? key : "");
	if (!model)
		return NB_ERR_NOMEM;

	if (entry->adapter[0] || !text)
		memcpy(model->adapter, entry->adapter, sizeof(model->adapter));

	if (!text)
		memcpy(model->api_base, entry->api_base, sizeof(model->api_base));

	memcpy(model->extra_body_json, entry->extra_body_json, sizeof(model->extra_body_json));
	model->timeout_seconds = entry->timeout_seconds;
	model->retry_count = entry->retry_count;
	model->connect_timeout_seconds = entry->connect_timeout_seconds;
	model->references = entry->references;
	model->idle_timeout_seconds = entry->idle_timeout_seconds;
	model->poll_interval_seconds = entry->poll_interval_seconds;
	model->poll_idle_timeout_seconds = entry->poll_idle_timeout_seconds;
	model->poll_timeout_seconds = entry->poll_timeout_seconds;
	if (entry->context_limit > 0)
		model->context_limit = entry->context_limit;

	if (entry->max_tokens > 0)
		model->max_tokens = entry->max_tokens;

	if (text && !llm_adapter_borrow(model))
		return NB_ERR_UNSUPPORTED;

	*out = model;
	model = NULL;
	return NB_OK;
}
