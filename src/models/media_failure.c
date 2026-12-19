#include "models/llm.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *media_field(const cJSON *json, const char *field)
{
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, field));
	return value ? value : "";
}

static bool contains(const char *text, const char *word)
{
	for (; *text; text++) {
		if (!strncasecmp(text, word, strlen(word)))
			return true;
	}

	return false;
}

void model_media_failure(struct model *model, int status, const cJSON *error)
{
	if (!model)
		return;

	const char *code = media_field(error, "code");
	const char *message = media_field(error, "message");
	const char *param = media_field(error, "param");
	struct tool_failure *failure = &model->failure;
	*failure = (struct tool_failure){0};
	if (!*code)
		code = media_field(error, "type");

	if (strlen(code) < sizeof(failure->provider_code) &&
	    strspn(code, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
		== strlen(code))
		memcpy(failure->provider_code, code, strlen(code) + 1);

	bool moderation = contains(code, "SensitiveContent") || contains(code, "moderation") ||
		contains(code, "content_policy") || contains(code, "content_filter") ||
		contains(code, "policyviolation") || contains(code, "safety") ||
		contains(code, "privacyinformation") || contains(code, "copyright") ||
		contains(code, "realperson") || contains(code, "real_person");
	if (moderation || contains(message, "copyright") || strstr(message, "版权") ||
	    strstr(message, "真人") || contains(message, "contains a real person") ||
	    contains(message, "may contain real person") ||
	    contains(message, "violates our content policy")) {
		bool input = !strncasecmp(code, "Input", 5);
		const char *stage = input ? "input" :
			!strncasecmp(code, "Output", 6) ? "output" : "review";
		memcpy(failure->stage, stage, strlen(stage) + 1);
		if (contains(code, "copyright") || contains(message, "copyright") ||
		    strstr(message, "版权")) {
			failure->kind = TOOL_FAILURE_COPYRIGHT;
		} else if (contains(code, "PrivacyInformation") ||
			   contains(code, "realperson") || contains(code, "real_person") ||
			   contains(message, "real person") || strstr(message, "真人")) {
			failure->kind = TOOL_FAILURE_PRIVACY;
			if (input && !strncmp(param, "content[", 8)) {
				char *end = NULL;
				long index = strtol(param + 8, &end, 10);
				if (index > 0 && index <= 100 && !strcmp(end, "]"))
					failure->input_index = (int)index;
			}
		} else {
			failure->kind = TOOL_FAILURE_POLICY;
		}
	} else if (status == 401 || status == 402 || status == 403 ||
		   contains(code, "insufficient") || contains(code, "balance") ||
		   contains(code, "quota_exceeded") || contains(code, "quotaexceeded") ||
		   contains(code, "accountoverdue") ||
		   contains(code, "authentication")) {
		failure->kind = TOOL_FAILURE_NEEDS_USER;
	} else if (status == 429) {
		/* The request was explicitly refused, no job was accepted. */
		failure->kind = contains(code, "concurrent") || contains(code, "concurrency")
					? TOOL_FAILURE_CONCURRENCY_LIMIT
					: TOOL_FAILURE_RATE_LIMIT;
	} else if (status == 400 || status == 422) {
		failure->kind = TOOL_FAILURE_CORRECTABLE;
	} else if (status >= 500 || status == 408 || !status) {
		failure->kind = TOOL_FAILURE_PENDING;
	} else {
		failure->kind = TOOL_FAILURE_FATAL;
	}
}

void model_media_failure_body(struct model *model, int status, const char *body)
{
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = body ? cJSON_Parse(body) : NULL;
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
	model_media_failure(model, status, error ? error : root);
}
