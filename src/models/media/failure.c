#include "models/media_failure.h"
#include "models/model.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <string.h>
#include <strings.h>

void media_failure_field(struct tool_failure *failure, const char *param,
			 const char *wire, const char *field)
{
	if (!strcmp(param, wire) && strlen(field) < sizeof(failure->field))
		memcpy(failure->field, field, strlen(field) + 1);
}

bool media_error_contains(const char *text, const char *term)
{
	size_t length = strlen(term);
	for (; *text; text++) {
		if (!strncasecmp(text, term, length))
			return true;
	}

	return false;
}

static const char *media_field(const cJSON *json, const char *field)
{
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, field));
	return value ? value : "";
}

static enum tool_failure_kind media_http_failure(int status)
{
	if (status == 401 || status == 402 || status == 403)
		return TOOL_FAILURE_NEEDS_USER;

	if (status == 429)
		return TOOL_FAILURE_RATE_LIMIT;

	if (status == 400 || status == 422)
		return TOOL_FAILURE_CORRECTABLE;

	if (status >= 500 || status == 408 || !status)
		return TOOL_FAILURE_PENDING;

	return TOOL_FAILURE_FATAL;
}

void media_failure_parse(struct model *model, int status, const cJSON *error,
			 media_failure_classifier classify)
{
	if (!model)
		return;

	struct media_error detail = {
		.status = status,
		.code = media_field(error, "code"),
		.message = media_field(error, "message"),
		.param = media_field(error, "param"),
	};
	if (!*detail.code)
		detail.code = media_field(error, "type");

	struct tool_failure failure = {.phase = MEDIA_PHASE_SUBMIT};
	if (classify)
		classify(&detail, &failure);

	if (failure.kind == TOOL_FAILURE_NONE)
		failure.kind = media_http_failure(status);

	/* Retain only a bounded machine code, never a provider message or parameter. */
	nb_str code = nb_str_from_cstr(detail.code);
	if (code.len < sizeof(failure.provider_code) && nb_str_is_alnum(code, "._-"))
		memcpy(failure.provider_code, code.ptr, code.len + 1);

	model->result.failure = failure;
}

void media_failure_parse_body(struct model *model, int status, const char *body,
			      media_failure_classifier classify)
{
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) =
		body ? cJSON_ParseWithOpts(body, NULL, true) : NULL;
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
	media_failure_parse(model, status, error ? error : root, classify);
}
