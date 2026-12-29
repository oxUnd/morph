#include "models/adapters/volcengine/adapter_volcengine_failure.h"
#include <nb/str.h>
#include <string.h>
#include <strings.h>

static int volcengine_reference_index(const char *param)
{
	/* Ark reports the prompt at content[0] and reference inputs from content[1]. */
	nb_str path = nb_str_from_cstr(param);
	nb_str prefix = NB_STR_LIT("content[");
	if (!nb_str_starts_with(path, prefix) || !nb_str_ends_with(path, NB_STR_LIT("]")))
		return 0;

	nb_str digits = nb_str_from_parts(path.ptr + prefix.len, path.len - prefix.len - 1);
	uint64_t index = 0;
	if (strspn(digits.ptr, "0123456789") != digits.len ||
	    !nb_str_to_u64(digits, &index) || index > 100)
		return 0;

	return (int)index;
}

static enum tool_failure_kind volcengine_review_kind(const struct media_error *error)
{
	const char *code = error->code;
	const char *message = error->message;
	if (media_error_contains(code, "copyright") || media_error_contains(message, "copyright") ||
	    strstr(message, "版权"))
		return TOOL_FAILURE_COPYRIGHT;

	if (media_error_contains(code, "PrivacyInformation") ||
	    media_error_contains(code, "realperson") || media_error_contains(code, "real_person") ||
	    media_error_contains(message, "contains a real person") ||
	    media_error_contains(message, "may contain real person") || strstr(message, "真人"))
		return TOOL_FAILURE_PRIVACY;

	if (media_error_contains(code, "SensitiveContent") ||
	    media_error_contains(code, "moderation") ||
	    media_error_contains(code, "content_policy") ||
	    media_error_contains(code, "content_filter") ||
	    media_error_contains(code, "PolicyViolation") || media_error_contains(code, "safety") ||
	    media_error_contains(message, "violates our content policy"))
		return media_error_contains(message, "real person") ?
			TOOL_FAILURE_PRIVACY : TOOL_FAILURE_POLICY;

	return TOOL_FAILURE_NONE;
}

void volcengine_classify_failure(const struct media_error *error, struct tool_failure *failure)
{
	const char *code = error->code;
	int status = error->status;
	if (error->status == 400 || error->status == 422) {
		static const char *const fields[] = {
			"size", "prompt", "model", "duration", "resolution",
			"ratio", "generate_audio", "seed", "output_format",
		};
		for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
			media_failure_field(failure, error->param, fields[i], fields[i]);

		media_failure_field(failure, error->param, "image", "reference_images");
	}

	failure->kind = volcengine_review_kind(error);
	if (tool_failure_is_review(failure->kind)) {
		bool input = !strncasecmp(code, "Input", 5);
		const char *stage = input ? "input" :
			!strncasecmp(code, "Output", 6) ? "output" : "review";
		memcpy(failure->stage, stage, strlen(stage) + 1);
		if (input && failure->kind == TOOL_FAILURE_PRIVACY)
			failure->input_index = volcengine_reference_index(error->param);

		return;
	}

	/* A generic 404 can also mean a bad gateway route. Only trust a
	 * definitive model/endpoint rejection, never a delivery failure. */
	const char *suffix = strrchr(code, '.');
	const char *reason = suffix ? suffix + 1 : code;
	if (status >= 400 && status < 500 && status != 408 && status != 429 &&
	    (!strcasecmp(code, "InvalidEndpoint.ClosedEndpoint") ||
	     !strcasecmp(code, "InvalidEndpointOrModel.NotFound") ||
	     !strcasecmp(reason, "ModelNotOpen") ||
	     !strcasecmp(reason, "ModelNotFound") ||
	     !strcasecmp(reason, "EndpointNotFound"))) {
		failure->kind = TOOL_FAILURE_ENDPOINT_CLOSED;
	} else if (media_error_contains(code, "insufficient") ||
		   media_error_contains(code, "balance") ||
		   media_error_contains(code, "quota_exceeded") ||
		   media_error_contains(code, "QuotaExceeded") ||
		   media_error_contains(code, "AccountOverdue") ||
		   media_error_contains(code, "authentication")) {
		failure->kind = TOOL_FAILURE_NEEDS_USER;
	} else if (status == 429 && (media_error_contains(code, "concurrent") ||
				    media_error_contains(code, "concurrency"))) {
		failure->kind = TOOL_FAILURE_CONCURRENCY_LIMIT;
	}
}

void volcengine_failure(struct model *model, int status, const cJSON *error)
{
	media_failure_parse(model, status, error, volcengine_classify_failure);
}

void volcengine_failure_body(struct model *model, int status, const char *body)
{
	media_failure_parse_body(model, status, body, volcengine_classify_failure);
}
