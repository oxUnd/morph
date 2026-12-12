#include "agent/tool_model.h"
#include "agent/tool_runtime.h"
#include "config/models.h"
#include "models/configured.h"
#include "errors.h"

void tool_model_request_cleanup(struct tool_model_request *request)
{
	model_owner_cleanup(&request->owned);
	request->model = NULL;
}

int tool_model_request_init(struct tool_model_request *request, const char *type,
	const cJSON *parameters, const struct tool_runtime_context *runtime,
	const struct model *fallback)
{
	if (!request || request->owned || request->model)
		return NB_ERR_INVAL;

	if (runtime) {
		const struct model *bound = NULL;
		switch (config_model_type_index(type)) {
		case CONFIG_MODEL_IMAGE: bound = runtime->models.image; break;
		case CONFIG_MODEL_VIDEO: bound = runtime->models.video; break;
		case CONFIG_MODEL_AUDIO: bound = runtime->models.audio; break;
		default: break;
		}

		if (bound)
			fallback = bound;
	}

	const cJSON *field = cJSON_GetObjectItemCaseSensitive(parameters, "model_key");
	if (field) {
		const char *key = cJSON_GetStringValue(field);
		if (!key || !*key || !runtime || !runtime->config ||
		    cJSON_GetObjectItemCaseSensitive(parameters, "model"))
			return NB_ERR_INVAL;

		struct config_model_entry entry = {0};
		int rc = config_model_resolve(runtime->config, type, key, &entry);
		if (rc != NB_OK)
			return rc;

		rc = model_configured_create(runtime->http.logger, type, &entry, &request->owned);
		if (rc != NB_OK)
			return rc;

		const struct model *billing = fallback ? fallback : runtime->models.text;
		if (billing) {
			request->owned->usage_sink = billing->usage_sink;
			request->owned->budget_sink = billing->budget_sink;
		}

		fallback = request->owned;
	}

	request->model = model_request_view_init(fallback, runtime ? &runtime->http : NULL,
						&request->view);
	return NB_OK;
}
