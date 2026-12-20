#include "models/llm.h"
#include <nb/cleanup.h>
#include <stdlib.h>
#include <string.h>

void chat_response_free(struct chat_response *resp)
{
	if (!resp)
		return;
	free(resp->content);
	resp->content = NULL;
	free(resp->reasoning_content);
	resp->reasoning_content = NULL;
	for (int i = 0; i < resp->tool_call_count; i++)
		tool_call_cleanup(&resp->tool_calls[i]);
	free(resp->tool_calls);
	resp->tool_calls = NULL;
	resp->tool_call_count = 0;
}

void chat_message_cleanup(struct chat_message *msg)
{
	if (!msg)
		return;
	free(msg->role);
	free(msg->content);
	free(msg->tool_call_id);
	free(msg->reasoning_content);
	cJSON_Delete(msg->content_parts);
	for (int i = 0; i < msg->tool_call_count; i++)
		tool_call_cleanup(&msg->tool_calls[i]);
	free(msg->tool_calls);
	memset(msg, 0, sizeof(*msg));
}

void tool_call_cleanup(struct tool_call *tc)
{
	if (!tc)
		return;
	free(tc->id);
	free(tc->tool_call_id);
	free(tc->name);
	free(tc->provider_item_id);
	free(tc->arguments);
	memset(tc, 0, sizeof(*tc));
}

int tool_call_clone(const struct tool_call *source, struct tool_call *out)
{
	if (!source || !out || source == out)
		return NB_ERR_INVAL;
	if (out->id || out->tool_call_id || out->name || out->provider_item_id || out->arguments)
		return NB_ERR_EXISTS;
	struct tool_call copy NB_CLEANUP(tool_call_cleanup) = {0};
	const char *values[] = {source->id, source->tool_call_id, source->name,
				 source->provider_item_id, source->arguments};
	char **slots[] = {&copy.id, &copy.tool_call_id, &copy.name,
			  &copy.provider_item_id, &copy.arguments};

	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		if (values[i]) {
			*slots[i] = strdup(values[i]);
			if (!*slots[i])
				return NB_ERR_NOMEM;
		}
	}
	copy.input_kind = source->input_kind;
	*out = copy;
	memset(&copy, 0, sizeof(copy));
	return 0;
}

int chat_message_clone(const struct chat_message *source, struct chat_message *out)
{
	if (!source || !out || source == out || source->tool_call_count < 0 ||
	    (source->tool_call_count && !source->tool_calls))
		return NB_ERR_INVAL;
	if (out->role || out->content || out->tool_call_id || out->tool_calls ||
	    out->reasoning_content || out->tool_call_count || out->content_parts)
		return NB_ERR_EXISTS;
	struct chat_message copy NB_CLEANUP(chat_message_cleanup) = {0};
	const char *values[] = {source->role, source->content, source->tool_call_id,
				source->reasoning_content};
	char **slots[] = {&copy.role, &copy.content, &copy.tool_call_id, &copy.reasoning_content};
	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		if (values[i]) {
			*slots[i] = strdup(values[i]);
			if (!*slots[i])
				return NB_ERR_NOMEM;
		}
	}
	if ((size_t)source->tool_call_count > SIZE_MAX / sizeof(*copy.tool_calls))
		return NB_ERR_RANGE;
	if (source->tool_call_count) {
		copy.tool_calls = calloc((size_t)source->tool_call_count, sizeof(*copy.tool_calls));
		if (!copy.tool_calls)
			return NB_ERR_NOMEM;
		copy.tool_call_count = source->tool_call_count;
		for (int i = 0; i < copy.tool_call_count; i++) {
			int rc = tool_call_clone(&source->tool_calls[i], &copy.tool_calls[i]);
			if (rc != 0)
				return rc;
		}
	}
	copy.is_context_summary = source->is_context_summary;
	if (source->content_parts) {
		copy.content_parts = cJSON_Duplicate(source->content_parts, 1);
		if (!copy.content_parts)
			return NB_ERR_NOMEM;
	}

	*out = copy;
	memset(&copy, 0, sizeof(copy));
	return 0;
}
