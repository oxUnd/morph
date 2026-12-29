#include "agent/tool_model.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_runtime.h"
#include "config/models.h"
#include "models/configured.h"
#include "errors.h"
#include "persistence/orm/runtime_store.h"
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>

void tool_model_request_cleanup(struct tool_model_request *request)
{
	model_owner_cleanup(&request->owned);
	request->model = NULL;
}

/* A pure selection step shared by recovery and execution. The bound client
 * and JSON strings are borrowed. An alias always owns a full config snapshot. */
struct media_selection {
	const struct model *bound;
	struct config_model_entry alias;
	bool configured;
	const char *base;
	const char *id;
};

static int media_select(struct media_selection *choice, const char *type, const cJSON *parameters,
			const struct tool_runtime_context *runtime, const struct model *fallback)
{
	if (runtime) {
		switch (config_model_type_index(type)) {
		case CONFIG_MODEL_IMAGE: choice->bound = runtime->models.image; break;
		case CONFIG_MODEL_VIDEO: choice->bound = runtime->models.video; break;
		case CONFIG_MODEL_AUDIO: choice->bound = runtime->models.audio; break;
		default: return NB_ERR_INVAL;
		}
	}

	if (!choice->bound)
		choice->bound = fallback;

	const cJSON *field = cJSON_GetObjectItemCaseSensitive(parameters, "model_key");
	const cJSON *raw = cJSON_GetObjectItemCaseSensitive(parameters, "model");
	if (field) {
		const char *key = cJSON_GetStringValue(field);
		if (!key || !runtime || !runtime->config || raw)
			return NB_ERR_INVAL;

		int rc = config_model_resolve(runtime->config, type, key, &choice->alias);
		if (rc)
			return rc;

		choice->configured = true;
		choice->base = choice->alias.api_base;
		choice->id = choice->alias.model;
		return NB_OK;
	}

	choice->base = choice->bound ? choice->bound->api_base : type;
	choice->id = choice->bound ? choice->bound->model_id : "";
	if (raw)
		return model_media_id_borrow(raw, &choice->id);

	return NB_OK;
}

int tool_model_endpoint(const struct tool_runtime_context *runtime, const char *name,
			const cJSON *input, struct tool_target *target)
{
	const char *type = !strcmp(name, "img_gen") ? "image" :
			   !strcmp(name, "vid_gen") ? "video" : "audio";
	struct media_selection choice = {0};
	int rc = media_select(&choice, type, input, runtime, NULL);
	/* Invalid selections have no upstream endpoint. Let the tool give its
	 * normal diagnostic without attributing a refusal to the bound model. */
	if (rc) {
		const char *key = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(input, "model_key"));
		return guardrail_fingerprint(name, key ? key : "", target->endpoint);
	}

	/* Only in-memory digests are retained. Match configured aliases to
	 * the active request view, including inherited credentials. */
	const char *token = choice.bound ? model_api_key_borrow(choice.bound) : "";
	if (choice.configured)
		token = *choice.alias.api_key ? choice.alias.api_key :
			*choice.alias.api_key_env ? getenv(choice.alias.api_key_env) : "";

	char base[sizeof(choice.alias.api_base)];
	rc = nb_str_copy_to(nb_str_from_cstr(choice.base), base, sizeof(base));
	if (rc)
		return rc;

	size_t len = strlen(base);
	while (len && base[len - 1] == '/')
		base[--len] = '\0';

	rc = guardrail_fingerprint(base, token ? token : "", target->account);
	return rc ? rc : guardrail_fingerprint(target->account, choice.id, target->endpoint);
}

int tool_model_request_init(struct tool_model_request *request, const char *type,
	const cJSON *parameters, const struct tool_runtime_context *runtime,
	const struct model *fallback)
{
	if (!request || request->owned || request->model)
		return NB_ERR_INVAL;

	struct media_selection choice = {0};
	int rc = media_select(&choice, type, parameters, runtime, fallback);
	if (rc)
		return rc;

	const struct model *selected = choice.bound;
	if (choice.configured) {
		rc = model_configured_create(runtime->http.logger, type, &choice.alias,
					     &request->owned);
		if (rc)
			return rc;

		const struct model *billing = selected ? selected : runtime->models.text;
		if (billing) {
			request->owned->request.usage_sink = billing->request.usage_sink;
			request->owned->request.budget_sink = billing->request.budget_sink;
		}

		selected = request->owned;
	}

	request->model = model_request_view_init(selected, runtime ? &runtime->http : NULL,
						&request->view);
	if (request->model && strcmp(request->model->model_id, choice.id))
		return model_media_id_set(request->model, choice.id);

	return NB_OK;
}

int tool_model_check_text(const struct tool_runtime_context *runtime, const char *key)
{
	if (!runtime || !key || !runtime->config || !runtime->models.text)
		return NB_ERR_NOT_PERMITTED;

	if (runtime->db) {
		if (runtime_store_model_key_check(runtime->db, runtime->memory_session_id,
						  "text", key) != NB_OK)
			return NB_ERR_NOT_PERMITTED;
	} else if (*key) {
		return NB_ERR_NOT_PERMITTED;
	}

	struct config_model_entry expected = {0};
	if (config_model_resolve(runtime->config, "text", key, &expected))
		return NB_ERR_NOT_PERMITTED;

	struct model *configured NB_CLEANUP(model_owner_cleanup) = NULL;
	if (model_configured_create(runtime->http.logger, "text", &expected, &configured))
		return NB_ERR_NOT_PERMITTED;

	const struct model *actual = runtime->models.text;
	if (strcmp(actual->model_id, configured->model_id) ||
	    strcmp(actual->provider, configured->provider) ||
	    strcmp(actual->adapter, configured->adapter) ||
	    strcmp(actual->api_base, configured->api_base) ||
	    strcmp(actual->extra_body_json, configured->extra_body_json) ||
	    strcmp(model_api_key_borrow(actual), model_api_key_borrow(configured)))
		return NB_ERR_NOT_PERMITTED;

	return NB_OK;
}
