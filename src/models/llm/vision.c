#include "internal.h"
#include "media/image.h"
#include "errors.h"
#include <nb/log.h>
#include <string.h>

int llm_chat_with_image(struct model *self, const char *system_prompt, const char *prompt,
			       const char *image_path, const struct model_image_chat_options *opts,
			       sse_callback cb, void *user_data)
{
	int max_tokens;
	int max_dim;
	long timeout;
	const char *detail = opts && opts->detail ? opts->detail : "auto";

	model_clear_last_error(self);
	if (!model_api_key_borrow(self)[0]) {
		nb_log_write(self ? self->request.http.logger : NULL, NB_LOG_ERROR,
			     "llm_chat_with_image: no API key configured");
		if (self) {
			model_clear_last_error(self);
			self->result.error_info.kind = MODEL_ERROR_CONFIG;
		}
		return nb_err_trace(self ? self->request.http.logger : NULL, MORPH_ERR_NOT_CONFIGURED,
				    morph_error_descriptions(), MORPH_ERROR_COUNT, __FILE__,
				    __LINE__);
	}
	if (!prompt || !*prompt || !image_path || !*image_path)
		return NB_ERR_INVAL;

	if (strcmp(detail, "auto") && strcmp(detail, "low") && strcmp(detail, "high") &&
	    strcmp(detail, "original"))
		return NB_ERR_INVAL;

	max_tokens = opts && opts->max_tokens > 0
			     ? opts->max_tokens
			     : (self->max_tokens > 0 ? self->max_tokens : 4096);
	max_dim = opts && opts->max_dim > 0 ? opts->max_dim : MORPH_IMAGE_MAX_DIMENSION;
	timeout = opts && opts->timeout_seconds > 0
			  ? opts->timeout_seconds
			  : (self->timeout_seconds > 0 ? self->timeout_seconds : 300L);

	struct image_encoded encoded NB_CLEANUP(image_encoded_cleanup) = {0};
	int rc = image_encode_base64_copy(image_path, max_dim, &encoded);
	if (rc) {
		model_set_last_error(self, "Failed to read or encode the selected image.");
		return rc;
	}

	cJSON *parts NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	cJSON *part NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateStringReference(encoded.base64);
	if (!parts || !part || !data || !cJSON_AddStringToObject(part, "type", "image") ||
	    !cJSON_AddStringToObject(part, "mimeType", encoded.mime_type) ||
	    !cJSON_AddStringToObject(part, "detail", detail) ||
	    !cJSON_AddItemToObject(part, "data", data))
		return NB_ERR_NOMEM;

	data = NULL;
	if (!cJSON_AddItemToArray(parts, part))
		return NB_ERR_NOMEM;

	part = NULL;
	struct chat_message user = {
		.role = "user", .content = (char *)prompt, .content_parts = parts,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {0};
	struct model_chat_options options = {.timeout_seconds = timeout, .max_tokens = max_tokens};
	rc = llm_chat_with_tools_impl(self, system_prompt, &user, 1, NULL, 0,
				      &response, cb, NULL, user_data, &options);
	if (rc >= 0 && response.tool_call_count) {
		model_set_last_error(self, "Vision request returned unexpected tool calls.");
		return NB_ERR_PROTOCOL;
	}

	return rc;
}
