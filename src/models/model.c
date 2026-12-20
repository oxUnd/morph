#include "models/llm.h"
#include "models/llm/internal.h"
#include "models/llm/adapter.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <string.h>
#include <stdlib.h>

static void llm_destroy(struct model *self)
{
	if (self) {
		free(self->api_key_owned);
		free(self);
	}
}

static void llm_owner_cleanup(struct model **owner)
{
	if (!owner)
		return;
	llm_destroy(*owner);
	*owner = NULL;
}

static struct model *llm_owner_steal(struct model **owner)
{
	struct model *model = *owner;

	*owner = NULL;
	return model;
}

struct model *model_llm_create(struct nb_log *logger, const char *provider, const char *model_id,
			       const char *api_base, const char *api_key)
{
	struct model *m NB_CLEANUP(llm_owner_cleanup) = calloc(1, sizeof(*m));
	if (!m)
		return NULL;
	m->request.http.logger = logger;
	const char *name = provider ? provider : "openai";
	const char *id = model_id ? model_id : "gpt-4o";
	const char *base = api_base ? api_base : "https://api.openai.com/v1";
	if (nb_str_copy_to(nb_str_from_cstr(name), m->provider, sizeof(m->provider)) ||
	    nb_str_copy_to(nb_str_from_cstr(llm_adapter_infer(name)), m->adapter,
			   sizeof(m->adapter)) ||
	    nb_str_copy_to(nb_str_from_cstr(id), m->model_id, sizeof(m->model_id)) ||
	    nb_str_copy_to(nb_str_from_cstr(base), m->api_base, sizeof(m->api_base)))
		return NULL;

	if (api_key && strlen(api_key) >= sizeof(m->api_key)) {
		m->api_key_owned = strdup(api_key);
		if (!m->api_key_owned)
			return NULL;
	} else if (api_key) {
		memcpy(m->api_key, api_key, strlen(api_key) + 1);
	}
	m->context_limit = 128000;
	m->max_tokens = 4096;
	m->timeout_seconds = 0;
	m->retry_count = 3;
	m->chat = llm_chat;
	m->chat_with_tools = llm_chat_with_tools;
	m->chat_with_tools_stream = llm_chat_with_tools_stream;
	m->chat_with_image = llm_chat_with_image;
	m->generate = llm_generate;
	m->destroy = llm_destroy;
	return llm_owner_steal(&m);
}

struct model *model_llm_clone(const struct model *source, struct nb_log *logger)
{
	struct model *copy;

	if (!source)
		return NULL;
	copy = model_llm_create(logger, source->provider, source->model_id, source->api_base,
				model_api_key_borrow(source));
	if (!copy)
		return NULL;
	memcpy(copy->name, source->name, sizeof(copy->name));
	memcpy(copy->adapter, source->adapter, sizeof(copy->adapter));
	memcpy(copy->extra_body_json, source->extra_body_json, sizeof(copy->extra_body_json));
	copy->context_limit = source->context_limit;
	copy->max_tokens = source->max_tokens;
	copy->timeout_seconds = source->timeout_seconds;
	copy->retry_count = source->retry_count;
	copy->connect_timeout_seconds = source->connect_timeout_seconds;
	copy->references = source->references;
	copy->idle_timeout_seconds = source->idle_timeout_seconds;
	copy->poll_interval_seconds = source->poll_interval_seconds;
	copy->poll_idle_timeout_seconds = source->poll_idle_timeout_seconds;
	copy->poll_timeout_seconds = source->poll_timeout_seconds;
	return copy;
}

int model_llm_set_reasoning_effort(struct model *model, const char *effort)
{
	if (!model || !effort || !*effort)
		return NB_ERR_INVAL;
	cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) = model->extra_body_json[0]
							     ? cJSON_Parse(model->extra_body_json)
							     : cJSON_CreateObject();
	if (!cJSON_IsObject(extra))
		return MORPH_ERR_CONFIG;
	cJSON_DeleteItemFromObjectCaseSensitive(extra, "reasoning_effort");
	const struct llm_adapter *adapter = llm_adapter_borrow(model);
	if (!adapter)
		return NB_ERR_UNSUPPORTED;

	if (adapter->responses_api) {
		cJSON *reasoning = cJSON_GetObjectItemCaseSensitive(extra, "reasoning");
		if (!reasoning)
			reasoning = cJSON_AddObjectToObject(extra, "reasoning");
		if (!cJSON_IsObject(reasoning))
			return MORPH_ERR_CONFIG;
		cJSON_DeleteItemFromObjectCaseSensitive(reasoning, "effort");
		if (!cJSON_AddStringToObject(reasoning, "effort", effort))
			return NB_ERR_NOMEM;
	} else if (!cJSON_AddStringToObject(extra, "reasoning_effort", effort)) {
		return NB_ERR_NOMEM;
	}
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(extra);
	if (!json)
		return NB_ERR_NOMEM;
	if (strlen(json) >= sizeof(model->extra_body_json))
		return NB_ERR_TOO_BIG;
	strcpy(model->extra_body_json, json);
	return 0;
}

void model_destroy(struct model *m)
{
	if (m && m->destroy)
		m->destroy(m);
}
