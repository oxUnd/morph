#include "test_timing.h"
#include <gtest/gtest.h>
#include "persistence/orm/test_fixture.h"
#include "agent/react.h"
#include "agent/agent_control.h"
#include "agent/tools/multi_agents.h"
#include "agent_http_test_support.hpp"
#include "agent/react_internal.h"
#include "agent/react_request.h"
#include "agent/history.h"
#include "agent/plan.h"
#include "agent/system_prompt.h"
#include "agent/tools/skill_activate.h"
#include "skill/skill.h"
#include "agent/environment_context.h"
#include "agent/tool.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include "agent/tools/apply_patch.h"
#include "agent/tools/audio_gen.h"
#include "agent/tools/exec_tool.h"
#include "agent/tools/img_gen.h"
#include "agent/tools/img_qa.h"
#include "agent/tools/vid_gen.h"
#include "agent/tools/request_permissions.h"
#include "agent/tokenizer.h"
#include "models/llm.h"
#include "models/video_gen.h"
#include <nb/cleanup.h>
#include <nb/buf.h>
#include "cJSON.h"
#include "http/request.h"
#include "http_test_support.hpp"
#include <nb/sse.h>
#include "config/config.h"
#include "persistence/orm/database.h"
#include "persistence/orm/session.h"
#include "errors.h"
#include <nb/file.h>
#include <nb/utf8.h>
#include <cstring>
#include <signal.h>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <sstream>
#include <atomic>
#include <cstdio>
#include <limits.h>
#include <memory>
#include <vector>
#include <unistd.h>

static void append_message_owned(struct message_list **head, struct message_list *message)
{
	struct message_list *owned NB_CLEANUP(msg_list_clear) = message;
	if (owned)
		EXPECT_EQ(msg_list_append_take(head, &owned), 0);
}

static void history_items_cleanup(struct model_history_item **items)
{
	model_history_free_list(*items);
	*items = nullptr;
}

struct sse_test_info {
	int count;
	std::string last_data;
};

/* ---- mock tools ---- */

static int test_tool_fn(const char *args_json, struct tool_result *result, void *user_data)
{
	(void)args_json;
	(void)user_data;
	(void)tool_result_success_json_text_copy(result, "{\"result\":\"test\"}");
	return 0;
}

static int large_tool_fn(const char *args_json, struct tool_result *result,
			 void *user_data)
{
	size_t bytes = *(size_t *)user_data;
	char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;

	(void)args_json;
	text = (char *)malloc(bytes + 1);
	if (!text)
		return NB_ERR_NOMEM;
	for (size_t i = 0; i < bytes; i++)
		text[i] = "word "[i % 5];
	text[bytes] = '\0';
	(void)tool_result_success_json_text_copy(result, text);
	return 0;
}

static int test_compress_cb(const char *text, void *user_data, char **out);

static int streaming_tool_fn(const char *args_json, struct tool_result *result,
			     void *user_data)
{
	(void)args_json;
	(void)user_data;
	(void)tool_runtime_emit_stream(result->runtime, "stream_tool", "text", "alpha ");
	(void)tool_runtime_emit_stream(result->runtime, "stream_tool", "text", "beta");
	(void)tool_result_success_json_text_copy(result, "{\"result\":\"done\"}");
	return 0;
}

static int failing_tool_fn(const char *args_json, struct tool_result *result, void *user_data)
{
	(void)args_json;
	(void)user_data;
	(void)tool_result_success_json_text_copy(result, "tool failed");
	return NB_ERR_IO;
}

static int json_object_tool_fn(const char *args_json,
			       struct tool_result *result, void *user_data)
{
	cJSON *root;

	(void)user_data;
	root = args_json ? cJSON_Parse(args_json) : nullptr;
	if (!cJSON_IsObject(root)) {
		cJSON_Delete(root);
		(void)tool_result_error_copy(
			result, "invalid_arguments",
			"arguments must be a valid JSON object; correct them and retry");
		return NB_ERR_INVAL;
	}
	cJSON_Delete(root);
	(void)tool_result_success_json_text_copy(result, "{\"result\":\"ok\"}");
	return 0;
}

struct text_tool_capture {
	int calls;
	std::string last_input;
};

static int text_tool_fn(const char *input, struct tool_result *result,
			void *user_data)
{
	struct text_tool_capture *capture =
		(struct text_tool_capture *)user_data;

	capture->calls++;
	capture->last_input = input ? input : "";
	if (!input || strstr(input, "*** Begin Patch") == nullptr) {
		(void)tool_result_error_copy(result, "invalid_patch",
					     "input must be a patch; correct it and retry");
		return NB_ERR_INVAL;
	}
	(void)tool_result_success_json_text_copy(result, "{\"result\":\"ok\"}");
	return 0;
}

static int slow_tool_fn(const char *args_json, struct tool_result *result,
			void *user_data)
{
	(void)args_json;
	(void)user_data;
	std::this_thread::sleep_for(std::chrono::milliseconds(2500));
	(void)tool_result_success_json_text_copy(result, "{\"result\":\"late\"}");
	return 0;
}

static int not_configured_tool_fn(const char *args_json,
				  struct tool_result *result,
				  void *user_data)
{
	(void)args_json;
	(void)user_data;
	(void)tool_result_success_json_text_copy(result, "{\"error\":\"missing api key\"}");
	return MORPH_ERR_NOT_CONFIGURED;
}

static int call_count_tool_fn(const char *args_json, struct tool_result *result, void *user_data)
{
	int *count = (int *)user_data;
	(*count)++;
	char buf[128];
	snprintf(buf, sizeof(buf), "{\"calls\":%d}", *count);
	(void)tool_result_success_json_text_copy(result, buf);
	return 0;
}

static int artifact_tool_fn(const char *args_json, struct tool_result *result,
			    void *user_data)
{
	(void)args_json;
	(void)user_data;
	(void)tool_result_success_json_text_copy(result, "{\"message\":\"artifact ready\"}");
	(void)tool_result_add_image_copy(result, "/tmp/morph-event-test.png", 640, 480);
	return 0;
}

static int tool_register_borrow(enum tool_origin origin, struct tool_registry *reg,
				const char *name, const char *description, const char *input_schema,
				tool_exec_fn exec, void *user_data,
				tool_user_data_destroy_fn user_data_destroy)
{
	struct tool_spec spec = {};
	spec.origin = origin;
	spec.name = name;
	spec.description = description;
	if (!input_schema || strcmp(input_schema, "{}") == 0 ||
	    strcmp(input_schema, "{\"type\":\"object\"}") == 0)
		spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	else
		spec.input_schema = input_schema;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = exec;
	spec.user_data = user_data;
	spec.user_data_destroy = user_data_destroy;
	return ::tool_register_take(reg, &spec);
}

/* ---- mock LLM helpers ---- */

static int mock_collect_cb(const char *token, void *user_data)
{
	nb_buf *buffer = static_cast<nb_buf *>(user_data);
	return nb_buf_append_cstr(buffer, token) ? NB_OK : nb_buf_status(buffer);
}

/* ---- mock LLM ---- */

struct mock_llm_data {
	const char *response;
	const char *failure_detail;
	int call_count;
	int fail_after;
	int should_fail;
	int sleep_ms;
};

static int mock_llm_chat(struct model *self, const char *system_prompt, const char **messages,
			 int n, const struct model_chat_options *opts, sse_callback cb,
			 void *user_data)
{

	(void)system_prompt;
	(void)messages;
	(void)n;
	(void)opts;
	struct mock_llm_data *data = (struct mock_llm_data *)self->handle;
	data->call_count++;
	if (data->should_fail) {
		if (data->failure_detail)
			std::snprintf(self->result.last_error, sizeof(self->result.last_error),
				      "%s", data->failure_detail);

		return NB_ERR_IO;
	}

	if (data->fail_after > 0 && data->call_count > data->fail_after)
		return NB_ERR_IO;
	if (data->sleep_ms > 0)
		std::this_thread::sleep_for(
			std::chrono::milliseconds(data->sleep_ms));
	if (cb && data->response)
		cb(data->response, user_data);
	return 200;
}

static int mock_llm_streaming_chat(struct model *self, const char *system_prompt,
				   const char **messages, int n,
				   const struct model_chat_options *opts, sse_callback cb,
				   void *user_data)
{

	(void)system_prompt;
	(void)messages;
	(void)n;
	(void)opts;
	struct mock_llm_data *data = (struct mock_llm_data *)self->handle;
	data->call_count++;
	if (data->should_fail)
		return NB_ERR_IO;
	if (data->fail_after > 0 && data->call_count > data->fail_after)
		return NB_ERR_IO;
	if (data->sleep_ms > 0)
		std::this_thread::sleep_for(
			std::chrono::milliseconds(data->sleep_ms));
	if (cb && data->response) {
		const char *r = data->response;
		size_t len = strlen(r);
		size_t chunk = len > 20 ? 20 : len;
		for (size_t i = 0; i < len; i += chunk) {
			size_t remaining = len - i;
			size_t this_chunk = remaining < chunk ? remaining : chunk;
			char *piece = (char *)malloc(this_chunk + 1);
			memcpy(piece, r + i, this_chunk);
			piece[this_chunk] = '\0';
			cb(piece, user_data);
			free(piece);
		}
	}
	return 200;
}

static char *strcasestr_local(const char *haystack, const char *needle)
{
	size_t nlen = strlen(needle);
	while (*haystack) {
		if (strncasecmp(haystack, needle, nlen) == 0)
			return (char *)haystack;
		haystack++;
	}
	return nullptr;
}

static void mock_emit_legacy_thought(const char *buf, char *final_pos,
				     sse_callback thought_cb, void *thought_ud)
{
	if (!buf || !final_pos || !thought_cb || final_pos <= buf)
		return;
	size_t len = (size_t)(final_pos - buf);
	char *thought = (char *)malloc(len + 1);
	if (!thought)
		return;
	memcpy(thought, buf, len);
	thought[len] = '\0';
	while (len > 0 && isspace((unsigned char)thought[len - 1]))
		thought[--len] = '\0';
	char *t = thought;
	if (strncasecmp(t, "Thought:", 8) == 0) {
		t += 8;
		while (*t == ' ')
			t++;
	}
	if (*t)
		thought_cb(t, thought_ud);
	free(thought);
}

static int mock_chat_with_tools(struct model *self, const char *system_prompt,
				struct chat_message *messages, int msg_count,
				struct tool_desc *tools, int tool_count,
				struct chat_response *response, sse_callback thought_cb,
				void *thought_ud)
{

	(void)system_prompt;
	(void)messages;
	(void)msg_count;
	(void)tools;
	(void)tool_count;

	nb_buf cd NB_CLEANUP(nb_buf_cleanup) = {};

	int status = self->chat(self, nullptr, nullptr, 0, nullptr, mock_collect_cb, &cd);
	if (status < 0) {
		return status;
	}

	memset(response, 0, sizeof(*response));

	char *action_pos = strcasestr_local(nb_buf_cstr(&cd), "Action:");
	if (action_pos && tool_count > 0) {
		if (action_pos > nb_buf_cstr(&cd)) {
			size_t tlen = action_pos - nb_buf_cstr(&cd);
			char *thought = (char *)malloc(tlen + 1);
			memcpy(thought, nb_buf_cstr(&cd), tlen);
			thought[tlen] = '\0';
			while (tlen > 0 && isspace((unsigned char)thought[tlen-1]))
				thought[--tlen] = '\0';
			char *t = thought;
			if (strncasecmp(t, "Thought:", 8) == 0) {
				t += 8;
				while (*t == ' ') t++;
			}
			if (*t) {
				response->content = strdup(t);
				if (thought_cb)
					thought_cb(t, thought_ud);
			}
			free(thought);
		}

		const char *ap = action_pos + 7;
		while (*ap == ' ') ap++;
		char tool_name[64] = {0};
		int ni = 0;
		while (*ap && *ap != '(' && *ap != '\n' && ni < 63)
			tool_name[ni++] = *ap++;
		char *args = strdup("{}");
		if (*ap == '(') {
			ap++;
			const char *args_start = ap;
			int depth = 1;
			while (*ap && depth > 0) {
				if (*ap == '(') depth++;
				else if (*ap == ')') depth--;
				ap++;
			}
			size_t alen = (size_t)((ap - 1) - args_start);
			free(args);
			args = (char *)malloc(alen + 1);
			memcpy(args, args_start, alen);
			args[alen] = '\0';
		}
		response->tool_calls = (struct tool_call *)calloc(1, sizeof(*response->tool_calls));
		response->tool_call_count = 1;
		response->tool_calls[0].id = strdup(("call_mock_" + std::to_string(0)).c_str());
		response->tool_calls[0].name = strdup(tool_name);
		response->tool_calls[0].arguments = args;
	} else {
		const char *content = nb_buf_cstr(&cd);
		char *final_pos = strcasestr_local(nb_buf_cstr(&cd), "Final:");
		if (final_pos) {
			mock_emit_legacy_thought(nb_buf_cstr(&cd), final_pos, thought_cb,
						 thought_ud);
		} else {
			char *thought_pos = strcasestr_local(nb_buf_cstr(&cd), "Thought:");
			if (thought_pos) {
				thought_pos += 8;
				while (*thought_pos == ' ') thought_pos++;
				content = thought_pos;
			}
		}
		response->content = strdup(content);
		if (!final_pos && thought_cb && response->content &&
		    *response->content)
			thought_cb(response->content, thought_ud);
	}

	return 200;
}

static void mock_llm_destroy(struct model *self)
{
	if (self && self->handle) {
		free(self->handle);
		self->handle = NULL;
	}
	free(self);
}

static struct model *create_mock_llm(const char *response)
{
	struct model *m = (struct model *)calloc(1, sizeof(*m));
	if (!m) return NULL;
	strncpy(m->provider, "mock", sizeof(m->provider) - 1);
	strncpy(m->model_id, "mock-model", sizeof(m->model_id) - 1);
	strncpy(m->api_key, "mock-key", sizeof(m->api_key) - 1);
	strncpy(m->api_base, "http://localhost:1", sizeof(m->api_base) - 1);
	m->context_limit = 128000;
	m->timeout_seconds = 60;
	m->chat = mock_llm_chat;
	m->chat_with_tools = mock_chat_with_tools;
	m->generate = NULL;
	m->destroy = mock_llm_destroy;
	struct mock_llm_data *data = (struct mock_llm_data *)calloc(1, sizeof(*data));
	data->response = response;
	data->call_count = 0;
	data->fail_after = 0;
	data->should_fail = 0;
	data->sleep_ms = 0;
	m->handle = data;
	return m;
}

static struct model *create_mock_streaming_llm(const char *response)
{
	struct model *m = create_mock_llm(response);
	m->chat = mock_llm_streaming_chat;
	return m;
}

struct direct_stream_data {
	const char **chunks;
	int chunk_count;
	const char *content;
	const char *final_content;
	const char *reasoning;
	int tool_on_first_call;
	int call_count;
};

static int direct_stream_chat_with_tools(struct model *self,
					 const char *system_prompt,
					 struct chat_message *messages,
					 int msg_count,
					 struct tool_desc *tools,
					 int tool_count,
					 struct chat_response *response,
					 llm_stream_callback stream_cb,
					 void *stream_ud)
{

	(void)system_prompt;
	(void)messages;
	(void)msg_count;
	(void)tools;
	(void)tool_count;
	struct direct_stream_data *data =
		(struct direct_stream_data *)self->handle;
	memset(response, 0, sizeof(*response));
	data->call_count++;
	if (data->reasoning) {
		int rc = stream_cb(LLM_STREAM_REASONING, data->reasoning, stream_ud);

		if (rc != 0)
			return rc;
		response->reasoning_content = strdup(data->reasoning);
		if (!response->reasoning_content)
			return NB_ERR_NOMEM;
	}
	if (data->tool_on_first_call && data->call_count > 1) {
		int rc = stream_cb(LLM_STREAM_CONTENT, data->final_content,
				   stream_ud);
		if (rc != 0)
			return rc;
		response->content = strdup(data->final_content);
		return 200;
	}
	for (int i = 0; i < data->chunk_count; i++) {
		int rc = stream_cb(LLM_STREAM_CONTENT, data->chunks[i], stream_ud);
		if (rc != 0)
			return rc;
	}
	response->content = strdup(data->content);
	if (data->tool_on_first_call) {
		response->tool_calls =
			(struct tool_call *)calloc(1, sizeof(*response->tool_calls));
		response->tool_call_count = 1;
		response->tool_calls[0].name = strdup("test_tool");
		response->tool_calls[0].id = strdup("typed_call_1");
		response->tool_calls[0].arguments = strdup("{}");
	}
	return 200;
}

static struct model *create_direct_stream_llm(const char **chunks,
					      int chunk_count,
					      const char *content)
{
	struct model *m = create_mock_llm(content);
	m->chat_with_tools_stream = direct_stream_chat_with_tools;
	struct direct_stream_data *data =
		(struct direct_stream_data *)calloc(1, sizeof(*data));
	data->chunks = chunks;
	data->chunk_count = chunk_count;
	data->content = content;
	free(m->handle);
	m->handle = data;
	return m;
}

static struct model *create_direct_stream_tool_llm(const char **chunks,
						    int chunk_count,
						    const char *thought,
						    const char *final_content)
{
	struct model *m = create_direct_stream_llm(chunks, chunk_count, thought);
	struct direct_stream_data *data =
		(struct direct_stream_data *)m->handle;
	data->tool_on_first_call = 1;
	data->final_content = final_content;
	return m;
}

/* ---- Multi-response mock: returns different responses per call ---- */

struct multi_mock_data {
	const char **responses;
	int count;
	int call_count;
	int should_fail;
	int replay_argument_checks;
	int invalid_replayed_arguments;
	int last_tool_count;
};

static int multi_mock_chat(struct model *self, const char *system_prompt, const char **messages,
			   int n, const struct model_chat_options *opts, sse_callback cb,
			   void *user_data)
{

	(void)system_prompt;
	(void)messages;
	(void)n;
	(void)opts;
	struct multi_mock_data *data = (struct multi_mock_data *)self->handle;
	int idx = data->call_count;
	data->call_count++;
	if (data->should_fail)
		return NB_ERR_IO;
	if (idx < data->count && cb && data->responses[idx])
		cb(data->responses[idx], user_data);
	return 200;
}

static int multi_mock_chat_with_tools(struct model *self, const char *system_prompt,
				      struct chat_message *messages, int msg_count,
				      struct tool_desc *tools, int tool_count,
				      struct chat_response *response, sse_callback thought_cb,
				      void *thought_ud)
{

	(void)system_prompt;
	(void)messages;
	(void)msg_count;
	(void)tools;
	(void)tool_count;

	struct multi_mock_data *data = (struct multi_mock_data *)self->handle;
	int idx = data->call_count;
	data->last_tool_count = tool_count;
	int environment_count = 0;
	for (int i = 0; i < msg_count; i++) {
		const char *text = messages[i].content;
		while (text && (text = strstr(text, "<environment_context>"))) {
			environment_count++;
			text++;
		}
	}
	EXPECT_EQ(environment_count, 1);
	EXPECT_GT(msg_count, 0);
	if (msg_count > 0) {
		EXPECT_STREQ(messages[0].role, "system");
		EXPECT_NE(strstr(messages[0].content, "<environment_context>"), nullptr);
	}
	for (int i = 0; i < msg_count; i++) {
		if (!messages[i].tool_calls)
			continue;
		for (int j = 0; j < messages[i].tool_call_count; j++) {
			cJSON *arguments = cJSON_Parse(
				messages[i].tool_calls[j].arguments);

			data->replay_argument_checks++;
			if (!cJSON_IsObject(arguments))
				data->invalid_replayed_arguments++;
			cJSON_Delete(arguments);
		}
	}

	nb_buf cd NB_CLEANUP(nb_buf_cleanup) = {};

	if (data->should_fail) {
		return NB_ERR_IO;
	}
	if (idx < data->count && data->responses[idx]) {
		int rc = mock_collect_cb(data->responses[idx], &cd);
		if (rc != NB_OK)
			return rc;
	}
	data->call_count++;

	memset(response, 0, sizeof(*response));

	char *action_pos = strcasestr_local(nb_buf_cstr(&cd), "Action:");
	if (action_pos && tool_count > 0) {
		if (action_pos > nb_buf_cstr(&cd)) {
			size_t tlen = action_pos - nb_buf_cstr(&cd);
			char *thought = (char *)malloc(tlen + 1);
			memcpy(thought, nb_buf_cstr(&cd), tlen);
			thought[tlen] = '\0';
			while (tlen > 0 && isspace((unsigned char)thought[tlen-1]))
				thought[--tlen] = '\0';
			char *t = thought;
			if (strncasecmp(t, "Thought:", 8) == 0) {
				t += 8;
				while (*t == ' ') t++;
			}
			if (*t) {
				response->content = strdup(t);
				if (thought_cb)
					thought_cb(t, thought_ud);
			}
			free(thought);
		}

		const char *ap = action_pos + 7;
		while (*ap == ' ') ap++;
		char tool_name[64] = {0};
		int ni = 0;
		while (*ap && *ap != '(' && *ap != '\n' && ni < 63)
			tool_name[ni++] = *ap++;
		char *args = strdup("{}");
		if (*ap == '(') {
			ap++;
			const char *args_start = ap;
			int depth = 1;
			while (*ap && depth > 0) {
				if (*ap == '(') depth++;
				else if (*ap == ')') depth--;
				ap++;
			}
			size_t alen = (size_t)((ap - 1) - args_start);
			free(args);
			args = (char *)malloc(alen + 1);
			memcpy(args, args_start, alen);
			args[alen] = '\0';
		}
		response->tool_calls = (struct tool_call *)calloc(1, sizeof(*response->tool_calls));
		response->tool_call_count = 1;
		response->tool_calls[0].id = strdup(("call_mock_" + std::to_string(idx)).c_str());
		response->tool_calls[0].name = strdup(tool_name);
		response->tool_calls[0].arguments = args;
	} else {
		const char *content = nb_buf_cstr(&cd);
		char *final_pos = strcasestr_local(nb_buf_cstr(&cd), "Final:");
		if (final_pos)
			mock_emit_legacy_thought(nb_buf_cstr(&cd), final_pos, thought_cb,
						 thought_ud);
		response->content = strdup(content);
		if (!final_pos && thought_cb && response->content &&
		    *response->content)
			thought_cb(response->content, thought_ud);
	}

	return 200;
}

static void multi_mock_destroy(struct model *self)
{
	if (self && self->handle) {
		free(self->handle);
		self->handle = NULL;
	}
	free(self);
}

static struct model *create_multi_mock_llm(const char **responses, int count)
{
	struct model *m = (struct model *)calloc(1, sizeof(*m));
	if (!m) return NULL;
	strncpy(m->provider, "mock", sizeof(m->provider) - 1);
	strncpy(m->model_id, "mock-model", sizeof(m->model_id) - 1);
	strncpy(m->api_key, "mock-key", sizeof(m->api_key) - 1);
	strncpy(m->api_base, "http://localhost:1", sizeof(m->api_base) - 1);
	m->context_limit = 128000;
	m->timeout_seconds = 60;
	m->chat = multi_mock_chat;
	m->chat_with_tools = multi_mock_chat_with_tools;
	m->generate = NULL;
	m->destroy = multi_mock_destroy;
	struct multi_mock_data *d = (struct multi_mock_data *)calloc(1, sizeof(*d));
	d->responses = responses;
	d->count = count;
	d->call_count = 0;
	d->should_fail = 0;
	m->handle = d;
	return m;
}

struct slot_mock_data {
	int call_count;
	int last_msg_count;
	int duplicate_provider_ids;
	int empty_provider_ids;
	char assistant_tool_call_ids[2][128];
	char tool_message_ids[2][128];
};

static int slot_mock_chat(struct model *self, const char *system_prompt, const char **messages,
			  int n, const struct model_chat_options *opts, sse_callback cb,
			  void *user_data)
{
	(void)self;

	(void)system_prompt;
	(void)messages;
	(void)n;
	(void)opts;
	(void)cb;
	(void)user_data;
	return 200;
}

static int slot_mock_chat_with_tools(struct model *self, const char *system_prompt,
				     struct chat_message *messages, int msg_count,
				     struct tool_desc *tools, int tool_count,
				     struct chat_response *response, sse_callback thought_cb,
				     void *thought_ud)
{
	struct slot_mock_data *d = (struct slot_mock_data *)self->handle;

	(void)system_prompt;
	(void)tools;
	(void)tool_count;
	memset(response, 0, sizeof(*response));
	d->last_msg_count = msg_count;
	d->call_count++;
	if (d->call_count == 1) {
		if (thought_cb)
			thought_cb("run two tools", thought_ud);
		response->content = strdup("run two tools");
		response->tool_call_count = 2;
		response->tool_calls = (struct tool_call *)calloc(
			2, sizeof(*response->tool_calls));
		if (!response->tool_calls)
			return NB_ERR_NOMEM;
		if (!d->empty_provider_ids) {
			response->tool_calls[0].id = strdup(d->duplicate_provider_ids ?
				 "slot_call_dup" : "slot_call_0");
		}
		response->tool_calls[0].name = strdup("slot_a");
		response->tool_calls[0].arguments = strdup("{\"n\":1}");
		if (!d->empty_provider_ids) {
			response->tool_calls[1].id = strdup(d->duplicate_provider_ids ?
				 "slot_call_dup" : "slot_call_1");
		}
		response->tool_calls[1].name = strdup("slot_b");
		response->tool_calls[1].arguments = strdup("{\"n\":2}");
		return 200;
	}
	for (int i = 0; i < msg_count; i++) {
		if (messages[i].tool_calls && messages[i].tool_call_count >= 2) {
			snprintf(d->assistant_tool_call_ids[0],
				 sizeof(d->assistant_tool_call_ids[0]), "%s",
				 messages[i].tool_calls[0].id);
			snprintf(d->assistant_tool_call_ids[1],
				 sizeof(d->assistant_tool_call_ids[1]), "%s",
				 messages[i].tool_calls[1].id);
		}
		if (messages[i].tool_call_id) {
			int out = d->tool_message_ids[0][0] ? 1 : 0;
			if (out < 2) {
				snprintf(d->tool_message_ids[out],
					 sizeof(d->tool_message_ids[out]), "%s",
					 messages[i].tool_call_id);
			}
		}
	}
	response->content = strdup("done with both tools");
	if (thought_cb)
		thought_cb(response->content, thought_ud);
	return 200;
}

static void slot_mock_destroy(struct model *self)
{
	if (!self)
		return;
	free(self->handle);
	free(self);
}

static struct model *create_slot_mock_llm(struct slot_mock_data **out)
{
	struct model *m = (struct model *)calloc(1, sizeof(*m));
	struct slot_mock_data *d;

	if (!m)
		return NULL;
	d = (struct slot_mock_data *)calloc(1, sizeof(*d));
	if (!d) {
		free(m);
		return NULL;
	}
	strncpy(m->provider, "mock", sizeof(m->provider) - 1);
	strncpy(m->model_id, "slot-mock", sizeof(m->model_id) - 1);
	strncpy(m->api_key, "mock-key", sizeof(m->api_key) - 1);
	m->context_limit = 128000;
	m->timeout_seconds = 60;
	m->chat = slot_mock_chat;
	m->chat_with_tools = slot_mock_chat_with_tools;
	m->destroy = slot_mock_destroy;
	m->handle = d;
	if (out)
		*out = d;
	return m;
}

/* ---- basic fixture ---- */

class ReactTest : public ::testing::Test {
protected:
	struct tool_registry tools;
	struct tokenizer *tok;
	struct compress_config cfg;

	void SetUp() override {
		tool_registry_init(NULL, &tools);
		tok = tokenizer_create(NULL, "gpt-4o", 128000);
		memset(&cfg, 0, sizeof(cfg));
		cfg.max_context_tokens = 128000;
		cfg.max_history_rounds = 6;
		cfg.summarize_threshold_ratio = 0.8;
		cfg.compress_target_ratio = 0.5;
	}
	void TearDown() override {
		tokenizer_destroy(tok);

		tool_registry_cleanup(&tools);
	}
};

/* ---- mock LLM fixture ---- */

class MockLlmTest : public ::testing::Test {
protected:
	struct tool_registry tools;
	struct tokenizer *tok;
	struct compress_config cfg;
	struct model *llm;
	struct mock_llm_data *llm_data;
	void SetUp() override {
		tool_registry_init(NULL, &tools);
		tok = tokenizer_create(NULL, "gpt-4o", 128000);
		memset(&cfg, 0, sizeof(cfg));
		cfg.max_context_tokens = 128000;
		cfg.max_history_rounds = 6;
		cfg.summarize_threshold_ratio = 0.8;
		cfg.compress_target_ratio = 0.5;
		llm = NULL;
		llm_data = NULL;
	}
	void TearDown() override {
		if (llm) model_destroy(llm);
		tokenizer_destroy(tok);
		tool_registry_cleanup(&tools);
	}
	void setup_llm_with_response(const char *response) {
		llm = create_mock_llm(response);
		llm_data = (struct mock_llm_data *)llm->handle;
	}
	void setup_streaming_llm_with_response(const char *response) {
		llm = create_mock_streaming_llm(response);
		llm_data = (struct mock_llm_data *)llm->handle;
	}
};

/* ============================================= */
/* Basic React tests                             */
/* ============================================= */

struct iteration_memory_probe {
	struct react_context *ctx;
	int calls = 0;
	int final_call = 40;
	int terminal_error = 0;
};

static int iteration_memory_chat(struct model *self, const char *, struct chat_message *messages,
				 int message_count, struct tool_desc *tools, int tool_count,
				 struct chat_response *response, sse_callback, void *)
{
	auto *probe = static_cast<iteration_memory_probe *>(self->handle);

	probe->calls++;
	char *scratch NB_CLEANUP(nb_charp_cleanup) = static_cast<char *>(malloc(1024 * 1024));
	if (!scratch)
		return NB_ERR_NOMEM;
	memset(scratch, 'x', 1024 * 1024);
	for (int i = 0; i < message_count; i++) {
		if (messages[i].tool_call_count == 0)
			continue;
		EXPECT_STREQ(messages[i].content, "thinking");
		EXPECT_STREQ(messages[i].reasoning_content, "reasoning");
		EXPECT_STREQ(messages[i].tool_calls[0].name, "test_tool");
		EXPECT_STREQ(messages[i].tool_calls[0].arguments, "{}");
	}
	EXPECT_EQ(tool_count, probe->calls == 1 ? 1 : 2);
	if (tool_count == 2)
		EXPECT_STREQ(tools[0].name, "late_tool");

	if (probe->calls == probe->final_call) {
		response->content = strdup("completed");
		if (probe->terminal_error == NB_ERR_CANCELLED)
			react_cancel(probe->ctx);
		return probe->terminal_error;
	}
	response->content = strdup("thinking");
	response->reasoning_content = strdup("reasoning");
	response->tool_calls =
		static_cast<struct tool_call *>(calloc(1, sizeof(*response->tool_calls)));
	if (!response->tool_calls)
		return NB_ERR_NOMEM;
	response->tool_call_count = 1;
	response->tool_calls[0].name = strdup("test_tool");
	response->tool_calls[0].arguments = strdup("{}");
	return 0;
}

static int register_late_tool(const char *, struct tool_result *result, void *data)
{
	auto *probe = static_cast<iteration_memory_probe *>(data);
	if (probe->calls == 1) {
		int rc = tool_register_borrow(TOOL_ORIGIN_BUILTIN, probe->ctx->tools, "late_tool",
					      "Registered during a turn", "{}", test_tool_fn,
					      nullptr, nullptr);
		if (rc != 0)
			return rc;
	}
	return tool_result_success_text_copy(result, "ok");
}

TEST_F(ReactTest, OwnedResponsesPreserveMessagesAcrossIterations)
{
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	iteration_memory_probe probe = {ctx};
	struct model model = {};
	strcpy(model.api_key, "mock");
	model.handle = &probe;
	model.chat_with_tools = iteration_memory_chat;
	ctx->llm_model = &model;
	ctx->hitl.enabled = 0;
	EXPECT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "Test tool", "{}",
				       register_late_tool, &probe, nullptr),
		  0);
	EXPECT_EQ(react_run(ctx, "Exercise request lifetimes", nullptr, nullptr), 0);
	EXPECT_EQ(probe.calls, 40);

	EXPECT_STREQ(ctx->final_answer, "completed");
	EXPECT_NE(ctx->steps, nullptr);
	if (ctx->steps)
		EXPECT_STREQ(ctx->steps->content, "thinking");
	react_context_destroy(ctx);
}

TEST_F(ReactTest, OwnedResponsesHandleErrorCancellationAndIterationLimit)
{
	for (int terminal : std::initializer_list<int>{NB_ERR_IO, NB_ERR_CANCELLED, 0}) {
		auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
		ASSERT_NE(ctx, nullptr);
		iteration_memory_probe probe = {ctx};
		probe.final_call = 3;
		probe.terminal_error = terminal;
		struct model model = {};
		strcpy(model.api_key, "mock");
		model.handle = &probe;
		model.chat_with_tools = iteration_memory_chat;
		ctx->llm_model = &model;
		ctx->hitl.enabled = 0;
		ctx->max_iterations = terminal == 0 ? 2 : 3;
		EXPECT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool",
					       "Test tool", "{}", register_late_tool, &probe,
					       nullptr),
			  0);
		EXPECT_LT(react_run(ctx, "Exercise early exit", nullptr, nullptr), 0);
		EXPECT_EQ(probe.calls, ctx->max_iterations);

		react_context_destroy(ctx);
		EXPECT_EQ(tool_unregister(&tools, "test_tool"), 0);
		EXPECT_EQ(tool_unregister(&tools, "late_tool"), 0);
	}
}

TEST_F(ReactTest, MediaInstructionsFollowTheSelectedModelAndToolAvailability)
{
	struct model video = {};
	std::strcpy(video.provider, "volcengine");
	std::strcpy(video.model_id, "doubao-seedance-2-0-mini-260615");
	std::strcpy(video.api_key, "credential-excluded");
	std::strcpy(video.references.instructions, "Prefer source motion.");
	ASSERT_EQ(vid_gen_init(&tools, &video, nullptr), NB_OK);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->tool_models.video = &video;
	char *first NB_CLEANUP(nb_charp_cleanup) = react_system_prompt_create(ctx);
	EXPECT_NE(std::string(first).find("images=9, videos=3, audios=3"), std::string::npos);
	EXPECT_NE(std::string(first).find("Prefer source motion."), std::string::npos);
	EXPECT_EQ(std::string(first).find("credential-excluded"), std::string::npos);
	std::strcpy(video.model_id, "doubao-seedance-2-5-flash-260901");
	video.references = {};
	char *second NB_CLEANUP(nb_charp_cleanup) = react_system_prompt_create(ctx);
	EXPECT_NE(std::string(second).find("images=10, videos=5, audios=5"), std::string::npos);
	EXPECT_EQ(std::string(second).find("Prefer source motion."), std::string::npos);
	EXPECT_EQ(tool_disable(&tools, "vid_gen"), NB_OK);
	char *disabled NB_CLEANUP(nb_charp_cleanup) = react_system_prompt_create(ctx);
	EXPECT_EQ(std::string(disabled).find("vid_gen active"), std::string::npos);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, CreateDestroy) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_INIT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_NONE);
	EXPECT_EQ(ctx->last_error_code, 0);
	EXPECT_EQ(ctx->max_iterations, 2048);
	EXPECT_EQ(ctx->hitl.enabled, 1);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, DefaultToolTimeoutAndRetries) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	EXPECT_EQ(ctx->tool_timeout_seconds, 300);
	EXPECT_EQ(ctx->tool_max_retries, 3);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, Reset) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->state = REACT_STATE_THINKING;
	react_reset(ctx);
	EXPECT_EQ(ctx->state, REACT_STATE_INIT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_NONE);
	EXPECT_EQ(ctx->last_error_code, 0);
	EXPECT_EQ(ctx->steps, nullptr);
	EXPECT_EQ(ctx->step_count, 0);
	EXPECT_EQ(ctx->cancelled, 0);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, CancelAndAbort) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	react_cancel(ctx);
	EXPECT_EQ(ctx->cancelled, 1);
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_TRUE(ctx->state == REACT_STATE_ABORT ||
		    ctx->state == REACT_STATE_DONE);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, CancelFn) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	EXPECT_EQ(ctx->cancelled, 0);
	react_cancel(ctx);
	EXPECT_EQ(ctx->cancelled, 1);
	react_cancel(nullptr);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, CreateStep) {

	struct react_step *s NB_CLEANUP(react_steps_clear) =
		react_step_create(REACT_STEP_THOUGHT, "thinking", nullptr, nullptr, nullptr);
	ASSERT_NE(s, nullptr);
	EXPECT_EQ(s->type, REACT_STEP_THOUGHT);
	EXPECT_STREQ(s->content, "thinking");
}

TEST_F(ReactTest, CreateStepWithTool) {

	struct react_step *s NB_CLEANUP(react_steps_clear) = react_step_create(
		REACT_STEP_ACTION, "calling tool", "test_tool", "{\"prompt\":\"hi\"}", nullptr);
	ASSERT_NE(s, nullptr);
	EXPECT_EQ(s->type, REACT_STEP_ACTION);
	EXPECT_STREQ(s->tool_name, "test_tool");
	EXPECT_STREQ(s->tool_args, "{\"prompt\":\"hi\"}");
}

TEST_F(ReactTest, StepNames) {
	EXPECT_STREQ(react_step_type_name(REACT_STEP_THOUGHT), "Thought");
	EXPECT_STREQ(react_step_type_name(REACT_STEP_ACTION), "Action");
	EXPECT_STREQ(react_step_type_name(REACT_STEP_OBSERVATION), "Observation");
	EXPECT_STREQ(react_step_type_name(REACT_STEP_FINAL), "Final");
}

TEST_F(ReactTest, StateNames) {
	EXPECT_STREQ(react_state_name(REACT_STATE_INIT), "INIT");
	EXPECT_STREQ(react_state_name(REACT_STATE_THINKING), "THINKING");
	EXPECT_STREQ(react_state_name(REACT_STATE_DONE), "DONE");
	EXPECT_STREQ(react_state_name(REACT_STATE_ABORT), "ABORT");
	EXPECT_STREQ(react_state_name(REACT_STATE_TOOL_FAIL), "TOOL_FAIL");
	EXPECT_STREQ(react_state_name(REACT_STATE_ACTING), "ACTING");
	EXPECT_STREQ(react_state_name(REACT_STATE_OBSERVING), "OBSERVING");
}

TEST_F(ReactTest, OutcomeNames) {
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_NONE), "none");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_SUCCESS), "success");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_CANCELLED), "cancelled");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_TIMEOUT), "timeout");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_MAX_ITERATIONS),
		     "max_iterations");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_LLM_ERROR),
		     "llm_error");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_TOOL_ERROR),
		     "tool_error");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_GUARDRAIL_DENIED),
		     "guardrail_denied");
	EXPECT_STREQ(react_outcome_name(REACT_OUTCOME_INTERNAL_ERROR),
		     "internal_error");
}

TEST_F(ReactTest, DestroyNull) {
	EXPECT_NO_FATAL_FAILURE(react_context_destroy(nullptr));
}

TEST_F(ReactTest, ResetNull) {
	EXPECT_NO_FATAL_FAILURE(react_reset(nullptr));
}

TEST_F(ReactTest, StepDestroyNull) {
	EXPECT_NO_FATAL_FAILURE(react_step_destroy(nullptr));
}

TEST_F(ReactTest, ToolRegistryIntegration) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "Generate text",
			     "{\"type\":\"object\"}", test_tool_fn, nullptr, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	EXPECT_EQ(ctx->tools->count, 1);
	struct tool_entry *e = tool_borrow(ctx->tools, "test_tool");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "test_tool");
	react_context_destroy(ctx);
}

TEST_F(ReactTest, RunBasic) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	int rc = react_run(ctx, "hello world", nullptr, nullptr);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, RunNullInput) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	int rc = react_run(ctx, nullptr, nullptr, nullptr);
	EXPECT_NE(rc, 0);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, NullContext)
{
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(nullptr, tok, &cfg, nullptr);
	EXPECT_NE(ctx, nullptr);
}

TEST_F(ReactTest, RunWithCallback)
{
	int callback_count = 0;
	auto cb = [](const struct react_output_event *event, void *ud) -> int {
		(void)event;
		++*static_cast<int *>(ud);
		return 0;
	};
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	struct model *m = create_mock_llm("Thought: ok\nFinal: done");
	ASSERT_NE(m, nullptr);
	ctx->llm_model = m;
	react_run(ctx, "test input", cb, &callback_count);
	react_context_destroy(ctx);
	model_destroy(m);
	EXPECT_GT(callback_count, 0);
}

TEST_F(MockLlmTest, CallbackReceivesStructuredToolStatus) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool",
			     R"({"type":"object","properties":{"prompt":{"type":"string"}}})",
			     test_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: use tool.\nAction: test_tool({\"prompt\":\"hi\"})\n",
		"Final: done"
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	struct callback_state {
		int action_start_count;
		int saw_observation_done;
	} state = {0, 0};
	auto cb = [](const struct react_output_event *event, void *ud) -> int {
		struct callback_state *state = (struct callback_state *)ud;
		if (event->type == REACT_STEP_ACTION &&
		    event->status == REACT_OUTPUT_STARTED &&
		    event->tool_name &&
		    strcmp(event->tool_name, "test_tool") == 0 &&
		    event->tool_args &&
		    strcmp(event->tool_args, "{\"prompt\":\"hi\"}") == 0) {
			state->action_start_count++;
		}
		if (event->type == REACT_STEP_OBSERVATION &&
		    event->status == REACT_OUTPUT_COMPLETED &&
		    event->error_code == 0) {
			state->saw_observation_done = 1;
		}
		return 0;
	};

	EXPECT_EQ(react_run(ctx, "use tool", cb, &state), 0);
	EXPECT_EQ(state.action_start_count, 1);
	EXPECT_EQ(state.saw_observation_done, 1);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, MaxIterationsAbort) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->max_iterations = 1;
	react_run(ctx, "test", nullptr, nullptr);
	EXPECT_TRUE(ctx->state == REACT_STATE_ABORT ||
		    ctx->state == REACT_STATE_DONE);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, ToolFailThresholdThree) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "failing_tool", "Always fails", "{}",
			     failing_tool_fn, nullptr, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	EXPECT_EQ(ctx->tool_max_retries, 3);
	react_context_destroy(ctx);
}

/* ============================================= */
/* Mock LLM tests: full ReAct cycle              */
/* ============================================= */

TEST_F(MockLlmTest, LlmFinalDirectly) {
	setup_llm_with_response("Final: Hello, I can help with that.");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(ctx->final_answer && strstr(ctx->final_answer, "Hello"));
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ContinuationWordingWithoutCompactionRemainsFinal) {
	setup_llm_with_response("Let me understand the requested explanation.");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	EXPECT_EQ(react_run(ctx, "explain this", nullptr, nullptr), 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_STREQ(ctx->final_answer,
		"Let me understand the requested explanation.");
	EXPECT_EQ(ctx->incomplete_final_retry_count, 0);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LlmThoughtAndFinal) {
	setup_llm_with_response("Thought: Let me think.\nFinal: Here is my answer.");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "what is 2+2?", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(ctx->final_answer && strstr(ctx->final_answer, "Here is my answer"));
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LlmActionToolCall) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool", "{}",
			     test_tool_fn, nullptr, nullptr);
	setup_llm_with_response("Thought: Using test tool.\nAction: test_tool({\"prompt\":\"hi\"})\n\nFinal: Done.");
	struct react_context *ctx2 = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx2, nullptr);
	ctx2->llm_model = llm;
	ctx2->max_iterations = 5;
	int cb_count = 0;
	auto cb = [](const struct react_output_event *event, void *ud) -> int {
		(void)event;
		int *n = (int *)ud;
		(*n)++;
		return 0;
	};
	react_run(ctx2, "use the test tool", cb, &cb_count);
	EXPECT_TRUE(ctx2->state == REACT_STATE_DONE ||
		    ctx2->state == REACT_STATE_ABORT);
	react_context_destroy(ctx2);
}

TEST_F(MockLlmTest, LlmStreamingFinal) {
	setup_streaming_llm_with_response("Final: streamed answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "stream test", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_NE(ctx->final_answer, nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LlmToolFailRetries) {
	int call_count = 0;
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "fail_tool", "Fails every time", "{}",
			     failing_tool_fn, nullptr, nullptr);
	setup_llm_with_response("Thought: try fail_tool.\nAction: fail_tool({\"q\":\"test\"})");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	react_run(ctx, "call failing tool", nullptr, nullptr);
	EXPECT_TRUE(ctx->state == REACT_STATE_DONE ||
		    ctx->state == REACT_STATE_ABORT);
	EXPECT_GE(ctx->step_count, 1);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LlmToolFailMaxRetries) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "fail_tool", "Fails every time", "{}",
			     failing_tool_fn, nullptr, nullptr);
	setup_llm_with_response("Thought: try again.\nAction: fail_tool({\"q\":\"test\"})");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 10;
	ctx->tool_max_retries = 3;
	react_run(ctx, "keep calling failing tool", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(ctx->final_answer && strstr(ctx->final_answer, "failed"));
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LlmCallCount) {
	setup_llm_with_response("Final: direct answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "simple question", nullptr, nullptr);
	EXPECT_EQ(llm_data->call_count, 1);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LlmMultiStepCallCount) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool", "{}",
			     test_tool_fn, nullptr, nullptr);
	setup_llm_with_response(
		"Thought: Step 1.\nAction: test_tool({\"prompt\":\"hi\"})");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	react_run(ctx, "multi-step question", nullptr, nullptr);
	EXPECT_GE(llm_data->call_count, 1);
	react_context_destroy(ctx);
}

/* ---- Multi-response termination tests ---- */

TEST_F(MockLlmTest, ActionThenFinal) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool", "{}",
			     test_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Using tool.\nAction: test_tool({\"p\":\"1\"})\n",
		"Thought: Tool done.\nFinal: The answer is here."
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int rc = react_run(ctx, "do it", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "answer is here") != nullptr);
	react_context_destroy(ctx);
}

static bool event_recorder_has_name(struct morph_event_recorder *rec,
				    const char *name)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0;
		cJSON_Delete(root);
		if (matched)
			return true;
	}
	return false;
}

static std::string event_recorder_data_string(
	struct morph_event_recorder *rec, const char *name, const char *key)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		cJSON *name_item;
		cJSON *data;
		cJSON *value;
		bool matched;
		std::string result;

		if (!root)
			continue;
		name_item = cJSON_GetObjectItem(root, "name");
		data = cJSON_GetObjectItem(root, "data");
		value = cJSON_IsObject(data) ? cJSON_GetObjectItem(data, key) :
			nullptr;
		matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0;
		if (matched && cJSON_IsString(value))
			result = value->valuestring;
		cJSON_Delete(root);
		if (matched)
			return result;
	}
	return "";
}

static int event_recorder_count_name(struct morph_event_recorder *rec,
				     const char *name)
{
	int count = 0;

	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		if (cJSON_IsString(name_item) &&
		    strcmp(name_item->valuestring, name) == 0)
			count++;
		cJSON_Delete(root);
	}
	return count;
}

static int event_recorder_index_name(struct morph_event_recorder *rec,
				     const char *name)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0;
		cJSON_Delete(root);
		if (matched)
			return (int)i;
	}
	return -1;
}

static bool event_recorder_observation_has_artifacts(
	struct morph_event_recorder *rec)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		cJSON *data = cJSON_GetObjectItem(root, "data");
		cJSON *artifacts = cJSON_IsObject(data) ?
			cJSON_GetObjectItem(data, "artifacts") : NULL;
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, "react.observation") == 0 &&
			cJSON_IsArray(artifacts) &&
			cJSON_GetArraySize(artifacts) > 0;
		cJSON_Delete(root);
		if (matched)
			return true;
	}
	return false;
}

static int event_recorder_nth_index_name(struct morph_event_recorder *rec,
					 const char *name, int nth)
{
	int seen = 0;

	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0;
		cJSON_Delete(root);
		if (!matched)
			continue;
		if (seen == nth)
			return (int)i;
		seen++;
	}
	return -1;
}

static bool event_recorder_has_outcome(struct morph_event_recorder *rec,
				       const char *name,
				       const char *outcome)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		cJSON *data = cJSON_GetObjectItem(root, "data");
		cJSON *outcome_item = data ?
			cJSON_GetObjectItem(data, "outcome") : nullptr;
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0 &&
			cJSON_IsString(outcome_item) &&
			strcmp(outcome_item->valuestring, outcome) == 0;
		cJSON_Delete(root);
		if (matched)
			return true;
	}
	return false;
}

static bool event_recorder_has_auth_required(struct morph_event_recorder *rec,
					     const char *backend,
					     const char *tool)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		cJSON *type_item = cJSON_GetObjectItem(root, "type");
		cJSON *data = cJSON_GetObjectItem(root, "data");
		cJSON *kind_item = data ?
			cJSON_GetObjectItem(data, "kind") : nullptr;
		cJSON *backend_item = data ?
			cJSON_GetObjectItem(data, "backend") : nullptr;
		cJSON *tool_item = data ?
			cJSON_GetObjectItem(data, "tool") : nullptr;
		cJSON *retryable = data ?
			cJSON_GetObjectItem(data, "retryable") : nullptr;
		bool matched = cJSON_IsString(type_item) &&
			strcmp(type_item->valuestring, "hitl") == 0 &&
			cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, "auth.required") == 0 &&
			cJSON_IsString(kind_item) &&
			strcmp(kind_item->valuestring, "auth_required") == 0 &&
			cJSON_IsString(backend_item) &&
			strcmp(backend_item->valuestring, backend) == 0 &&
			cJSON_IsString(tool_item) &&
			strcmp(tool_item->valuestring, tool) == 0 &&
			cJSON_IsTrue(retryable);
		cJSON_Delete(root);
		if (matched)
			return true;
	}
	return false;
}

static std::string event_recorder_turn_id(struct morph_event_recorder *rec,
					  const char *name)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		cJSON *turn_id = cJSON_GetObjectItem(root, "turn_id");
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0 &&
			cJSON_IsString(turn_id);
		std::string out = matched ? turn_id->valuestring : "";
		cJSON_Delete(root);
		if (matched)
			return out;
	}
	return "";
}

static std::string event_recorder_tool_call_id(
	struct morph_event_recorder *rec, const char *name, int nth)
{
	int seen = 0;

	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		cJSON *data = cJSON_GetObjectItem(root, "data");
		cJSON *tool_call_id = cJSON_IsObject(data) ?
			cJSON_GetObjectItem(data, "tool_call_id") : nullptr;
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0;
		std::string out = matched && seen == nth &&
			cJSON_IsString(tool_call_id) ? tool_call_id->valuestring : "";
		cJSON_Delete(root);
		if (!matched)
			continue;
		if (seen == nth)
			return out;
		seen++;
	}
	return "";
}

static std::string event_recorder_tool_input(
	struct morph_event_recorder *rec, const char *tool)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);

		if (!root)
			continue;
		cJSON *name = cJSON_GetObjectItem(root, "name");
		cJSON *data = cJSON_GetObjectItem(root, "data");
		cJSON *tool_item = cJSON_IsObject(data) ?
			cJSON_GetObjectItem(data, "tool") : nullptr;
		cJSON *args = cJSON_IsObject(data) ?
			cJSON_GetObjectItem(data, "args") : nullptr;
		cJSON *input = cJSON_IsObject(args) ?
			cJSON_GetObjectItem(args, "input") : nullptr;
		bool matched = cJSON_IsString(name) &&
			strcmp(name->valuestring, "tool.call") == 0 &&
			cJSON_IsString(tool_item) &&
			strcmp(tool_item->valuestring, tool) == 0;
		std::string out = matched && cJSON_IsString(input) ?
			input->valuestring : "";

		cJSON_Delete(root);
		if (matched)
			return out;
	}
	return "";
}

static bool event_recorder_all_turn_ids_match(struct morph_event_recorder *rec,
					      const char *turn_id)
{
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *type = cJSON_GetObjectItem(root, "type");
		cJSON *id = cJSON_GetObjectItem(root, "turn_id");
		bool checked = cJSON_IsString(type) &&
			(strcmp(type->valuestring, "react") == 0 ||
			 strcmp(type->valuestring, "tool") == 0 ||
			 strcmp(type->valuestring, "artifact") == 0 ||
			 strcmp(type->valuestring, "hitl") == 0);
		bool ok = !checked || (cJSON_IsString(id) &&
			strcmp(id->valuestring, turn_id) == 0);
		cJSON_Delete(root);
		if (!ok)
			return false;
	}
	return true;
}

static bool event_recorder_named_text_valid_utf8(struct morph_event_recorder *rec,
						 const char *name)
{
	bool seen = false;

	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		if (nb_utf8_validate(nb_str_from_cstr(json), NULL) != NB_UTF8_OK)
			return false;
		cJSON *root = cJSON_Parse(json);
		if (!root)
			return false;
		cJSON *name_item = cJSON_GetObjectItem(root, "name");
		cJSON *data = cJSON_GetObjectItem(root, "data");
		cJSON *text = cJSON_IsObject(data) ?
			cJSON_GetObjectItem(data, "text") : nullptr;
		bool matched = cJSON_IsString(name_item) &&
			strcmp(name_item->valuestring, name) == 0;
		if (matched) {
			seen = true;
			if (cJSON_IsString(text) &&
			    nb_utf8_validate(nb_str_from_cstr(text->valuestring), NULL) !=
				    NB_UTF8_OK) {
				cJSON_Delete(root);
				return false;
			}
		}
		cJSON_Delete(root);
	}
	return seen;
}

static std::string event_recorder_join_text(struct morph_event_recorder *rec,
					    const char *expected_name)
{
	std::string out;
	for (size_t i = 0; i < morph_event_recorder_count(rec); i++) {
		const char *json = morph_event_recorder_borrow(rec, i);
		cJSON *root = cJSON_Parse(json);
		if (!root)
			continue;
		cJSON *name = cJSON_GetObjectItem(root, "name");
		cJSON *data = cJSON_GetObjectItem(root, "data");
		cJSON *text = cJSON_IsObject(data) ?
			cJSON_GetObjectItem(data, "text") : nullptr;
		if (cJSON_IsString(name) && cJSON_IsString(text) &&
		    strcmp(name->valuestring, expected_name) == 0)
			out += text->valuestring;
		cJSON_Delete(root);
	}
	return out;
}

struct compaction_memory_probe {
	struct react_context *ctx;
	struct morph_event_recorder *recorder;
	int observed = 0;
	const char *expected_hook_context = nullptr;
};

static int record_compaction_memory(const struct morph_event *event, void *data)
{
	auto *probe = static_cast<compaction_memory_probe *>(data);
	if (strcmp(event->name, "react.compaction.completed") == 0) {
		if (probe->expected_hook_context) {
			EXPECT_NE(probe->ctx->hook_context, nullptr);
			if (probe->ctx->hook_context)
				EXPECT_NE(strstr(probe->ctx->hook_context,
					probe->expected_hook_context), nullptr);
		}
		probe->observed++;
	}
	return morph_event_recorder_cb(event, probe->recorder);
}

TEST_F(MockLlmTest, EmptyCompactionSummaryReplacesEarlierToolError)
{
	llm = create_mock_llm("");
	ASSERT_NE(llm, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->history_compaction_prompt = strdup("Write a plain text checkpoint.");
	ctx->last_error_detail = strdup(
		"tool error: wait_ms must be an integer from 0 to 60000");
	char *summary = nullptr;
	EXPECT_EQ(ctx->compress.summarize("Summarize the work.", ctx->compress.summarize_user_data,
					  &summary),
		  NB_ERR_PROTOCOL);
	EXPECT_EQ(summary, nullptr);
	ASSERT_NE(ctx->last_error_detail, nullptr);
	EXPECT_STREQ(ctx->last_error_detail,
		"Context compression returned an empty summary from the model.");
	static_cast<mock_llm_data *>(llm->handle)->response = "Continuation checkpoint";
	EXPECT_EQ(ctx->compress.summarize("Summarize the work.",
		ctx->compress.summarize_user_data, &summary), 0);
	ASSERT_NE(summary, nullptr);
	EXPECT_STREQ(summary, "Continuation checkpoint");
	EXPECT_EQ(ctx->last_error_detail, nullptr);
	free(summary);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, DefaultCheckpointRequiresCompleteFields)
{
	llm = create_mock_llm("{\"objective\":\"Render the video\"}");
	ASSERT_NE(llm, nullptr);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	char *summary = nullptr;
	EXPECT_EQ(ctx->compress.summarize("Build passed; review pending.", ctx, &summary),
		  NB_ERR_PROTOCOL);
	EXPECT_EQ(summary, nullptr);
	const char *complete = "{\"objective\":\"Render video\",\"constraints\":\"Chinese\","
		"\"completed_work\":\"Build passed\",\"working_state\":\"/tmp/video.mp4\","
		"\"pending_work\":\"Visual review\",\"verification\":\"Build exit 0\"}";
	static_cast<mock_llm_data *>(llm->handle)->response = complete;
	ASSERT_EQ(ctx->compress.summarize("Build passed; review pending.", ctx, &summary), 0);
	ASSERT_NE(summary, nullptr);
	EXPECT_STREQ(summary, complete);
	free(summary);
	react_context_destroy(ctx);
}

static int record_compaction_with_stale_tool_error(const struct morph_event *event,
	void *data)
{
	auto *probe = static_cast<compaction_memory_probe *>(data);
	if (strcmp(event->name, "react.thinking") == 0) {
		free(probe->ctx->last_error_detail);
		probe->ctx->last_error_detail = strdup(
			"tool error: wait_ms must be an integer from 0 to 60000");
	}
	return morph_event_recorder_cb(event, probe->recorder);
}

TEST_F(MockLlmTest, CompactsWithinTurnAfterLargeToolResult)
{
	const char *responses[] = {
		"Thought: gather data.\nAction: large_tool({})\n",
		"Let me understand the current task before continuing.",
		"Final: continued after compaction"
	};
	char db_path[PATH_MAX];
	struct db db;
	struct session session;
	struct morph_event_recorder rec;
	size_t result_bytes = 80000;
	int active_count = 0;

	snprintf(db_path, sizeof(db_path),
		 "/tmp/morph_react_compact_%d.db", getpid());
	std::remove(db_path);
	ASSERT_EQ(db_open(NULL, &db, db_path), 0);
	ASSERT_EQ(db_init_schema(&db), 0);
	ASSERT_EQ(session_create(&db, "compact", "mock-model", &session), 0);
	ASSERT_EQ(morph_event_recorder_init(&rec), 0);
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "large_tool",
				       "Return a large result", "{}", large_tool_fn, &result_bytes,
				       nullptr),
		  0);
	cfg.max_context_tokens = 18000;
	cfg.max_history_rounds = 6;
	cfg.in_turn_compaction = 1;
	cfg.protocol_reserve_tokens = 0;
	cfg.summarize_threshold_ratio = 0.8;
	cfg.compress_target_ratio = 0.5;
	cfg.tool_result_max_tokens = 20000;
	cfg.compaction_user_message_tokens = 2000;
	cfg.compaction_summary_max_tokens = 1000;
	llm = create_multi_mock_llm(responses, 3);
	ASSERT_NE(llm, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
		nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->history_enabled = 1;
	ctx->history_db = &db;
	ctx->history_session_id = session.id;
	ctx->compress.summarize = test_compress_cb;
	ctx->compress.summarize_user_data = nullptr;
	ASSERT_EQ(react_set_turn_id(ctx, "turn_in_turn_compaction"), 0);
	/* Keep the synthetic context budget independent of this repository's AGENTS.md. */
	ctx->workdir = strdup("/tmp");
	compaction_memory_probe memory_probe = {ctx, &rec};
	memory_probe.expected_hook_context = "COMPACT_HOOK_CONTEXT";
	std::string hook_order;
	ctx->hook_user = &hook_order;
	ctx->hook_fn = [](void *user, const char *event, const cJSON *input, cJSON **out) -> int {
		*out = cJSON_CreateObject();
		if (strcmp(event, "PreCompact") == 0 || strcmp(event, "PostCompact") == 0) {
			*static_cast<std::string *>(user) += std::string(event) + ":";
			EXPECT_STREQ(cJSON_GetObjectItem(input, "trigger")->valuestring, "auto");
		}
		if (strcmp(event, "SessionStart") == 0) {
			EXPECT_STREQ(cJSON_GetObjectItem(input, "source")->valuestring, "compact");
			*static_cast<std::string *>(user) += "SessionStart:compact";
			cJSON_AddStringToObject(*out, "context", "COMPACT_HOOK_CONTEXT");
		}
		return 0;
	};
	ASSERT_EQ(react_set_event_callback(ctx, record_compaction_memory, &memory_probe), 0);

	EXPECT_EQ(react_run(ctx, "collect the large result", nullptr, nullptr),
		0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_STREQ(ctx->final_answer, "continued after compaction");
	EXPECT_EQ(ctx->compress.in_turn_compaction, 1);
	EXPECT_TRUE(ctx->history_enabled);
	EXPECT_TRUE(event_recorder_has_name(&rec, "tool.call"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.observation"));
	EXPECT_GT(model_history_count(&db, session.id, 0), 1);
	EXPECT_EQ(ctx->in_turn_compaction_count, 1);
	EXPECT_EQ(memory_probe.observed, 1);
	EXPECT_EQ(hook_order, "PreCompact:PostCompact:SessionStart:compact");
	EXPECT_EQ(ctx->incomplete_final_retry_count, 1);
	EXPECT_TRUE(event_recorder_has_name(&rec,
		"react.compaction.completed"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.final.retry"));
	struct model_history_item *active = model_history_list(&db,
		session.id, 1, &active_count);
	ASSERT_NE(active, nullptr);
	ASSERT_GE(active_count, 2);
	bool found_summary = false;
	for (struct model_history_item *item = active; item;
	     item = item->next) {
		if (std::strcmp(item->kind, "compaction_summary") == 0)
			found_summary = true;
	}
	EXPECT_TRUE(found_summary);
	model_history_free_list(active);

	react_context_destroy(ctx);
	morph_event_recorder_cleanup(&rec);
	db_close(&db);
	std::remove(db_path);
}

TEST_F(MockLlmTest, InTurnCompactionOverBudgetRollsBackCheckpoint)
{
	char db_path[PATH_MAX];
	struct db db;
	struct session session;
	struct morph_event_recorder rec;
	snprintf(db_path, sizeof(db_path), "/tmp/morph_compact_budget_%d.db", getpid());
	std::remove(db_path);
	ASSERT_EQ(db_open(NULL, &db, db_path), 0);
	ASSERT_EQ(db_init_schema(&db), 0);
	ASSERT_EQ(session_create(&db, "budget_rollback", "mock-model", &session), 0);
	ASSERT_EQ(morph_event_recorder_init(&rec), 0);
	cfg.max_context_tokens = 1000;
	cfg.in_turn_compaction = 1;
	cfg.protocol_reserve_tokens = 0;
	cfg.summarize_threshold_ratio = 0.8;
	cfg.compress_target_ratio = 0.5;
	cfg.compaction_summary_max_tokens = 100;
	llm = create_mock_llm("Final: should not be called");
	ASSERT_NE(llm, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->history_enabled = 1;
	ctx->history_db = &db;
	ctx->history_session_id = session.id;
	ASSERT_EQ(orm_fixture_execute(&db, "CREATE TABLE compaction_usage_probe(value INTEGER)"),
		  0);
	ctx->compress.summarize_user_data = &db;
	ctx->compress.summarize = [](const char *text, void *data, char **out) -> int {
		auto *database = static_cast<struct db *>(data);
		EXPECT_TRUE(orm_fixture_transaction_idle(database));
		EXPECT_EQ(orm_fixture_execute(database,
					      "INSERT INTO compaction_usage_probe VALUES(1)"),
			  0);
		return test_compress_cb(text, nullptr, out);
	};
	ctx->system_prompt_replace = 1;
	ctx->system_prompt = strdup(std::string(8000, '!').c_str());
	compaction_memory_probe error_probe = {ctx, &rec};
	ASSERT_EQ(react_set_event_callback(ctx,
		record_compaction_with_stale_tool_error, &error_probe), 0);
	EXPECT_NE(react_run(ctx, "keep the original objective", nullptr, nullptr), 0);
	EXPECT_EQ(ctx->last_error_detail, nullptr);
	EXPECT_EQ(model_history_compaction_count(&db, session.id), 0);
	EXPECT_EQ(model_history_count(&db, session.id, 0), 1);
	EXPECT_EQ(model_history_count(&db, session.id, 1), 1);
	ASSERT_NE(ctx->history_items, nullptr);
	EXPECT_STREQ(ctx->history_items->content, "keep the original objective");
	EXPECT_TRUE(orm_fixture_transaction_idle(&db));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.compaction.failed"));
	EXPECT_FALSE(event_recorder_has_name(&rec, "react.compaction.completed"));
	char *attempt_status NB_CLEANUP(nb_charp_cleanup) = nullptr;
	int64_t usage_count = 0;
	size_t attempts = 0;

	ASSERT_EQ(orm_fixture_text_copy(
			  &db, "SELECT status FROM history_compaction_attempts ORDER BY id",
			  &attempt_status),
		  0);
	EXPECT_STREQ(attempt_status, "failed");
	ASSERT_EQ(orm_fixture_row_count(&db, "SELECT status FROM history_compaction_attempts",
					&attempts),
		  0);
	EXPECT_EQ(attempts, 1u);
	ASSERT_EQ(orm_fixture_integer(&db, "SELECT count(*) FROM compaction_usage_probe",
				      &usage_count),
		  0);
	EXPECT_EQ(usage_count, 1);
	react_context_destroy(ctx);
	morph_event_recorder_cleanup(&rec);
	db_close(&db);
	std::remove(db_path);
}

TEST_F(MockLlmTest, StreamsNativeContentSeparatelyFromThoughtUntilFinal) {
	const char *chunks[] = {
		"# ",
		"Title\n\nword",
		" between",
		" words"
	};
	llm = create_direct_stream_llm(chunks, 4,
				       "# Title\n\nword between words");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb, &rec));

	int rc = react_run(ctx, "stream final", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(event_recorder_count_name(&rec, "react.content.delta"), 4);
	EXPECT_EQ(event_recorder_join_text(&rec, "react.content.delta"),
		  "# Title\n\nword between words");
	EXPECT_EQ(event_recorder_count_name(&rec, "react.final.delta"), 0);
	EXPECT_EQ(event_recorder_count_name(&rec, "react.thought.delta"), 0);
	EXPECT_LT(event_recorder_index_name(&rec, "react.content.delta"),
		  event_recorder_index_name(&rec, "react.final"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.final"));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, StreamsNativeContentBeforeToolsAndPromotesLastResponse) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool", "{}",
			     test_tool_fn, nullptr, nullptr);
	const char *chunks[] = {"I will ", "inspect first."};
	llm = create_direct_stream_tool_llm(
		chunks, 2, "I will inspect first.", "Done.");
	struct react_context *ctx =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(
		ctx, morph_event_recorder_cb, &rec));

	int rc = react_run(ctx, "inspect", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(event_recorder_join_text(&rec, "react.content.delta"),
		  "I will inspect first.Done.");
	EXPECT_EQ(event_recorder_count_name(&rec, "react.content.delta"), 3);
	EXPECT_EQ(event_recorder_count_name(&rec, "react.final.delta"), 0);
	EXPECT_EQ(event_recorder_count_name(&rec, "react.thought.delta"), 0);
	EXPECT_LT(event_recorder_index_name(&rec, "react.content.delta"),
		  event_recorder_index_name(&rec, "tool.call"));
	ASSERT_NE(ctx->steps, nullptr);
	EXPECT_EQ(ctx->steps->type, REACT_STEP_CONTENT);
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.content.end"));
	EXPECT_FALSE(event_recorder_has_name(&rec, "react.thought.end"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.final"));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, StreamingDeltasDoNotSplitUtf8Codepoints) {
	const char *chunks[] = {
		"Thought: \xE5\x8D",
		"\x95词释义\nFi",
		"nal: 答案是\xE8\x8B",
		"\xB9果"
	};
	llm = create_direct_stream_llm(chunks, 4, "答案是苹果");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb, &rec));

	int rc = react_run(ctx, "stream utf8", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_TRUE(event_recorder_named_text_valid_utf8(&rec,
							"react.content.delta"));
	EXPECT_EQ(event_recorder_count_name(&rec, "react.final.delta"), 0);
	EXPECT_EQ(event_recorder_count_name(&rec, "react.thought.delta"), 0);
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.final"));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, EmitsStructuredToolEvents) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool",
			     R"({"type":"object","properties":{"p":{"type":"string"}}})",
			     test_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Using tool.\nAction: test_tool({\"p\":\"1\"})\n",
		"Thought: Tool done.\nFinal: The answer is here."
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb, &rec));

	int rc = react_run(ctx, "do it", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.turn.begin"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.thought.delta"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.action"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "tool.call"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "tool.running"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "tool.result"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.final"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.turn.end"));
	EXPECT_EQ(event_recorder_count_name(&rec, "react.final.delta"), 0);
	EXPECT_LT(event_recorder_index_name(&rec, "tool.call"),
		  event_recorder_index_name(&rec, "tool.running"));
	EXPECT_LT(event_recorder_index_name(&rec, "tool.running"),
		  event_recorder_index_name(&rec, "tool.result"));
	EXPECT_TRUE(event_recorder_has_outcome(&rec, "react.turn.end",
					       "success"));
	std::string turn_id = event_recorder_turn_id(&rec, "react.turn.begin");
	ASSERT_FALSE(turn_id.empty());
	EXPECT_TRUE(event_recorder_all_turn_ids_match(&rec, turn_id.c_str()));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, EmitsToolStreamEventsFromToolThread) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "stream_tool", "Streams from tool", "{}",
			     streaming_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Using streaming tool.\nAction: stream_tool({})\n",
		"Thought: Tool done.\nFinal: Streamed."
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb,
					      &rec));

	int rc = react_run(ctx, "do it", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(event_recorder_count_name(&rec, "tool.stream.delta"), 2);
	EXPECT_TRUE(event_recorder_has_name(&rec, "tool.result"));
	std::string tool_call_id =
		event_recorder_tool_call_id(&rec, "tool.call", 0);
	ASSERT_FALSE(tool_call_id.empty());
	EXPECT_EQ(event_recorder_tool_call_id(&rec, "tool.stream.delta", 0),
		  tool_call_id);
	EXPECT_EQ(event_recorder_tool_call_id(&rec, "tool.stream.delta", 1),
		  tool_call_id);
	EXPECT_EQ(event_recorder_tool_call_id(&rec, "tool.result", 0),
		  tool_call_id);
	std::string turn_id = event_recorder_turn_id(&rec, "react.turn.begin");
	ASSERT_FALSE(turn_id.empty());
	EXPECT_TRUE(event_recorder_all_turn_ids_match(&rec, turn_id.c_str()));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, UsesInjectedTurnIdForEvents) {
	const char *responses[] = {
		"Thought: Done.\nFinal: Injected turn."
	};
	llm = create_multi_mock_llm(responses, 1);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb, &rec));
	ASSERT_EQ(0, react_set_turn_id(ctx, "turn_external"));

	int rc = react_run(ctx, "do it", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ("turn_external", react_turn_id_borrow(ctx));
	EXPECT_TRUE(event_recorder_all_turn_ids_match(&rec, "turn_external"));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, EmitsAuthRequiredWhenLlmKeyMissing) {
	llm = create_mock_llm("Thought: Done.\nFinal: no key");
	ASSERT_NE(llm, nullptr);
	llm->api_key[0] = '\0';
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb,
					      &rec));

	int rc = react_run(ctx, "do it", nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_NOT_CONFIGURED);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_LLM_ERROR);
	EXPECT_TRUE(event_recorder_has_auth_required(&rec, "text", ""));
	EXPECT_TRUE(event_recorder_has_outcome(&rec, "react.turn.end",
					       "llm_error"));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, EmitsAuthRequiredWhenToolKeyMissing) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "img_qa", "Needs key", "{}",
			     not_configured_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Need tool.\nAction: img_qa({})\n",
		"Thought: Tool failed.\nFinal: cannot continue."
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb,
					      &rec));

	int rc = react_run(ctx, "do it", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_TRUE(event_recorder_has_auth_required(&rec, "text",
						     "img_qa"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "tool.failed"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "react.final"));

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, EmitsStructuredArtifactEvents) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "artifact_tool", "Returns artifact", "{}",
			     artifact_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Creating artifact.\nAction: artifact_tool({})\n",
		"Thought: Done.\nFinal: Artifact is ready."
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb,
					      &rec));

	int rc = react_run(ctx, "make an artifact", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_TRUE(event_recorder_has_name(&rec, "artifact.ready"));
	EXPECT_TRUE(event_recorder_observation_has_artifacts(&rec));

	int artifact_steps = 0;
	for (auto *step = ctx->steps; step; step = step->next) {
		if (step->artifact_count == 0) {
			EXPECT_EQ(step->artifacts, nullptr);
			continue;
		}
		artifact_steps++;
		EXPECT_EQ(step->artifact_count, 1);
		EXPECT_STREQ(step->artifacts[0].path, "/tmp/morph-event-test.png");
		EXPECT_EQ(step->artifacts[0].width, 640);
	}
	EXPECT_EQ(artifact_steps, 1);

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, MultipleToolCallsUseSlotArray) {
	int slot_a_count = 0;
	int slot_b_count = 0;
	struct slot_mock_data *slot_data = nullptr;

	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_a", "Slot A",
			     R"({"type":"object","properties":{"n":{"type":"integer"}}})",
			     call_count_tool_fn, &slot_a_count, nullptr);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_b", "Slot B",
			     R"({"type":"object","properties":{"n":{"type":"integer"}}})",
			     call_count_tool_fn, &slot_b_count, nullptr);
	llm = create_slot_mock_llm(&slot_data);
	ASSERT_NE(llm, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb,
					      &rec));

	int rc = react_run(ctx, "run both", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_EQ(slot_a_count, 1);
	EXPECT_EQ(slot_b_count, 1);
	ASSERT_NE(slot_data, nullptr);
	EXPECT_EQ(slot_data->call_count, 2);
	EXPECT_EQ(event_recorder_count_name(&rec, "tool.result"), 2);
	EXPECT_EQ(event_recorder_count_name(&rec, "tool.running"), 2);
	{
		std::string id0 = event_recorder_tool_call_id(&rec, "tool.call", 0);
		std::string id1 = event_recorder_tool_call_id(&rec, "tool.call", 1);
		ASSERT_FALSE(id0.empty());
		ASSERT_FALSE(id1.empty());
		EXPECT_NE(id0, id1);
		EXPECT_EQ(id0.rfind("tc_", 0), 0u);
		EXPECT_EQ(id1.rfind("tc_", 0), 0u);
	}
	EXPECT_STREQ(slot_data->assistant_tool_call_ids[0], "slot_call_0");
	EXPECT_STREQ(slot_data->assistant_tool_call_ids[1], "slot_call_1");
	EXPECT_STREQ(slot_data->tool_message_ids[0], "slot_call_0");
	EXPECT_STREQ(slot_data->tool_message_ids[1], "slot_call_1");
	EXPECT_LT(event_recorder_nth_index_name(&rec, "tool.call", 1),
		  event_recorder_nth_index_name(&rec, "tool.running", 0));
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "both tools"), nullptr);

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LocalToolCallIdsSurviveDuplicateProviderIds) {
	int slot_a_count = 0;
	int slot_b_count = 0;
	struct slot_mock_data *slot_data = nullptr;

	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_a", "Slot A", "{}",
			     call_count_tool_fn, &slot_a_count, nullptr);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_b", "Slot B", "{}",
			     call_count_tool_fn, &slot_b_count, nullptr);
	llm = create_slot_mock_llm(&slot_data);
	ASSERT_NE(llm, nullptr);
	ASSERT_NE(slot_data, nullptr);
	slot_data->duplicate_provider_ids = 1;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb,
					      &rec));

	int rc = react_run(ctx, "run both", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	std::string id0 = event_recorder_tool_call_id(&rec, "tool.call", 0);
	std::string id1 = event_recorder_tool_call_id(&rec, "tool.call", 1);
	ASSERT_FALSE(id0.empty());
	ASSERT_FALSE(id1.empty());
	EXPECT_NE(id0, id1);
	EXPECT_EQ(id0.rfind("tc_", 0), 0u);
	EXPECT_EQ(id1.rfind("tc_", 0), 0u);
	EXPECT_STREQ(slot_data->assistant_tool_call_ids[0], "slot_call_dup");
	EXPECT_STREQ(slot_data->assistant_tool_call_ids[1], "slot_call_dup");
	EXPECT_STREQ(slot_data->tool_message_ids[0], "slot_call_dup");
	EXPECT_STREQ(slot_data->tool_message_ids[1], "slot_call_dup");

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, MissingProviderIdsGetProtocolFallbacks) {
	int slot_a_count = 0;
	int slot_b_count = 0;
	struct slot_mock_data *slot_data = nullptr;

	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_a", "Slot A", "{}",
			     call_count_tool_fn, &slot_a_count, nullptr);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_b", "Slot B", "{}",
			     call_count_tool_fn, &slot_b_count, nullptr);
	llm = create_slot_mock_llm(&slot_data);
	ASSERT_NE(llm, nullptr);
	ASSERT_NE(slot_data, nullptr);
	slot_data->empty_provider_ids = 1;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb,
					      &rec));

	int rc = react_run(ctx, "run both", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	std::string local0 = event_recorder_tool_call_id(&rec, "tool.call", 0);
	std::string local1 = event_recorder_tool_call_id(&rec, "tool.call", 1);
	ASSERT_FALSE(local0.empty());
	ASSERT_FALSE(local1.empty());
	EXPECT_NE(local0, local1);
	EXPECT_EQ(local0.rfind("tc_", 0), 0u);
	EXPECT_EQ(local1.rfind("tc_", 0), 0u);
	std::string provider0 = slot_data->assistant_tool_call_ids[0];
	std::string provider1 = slot_data->assistant_tool_call_ids[1];
	ASSERT_FALSE(provider0.empty());
	ASSERT_FALSE(provider1.empty());
	EXPECT_NE(provider0, provider1);
	EXPECT_EQ(provider0.rfind("pc_", 0), 0u);
	EXPECT_EQ(provider1.rfind("pc_", 0), 0u);
	EXPECT_EQ(provider0, slot_data->tool_message_ids[0]);
	EXPECT_EQ(provider1, slot_data->tool_message_ids[1]);

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

static void counting_environment(void *data, struct prompt_context_input *out)
{
	auto *count = static_cast<int *>(data);
	(*count)++;
	out->cwd = "/tmp";
	out->shell = "/bin/bash";
}

TEST_F(MockLlmTest, EnvironmentCollectedOncePerTurnAcrossToolIterations)
{
	int collections = 0;
	struct tool_spec spec{};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "exec";
	spec.description = "Test execution context";
	spec.input_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = test_tool_fn;
	spec.user_data = &collections;
	spec.get_environment = counting_environment;
	ASSERT_EQ(tool_register_borrow(&tools, &spec), 0);
	const char *responses[] = {
		"Thought: run.\nAction: exec({})\n",
		"Final: done", "Final: next"
	};
	llm = create_multi_mock_llm(responses, 3);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	EXPECT_EQ(collections, 1);
	EXPECT_EQ(static_cast<multi_mock_data *>(llm->handle)->call_count, 2);
	ASSERT_EQ(react_run(ctx, "next", nullptr, nullptr), 0);
	EXPECT_EQ(collections, 2);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, MessageArrayGrowsBeyondInitialCapacity) {
	struct slot_mock_data *slot_data = nullptr;
	llm = create_slot_mock_llm(&slot_data);
	ASSERT_NE(llm, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 1;

	for (int i = 0; i < 70; i++) {
		char content[64];
		snprintf(content, sizeof(content), "history %d", i);
		append_message_owned(
			&ctx->messages,
			msg_list_create(i % 2 == 0 ? "user" : "assistant", content, 1));
	}

	int rc = react_run(ctx, "final prompt", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(slot_data, nullptr);
	/* 70 history messages, current user, environment, optional project guidance. */
	EXPECT_GE(slot_data->last_msg_count, 72);
	EXPECT_LE(slot_data->last_msg_count, 73);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ActionActionThenFinal) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool", "{}",
			     test_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Step 1.\nAction: test_tool({\"p\":\"1\"})\n",
		"Thought: Step 2.\nAction: test_tool({\"p\":\"2\"})\n",
		"Thought: Done.\nFinal: Final result after two steps."
	};
	llm = create_multi_mock_llm(responses, 3);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int rc = react_run(ctx, "multi step", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "after two steps") != nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ActionNeverFinal) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool", "{}",
			     test_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Step 1.\nAction: test_tool({\"p\":\"1\"})\n",
		"Thought: Step 2.\nAction: test_tool({\"p\":\"2\"})\n",
		"Thought: Step 3.\nAction: test_tool({\"p\":\"3\"})\n",
		"Thought: Step 4.\nAction: test_tool({\"p\":\"4\"})\n",
		"Thought: Step 5.\nAction: test_tool({\"p\":\"5\"})\n",
	};
	llm = create_multi_mock_llm(responses, 5);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 3;
	int rc = react_run(ctx, "never final", nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_REACT_MAX_ITERATIONS);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_MAX_ITERATIONS);
	EXPECT_EQ(ctx->last_error_code, MORPH_ERR_REACT_MAX_ITERATIONS);
	EXPECT_STREQ(ctx->outcome_reason, "max_iterations");
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ToolFailThenFinal) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "fail_tool", "Fails always", "{}",
			     failing_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: Try failing tool.\nAction: fail_tool({\"q\":\"x\"})\n",
		"Thought: It failed, giving up.\nFinal: Sorry, tool failed."
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int rc = react_run(ctx, "call tool", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "failed") != nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, InvalidToolArgumentsAreReplayedSafelyAndRetried) {
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "json_tool",
		"Requires a JSON object",
		R"({"type":"object","properties":{"ok":{"type":"boolean"}},
"required":["ok"],"additionalProperties":false})",
		json_object_tool_fn, nullptr, nullptr), NB_OK);
	const char *responses[] = {
		"Thought: malformed.\nAction: json_tool({not-json)\n",
		"Thought: correct arguments.\nAction: json_tool({\"ok\":true})\n",
		"Final: recovered after correcting arguments"
	};
	llm = create_multi_mock_llm(responses, 3);
	struct multi_mock_data *data =
		(struct multi_mock_data *)llm->handle;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
		nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;

	int rc = react_run(ctx, "write the file", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(data->call_count, 3);
	EXPECT_GT(data->replay_argument_checks, 0);
	EXPECT_EQ(data->invalid_replayed_arguments, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "recovered"), nullptr);
	bool saw_invalid_arguments = false;
	bool saw_success = false;
	for (struct react_step *step = ctx->steps; step; step = step->next) {
		if (step->type != REACT_STEP_OBSERVATION)
			continue;
		if (step->error_code == NB_ERR_INVAL)
			saw_invalid_arguments = true;
		if (step->error_code == 0)
			saw_success = true;
	}
	EXPECT_TRUE(saw_invalid_arguments);
	EXPECT_TRUE(saw_success);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, TextToolFallbackFailureIsObservedAndRetried) {
	struct text_tool_capture capture{};
	struct tool_spec spec{};
	struct morph_event_recorder rec;
	const char *responses[] = {
		"Thought: malformed.\nAction: apply_text({not-json)\n",
		"Thought: retry.\nAction: apply_text({\"input\":\"*** Begin Patch\\n*** End Patch\"})\n",
		"Final: recovered after correcting the patch"
	};

	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "apply_text";
	spec.description = "Apply raw text";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.input_kind = TOOL_INPUT_TEXT;
	spec.exec = text_tool_fn;
	spec.user_data = &capture;
	ASSERT_EQ(::tool_register_borrow(&tools, &spec), 0);
	llm = create_multi_mock_llm(responses, 3);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
		nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb, &rec));

	int rc = react_run(ctx, "apply the patch", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(capture.calls, 2);
	EXPECT_EQ(capture.last_input,
		"*** Begin Patch\n*** End Patch");
	EXPECT_EQ(event_recorder_tool_input(&rec, "apply_text"),
		"{not-json");
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "recovered"), nullptr);
	bool saw_invalid_patch = false;
	bool saw_success = false;
	for (struct react_step *step = ctx->steps; step; step = step->next) {
		if (step->type != REACT_STEP_OBSERVATION)
			continue;
		if (step->error_code == NB_ERR_INVAL)
			saw_invalid_patch = true;
		if (step->error_code == 0)
			saw_success = true;
	}
	EXPECT_TRUE(saw_invalid_patch);
	EXPECT_TRUE(saw_success);
	EXPECT_EQ(ctx->last_error_detail, nullptr);
	EXPECT_EQ(event_recorder_data_string(&rec, "tool.failed", "error"),
		"input must be a patch; correct it and retry");

	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, MaxIterationsDoesNotUseToolErrorAsFinal) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "fail_tool", "Fails always", "{}",
			     failing_tool_fn, nullptr, nullptr);
	setup_llm_with_response("Thought: Try failing tool.\nAction: fail_tool({\"q\":\"x\"})");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 1;
	int rc = react_run(ctx, "call tool", nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_REACT_MAX_ITERATIONS);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_MAX_ITERATIONS);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_EQ(strstr(ctx->final_answer, "tool error:"), nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "Maximum iterations reached"),
		  nullptr);
	struct react_step *obs = ctx->steps;
	while (obs && obs->type != REACT_STEP_OBSERVATION)
		obs = obs->next;
	ASSERT_NE(obs, nullptr);
	EXPECT_LT(obs->error_code, 0);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, LlmFailureReturnsAbort) {
	llm = create_mock_llm("should not matter");
	llm_data = (struct mock_llm_data *)llm->handle;
	llm_data->should_fail = 1;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	int rc = react_run(ctx, "trigger LLM failure", nullptr, nullptr);
	EXPECT_EQ(rc, NB_ERR_IO);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_LLM_ERROR);
	EXPECT_EQ(ctx->last_error_code, NB_ERR_IO);
	EXPECT_STREQ(ctx->outcome_reason, "llm_error");
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, SharedModelKeepsRequestErrorsIsolated)
{
	llm = create_mock_llm("unused");
	llm_data = static_cast<struct mock_llm_data *>(llm->handle);
	llm->chat_with_tools = nullptr;
	llm->chat = [](struct model *self, const char *, const char **messages, int count,
		       const struct model_chat_options *, sse_callback, void *) -> int {
		std::snprintf(self->result.last_error, sizeof(self->result.last_error), "request failed: %s",
			      count ? messages[count - 1] : "empty");
		self->result.error_info.kind = MODEL_ERROR_SERVER;
		return NB_ERR_IO;
	};
	std::strcpy(llm->result.last_error, "configured sentinel");
	llm->result.error_info.kind = MODEL_ERROR_AUTH;
	struct react_context *first = react_context_create(&tools, tok, &cfg, nullptr);
	struct react_context *second = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(first, nullptr);
	ASSERT_NE(second, nullptr);
	first->llm_model = llm;
	second->llm_model = llm;
	int first_rc = 0, second_rc = 0;
	std::thread first_turn([&] { first_rc = react_run(first, "first", nullptr, nullptr); });
	std::thread second_turn([&] { second_rc = react_run(second, "second", nullptr, nullptr); });
	first_turn.join();
	second_turn.join();
	EXPECT_EQ(first_rc, NB_ERR_IO);
	EXPECT_EQ(second_rc, NB_ERR_IO);
	EXPECT_STREQ(first->last_error_detail, "request failed: first");
	EXPECT_STREQ(second->last_error_detail, "request failed: second");
	EXPECT_STREQ(llm->result.last_error, "configured sentinel");
	EXPECT_EQ(llm->result.error_info.kind, MODEL_ERROR_AUTH);
	react_context_destroy(first);
	react_context_destroy(second);
}

TEST_F(MockLlmTest, LlmFailurePreservesProviderErrorDetail) {
	llm = create_mock_llm("unused");
	llm_data = (struct mock_llm_data *)llm->handle;
	llm_data->should_fail = 1;
	llm_data->failure_detail = "HTTP 400: reasoning_content is required";
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	struct morph_event_recorder rec;
	ASSERT_EQ(morph_event_recorder_init(&rec), 0);
	ASSERT_EQ(react_set_event_callback(ctx, morph_event_recorder_cb, &rec), 0);
	EXPECT_EQ(react_run(ctx, "continue", nullptr, nullptr), NB_ERR_IO);
	ASSERT_NE(ctx->last_error_detail, nullptr);
	EXPECT_STREQ(ctx->last_error_detail, llm_data->failure_detail);
	EXPECT_FALSE(llm->result.last_error[0]);
	bool found_detail = false;
	for (size_t i = 0; i < rec.records.len; i++) {
		auto *record = static_cast<struct morph_event_record *>(nb_vec_at(&rec.records, i));
		if (std::strstr(record->json, "react.turn.end") &&
		    std::strstr(record->json, "HTTP 400: reasoning_content is required"))
			found_detail = true;
	}
	EXPECT_TRUE(found_detail);
	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, StepCountAfterFinal) {
	setup_llm_with_response("Final: quick answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "simple", nullptr, nullptr);
	EXPECT_GE(ctx->step_count, 1);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, CallbackReceivesFinalStep) {
	setup_llm_with_response("Final: direct answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "simple question", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(ctx->final_answer && strstr(ctx->final_answer, "direct answer"));
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, CancelDuringRun) {
	setup_llm_with_response("Thought: thinking...\nFinal: answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	react_cancel(ctx);
	react_run(ctx, "cancelled test", nullptr, nullptr);
	EXPECT_TRUE(ctx->state == REACT_STATE_ABORT ||
		    ctx->state == REACT_STATE_DONE);
	react_context_destroy(ctx);
}

static int drain_cancel_once(void *user_data, struct react_action *out,
			     int block)
{
	int *count = (int *)user_data;

	(void)block;
	if (*count > 0)
		return 0;
	(*count)++;
	out->type = "cancel";
	out->payload_json = NULL;
	return 1;
}

static int drain_prompt_once(void *user_data, struct react_action *out,
			     int block)
{
	int *count = (int *)user_data;

	(void)block;
	if (*count > 0)
		return 0;
	(*count)++;
	out->type = "prompt";
	out->payload_json = "{\"text\":\"also add tests\",\"display_text\":\"add tests\"}";
	return 1;
}

TEST_F(MockLlmTest, InterruptHookRunsOnceAfterOwnerCancellation)
{
	setup_llm_with_response("Final: should not run");
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	int drains = 0, interrupts = 0;
	ctx->hook_user = &interrupts;
	ctx->hook_fn = [](void *user, const char *event, const cJSON *, cJSON **out) -> int {
		*out = nullptr;
		if (strcmp(event, "Interrupt") == 0)
			++*static_cast<int *>(user);
		return 0;
	};
	ASSERT_EQ(react_set_action_drain(ctx, drain_cancel_once, &drains), 0);
	EXPECT_EQ(react_run(ctx, "cancel", nullptr, nullptr), NB_ERR_CANCELLED);
	EXPECT_EQ(interrupts, 1);
	EXPECT_EQ(llm_data->call_count, 0);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_CANCELLED);
	react_context_destroy(ctx);
}

static int drain_prompt_after_first_call(void *user_data,
					 struct react_action *out, int block)
{
	int *count = (int *)user_data;

	(void)block;
	(*count)++;
	if (*count != 2)
		return 0;
	out->type = "prompt";
	out->payload_json = "{\"text\":\"change the implementation\"}";
	return 1;
}

TEST_F(MockLlmTest, ActionDrainCancelBeforeLlmCall) {
	setup_llm_with_response("Final: should not be called");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int drain_count = 0;
	ASSERT_EQ(react_set_action_drain(ctx, drain_cancel_once,
					 &drain_count), 0);

	int rc = react_run(ctx, "cancel through drain", nullptr, nullptr);
	EXPECT_EQ(rc, NB_ERR_CANCELLED);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_CANCELLED);
	EXPECT_EQ(llm_data->call_count, 0);
	EXPECT_EQ(drain_count, 1);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ActionDrainInjectsPromptIntoCurrentLoop) {
	setup_llm_with_response("Final: updated implementation");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int drain_count = 0;
	ASSERT_EQ(react_set_action_drain(ctx, drain_prompt_once,
					 &drain_count), 0);

	struct morph_event_recorder rec;
	ASSERT_EQ(morph_event_recorder_init(&rec), 0);
	ASSERT_EQ(react_set_event_callback(ctx, morph_event_recorder_cb, &rec), 0);
	ASSERT_EQ(react_run(ctx, "implement feature", nullptr, nullptr), 0);
	ASSERT_NE(ctx->messages, nullptr);
	EXPECT_STREQ(ctx->messages->content, "implement feature");
	ASSERT_NE(ctx->messages->next, nullptr);
	EXPECT_STREQ(ctx->messages->next->role, "user");
	EXPECT_STREQ(ctx->messages->next->content, "also add tests");
	EXPECT_EQ(llm_data->call_count, 1);
	int displayed = 0;
	for (size_t i = 0; i < rec.records.len; i++) {
		auto *record = static_cast<struct morph_event_record *>(nb_vec_at(&rec.records, i));
		cJSON *event = cJSON_Parse(record->json);
		const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(event, "name"));
		if (name && strcmp(name, "react.user.steer") == 0) {
			cJSON *data = cJSON_GetObjectItem(event, "data");
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(data, "text")),
				"also add tests");
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(data, "display_text")),
				"add tests");
			displayed++;
		}
		cJSON_Delete(event);
	}
	EXPECT_EQ(displayed, 1);
	morph_event_recorder_cleanup(&rec);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, PromptArrivingDuringModelCallContinuesCurrentLoop) {
	setup_llm_with_response("Final: implementation");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int drain_count = 0;
	ASSERT_EQ(react_set_action_drain(ctx, drain_prompt_after_first_call,
					 &drain_count), 0);

	ASSERT_EQ(react_run(ctx, "build it", nullptr, nullptr), 0);
	EXPECT_EQ(llm_data->call_count, 2);
	ASSERT_NE(ctx->messages, nullptr);
	ASSERT_NE(ctx->messages->next, nullptr);
	EXPECT_STREQ(ctx->messages->next->content,
		     "change the implementation");

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, SteeringDiscardsToolsChosenBeforeRequirementChanged) {
	setup_llm_with_response("Thought: old plan.\nAction: test_tool({})");
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "Test", "{}", test_tool_fn,
			     nullptr, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 1;
	int drain_count = 0;
	ASSERT_EQ(react_set_action_drain(ctx, drain_prompt_after_first_call,
					 &drain_count), 0);
	(void)react_run(ctx, "build it", nullptr, nullptr);
	EXPECT_EQ(ctx->steer_count, 1);
	for (struct react_step *step = ctx->steps; step; step = step->next)
		EXPECT_NE(step->type, REACT_STEP_ACTION);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ModelTimeoutField) {
	llm = create_mock_llm("Final: test");
	ASSERT_NE(llm, nullptr);
	EXPECT_EQ(llm->timeout_seconds, 60);
	llm->timeout_seconds = 30;
	EXPECT_EQ(llm->timeout_seconds, 30);
	model_destroy(llm);
	llm = nullptr;
}

TEST_F(MockLlmTest, ConfigurableMaxIterations) {
	setup_llm_with_response("Thought: looping.\nAction: test_tool({})");
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "Test", "{}", test_tool_fn,
			     nullptr, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 3;
	react_run(ctx, "loop test", nullptr, nullptr);
	EXPECT_TRUE(ctx->state == REACT_STATE_ABORT ||
		    ctx->state == REACT_STATE_DONE ||
		    ctx->state == REACT_STATE_DONE);
	EXPECT_LE(ctx->step_count, 3 * 4 + 2);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ToolCallCount) {
	int call_count = 0;
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "counter", "Counts calls", "{}",
			     call_count_tool_fn, &call_count, nullptr);
	setup_llm_with_response("Thought: call counter.\nAction: counter({})");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	react_run(ctx, "count calls", nullptr, nullptr);
	EXPECT_GE(call_count, 1);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, GlobalToolTimeoutLetsLoopContinue) {
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slow_tool", "Slow tool", "{}",
				       slow_tool_fn, nullptr, nullptr),
		  0);
	const char *responses[] = {
		"Thought: call slow.\nAction: slow_tool({})",
		"Final: done after timeout"
	};
	llm = create_multi_mock_llm(responses, 2);
	ASSERT_NE(llm, nullptr);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->tool_timeout_seconds = 1;
	struct callback_state {
		int action_timeout_count;
		int observation_failed_count;
	} state = {0, 0};
	auto cb = [](const struct react_output_event *event, void *ud) -> int {
		struct callback_state *state = (struct callback_state *)ud;
		if (event->type == REACT_STEP_ACTION && event->status == REACT_OUTPUT_TIMEOUT &&
		    event->error_code == NB_ERR_TIMEOUT && event->tool_name &&
		    strcmp(event->tool_name, "slow_tool") == 0 && event->text &&
		    strstr(event->text, "timed out")) {
			state->action_timeout_count++;
		}
		if (event->type == REACT_STEP_OBSERVATION && event->status == REACT_OUTPUT_FAILED &&
		    event->error_code == NB_ERR_TIMEOUT && event->tool_name &&
		    strcmp(event->tool_name, "slow_tool") == 0 && event->text &&
		    strstr(event->text, "timed out")) {
			state->observation_failed_count++;
		}
		return 0;
	};
	auto start = std::chrono::steady_clock::now();
	int rc = react_run(ctx, "run slow tool", cb, &state);
	auto elapsed = std::chrono::steady_clock::now() - start;

	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "done after timeout"), nullptr);
	EXPECT_EQ(state.action_timeout_count, 1);
	EXPECT_EQ(state.observation_failed_count, 1);
	EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(
			  elapsed).count(), 2000);
	react_context_destroy(ctx);
}

static int bounded_agent_wait_tool(const char *arguments, struct tool_result *result, void *opaque)
{
	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(arguments);
	const cJSON *timeout = cJSON_GetObjectItemCaseSensitive(args, "timeout_ms");
	if (timeout &&
	    (!cJSON_IsNumber(timeout) || timeout->valuedouble < 1 ||
	     timeout->valuedouble > 3600000 || timeout->valuedouble != (double)timeout->valueint))
		return NB_ERR_INVAL;
	std::this_thread::sleep_for(std::chrono::milliseconds(*static_cast<int *>(opaque)));
	return tool_result_success_json_text_copy(result, R"({"timed_out":true})");
}

static void react_test_model_cleanup(struct model **model)
{
	model_destroy(*model);
	*model = nullptr;
}

static void react_test_agent_info_cleanup(struct agent_info **info)
{
	agent_control_free_list(*info, *info ? 1 : 0);
	*info = nullptr;
}

TEST_F(MockLlmTest, HumanQuestionsPauseTheGenericToolDeadline)
{
	ASSERT_EQ(ask_user_init_deferred(&tools), 0);
	const char *responses[] = {
		"Action: ask_user({\"question\":\"Take your time\",\"choices\":[\"Yes\"]})",
		"Final: human answer collected"};
	llm = create_multi_mock_llm(responses, 2);
	ASSERT_NE(llm, nullptr);
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->tool_timeout_seconds = 1;
	ctx->ask_user_fn = [](const char *, const char *const *, int, const char *, int, int,
			      const struct ask_user_options *options, char ***answers, int *count,
			      void *) -> int {
		EXPECT_FALSE(options && options->optional);
		std::this_thread::sleep_for(std::chrono::milliseconds(1250));
		*answers = static_cast<char **>(calloc(1, sizeof(**answers)));
		if (!*answers)
			return NB_ERR_NOMEM;

		*count = 1;
		(*answers)[0] = strdup("Yes");
		return (*answers)[0] ? 0 : NB_ERR_NOMEM;
	};
	ASSERT_EQ(react_run(ctx, "ask a required question", nullptr, nullptr), 0);
	int observations = 0;
	for (const struct react_step *step = ctx->steps; step; step = step->next) {
		if (step->type == REACT_STEP_OBSERVATION) {
			EXPECT_EQ(step->error_code, 0);
			EXPECT_NE(strstr(step->content, "Yes"), nullptr);
			observations++;
		}
	}

	EXPECT_EQ(observations, 1);
}

TEST_F(MockLlmTest, AgentWaitDeadlineOutlivesTheGenericToolTimeout)
{
	int duration = 1100;
	ASSERT_EQ(tool_register_borrow(
			  TOOL_ORIGIN_BUILTIN, &tools, "wait_agent", "Bounded wait",
			  R"({"type":"object","properties":{"timeout_ms":{"type":"integer"}}})",
			  bounded_agent_wait_tool, &duration, nullptr),
		  0);
	for (const char *wait :
	     {"Action: wait_agent({\"timeout_ms\":2000})", "Action: wait_agent({})"}) {
		const char *responses[] = {wait, "Final: normal wait timeout collected"};
		llm = create_multi_mock_llm(responses, 2);
		ASSERT_NE(llm, nullptr);
		struct react_context *ctx NB_CLEANUP(react_context_clear) =
			react_context_create(&tools, tok, &cfg, nullptr);
		ASSERT_NE(ctx, nullptr);
		ctx->llm_model = llm;
		ctx->tool_timeout_seconds = 1;
		ASSERT_EQ(react_run(ctx, "collect the bounded wait", nullptr, nullptr), 0);
		int observations = 0;
		for (const struct react_step *step = ctx->steps; step; step = step->next) {
			if (step->type == REACT_STEP_OBSERVATION) {
				EXPECT_EQ(step->error_code, 0);
				EXPECT_NE(strstr(step->content, "timed_out"), nullptr);
				observations++;
			}
		}
		EXPECT_EQ(observations, 1);
		react_context_clear(&ctx);
		model_destroy(llm);
		llm = nullptr;
	}
}

TEST_F(MockLlmTest, InvalidAgentWaitArgumentsRetainTheirActualError)
{
	int duration = 0;
	ASSERT_EQ(tool_register_borrow(
			  TOOL_ORIGIN_BUILTIN, &tools, "wait_agent", "Bounded wait",
			  R"({"type":"object","properties":{"timeout_ms":{"type":"number"}}})",
			  bounded_agent_wait_tool, &duration, nullptr),
		  0);
	const char *responses[] = {"Action: wait_agent({\"timeout_ms\":1.5})",
				   "Final: invalid wait arguments were rejected"};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ASSERT_EQ(react_run(ctx, "reject invalid wait", nullptr, nullptr), 0);
	bool rejected = false;
	for (const struct react_step *step = ctx->steps; step; step = step->next) {
		if (step->type == REACT_STEP_OBSERVATION && step->error_code == NB_ERR_INVAL)
			rejected = true;
	}
	EXPECT_TRUE(rejected);
}

class ReactAgentConvergenceTest : public ReactTest
{
      protected:
	AgentHttpServer server;
	struct db database{};
	struct session session{};
	struct config configuration{};
	struct model *child_model = nullptr;
	struct agent_control *control = nullptr;
	struct tool_runtime_context runtime{};
	std::atomic<bool> entered{false};
	bool honor_finish = true;
	bool interim_reports = false;

	void SetUp() override
	{
		ReactTest::SetUp();
		server.start();
		ASSERT_EQ(db_open(nullptr, &database, ":memory:"), 0);
		ASSERT_EQ(db_init_schema(&database), 0);
		ASSERT_EQ(session_create(&database, "convergence", "test-model", &session), 0);
		config_set_defaults(nullptr, &configuration);
		configuration.react.max_iterations = 12 * morph_test_timeout_scale();
		configuration.agents.task_timeout_seconds = 0;
		configuration.agents.finalize_wait_seconds = morph_test_timeout_scale();
		configuration.agents.finalize_grace_seconds = morph_test_timeout_scale();
		std::string url = "http://127.0.0.1:" + std::to_string(server.port) + "/v1";
		child_model =
			model_llm_create(nullptr, "openai", "test-model", url.c_str(), "test");
		ASSERT_NE(child_model, nullptr);
		child_model->retry_count = 0;
		ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "ongoing_review",
					       "Review until asked to hand back evidence", "{}",
					       review_tool, this, nullptr),
			  0);
		tool_borrow(&tools, "ongoing_review")->flags |= TOOL_FLAG_READONLY;
		server.respond = [](const std::string &body) -> std::string {
			if (body.find("<agent_finish_request>") != std::string::npos)
				return R"({"content":"Verified initial check; additional review unfinished."})";
			return R"({"content":"Initial map check completed.","tool_calls":[{"index":0,"id":"call_work","type":"function","function":{"name":"ongoing_review","arguments":"{}"}}]})";
		};
		runtime.db = &database;
		runtime.config = &configuration;
		runtime.memory_session_id = session.id;
		runtime.agent_id = "/root";
	}

	void TearDown() override
	{
		agent_control_destroy(control);
		model_destroy(child_model);
		db_close(&database);
		ReactTest::TearDown();
	}

	void spawn()
	{
		control = agent_control_create(&tools, child_model, tok, &cfg,
					       &configuration.agents, &database);
		ASSERT_NE(control, nullptr);
		ASSERT_EQ(agent_control_set_parent_session(control, session.id), 0);
		ASSERT_EQ(multi_agents_register(&tools, control), 0);
		runtime.agents = control;
		cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
			R"({"task_name":"reader","message":"Inspect only the assigned map path.","fork_turns":"none"})");
		cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		ASSERT_EQ(agent_control_call(control, "spawn_agent", args, &runtime, &result), 0);
	}

	static int review_tool(const char *, struct tool_result *result, void *opaque)
	{
		auto *fixture = static_cast<ReactAgentConvergenceTest *>(opaque);
		fixture->entered.store(true);
		for (int tick = 0; tick < 5000 * morph_test_timeout_scale(); tick++) {
			if (nb_cancel_requested(result->runtime->http.cancel_token))
				return NB_ERR_CANCELLED;
			if (fixture->honor_finish &&
			    agent_control_finish_requested(fixture->control,
							   result->runtime->agent_id))
				return tool_result_success_text_copy(result,
								     "Verified initial map check.");
			if (fixture->interim_reports && tick && tick % 100 == 0) {
				cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
					R"({"target":"/root","message":"Initial check recorded; optional review still running."})");
				cJSON *reply NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
				int rc = agent_control_call(fixture->control, "send_message", args,
							    result->runtime, &reply);
				if (rc != 0)
					return rc;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return NB_ERR_TIMEOUT;
	}

	struct react_context *create_root(struct model *root_model)
	{
		struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
		if (!ctx)
			return nullptr;
		ctx->llm_model = root_model;
		ctx->agents = control;
		ctx->max_iterations = 12 * morph_test_timeout_scale();
		react_set_tool_runtime_context(ctx, &runtime);
		return ctx;
	}
};

TEST_F(ReactAgentConvergenceTest, FinalizationCollectsPromptPartialReports)
{
	spawn();
	ASSERT_NE(control, nullptr);
	const char *responses[] = {"Final: candidate before child report",
				   "Final: integrated partial report"};
	struct model *root_model NB_CLEANUP(react_test_model_cleanup) =
		create_multi_mock_llm(responses, 2);
	struct react_context *ctx NB_CLEANUP(react_context_clear) = create_root(root_model);
	ASSERT_NE(ctx, nullptr);
	auto before = std::chrono::steady_clock::now();
	EXPECT_EQ(react_run(ctx, "finish with checked evidence", nullptr, nullptr), 0);
	auto elapsed = std::chrono::steady_clock::now() - before;
	EXPECT_TRUE(entered.load());
	EXPECT_EQ(agent_control_descendants_active(control, "/root"), 0);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_STREQ(ctx->final_answer, "integrated partial report");
	EXPECT_TRUE(ctx->agent_finalize_finish_requested_ms > 0);
	EXPECT_FALSE(ctx->agent_finalize_interrupted);
	EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(),
		  3000 * morph_test_timeout_scale());
	bool summary_without_tools = false;
	for (const std::string &request : server.snapshot()) {
		if (request.find("<agent_finish_request>") != std::string::npos) {
			cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(request.c_str());
			summary_without_tools = !cJSON_GetObjectItemCaseSensitive(body, "tools");
		}
	}
	EXPECT_TRUE(summary_without_tools);
}

TEST_F(ReactAgentConvergenceTest, FinalizationInterruptsUnfinishedChildrenAfterGrace)
{
	honor_finish = false;
	spawn();
	ASSERT_NE(control, nullptr);
	const char *responses[] = {"Final: candidate",
				   "Final: report includes the interrupted branch"};
	struct model *root_model NB_CLEANUP(react_test_model_cleanup) =
		create_multi_mock_llm(responses, 2);
	struct react_context *ctx NB_CLEANUP(react_context_clear) = create_root(root_model);
	ASSERT_NE(ctx, nullptr);
	auto before = std::chrono::steady_clock::now();
	EXPECT_EQ(react_run(ctx, "stop the optional review and report", nullptr, nullptr), 0);
	auto elapsed = std::chrono::steady_clock::now() - before;
	EXPECT_TRUE(ctx->agent_finalize_interrupted);
	EXPECT_EQ(agent_control_descendants_active(control, "/root"), 0);
	EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(),
		  3500 * morph_test_timeout_scale());
	struct agent_info *detail NB_CLEANUP(react_test_agent_info_cleanup) = nullptr;
	ASSERT_EQ(agent_control_read_copy(control, "/root/reader", &detail), 0);
	ASSERT_NE(detail, nullptr);
	EXPECT_EQ(detail->status, AGENT_CANCELLED);
	ASSERT_NE(detail->result, nullptr);
	EXPECT_NE(strstr(detail->result, "Partial report"), nullptr);
	EXPECT_NE(strstr(detail->result, "Initial map check completed"), nullptr);
}

TEST_F(ReactAgentConvergenceTest, ChildSoftDeadlineEndsInvestigationWithoutParentFinalization)
{
	configuration.agents.task_timeout_seconds = morph_test_timeout_scale();
	spawn();
	ASSERT_NE(control, nullptr);
	agent_control_join(control);
	EXPECT_TRUE(entered.load());
	struct agent_info *detail NB_CLEANUP(react_test_agent_info_cleanup) = nullptr;
	ASSERT_EQ(agent_control_read_copy(control, "/root/reader", &detail), 0);
	ASSERT_NE(detail, nullptr);
	EXPECT_EQ(detail->status, AGENT_COMPLETED);
	ASSERT_NE(detail->result, nullptr);
	EXPECT_NE(strstr(detail->result, "additional review unfinished"), nullptr);
	EXPECT_EQ(server.snapshot().size(), 2u);
}

TEST_F(ReactAgentConvergenceTest, ClosureCannotExecuteAProviderRequestedLateInvestigation)
{
	int late_checks = 0;
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "late_recheck", "Late check",
				       "{}", call_count_tool_fn, &late_checks, nullptr),
		  0);
	spawn();
	ASSERT_NE(control, nullptr);
	struct probe {
		struct react_context *ctx = nullptr;
		int calls = 0;
		int64_t original_started = 0;
		int64_t original_finish_request = 0;
	} state;
	struct model root_model{};
	strcpy(root_model.api_key, "mock");
	root_model.handle = &state;
	root_model.chat_with_tools = [](struct model *self, const char *prompt,
					struct chat_message *, int, struct tool_desc *, int count,
					struct chat_response *response, sse_callback,
					void *) -> int {
		auto *current = static_cast<probe *>(self->handle);
		current->calls++;
		if (current->calls == 1) {
			response->content = strdup("candidate before the report");
			return 0;
		}
		EXPECT_EQ(count, 0);
		EXPECT_NE(strstr(prompt, "<agent_finish_request>"), nullptr);
		if (current->calls == 2) {
			current->original_started = current->ctx->agent_finalize_started_ms;
			current->original_finish_request =
				current->ctx->agent_finalize_finish_requested_ms;
			response->tool_calls = static_cast<struct tool_call *>(
				calloc(1, sizeof(*response->tool_calls)));
			if (!response->tool_calls)
				return NB_ERR_NOMEM;
			response->tool_call_count = 1;
			response->tool_calls[0].name = strdup("late_recheck");
			response->tool_calls[0].arguments = strdup("{}");
			return response->tool_calls[0].name && response->tool_calls[0].arguments
				       ? 0
				       : NB_ERR_NOMEM;
		}
		EXPECT_EQ(current->ctx->agent_finalize_started_ms, current->original_started);
		EXPECT_EQ(current->ctx->agent_finalize_finish_requested_ms,
			  current->original_finish_request);
		response->content = strdup("integrated available evidence; review closed");
		return 0;
	};
	struct react_context *ctx NB_CLEANUP(react_context_clear) = create_root(&root_model);
	ASSERT_NE(ctx, nullptr);
	state.ctx = ctx;
	EXPECT_EQ(react_run(ctx, "report current evidence", nullptr, nullptr), 0);
	EXPECT_EQ(late_checks, 0);
	EXPECT_EQ(state.calls, 3);
	EXPECT_EQ(ctx->agent_summary_attempts, 2);
	EXPECT_GT(state.original_started, 0);
	EXPECT_GT(state.original_finish_request, 0);
	EXPECT_STREQ(ctx->final_answer, "integrated available evidence; review closed");
}

TEST_F(ReactAgentConvergenceTest, RepeatedFinalProposalsAndInterimMailDoNotResetTheDeadline)
{
	honor_finish = false;
	interim_reports = true;
	spawn();
	ASSERT_NE(control, nullptr);
	struct probe {
		struct react_context *ctx = nullptr;
		int calls = 0;
		int64_t started = 0;
		bool retained_partial = false;
	} state;
	struct model root_model{};
	strcpy(root_model.api_key, "mock");
	root_model.handle = &state;
	root_model.chat_with_tools = [](struct model *self, const char *,
					struct chat_message *messages, int count,
					struct tool_desc *, int, struct chat_response *response,
					sse_callback, void *) -> int {
		auto *current = static_cast<probe *>(self->handle);
		current->calls++;
		if (current->ctx->agent_finalize_started_ms) {
			if (!current->started)
				current->started = current->ctx->agent_finalize_started_ms;
			EXPECT_EQ(current->ctx->agent_finalize_started_ms, current->started);
		}
		for (int i = 0; i < count; i++) {
			if (messages[i].content && strstr(messages[i].content, "Partial report:") &&
			    strstr(messages[i].content, "Initial map check completed"))
				current->retained_partial = true;
		}
		response->content = strdup("Report completed checks and the unfinished review.");
		return response->content ? 0 : NB_ERR_NOMEM;
	};
	struct react_context *ctx NB_CLEANUP(react_context_clear) = create_root(&root_model);
	ASSERT_NE(ctx, nullptr);
	state.ctx = ctx;
	auto before = std::chrono::steady_clock::now();
	EXPECT_EQ(react_run(ctx, "finish using available evidence", nullptr, nullptr), 0);
	auto elapsed = std::chrono::steady_clock::now() - before;
	EXPECT_GE(state.calls, 3);
	EXPECT_GT(state.started, 0);
	EXPECT_TRUE(state.retained_partial);
	EXPECT_TRUE(ctx->agent_finalize_interrupted);
	EXPECT_EQ(agent_control_descendants_active(control, "/root"), 0);
	EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(),
		  3500 * morph_test_timeout_scale());
}

/* ============================================= */
/* HTTP timeout tests                             */
/* ============================================= */

TEST(HttpTimeoutTest, NativeCallsRejectInvalidUrlsAndRefusedConnections)
{
	HttpProbe probe;
	nb_http_client_options options;
	nb_http_client_options_init(&options);
	options.proxy_url = "";
	ASSERT_EQ(nb_http_client_new(&options, &probe.client, nullptr), NB_OK);
	EXPECT_EQ(probe.run("POST", nullptr), NB_ERR_INVAL);
	EXPECT_NE(probe.run("POST", "http://127.0.0.1:1/test", NB_STR_LIT("{}")), NB_OK);
}

/* ============================================= */
/* Mock HTTP server for integration tests         */
/* ============================================= */

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <nb/thread.h>

struct mock_server {
	int port;
	int server_fd;
	nb_thread *thread;
	int thread_started;
	volatile int running;
	const char *response_body;
	const char *extra_response_headers;
	int response_status;
	const char *transient_error_body;
	int transient_error_status;
	int transient_failures;
	int transient_sse_body;
	int response_json_body;
	int transient_partial_file;
	int request_count;
	char request_method[16];
	char last_request[8192];
};

static bool mock_http_send(int fd, const char *data, size_t size)
{
	while (size) {
		int flags = 0;
#ifdef MSG_NOSIGNAL
		flags = MSG_NOSIGNAL;
#endif
		ssize_t written = send(fd, data, size, flags);
		if (written < 0 && errno == EINTR)
			continue;
		if (written <= 0)
			return false;
		data += written;
		size -= static_cast<size_t>(written);
	}
	return true;
}

static bool mock_http_read_request(int fd, std::string *request)
{
	for (;;) {
		char chunk[BUFSIZ];
		ssize_t received = recv(fd, chunk, sizeof(chunk), 0);
		if (received < 0 && errno == EINTR)
			continue;
		if (received <= 0)
			return false;
		request->append(chunk, static_cast<size_t>(received));
		size_t end = request->find("\r\n\r\n");
		if (end == std::string::npos)
			continue;
		size_t header = request->find("Content-Length:");
		size_t body_size = header == std::string::npos ? 0 :
			static_cast<size_t>(std::strtoull(
				request->c_str() + header + 15, nullptr, 10));
		if (request->size() - end - 4 >= body_size)
			return true;
	}
}

static void *mock_http_server_thread(void *arg)
{
	struct mock_server *srv = (struct mock_server *)arg;
	while (srv->running) {
		struct sockaddr_in client_addr;
		socklen_t client_len = sizeof(client_addr);
		int client_fd = accept(srv->server_fd,
				       (struct sockaddr *)&client_addr, &client_len);
		if (client_fd < 0)
			continue;
#ifdef SO_NOSIGPIPE
		int no_sigpipe = 1;
		setsockopt(client_fd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
		std::string request;
		if (!mock_http_read_request(client_fd, &request)) {
			close(client_fd);
			continue;
		}
		srv->request_count++;
		snprintf(srv->last_request, sizeof(srv->last_request), "%s", request.c_str());
		sscanf(request.c_str(), "%15s", srv->request_method);
		bool is_sse = request.find("text/event-stream") != std::string::npos;
		bool transient = srv->request_count <= srv->transient_failures;
		const char *data = transient ? srv->transient_error_body : srv->response_body;
		int status = transient ? srv->transient_error_status : srv->response_status;
		bool streaming = transient ? srv->transient_sse_body != 0 :
			!srv->response_json_body && data && is_sse &&
			(status == 0 || status == 200);
		if (!status)
			status = data ? 200 : 404;
		if (!data)
			data = transient ? "{}" : "";
		std::string header = "HTTP/1.1 " + std::to_string(status) +
			" OK\r\nContent-Type: " +
			(streaming ? "text/event-stream" : "application/json") +
			"\r\nConnection: close\r\n";
		if (!streaming)
			header += "Content-Length: " + std::to_string(strlen(data)) + "\r\n";
		else if (transient && srv->transient_partial_file)
			header += "Content-Length: 100000\r\n";
		if (!transient && srv->extra_response_headers)
			header += srv->extra_response_headers;
		header += "\r\n";
		if (mock_http_send(client_fd, header.data(), header.size())) {
			if (streaming) {
				std::string events = std::string("data: ") + data + "\n\n";
				if (!transient)
					events += "data: [DONE]\n\n";
				mock_http_send(client_fd, events.data(), events.size());
			} else {
				mock_http_send(client_fd, data, strlen(data));
			}
		}
		close(client_fd);
	}
	return nullptr;
}

static int mock_server_start(struct mock_server *srv, int suggested_port)
{
	const char *saved_body = srv->response_body;
	const char *saved_extra_headers = srv->extra_response_headers;
	int saved_status = srv->response_status;
	const char *saved_transient_body = srv->transient_error_body;
	int saved_transient_status = srv->transient_error_status;
	int saved_transient_failures = srv->transient_failures;
	int saved_transient_sse_body = srv->transient_sse_body;
	int saved_json_body = srv->response_json_body;
	int saved_partial_file = srv->transient_partial_file;
	memset(srv, 0, sizeof(*srv));
	srv->response_body = saved_body;
	srv->extra_response_headers = saved_extra_headers;
	srv->response_status = saved_status;
	srv->transient_error_body = saved_transient_body;
	srv->transient_error_status = saved_transient_status;
	srv->transient_failures = saved_transient_failures;
	srv->transient_sse_body = saved_transient_sse_body;
	srv->response_json_body = saved_json_body;
	srv->transient_partial_file = saved_partial_file;
	srv->server_fd = -1;
	srv->server_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (srv->server_fd < 0)
		return -1;
	int opt = 1;
	setsockopt(srv->server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons(suggested_port);
	if (bind(srv->server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(srv->server_fd);
		srv->server_fd = -1;
		return -1;
	}
	if (listen(srv->server_fd, 5) < 0) {
		close(srv->server_fd);
		srv->server_fd = -1;
		return -1;
	}
	socklen_t addr_len = sizeof(addr);
	getsockname(srv->server_fd, (struct sockaddr *)&addr, &addr_len);
	srv->port = ntohs(addr.sin_port);
	srv->running = 1;
	if (nb_thread_create(&srv->thread, mock_http_server_thread, srv, NULL) != 0) {
		srv->running = 0;
		close(srv->server_fd);
		srv->server_fd = -1;
		return -1;
	}
	srv->thread_started = 1;
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	return 0;
}

static void mock_server_stop(struct mock_server *srv)
{
	srv->running = 0;
	if (srv->server_fd >= 0) {
		shutdown(srv->server_fd, SHUT_RDWR);
		close(srv->server_fd);
		srv->server_fd = -1;
	}
	if (srv->thread_started) {
		nb_thread_join_take(&srv->thread, nullptr);
		srv->thread_started = 0;
	}
}

/* ---- Integration tests with mock server ---- */

class MockServerTest : public ::testing::Test {
protected:
	struct mock_server srv;
	void SetUp() override {
		memset(&srv, 0, sizeof(srv));
		srv.server_fd = -1;
	}
	void TearDown() override {
		if (srv.running || srv.thread_started || srv.server_fd >= 0)
			mock_server_stop(&srv);
	}
};

#define START_MOCK_OR_SKIP(srv)						\
	do {								\
		if (mock_server_start((srv), 0) != 0)			\
			GTEST_SKIP() << "local HTTP mock server unavailable";	\
	} while (0)

TEST_F(MockServerTest, HttpGetSuccess)
{
	srv.response_body = "{\"result\":\"ok\"}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/test", srv.port);
	HttpProbe probe;
	EXPECT_EQ(probe.run("GET", url, NB_STR_LIT("")), NB_OK);
	EXPECT_EQ(probe.status, 200);
	EXPECT_STREQ(srv.request_method, "GET");
	EXPECT_NE(probe.body.find("ok"), std::string::npos);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, HttpPostSuccess)
{
	srv.response_body = "{\"result\":\"posted\"}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/test", srv.port);
	HttpProbe probe;
	EXPECT_EQ(probe.run("POST", url, NB_STR_LIT("{\"data\":1}")), NB_OK);
	EXPECT_EQ(probe.status, 200);
	EXPECT_STREQ(srv.request_method, "POST");
	EXPECT_NE(probe.body.find("posted"), std::string::npos);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, HttpPostEmptyBodyUsesPost)
{
	srv.response_body = "{\"result\":\"posted\"}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/test", srv.port);
	HttpProbe probe;
	EXPECT_EQ(probe.run("POST", url, NB_STR_LIT("")), NB_OK);
	EXPECT_EQ(probe.status, 200);
	EXPECT_STREQ(srv.request_method, "POST");
	EXPECT_NE(probe.body.find("posted"), std::string::npos);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, HttpPostExAddsExtraHeadersAndClearsResponse)
{
	srv.response_body = "{\"result\":\"posted\"}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/test", srv.port);
	HttpProbe probe;
	EXPECT_EQ(probe.run("POST", url, NB_STR_LIT("{}"),
			    {{NB_STR_LIT("X-Morph-Test"), NB_STR_LIT("yes")}}),
		  NB_OK);
	EXPECT_EQ(probe.status, 200);
	EXPECT_STREQ(srv.request_method, "POST");
	EXPECT_NE(probe.body.find("posted"), std::string::npos);
	EXPECT_NE(strstr(srv.last_request, "X-Morph-Test: yes"), nullptr);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, NativeClientReusesPoolWithIndependentHeaders)
{
	srv.response_body = "{\"result\":\"posted\"}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/session", srv.port);
	HttpProbe probe;
	for (const char *value : {"one", "two"}) {
		EXPECT_EQ(
			probe.run("POST", url, NB_STR_LIT("{}"),
				  {{NB_STR_LIT("X-Morph-Session-Test"), nb_str_from_cstr(value)}}),
			NB_OK);
		EXPECT_EQ(probe.status, 200);
		std::string header = std::string("X-Morph-Session-Test: ") + value;
		EXPECT_NE(strstr(srv.last_request, header.c_str()), nullptr);
	}
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, SSEStreamingResponse)
{
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"Hello\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	nb_sse *parser = nullptr;
	ASSERT_EQ(nb_sse_new(nullptr, &parser, nullptr), NB_OK);
	sse_test_info info{0, ""};
	auto message = [](nb_sse *, const nb_sse_event *event, void *ctx, nb_err *) -> nb_status {
		auto *state = static_cast<sse_test_info *>(ctx);
		state->count++;
		state->last_data.assign(event->value.message.data.ptr,
					event->value.message.data.len);
		return NB_OK;
	};
	ASSERT_EQ(nb_sse_on(parser, NB_SSE_MESSAGE, message, &info, nullptr, nullptr), NB_OK);
	nb_http_handler handler{};
	handler.ctx = parser;
	handler.on_data = [](nb_http_call *, nb_str data, void *ctx, nb_err *err) -> nb_status {
		return nb_sse_feed(static_cast<nb_sse *>(ctx), data.ptr, data.len, err);
	};
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/v1/chat/completions", srv.port);
	HttpProbe probe;
	EXPECT_EQ(probe.run("POST", url, NB_STR_LIT("{}"),
			    {{NB_STR_LIT("Accept"), NB_STR_LIT("text/event-stream")}}, &handler,
			    5000),
		  NB_OK);
	EXPECT_EQ(probe.status, 200);
	EXPECT_EQ(nb_sse_finish(parser, nullptr), NB_OK);
	EXPECT_GT(info.count, 0);
	EXPECT_STREQ(srv.request_method, "POST");
	nb_sse_free(parser);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, SSEWithTimeout)
{
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"Hello\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	nb_sse *parser = nullptr;
	ASSERT_EQ(nb_sse_new(nullptr, &parser, nullptr), NB_OK);
	sse_test_info info{0, ""};
	auto message = [](nb_sse *, const nb_sse_event *event, void *ctx, nb_err *) -> nb_status {
		auto *state = static_cast<sse_test_info *>(ctx);
		state->count++;
		state->last_data.assign(event->value.message.data.ptr,
					event->value.message.data.len);
		return NB_OK;
	};
	ASSERT_EQ(nb_sse_on(parser, NB_SSE_MESSAGE, message, &info, nullptr, nullptr), NB_OK);
	nb_http_handler handler{};
	handler.ctx = parser;
	handler.on_data = [](nb_http_call *, nb_str data, void *ctx, nb_err *err) -> nb_status {
		return nb_sse_feed(static_cast<nb_sse *>(ctx), data.ptr, data.len, err);
	};
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/v1/chat/completions", srv.port);
	HttpProbe probe;
	EXPECT_EQ(probe.run("POST", url, NB_STR_LIT("{}"),
			    {{NB_STR_LIT("Accept"), NB_STR_LIT("text/event-stream")}}, &handler,
			    30000),
		  NB_OK);
	EXPECT_EQ(probe.status, 200);
	EXPECT_EQ(nb_sse_finish(parser, nullptr), NB_OK);
	EXPECT_GT(info.count, 0);
	EXPECT_STREQ(srv.request_method, "POST");
	nb_sse_free(parser);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmStreamsReasoningWithoutAccumulatingIt) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"reasoning_content\":\"think\"}}]}\n\n"
		"data: {\"choices\":[{\"delta\":{\"content\":\"answer\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);


	struct chat_message msg = {
		(char *)"user",
		(char *)"hello",
		NULL,
		NULL,
		0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	std::string streamed;

	int rc = model->chat_with_tools_stream(
		model, NULL, &msg, 1, NULL, 0, &response,
		[](enum llm_stream_kind kind, const char *token, void *ud) -> int {
			auto *out = static_cast<std::string *>(ud);
			if (kind == LLM_STREAM_REASONING)
				out->append("R:");
			else
				out->append("C:");
			if (token)
				out->append(token);
			return 0;
		},
		&streamed);
	EXPECT_EQ(rc, 200);
	EXPECT_EQ(streamed, "R:thinkC:answer");
	ASSERT_NE(response.content, nullptr);
	EXPECT_STREQ(response.content, "answer");

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, DeepSeekAdapterCapturesReasoningContent) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"reasoning_content\":\"plan \"}}]}"
		"\n\ndata: {\"choices\":[{\"delta\":{\"reasoning_content\":\"next\","
		"\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"function\":{"
		"\"name\":\"lookup\",\"arguments\":\"{}\"}}]}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model =
		model_llm_create(NULL, "deepseek", "deepseek-v4-flash", api_base, "test-key");
	ASSERT_NE(model, nullptr);
	EXPECT_STREQ(model->adapter, "deepseek");

	struct chat_message message{};
	message.role = const_cast<char *>("user");
	message.content = const_cast<char *>("lookup");
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools_stream(model, nullptr, &message, 1, nullptr, 0, &response,
					       nullptr, nullptr);
	EXPECT_EQ(rc, 200);
	ASSERT_NE(response.reasoning_content, nullptr);
	EXPECT_STREQ(response.reasoning_content, "plan next");
	ASSERT_EQ(response.tool_call_count, 1);
	EXPECT_STREQ(response.tool_calls[0].id, "call_1");

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, DeepSeekThinkingReplaysReasoningWithoutToolChoice) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"content\":\"done\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model =
		model_llm_create(NULL, "deepseek", "deepseek-flash", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct tool_call prior_call{};
	prior_call.id = const_cast<char *>("call_1");
	prior_call.name = const_cast<char *>("lookup");
	prior_call.arguments = const_cast<char *>("{}");
	struct chat_message messages[3]{};
	messages[0].role = const_cast<char *>("user");
	messages[0].content = const_cast<char *>("lookup");
	messages[1].role = const_cast<char *>("assistant");
	messages[1].reasoning_content = const_cast<char *>("plan next");
	messages[1].tool_calls = &prior_call;
	messages[1].tool_call_count = 1;
	messages[2].role = const_cast<char *>("tool");
	messages[2].content = const_cast<char *>("result");
	messages[2].tool_call_id = const_cast<char *>("call_1");
	struct tool_desc tool{};
	tool.name = "lookup";
	tool.description = "Lookup data";
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools_stream(model, nullptr, messages, 3, &tool, 1, &response,
					       nullptr, nullptr);
	EXPECT_EQ(rc, 200);
	const char *body = std::strstr(srv.last_request, "\r\n\r\n");
	ASSERT_NE(body, nullptr);
	cJSON *request = cJSON_Parse(body + 4);
	ASSERT_NE(request, nullptr);
	EXPECT_EQ(cJSON_GetObjectItem(request, "tool_choice"), nullptr);
	cJSON *sent_messages = cJSON_GetObjectItem(request, "messages");
	cJSON *assistant = cJSON_GetArrayItem(sent_messages, 1);
	EXPECT_STREQ(cJSON_GetStringValue(
		cJSON_GetObjectItem(assistant, "content")), "");
	EXPECT_STREQ(cJSON_GetStringValue(
		cJSON_GetObjectItem(assistant, "reasoning_content")), "plan next");
	cJSON_Delete(request);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, DeepSeekCompactedHistoryKeepsReasoningFields) {
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"done\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1", srv.port);
	struct model *model =
		model_llm_create(NULL, "deepseek", "deepseek-v4-flash", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct model_history_item summary{};
	struct model_history_item answer{};
	std::strcpy(summary.kind, "compaction_summary");
	summary.content = const_cast<char *>("Earlier work checkpoint");
	summary.next = &answer;
	std::strcpy(answer.kind, "assistant_message");
	answer.content = const_cast<char *>("Earlier answer");
	answer.payload_json = const_cast<char *>("{\"reasoning_content\":\"Original reasoning\"}");
	nb_vec messages NB_CLEANUP(agent_chat_messages_cleanup) = {};
	ASSERT_EQ((nb_vec_init(&messages, sizeof(struct chat_message)),
		   nb_vec_reserve(&messages, 4) ? 0 : NB_ERR_NOMEM),
		  0);
	ASSERT_EQ(
		agent_history_messages_copy(model ? model->request.http.logger : NULL, &summary, &messages),
		0);
	/* Old non-thinking history has no reasoning to replay. */
	struct chat_message *legacy = static_cast<struct chat_message *>(nb_vec_push(&messages));
	ASSERT_NE(legacy, nullptr);
	*legacy = {};
	legacy->role = strdup("assistant");
	legacy->content = strdup("Legacy answer");
	struct tool_desc tool{};
	tool.name = "lookup";
	tool.description = "Lookup data";
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	EXPECT_EQ(model->chat_with_tools_stream(
			  model, nullptr, reinterpret_cast<struct chat_message *>(messages.data),
			  (int)messages.len, &tool, 1, &response, nullptr, nullptr),
		  200);
	const char *body = std::strstr(srv.last_request, "\r\n\r\n");
	ASSERT_NE(body, nullptr);
	cJSON *request = cJSON_Parse(body + 4);
	ASSERT_NE(request, nullptr);
	cJSON *sent = cJSON_GetObjectItem(request, "messages");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
		cJSON_GetArrayItem(sent, 0), "role")), "user");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
		cJSON_GetArrayItem(sent, 1), "reasoning_content")), "Original reasoning");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
		cJSON_GetArrayItem(sent, 2), "reasoning_content")), "");
	cJSON_Delete(request);
	chat_response_free(&response);
	agent_chat_messages_cleanup(&messages);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, AdapterSelectionScopesDeepSeekHistoryRules) {
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"done\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1", srv.port);
	struct adapter_case {
		const char *provider;
		const char *adapter;
		bool thinking;
		bool deepseek;
	};
	const adapter_case cases[] = {
		{"openai", "openai-chat-compatible", true, false},
		{"deepseek", "openai-chat-compatible", true, false},
		{"deepseek", "openai-responses", true, false},
		{"openai", "deepseek", true, true},
		{"deepseek", "deepseek", false, true},
	};
	for (const auto &test : cases) {
		bool responses_api = std::strcmp(test.adapter, "openai-responses") == 0;
		srv.response_body = responses_api ?
			"{\"type\":\"response.output_text.delta\",\"delta\":\"done\"}\n\n"
			"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"r_done\"}}" :
			"{\"choices\":[{\"delta\":{\"content\":\"done\"}}]}";
		SCOPED_TRACE(std::string(test.provider) + "/" + test.adapter +
			(test.thinking ? "/thinking" : "/non-thinking"));
		struct model *model = model_llm_create(NULL, test.provider, "deepseek-v4-flash",
						       api_base, "test-key");
		ASSERT_NE(model, nullptr);
		std::strcpy(model->adapter, test.adapter);
		std::strcpy(model->extra_body_json, test.thinking ?
			"{\"thinking\":{\"type\":\"enabled\"}}" :
			"{\"thinking\":{\"type\":\"disabled\"}}");
		struct chat_message messages[3]{};
		messages[0].role = const_cast<char *>("assistant");
		messages[0].content = const_cast<char *>("Checkpoint");
		messages[0].is_context_summary = 1;
		messages[1].role = const_cast<char *>("assistant");
		messages[1].content = const_cast<char *>("Earlier reply");
		messages[1].reasoning_content = const_cast<char *>("Original trace");
		messages[2].role = const_cast<char *>("assistant");
		messages[2].content = const_cast<char *>("Legacy reply");

		struct chat_response response NB_CLEANUP(chat_response_free) = {};
		EXPECT_EQ(model->chat_with_tools_stream(model, nullptr, messages, 3, nullptr, 0,
							&response, nullptr, nullptr),
			  200);
		const char *body = std::strstr(srv.last_request, "\r\n\r\n");
		ASSERT_NE(body, nullptr);
		cJSON *request = cJSON_Parse(body + 4);
		ASSERT_NE(request, nullptr);
		cJSON *sent = cJSON_GetObjectItem(request, responses_api ? "input" : "messages");
		cJSON *summary = cJSON_GetArrayItem(sent, 0);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(summary, "role")),
			test.deepseek && test.thinking ? "user" : "assistant");
		EXPECT_EQ(cJSON_GetObjectItem(summary, "reasoning_content"), nullptr);
		cJSON *reasoning = cJSON_GetObjectItem(cJSON_GetArrayItem(sent, 1),
			"reasoning_content");
		if (test.deepseek)
			EXPECT_STREQ(cJSON_GetStringValue(reasoning), "Original trace");
		else
			EXPECT_EQ(reasoning, nullptr);
		cJSON *legacy = cJSON_GetObjectItem(cJSON_GetArrayItem(sent, 2),
			"reasoning_content");
		if (test.deepseek && test.thinking)
			EXPECT_STREQ(cJSON_GetStringValue(legacy), "");
		else
			EXPECT_EQ(legacy, nullptr);
		/* Wire conversion must not mutate shared history when changing models. */
		EXPECT_STREQ(messages[0].role, "assistant");
		EXPECT_EQ(messages[2].reasoning_content, nullptr);
		cJSON_Delete(request);
		chat_response_free(&response);

		model_destroy(model);
	}
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, DeepSeekDisabledThinkingUsesToolChoice) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"content\":\"done\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model =
		model_llm_create(NULL, "deepseek", "deepseek-flash", api_base, "test-key");
	ASSERT_NE(model, nullptr);
	std::strcpy(model->extra_body_json,
		"{\"reasoning_effort\":\"none\"}");

	struct chat_message message{};
	message.role = const_cast<char *>("user");
	message.content = const_cast<char *>("lookup");
	struct tool_desc tool{};
	tool.name = "lookup";
	tool.description = "Lookup data";
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools_stream(model, nullptr, &message, 1, &tool, 1, &response,
					       nullptr, nullptr);
	EXPECT_EQ(rc, 200);
	EXPECT_NE(std::strstr(srv.last_request,
		"\"tool_choice\":\"auto\""), nullptr);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmMergesExtraBodyJsonIntoToolRequest) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"content\":\"answer\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);
	strncpy(model->extra_body_json,
		"{\"reasoning_effort\":\"high\",\"chat_template_kwargs\":"
		"{\"enable_thinking\":true}}",
		sizeof(model->extra_body_json) - 1);

	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	int rc =
		model->chat_with_tools_stream(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL);

	EXPECT_EQ(rc, 200);
	EXPECT_NE(strstr(srv.last_request,
		"\"reasoning_effort\":\"high\""), nullptr);
	EXPECT_NE(strstr(srv.last_request,
		"\"chat_template_kwargs\":{\"enable_thinking\":true}"),
		nullptr);
	EXPECT_NE(strstr(srv.last_request, "\"stream\":true"), nullptr);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, ResponsesAdapterStreamsNativeCustomToolInput) {
	srv.response_body =
		"{\"type\":\"response.output_item.added\",\"item\":{"
		"\"type\":\"custom_tool_call\",\"id\":\"item_patch\","
		"\"call_id\":\"call_patch\",\"name\":\"apply_patch\","
		"\"input\":\"\"}}\n\n"
		"data: {\"type\":\"response.custom_tool_call_input.delta\","
		"\"item_id\":\"item_patch\","
		"\"delta\":\"*** Begin Patch\\n*** End Patch\"}\n\n"
		"data: {\"type\":\"response.output_item.done\",\"item\":{"
		"\"type\":\"custom_tool_call\",\"id\":\"item_patch\","
		"\"call_id\":\"call_patch\",\"name\":\"apply_patch\","
		"\"input\":\"*** Begin Patch\\n*** End Patch\"}}\n\n"
		"data: {\"type\":\"response.completed\",\"response\":{\"id\":\"r_done\"}}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "openai", "gpt-test", api_base, "test-key");
	ASSERT_NE(model, nullptr);
	std::strcpy(model->adapter, "openai-responses");

	struct chat_message message{};
	message.role = const_cast<char *>("user");
	message.content = const_cast<char *>("edit the file");
	struct tool_desc tool{};
	tool.name = "apply_patch";
	tool.description = "Apply a source patch";
	tool.input_kind = TOOL_INPUT_TEXT;
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools_stream(model, nullptr, &message, 1, &tool, 1, &response,
					       nullptr, nullptr);
	ASSERT_EQ(rc, 200);
	ASSERT_EQ(response.tool_call_count, 1);
	EXPECT_STREQ(response.tool_calls[0].id, "call_patch");
	EXPECT_STREQ(response.tool_calls[0].name, "apply_patch");
	EXPECT_EQ(response.tool_calls[0].input_kind, TOOL_INPUT_TEXT);
	EXPECT_STREQ(response.tool_calls[0].arguments,
		"*** Begin Patch\n*** End Patch");
	EXPECT_NE(std::strstr(srv.last_request, "POST /v1/responses"), nullptr);
	EXPECT_NE(std::strstr(srv.last_request,
		"\"type\":\"custom\",\"name\":\"apply_patch\""), nullptr);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, ResponsesAdapterRejectsMissingApiKeyBeforeRequest) {
	struct model *model =
		model_llm_create(NULL, "openai", "gpt-test", "http://127.0.0.1:1/v1", "");
	ASSERT_NE(model, nullptr);
	std::strcpy(model->adapter, "openai-responses");

	struct chat_message message{};
	message.role = const_cast<char *>("user");
	message.content = const_cast<char *>("edit");
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools_stream(model, nullptr, &message, 1, nullptr, 0, &response,
					       nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_NOT_CONFIGURED);
	EXPECT_NE(strstr(model->result.last_error, "no API key"), nullptr);

	model_destroy(model);
}

TEST_F(MockServerTest, ChatAdapterFallsBackToStringFunctionArgument) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"content\":\"answer\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct tool_call prior_call{};
	prior_call.id = const_cast<char *>("call_patch");
	prior_call.name = const_cast<char *>("apply_patch");
	prior_call.arguments = const_cast<char *>(
		"*** Begin Patch\n*** End Patch");
	prior_call.input_kind = TOOL_INPUT_TEXT;
	struct chat_message messages[3]{};
	messages[0].role = const_cast<char *>("user");
	messages[0].content = const_cast<char *>("edit");
	messages[1].role = const_cast<char *>("assistant");
	messages[1].tool_calls = &prior_call;
	messages[1].tool_call_count = 1;
	messages[2].role = const_cast<char *>("tool");
	messages[2].content = const_cast<char *>("invalid patch");
	messages[2].tool_call_id = const_cast<char *>("call_patch");
	struct tool_desc tool{};
	tool.name = "apply_patch";
	tool.description = "Apply patch";
	tool.input_kind = TOOL_INPUT_TEXT;
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools_stream(model, nullptr, messages, 3, &tool, 1, &response,
					       nullptr, nullptr);
	EXPECT_EQ(rc, 200);
	EXPECT_NE(std::strstr(srv.last_request,
		"\"required\":[\"input\"]"), nullptr);
	EXPECT_NE(std::strstr(srv.last_request,
		"\"additionalProperties\":false"), nullptr);
	const char *body = std::strstr(srv.last_request, "\r\n\r\n");
	ASSERT_NE(body, nullptr);
	cJSON *request = cJSON_Parse(body + 4);
	ASSERT_NE(request, nullptr);
	cJSON *sent_messages = cJSON_GetObjectItem(request, "messages");
	cJSON *assistant = cJSON_GetArrayItem(sent_messages, 1);
	cJSON *sent_calls = cJSON_GetObjectItem(assistant, "tool_calls");
	cJSON *sent_call = cJSON_GetArrayItem(sent_calls, 0);
	cJSON *function = cJSON_GetObjectItem(sent_call, "function");
	const char *arguments = cJSON_GetStringValue(
		cJSON_GetObjectItem(function, "arguments"));
	ASSERT_NE(arguments, nullptr);
	cJSON *wrapper = cJSON_Parse(arguments);
	ASSERT_NE(wrapper, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(wrapper, "input")),
		"*** Begin Patch\n*** End Patch");
	cJSON_Delete(wrapper);
	cJSON_Delete(request);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmRetriesTransientHttpErrorsBeforeStreaming) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"content\":\"recovered\"}}]}";
	srv.response_status = 200;
	srv.transient_error_body =
		"{\"error\":{\"message\":\"engine overloaded\"}}";
	srv.transient_error_status = 429;
	srv.transient_failures = 2;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);
	EXPECT_EQ(model->retry_count, 3);

	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	std::string streamed;

	int rc = model->chat_with_tools(
		model, NULL, &msg, 1, NULL, 0, &response,
		[](const char *token, void *ud) -> int {
			static_cast<std::string *>(ud)->append(token ? token : "");
			return 0;
		},
		&streamed);
	EXPECT_EQ(rc, 200);
	EXPECT_EQ(srv.request_count, 3);
	EXPECT_EQ(streamed, "recovered");
	ASSERT_NE(response.content, nullptr);
	EXPECT_STREQ(response.content, "recovered");

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmStopsAfterConfiguredRetriesAndKeepsLastError) {
	srv.response_body = "{}";
	srv.response_status = 200;
	srv.transient_error_body =
		"{\"error\":{\"message\":\"engine overloaded\"}}";
	srv.transient_error_status = 503;
	srv.transient_failures = 10;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);
	model->retry_count = 1;
	struct model_retry_observer observer = {};
	observer.reconnect = 1;
	model->request.retry_observer = &observer;


	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL);
	EXPECT_EQ(rc, MORPH_ERR_API);
	EXPECT_EQ(srv.request_count, 2);
	EXPECT_NE(strstr(model->result.last_error, "HTTP 503"), nullptr);
	EXPECT_NE(strstr(model->result.last_error, "engine overloaded"), nullptr);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmDoesNotRetryNonTransientHttpErrors) {
	srv.response_body = "{\"error\":{\"message\":\"bad request\"}}";
	srv.response_status = 400;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL);
	EXPECT_EQ(rc, MORPH_ERR_API);
	EXPECT_EQ(srv.request_count, 1);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, UsagePhaseIsPassedPerCallWithoutLeakingToTheNextCall)
{
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"ok\"}}],"
		"\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1}}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	auto *model = model_llm_create(NULL, "test", "mock-model", base, "test-key");
	ASSERT_NE(model, nullptr);

	struct model_usage captured{};
	struct model_usage_sink sink{};
	sink.user_data = &captured;
	model->request.usage_sink = &sink;
	sink.callback = [](const struct model_usage *usage, void *data) {
		*static_cast<struct model_usage *>(data) = *usage;
	};
	const char *messages[] = {"hello"};
	struct model_chat_options options{};
	options.usage_phase = "compaction";
	EXPECT_EQ(model->chat(model, nullptr, messages, 1, &options, nullptr, nullptr), 200);
	EXPECT_STREQ(captured.phase, "compaction");
	EXPECT_EQ(model->chat(model, nullptr, messages, 1, nullptr, nullptr, nullptr), 200);
	EXPECT_STREQ(captured.phase, "turn");

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, CompactionDisablesThinkingWithoutChangingNormalRequests)
{
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"Complete checkpoint\"},"
		"\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":20,"
		"\"completion_tokens\":4}}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	auto *model = model_llm_create(nullptr, "deepseek", "deepseek-flash", base, "test-key");
	ASSERT_NE(model, nullptr);
	const char *extra = "{\"thinking\":{\"type\":\"enabled\"},"
		"\"chat_template_kwargs\":{\"enable_thinking\":true,"
		"\"reasoning_effort\":\"high\"},\"temperature\":0.5}";
	std::strcpy(model->extra_body_json, extra);
	auto *ctx = react_context_create(nullptr, nullptr, nullptr, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = model;
	ctx->history_compaction_prompt = strdup("Write a plain text checkpoint.");
	ctx->compress.compaction_summary_max_tokens = 4000;
	char *summary = nullptr;
	ASSERT_EQ(ctx->compress.summarize("Completed build and checks.", ctx, &summary), 0);
	ASSERT_NE(summary, nullptr);
	EXPECT_STREQ(summary, "Complete checkpoint");
	free(summary);
	const char *body = std::strstr(srv.last_request, "\r\n\r\n");
	ASSERT_NE(body, nullptr);
	cJSON *request = cJSON_Parse(body + 4);
	ASSERT_NE(request, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
		cJSON_GetObjectItem(request, "thinking"), "type")), "disabled");
	EXPECT_EQ(cJSON_GetObjectItem(cJSON_GetObjectItem(request, "chat_template_kwargs"),
		"enable_thinking"), nullptr);
	EXPECT_EQ(cJSON_GetObjectItem(request, "max_tokens")->valueint, 4000);
	EXPECT_DOUBLE_EQ(cJSON_GetObjectItem(request, "temperature")->valuedouble, 0.5);
	cJSON_Delete(request);
	EXPECT_STREQ(model->extra_body_json, extra);
	const char *messages[] = {"normal turn"};
	ASSERT_EQ(model->chat(model, nullptr, messages, 1, nullptr, nullptr, nullptr), 200);
	EXPECT_NE(std::strstr(srv.last_request, "\"type\":\"enabled\""), nullptr);
	EXPECT_NE(std::strstr(srv.last_request, "\"enable_thinking\":true"), nullptr);
	react_context_destroy(ctx);
	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, CompactionRejectsTruncatedReasoningAndToolProtocol)
{
	const char *responses[] = {
		"{\"choices\":[{\"delta\":{\"content\":\"Partial checkpoint\"},"
			"\"finish_reason\":\"length\"}]}",
		"{\"choices\":[{\"delta\":{\"reasoning_content\":\"Still thinking\"},"
			"\"finish_reason\":\"length\"}],\"usage\":{\"completion_tokens\":4000,"
			"\"completion_tokens_details\":{\"reasoning_tokens\":4000}}}",
		"{\"choices\":[{\"delta\":{\"content\":\"<｜｜DSML｜｜ calls>\"},"
			"\"finish_reason\":\"stop\"}]}",
		"{\"choices\":[{\"delta\":{\"content\":\"   \"},"
			"\"finish_reason\":\"stop\"}]}",
		"{\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}",
	};
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	auto *model = model_llm_create(nullptr, "test", "mock-model", base, "test-key");
	ASSERT_NE(model, nullptr);
	auto *ctx = react_context_create(nullptr, nullptr, nullptr, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = model;
	ctx->history_compaction_prompt = strdup("Write a plain text checkpoint.");
	for (const char *response : responses) {
		srv.response_body = response;
		char *summary = nullptr;
		EXPECT_EQ(ctx->compress.summarize("Historical evidence", ctx, &summary),
			  NB_ERR_PROTOCOL);
		EXPECT_EQ(summary, nullptr);
		ASSERT_NE(ctx->last_error_detail, nullptr);
		EXPECT_NE(std::strstr(ctx->last_error_detail, "Context compression"), nullptr);
	}
	react_context_destroy(ctx);
	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, SseRetryMetadataBelongsToTheRequest)
{
	srv.response_body = "{\"error\":{\"message\":\"rate limited\"}}";
	srv.response_status = 429;
	srv.extra_response_headers = "Retry-After: 3\r\n";
	START_MOCK_OR_SKIP(&srv);
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/v1/test", srv.port);
	HttpProbe first;
	HttpProbe second;
	EXPECT_EQ(first.run("POST", url, NB_STR_LIT("{}")), NB_OK);
	EXPECT_EQ(first.status, 429);
	EXPECT_EQ(first.header("Retry-After"), "3");
	EXPECT_EQ(second.run("POST", url, NB_STR_LIT("{}")), NB_OK);
	EXPECT_EQ(second.header("Retry-After"), "3");
	EXPECT_EQ(first.header("Retry-After"), "3");
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmPreservesRetryAfterAndRateLimitCategory)
{
	srv.response_body = "{\"error\":{\"message\":\"bad request\"}}";
	srv.response_status = 429;
	srv.extra_response_headers = "Retry-After: 3\r\n";
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1", srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);
	model->retry_count = 0;

	struct chat_message msg = {
	    (char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL);
	EXPECT_EQ(rc, MORPH_ERR_API);
	EXPECT_EQ(srv.request_count, 1);
	EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_RATE_LIMIT);
	EXPECT_EQ(model->result.error_info.retry_after_seconds, 3);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmClassifiesContextOverflowWithoutBlindRetry)
{
	srv.response_body =
	    "{\"error\":{\"message\":\"too much context\",\"code\":\"context_length_exceeded\"}}";
	srv.response_status = 400;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1", srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct chat_message msg = {
	    (char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL);
	EXPECT_EQ(rc, MORPH_ERR_CONTEXT_LIMIT);
	EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_CONTEXT);
	EXPECT_STREQ(model->result.error_info.provider_code, "context_length_exceeded");
	EXPECT_EQ(srv.request_count, 1);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmRecognizesInputTooLargeAndKeepsOtherErrorsDistinct)
{
	srv.response_body = "{}";
	srv.response_status = 400;
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "test-key"), model_destroy);
	ASSERT_NE(model, nullptr);
	struct error_case {
		int status;
		const char *body;
		enum model_error_kind kind;
	};
	const error_case cases[] = {
		{400, R"({"error":{"message":"Input too large"}})", MODEL_ERROR_CONTEXT},
		{413, R"({"error":{"message":"INPUT TOO LARGE for this model"}})",
		 MODEL_ERROR_CONTEXT},
		{400, R"({"error":{"message":"Input is too large."}})", MODEL_ERROR_CONTEXT},
		{400, R"({"error":{"message":"rejected","code":"input_too_large"}})",
		 MODEL_ERROR_CONTEXT},
		{400, R"({"error":{"message":"Maximum context length exceeded"}})",
		 MODEL_ERROR_CONTEXT},
		{400, R"({"code":"context_length_exceeded","message":"too much context"})",
		 MODEL_ERROR_CONTEXT},
		{400, R"({"error":"Input too large"})", MODEL_ERROR_CONTEXT},
		{400, R"({"error":{"code":"400","type":"prompt_too_long"}})",
		 MODEL_ERROR_CONTEXT},
		{400, R"({"error":{"message":"invalid parameter"}})", MODEL_ERROR_API},
		{413, R"({"error":{"message":"request body too large"}})", MODEL_ERROR_API},
		{401, R"({"error":{"message":"Input too large"}})", MODEL_ERROR_AUTH},
		{403, R"({"error":{"message":"Input too large"}})", MODEL_ERROR_AUTH},
		{429, R"({"error":{"message":"Input too large"}})", MODEL_ERROR_RATE_LIMIT},
		{500, R"({"error":{"message":"Input too large"}})", MODEL_ERROR_SERVER},
	};
	model->retry_count = 0;
	for (const auto &test : cases) {
		SCOPED_TRACE(test.body);
		srv.response_status = test.status;
		srv.response_body = test.body;
		struct chat_message message{};
		message.role = const_cast<char *>("user");
		message.content = const_cast<char *>("continue");
		struct chat_response response NB_CLEANUP(chat_response_free) = {};
		int requests = srv.request_count;
		EXPECT_EQ(model->chat_with_tools(model.get(), nullptr, &message, 1, nullptr, 0,
			&response, nullptr, nullptr),
			test.kind == MODEL_ERROR_CONTEXT ? MORPH_ERR_CONTEXT_LIMIT : MORPH_ERR_API);
		EXPECT_EQ(model->result.error_info.kind, test.kind);
		EXPECT_EQ(srv.request_count, requests + 1);
	}
}

TEST_F(MockServerTest, StreamContextErrorsPreserveCodesAndDoNotReplayPartialOutput)
{
	srv.response_status = 200;
	srv.response_body = "{}";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "test-key"), model_destroy);
	ASSERT_NE(model, nullptr);
	struct stream_case {
		const char *adapter;
		const char *event;
		const char *code;
	};
	const stream_case cases[] = {
		{"openai-chat-compatible", R"({"error":{"message":"Input too large"}})", ""},
		{"openai-chat-compatible", R"({"error":"Input too large"})", ""},
		{"openai-chat-compatible", R"({"error":{"code":"input_too_large","message":"rejected"}})",
		 "input_too_large"},
		{"openai-responses", R"({"type":"error","message":"Input too large"})", ""},
		{"openai-responses", R"({"type":"error","error":"Input too large"})", ""},
		{"openai-responses",
		 R"({"type":"error","code":"input_too_large","message":"rejected"})",
		 "input_too_large"},
		{"openai-responses",
		 "{\"type\":\"response.failed\",\"response\":{\"error\":{"
		 "\"code\":\"context_length_exceeded\",\"message\":\"rejected\"}}}",
		 "context_length_exceeded"},
	};
	for (const auto &test : cases) {
		SCOPED_TRACE(test.event);
		strcpy(model->adapter, test.adapter);
		for (bool partial : {false, true}) {
			SCOPED_TRACE(partial);
			std::string body;
			if (partial) {
				body = !strcmp(test.adapter, "openai-responses")
					? "{\"type\":\"response.output_text.delta\","
					  "\"delta\":\"partial\"}"
					: R"({"choices":[{"delta":{"content":"partial"}}]})";
				body += "\n\ndata: ";
			}

			body += test.event;
			srv.response_body = body.c_str();
			struct chat_message message{};
			message.role = const_cast<char *>("user");
			message.content = const_cast<char *>("continue");
			struct chat_response response NB_CLEANUP(chat_response_free) = {};
			int requests = srv.request_count;
			EXPECT_EQ(model->chat_with_tools_stream(model.get(), nullptr, &message, 1,
				nullptr, 0, &response, nullptr, nullptr),
				partial ? MORPH_ERR_API : MORPH_ERR_CONTEXT_LIMIT);
			EXPECT_EQ(model->result.error_info.kind,
				partial ? MODEL_ERROR_INCOMPLETE : MODEL_ERROR_CONTEXT);
			EXPECT_STREQ(model->result.error_info.provider_code, test.code);
			EXPECT_EQ(model->result.error_info.output_started, partial);
			EXPECT_EQ(model->result.error_info.retryable, 0);
			EXPECT_EQ(model->result.error_info.recoverable, 0);
			EXPECT_EQ(srv.request_count, requests + 1);
			if (partial)
				EXPECT_STREQ(response.content, "partial");
		}
	}

	/* HTTP failures retain their category even when the body contains SSE errors. */
	srv.transient_sse_body = 1;
	srv.transient_failures = srv.request_count + 1;
	srv.transient_error_status = 401;
	srv.transient_error_body =
		R"({"type":"error","code":"input_too_large","message":"Input too large"})";
	struct chat_message message{};
	message.role = const_cast<char *>("user");
	message.content = const_cast<char *>("continue");
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	EXPECT_EQ(model->chat_with_tools_stream(model.get(), nullptr, &message, 1, nullptr, 0,
		&response, nullptr, nullptr), MORPH_ERR_API);
	EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_AUTH);
}

TEST_F(MockServerTest, InputTooLargeCompactsHistoryAndContinuesTheTurn)
{
	srv.transient_failures = 1;
	srv.transient_error_status = 400;
	srv.transient_error_body = R"({"error":{"message":"Input too large"}})";
	srv.response_status = 200;
	srv.response_body =
		R"({"choices":[{"delta":{"content":"Recovered answer"},"finish_reason":"stop"}]})";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "test-key"), model_destroy);
	ASSERT_NE(model, nullptr);
	struct db database NB_CLEANUP(db_close) = {};
	ASSERT_EQ(db_open(nullptr, &database, ":memory:"), 0);
	ASSERT_EQ(db_init_schema(&database), 0);
	struct session session{};
	ASSERT_EQ(session_create(&database, "overflow-recovery", "mock", &session), 0);
	std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
		react_context_create(nullptr, nullptr, nullptr, nullptr), react_context_destroy);
	ASSERT_NE(context, nullptr);
	context->llm_model = model.get();
	context->workdir = strdup("/tmp");
	context->history_enabled = 1;
	context->history_db = &database;
	context->history_session_id = session.id;
	context->compress.max_context_tokens = 128000;
	context->compress.in_turn_compaction = 1;
	context->compress.summarize_threshold_ratio = .8;
	context->compress.compress_target_ratio = .1;
	context->compress.compaction_summary_max_tokens = 1000;
	context->compress.compaction_user_message_tokens = 2000;
	int summaries = 0;
	context->compress.summarize_user_data = &summaries;
	context->compress.summarize = [](const char *, void *data, char **out) -> int {
		++*static_cast<int *>(data);
		*out = strdup("Earlier investigation completed; continue the user's request.");
		return *out ? 0 : NB_ERR_NOMEM;
	};
	ASSERT_EQ(react_set_turn_id(context.get(), "prior-turn"), 0);
	ASSERT_EQ(agent_history_record_user(context.get(), "Investigate the error"), 0);
	std::string evidence;
	for (int i = 0; i < 20000; i++)
		evidence += "word ";

	ASSERT_EQ(agent_history_record_assistant(context.get(), evidence.c_str()), 0);
	context->state = REACT_STATE_DONE;
	context->outcome = REACT_OUTCOME_SUCCESS;
	ASSERT_EQ(agent_history_record_turn_outcome(context.get()), 0);
	ASSERT_EQ(agent_history_reload(context.get()), 0);
	ASSERT_EQ(react_set_turn_id(context.get(), "recovery-turn"), 0);
	EXPECT_EQ(react_run(context.get(), "Continue investigating", nullptr, nullptr), 0);
	EXPECT_EQ(context->outcome, REACT_OUTCOME_SUCCESS);
	EXPECT_STREQ(context->final_answer, "Recovered answer");
	EXPECT_EQ(context->context_recovery_count, 1);
	EXPECT_EQ(context->in_turn_compaction_count, 1);
	EXPECT_EQ(summaries, 1);
	EXPECT_EQ(srv.request_count, 2);
}

TEST_F(MockServerTest, ProviderStreamRetriesOnlyKnownTransientErrorsBeforeOutput)
{
	for (const char *adapter : {"openai-chat-compatible", "openai-responses"}) {
		for (const char *code : {"rate_limit_exceeded", "server_error",
					"insufficient_quota", "unknown_error"}) {
			for (bool partial : {false, true}) {
				SCOPED_TRACE(adapter);
				SCOPED_TRACE(code);
				SCOPED_TRACE(partial);
				bool responses = !strcmp(adapter, "openai-responses");
				bool transient = !strcmp(code, "rate_limit_exceeded") ||
					!strcmp(code, "server_error");
				std::string event = std::string("{\"error\":{\"code\":\"") + code +
					"\",\"message\":\"provider rejected the request\"}" +
					(responses ? ",\"type\":\"error\"}" : "}");
				if (partial) {
					std::string delta = responses
						? "{\"type\":\"response.output_text.delta\","
						  "\"delta\":\"partial\"}"
						: "{\"choices\":[{\"delta\":{"
						  "\"content\":\"partial\"}}]}";
					event = delta + "\n\ndata: " + event;
				}

				srv.transient_failures = 1;
				srv.transient_error_status = 200;
				srv.transient_sse_body = 1;
				srv.transient_error_body = event.c_str();
				srv.response_status = 200;
				srv.response_body = responses
					? "{\"type\":\"response.output_text.delta\","
					  "\"delta\":\"recovered\"}\n\ndata: "
					  "{\"type\":\"response.completed\",\"response\":{}}"
					: R"({"choices":[{"delta":{"content":"recovered"}}]})";
				START_MOCK_OR_SKIP(&srv);
				char base[256];
				snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
				std::unique_ptr<model, decltype(&model_destroy)> model(
					model_llm_create(nullptr, "test", "mock", base, "key"),
					model_destroy);
				ASSERT_NE(model, nullptr);
				strcpy(model->adapter, adapter);
				model->retry_count = 1;
				struct chat_message message{};
				message.role = const_cast<char *>("user");
				message.content = const_cast<char *>("continue");
				struct chat_response response NB_CLEANUP(chat_response_free) = {};
				bool recovered = transient && !partial;
				EXPECT_EQ(model->chat_with_tools_stream(
					model.get(), nullptr, &message, 1, nullptr, 0,
					&response, nullptr, nullptr),
					recovered ? 200 : MORPH_ERR_API);
				EXPECT_EQ(srv.request_count, recovered ? 2 : 1);
				const char *expected = recovered ? "recovered" : "partial";
				if (recovered || partial)
					EXPECT_STREQ(response.content, expected);

				if (!recovered) {
					EXPECT_STREQ(model->result.error_info.provider_code, code);
					EXPECT_EQ(model->result.error_info.output_started, partial);
				}

				mock_server_stop(&srv);
			}
		}
	}
}

TEST_F(MockServerTest, FailedChatFinishReasonsNeverExecutePendingTools)
{
	srv.response_status = 200;
	srv.response_body = "{}";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "key"), model_destroy);
	ASSERT_NE(model, nullptr);
	struct tool_registry tools NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &tools);
	int executions = 0;
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "probe", "Count executions",
		"{}", call_count_tool_fn, &executions, nullptr), 0);
	for (const char *finish : {"content_filter", "error"}) {
		SCOPED_TRACE(finish);
		std::string body =
			"{\"choices\":[{\"delta\":{\"content\":\"Incomplete result\","
			"\"tool_calls\":[{\"index\":0,\"id\":\"pending\",\"function\":{"
			"\"name\":\"probe\",\"arguments\":\"{}\"}}]},\"finish_reason\":\"";
		body += std::string(finish) + "\"}]}";
		srv.response_body = body.c_str();
		std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
			react_context_create(&tools, nullptr, nullptr, nullptr),
			react_context_destroy);
		ASSERT_NE(context, nullptr);
		context->llm_model = model.get();
		context->workdir = strdup("/tmp");
		context->max_iterations = 2;
		EXPECT_EQ(react_run(context.get(), "continue", nullptr, nullptr), MORPH_ERR_API);
		EXPECT_EQ(context->outcome, REACT_OUTCOME_LLM_ERROR);
		EXPECT_EQ(executions, 0);
		ASSERT_NE(context->last_error_detail, nullptr);
		EXPECT_NE(strstr(context->last_error_detail, finish), nullptr);
	}
}

TEST_F(MockServerTest, SuccessfulHttpStatusDoesNotHideJsonErrorBodies)
{
	srv.response_status = 200;
	srv.response_json_body = 1;
	srv.response_body = R"({"error":{"message":"Input too large"}})";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "key"), model_destroy);
	ASSERT_NE(model, nullptr);
	const char *messages[] = {"continue"};
	EXPECT_EQ(model->chat(model.get(), nullptr, messages, 1, nullptr, nullptr, nullptr),
		MORPH_ERR_CONTEXT_LIMIT);
	EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_CONTEXT);
	EXPECT_NE(strstr(model->result.last_error, "Input too large"), nullptr);
	EXPECT_EQ(srv.request_count, 1);
	srv.response_body = R"({"error":"invalid parameter"})";
	EXPECT_EQ(model->chat(model.get(), nullptr, messages, 1, nullptr, nullptr, nullptr),
		MORPH_ERR_API);
	EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_API);
	EXPECT_NE(strstr(model->result.last_error, "invalid parameter"), nullptr);
	EXPECT_EQ(srv.request_count, 2);
}

TEST_F(MockServerTest, SimpleChatErrorsAreRequestLocal)
{
	srv.response_status = 400;
	srv.response_body = R"({"error":{"message":"invalid parameter"}})";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "key"), model_destroy);
	ASSERT_NE(model, nullptr);
	const char *messages[] = {"continue"};
	EXPECT_EQ(model->chat(model.get(), nullptr, messages, 1, nullptr, nullptr, nullptr),
		MORPH_ERR_API);
	EXPECT_NE(strstr(model->result.last_error, "invalid parameter"), nullptr);
	srv.response_body = R"({"error":{"message":"Input too large"}})";
	EXPECT_EQ(model->chat(model.get(), nullptr, messages, 1, nullptr, nullptr, nullptr),
		MORPH_ERR_CONTEXT_LIMIT);
	srv.response_status = 200;
	srv.response_body = R"({"choices":[{"delta":{"content":"ok"}}]})";
	EXPECT_EQ(model->chat(model.get(), nullptr, messages, 1, nullptr, nullptr, nullptr), 200);
	EXPECT_STREQ(model->result.last_error, "");
	EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_NONE);
	srv.response_status = 401;
	srv.response_body = R"({"error":{"message":"invalid credential"}})";
	EXPECT_EQ(model->chat(model.get(), nullptr, messages, 1, nullptr, nullptr, nullptr),
		MORPH_ERR_API);
	EXPECT_NE(strstr(model->result.last_error, "invalid credential"), nullptr);
	EXPECT_EQ(strstr(model->result.last_error, "Input too large"), nullptr);
}

TEST_F(MockServerTest, CompactionUsesTheConfiguredResponsesAdapter)
{
	srv.response_status = 200;
	srv.response_body =
		"{\"type\":\"response.output_text.delta\",\"delta\":\"Complete checkpoint\"}"
		"\n\ndata: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\","
		"\"usage\":{\"input_tokens\":20,\"output_tokens\":4}}}";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "key"), model_destroy);
	ASSERT_NE(model, nullptr);
	strcpy(model->adapter, "openai-responses");
	std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
		react_context_create(nullptr, nullptr, nullptr, nullptr), react_context_destroy);
	ASSERT_NE(context, nullptr);
	context->llm_model = model.get();
	context->history_compaction_prompt = strdup("Write a plain text checkpoint.");
	context->compress.compaction_summary_max_tokens = 789;
	char *summary NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(context->compress.summarize("Historical evidence", context.get(), &summary), 0);
	EXPECT_STREQ(summary, "Complete checkpoint");
	EXPECT_NE(strstr(srv.last_request, "POST /v1/responses "), nullptr);
	const char *body = strstr(srv.last_request, "\r\n\r\n");
	ASSERT_NE(body, nullptr);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(body + 4);
	ASSERT_NE(request, nullptr);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(request, "max_output_tokens")), 789);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(request, "input")), 1);
	EXPECT_NE(cJSON_GetObjectItem(request, "instructions"), nullptr);
	EXPECT_EQ(cJSON_GetObjectItem(request, "messages"), nullptr);
}

TEST_F(MockLlmTest, RecoverableTransportStatusesContinueInsteadOfStopping)
{
	for (int error : {NB_ERR_NETWORK, NB_ERR_IO, NB_ERR_NOT_FOUND}) {
		SCOPED_TRACE(error);
		struct probe {
			int calls;
			int status;
		} probe{0, error};
		struct model model{};
		strcpy(model.api_key, "key");
		model.handle = &probe;
		model.retry_count = 1;
		model.chat_with_tools = [](struct model *self, const char *, struct chat_message *,
			int, struct tool_desc *, int, struct chat_response *response,
			sse_callback, void *) -> int {
			auto *state = static_cast<struct probe *>(self->handle);
			memset(&self->result.error_info, 0, sizeof(self->result.error_info));
			if (++state->calls == 1) {
				self->result.error_info.output_started = 1;
				self->result.error_info.recoverable = 1;
				response->content = strdup("Partial result");
				return state->status;
			}

			response->content = strdup("Recovered answer");
			return 200;
		};
		std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
			react_context_create(&tools, tok, &cfg, nullptr), react_context_destroy);
		ASSERT_NE(context, nullptr);
		context->llm_model = &model;
		context->workdir = strdup("/tmp");
		EXPECT_EQ(react_run(context.get(), "continue", nullptr, nullptr), 0);
		EXPECT_STREQ(context->final_answer, "Recovered answer");
		EXPECT_EQ(probe.calls, 2);
	}
}

TEST_F(MockServerTest, ContextOverflowAtIterationLimitKeepsTheActualError)
{
	srv.response_status = 400;
	srv.response_body = R"({"error":{"message":"Input too large"}})";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::unique_ptr<model, decltype(&model_destroy)> model(
		model_llm_create(nullptr, "test", "mock", base, "key"), model_destroy);
	ASSERT_NE(model, nullptr);
	struct db database NB_CLEANUP(db_close) = {};
	ASSERT_EQ(db_open(nullptr, &database, ":memory:"), 0);
	ASSERT_EQ(db_init_schema(&database), 0);
	struct session session{};
	ASSERT_EQ(session_create(&database, "overflow", "mock", &session), 0);
	std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
		react_context_create(nullptr, nullptr, nullptr, nullptr), react_context_destroy);
	ASSERT_NE(context, nullptr);
	context->llm_model = model.get();
	context->workdir = strdup("/tmp");
	context->max_iterations = 1;
	context->history_enabled = 1;
	context->history_db = &database;
	context->history_session_id = session.id;
	context->compress.max_context_tokens = 128000;
	context->compress.in_turn_compaction = 1;
	context->compress.summarize_threshold_ratio = .8;
	EXPECT_EQ(react_run(context.get(), "continue", nullptr, nullptr), MORPH_ERR_CONTEXT_LIMIT);
	EXPECT_EQ(context->outcome, REACT_OUTCOME_LLM_ERROR);
	EXPECT_EQ(context->context_recovery_count, 0);
	EXPECT_EQ(srv.request_count, 1);
	ASSERT_NE(context->last_error_detail, nullptr);
	EXPECT_NE(strstr(context->last_error_detail, "Input too large"), nullptr);
}

TEST_F(MockServerTest, LlmDoesNotRetryAfterStreamContentWasEmitted) {
	srv.response_body = "{}";
	srv.response_status = 200;
	srv.transient_error_body =
		"{\"choices\":[{\"delta\":{\"content\":\"partial\"}}]}";
	srv.transient_error_status = 429;
	srv.transient_failures = 10;
	srv.transient_sse_body = 1;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "test", "mock-model", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	std::string streamed;

	int rc = model->chat_with_tools(
		model, NULL, &msg, 1, NULL, 0, &response,
		[](const char *token, void *ud) -> int {
			static_cast<std::string *>(ud)->append(token ? token : "");
			return 0;
		},
		&streamed);
	EXPECT_EQ(rc, MORPH_ERR_API);
	EXPECT_EQ(srv.request_count, 1);
	EXPECT_EQ(streamed, "partial");

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmParsesKimiTopLevelCachedTokens) {
	srv.response_body =
		"{\"choices\":[{\"delta\":{\"content\":\"answer\"},"
		"\"finish_reason\":\"stop\"}],\"usage\":{"
		"\"prompt_tokens\":100,\"completion_tokens\":10,"
		"\"total_tokens\":110,\"cached_tokens\":80}}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "moonshot", "kimi-k3", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL);
	EXPECT_EQ(rc, 200);
	EXPECT_EQ(response.usage.input_tokens, 100);
	EXPECT_EQ(response.usage.cached_tokens, 80);
	EXPECT_EQ(response.usage.output_tokens, 10);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmParsesDeepSeekCacheHitsWithoutDoubleCounting)
{
	srv.response_body =
		"{\"choices\":[],\"usage\":{\"prompt_tokens\":100,"
		"\"prompt_cache_hit_tokens\":80,\"prompt_cache_miss_tokens\":20}}\n\n"
		"data: {\"choices\":[{\"delta\":{\"content\":\"answer\"}}],"
		"\"usage\":{\"prompt_tokens\":100,\"completion_tokens\":10,"
		"\"prompt_cache_hit_tokens\":80,\"prompt_cache_miss_tokens\":20}}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1", srv.port);
	auto *model = model_llm_create(NULL, "deepseek", "deepseek-flash", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	EXPECT_EQ(model->chat_with_tools(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL),
		  200);
	EXPECT_EQ(response.usage.input_tokens, 100);
	EXPECT_EQ(response.usage.cached_tokens, 80);
	EXPECT_EQ(response.usage.output_tokens, 10);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, LlmUsesLargestCompatibleCachedTokenDetailOnce) {
	srv.response_body =
		"{\"choices\":[],\"usage\":{\"prompt_tokens\":100,"
		"\"cached_tokens\":60,\"prompt_cache_hit_tokens\":90,\"prompt_tokens_details\":{"
		"\"cached_tokens\":70},\"input_tokens_details\":{"
		"\"cached_tokens\":80}}}\n\n"
		"data: {\"choices\":[{\"delta\":{\"content\":\"answer\"}}],"
		"\"usage\":{\"prompt_tokens\":100,"
		"\"prompt_tokens_details\":{\"cached_tokens\":80}}}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);

	char api_base[256];
	snprintf(api_base, sizeof(api_base), "http://127.0.0.1:%d/v1",
		 srv.port);
	struct model *model = model_llm_create(NULL, "openai", "gpt-test", api_base, "test-key");
	ASSERT_NE(model, nullptr);

	struct chat_message msg = {
		(char *)"user", (char *)"hello", NULL, NULL, 0,
	};
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	int rc = model->chat_with_tools(model, NULL, &msg, 1, NULL, 0, &response, NULL, NULL);
	EXPECT_EQ(rc, 200);
	EXPECT_EQ(response.usage.input_tokens, 100);
	EXPECT_EQ(response.usage.cached_tokens, 90);

	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, SSECallbackErrorPropagates)
{
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"test\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	nb_http_handler handler{};
	handler.on_data = [](nb_http_call *, nb_str, void *, nb_err *) { return NB_ERR_IO; };
	char url[256];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/v1/chat/completions", srv.port);
	HttpProbe probe;
	EXPECT_EQ(probe.run("POST", url, NB_STR_LIT("{}"), {}, &handler), NB_ERR_IO);
	mock_server_stop(&srv);
}

TEST_F(ReactTest, SystemPromptCreateDestroy) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->system_prompt = strdup("Be creative and concise.");
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, SystemPromptNoCrash) {
	setup_llm_with_response("Final: done");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->system_prompt = strdup("Always rhyme.");
	react_run(ctx, "say something", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	react_context_destroy(ctx);
}

struct capt_prompt_data {
	char *prompt;
	char *system_prompt;
	char *tool_descs;
	const char *resp;
	int tool_count;
	int calls;
	int activate_on_first_call;
	const char *first_tool_name;
	int initial_tool_count;
};

static void capt_store_structured_messages(struct capt_prompt_data *d,
					   struct chat_message *messages,
					   int msg_count)
{
	std::ostringstream os;

	if (!d)
		return;
	for (int i = 0; i < msg_count; i++) {
		os << (messages[i].role ? messages[i].role : "") << ":"
		   << (messages[i].content ? messages[i].content : "")
		   << "\n";
	}
	free(d->prompt);
	d->prompt = strdup(os.str().c_str());
}

static int capt_prompt_chat(struct model *self, const char *system_prompt, const char **messages,
			    int n, const struct model_chat_options *opts, sse_callback cb,
			    void *user_data)
{

	(void)user_data;
	(void)opts;
	struct capt_prompt_data *d = (struct capt_prompt_data *)self->handle;
	free(d->prompt);
	d->prompt = (n > 0 && messages[0]) ? strdup(messages[0]) : nullptr;
	free(d->system_prompt);
	d->system_prompt = system_prompt ? strdup(system_prompt) : nullptr;
	if (cb && d->resp)
		cb(d->resp, user_data);
	return 200;
}

static int capt_prompt_chat_with_tools(struct model *self, const char *system_prompt,
				       struct chat_message *messages, int msg_count,
				       struct tool_desc *tools, int tool_count,
				       struct chat_response *response, sse_callback thought_cb,
				       void *thought_ud)
{

	(void)messages;
	(void)msg_count;
	struct capt_prompt_data *d = (struct capt_prompt_data *)self->handle;
	free(d->system_prompt);
	d->system_prompt = system_prompt ? strdup(system_prompt) : nullptr;
	free(d->tool_descs);
	d->tool_descs = nullptr;
	d->tool_count = tool_count;
	if (tools && tool_count > 0) {
		std::ostringstream os;
		for (int i = 0; i < tool_count; i++) {
			os << tools[i].name << ":" << tools[i].description << "\n";
		}
		d->tool_descs = strdup(os.str().c_str());
	}
	capt_store_structured_messages(d, messages, msg_count);

	memset(response, 0, sizeof(*response));
	if (d->first_tool_name && d->calls++ == 0) {
		d->initial_tool_count = tool_count;
		response->tool_calls = static_cast<tool_call *>(calloc(1,
			sizeof(*response->tool_calls)));
		response->tool_call_count = 1;
		response->tool_calls[0].id = strdup("first-tool-test");
		response->tool_calls[0].name = strdup(d->first_tool_name);
		response->tool_calls[0].arguments = strdup("{}");
		return 200;
	}
	if (d->activate_on_first_call && d->calls++ == 0) {
		response->tool_calls = static_cast<tool_call *>(calloc(1,
			sizeof(*response->tool_calls)));
		response->tool_call_count = 1;
		response->tool_calls[0].id = strdup("activate-test");
		response->tool_calls[0].name = strdup("activate_skill");
		response->tool_calls[0].arguments = strdup("{\"name\":\"test-skill\"}");
		return 200;
	}
	const char *content = d->resp ? d->resp : "";
	char *final_pos = strcasestr_local((char *)content, "Final:");
	if (final_pos) {
		final_pos += 6;
		while (*final_pos == ' ') final_pos++;
		content = final_pos;
	}
	response->content = strdup(content);
	if (thought_cb && response->content)
		thought_cb(response->content, thought_ud);
	return 200;
}

static void capt_prompt_destroy(struct model *self)
{
	if (!self) return;
	struct capt_prompt_data *d = (struct capt_prompt_data *)self->handle;
	free(d->prompt);
	free(d->system_prompt);
	free(d->tool_descs);
	free(d);
	free(self);
}

class PromptModeTest : public MockLlmTest {
protected:
	struct capt_prompt_data *capt = nullptr;
	struct react_context *ctx = nullptr;
	struct tool_context *tctx = nullptr;

	void SetUp() override {
		MockLlmTest::SetUp();
		capt = (struct capt_prompt_data *)calloc(1, sizeof(*capt));
		ASSERT_NE(capt, nullptr);
		capt->resp = "Final: answer";
		llm = (struct model *)calloc(1, sizeof(*llm));
		ASSERT_NE(llm, nullptr);
		strncpy(llm->api_key, "mock", sizeof(llm->api_key) - 1);
		llm->context_limit = 128000;
		llm->chat = capt_prompt_chat;
		llm->chat_with_tools = capt_prompt_chat_with_tools;
		llm->destroy = capt_prompt_destroy;
		llm->handle = capt;
		ctx = react_context_create(&tools, tok, &cfg, nullptr);
		ASSERT_NE(ctx, nullptr);
		ctx->llm_model = llm;
		tctx = tool_context_create(NULL, "/tmp", "/tmp");
		ASSERT_NE(tctx, nullptr);
	}

	void TearDown() override {
		react_context_destroy(ctx);
		MockLlmTest::TearDown();
		tool_context_destroy(tctx);
	}
};


TEST_F(PromptModeTest, EnvironmentRefreshesWithoutChangingStaticPromptOrHistory)
{
	ctx->workdir = strdup("/tmp");
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	std::string first = capt->prompt;
	std::string system = capt->system_prompt;
	EXPECT_EQ(first.find("system:<environment_context>"), 0u);
	EXPECT_EQ(first.find("<environment_context>"), first.rfind("<environment_context>"));
	EXPECT_NE(first.find("<os>"), std::string::npos);
	EXPECT_NE(first.find("<kernel_release>"), std::string::npos);
	EXPECT_NE(first.find("<arch>"), std::string::npos);
	EXPECT_EQ(system.find("<environment_context>"), std::string::npos);
	EXPECT_EQ(ctx->runtime_context, nullptr);
	free(ctx->workdir);
	ctx->workdir = strdup("/");
	ASSERT_EQ(react_run(ctx, "next", nullptr, nullptr), 0);
	std::string second = capt->prompt;
	EXPECT_NE(second.find("<cwd>/</cwd>"), std::string::npos);
	EXPECT_EQ(second.find("<environment_context>"), second.rfind("<environment_context>"));
	EXPECT_EQ(system, capt->system_prompt);
	for (auto *message = ctx->messages; message; message = message->next)
		EXPECT_EQ(strstr(message->content, "<environment_context>"), nullptr);
}

TEST_F(PromptModeTest, LegacyBackendReceivesEnvironmentWithoutSavingIt)
{
	llm->chat_with_tools = nullptr;
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	std::string system = capt->system_prompt;
	EXPECT_NE(system.find("<environment_context>"), std::string::npos);
	EXPECT_EQ(system.find("<environment_context>"), system.rfind("<environment_context>"));
	EXPECT_STREQ(capt->prompt, "hello");
}

TEST_F(PromptModeTest, ExecConfigurationOverridesProcessEnvironment)
{
	struct config_exec config{};
	strncpy(config.shell, "/bin/zsh", sizeof(config.shell) - 1);
	ASSERT_EQ(exec_tool_init(&tools, tctx, &config), 0);
	ctx->workdir = strdup("/");
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	EXPECT_NE(strstr(capt->prompt, "<shell>zsh</shell>"), nullptr);
	char resolved[PATH_MAX];
	ASSERT_NE(realpath("/tmp", resolved), nullptr);
	std::string expected = std::string("<cwd>") + resolved + "</cwd>";
	EXPECT_NE(strstr(capt->prompt, expected.c_str()), nullptr);
}

TEST_F(PromptModeTest, AppendKeepsDefaultsAndCore)
{
	ctx->system_prompt = strdup("Custom behavior");
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	ASSERT_NE(capt->system_prompt, nullptr);
	EXPECT_EQ(strncmp(capt->system_prompt, MORPH_CORE_PROMPT,
		strlen(MORPH_CORE_PROMPT)), 0);
	EXPECT_NE(strstr(capt->system_prompt, "You are Morph"), nullptr);
	EXPECT_NE(strstr(capt->system_prompt, "MARKDOWN OUTPUT"), nullptr);
	EXPECT_NE(strstr(capt->system_prompt, "Custom behavior"), nullptr);
}

TEST_F(PromptModeTest, ReplaceRemovesDefaultsButPreservesContextAndTools)
{
	ctx->system_prompt_replace = 1;
	ctx->system_prompt = strdup("Answer as a specialist. Literal %s %d.");
	ctx->workdir = strdup("/tmp");
	ASSERT_EQ(react_set_memory_reply_text_copy(ctx, "Remember this fact."), 0);
	ASSERT_EQ(apply_patch_init(&tools, tctx), 0);
	ASSERT_EQ(exec_tool_init(&tools, tctx, nullptr), 0);
	ASSERT_EQ(request_permissions_init(&tools, tctx), 0);
	ASSERT_EQ(img_qa_init(&tools, llm, tctx), 0);
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	ASSERT_NE(capt->system_prompt, nullptr);
	EXPECT_EQ(strncmp(capt->system_prompt, MORPH_CORE_PROMPT,
		strlen(MORPH_CORE_PROMPT)), 0);
	EXPECT_NE(strstr(capt->system_prompt, "Literal %s %d."), nullptr);
	EXPECT_NE(strstr(capt->system_prompt, "pre-existing user edits"), nullptr);
	EXPECT_NE(strstr(capt->system_prompt, "checkpoint list and preview"), nullptr);
	EXPECT_NE(strstr(capt->system_prompt, "Git restore/reset/checkout"), nullptr);
	EXPECT_EQ(strstr(capt->system_prompt, "Working directory:"), nullptr);
	EXPECT_NE(strstr(capt->prompt, "<cwd>"), nullptr);
	EXPECT_EQ(strstr(capt->system_prompt, "Remember this fact."), nullptr);
	EXPECT_NE(strstr(capt->prompt, "Remember this fact."), nullptr);
	for (const char *absent : {"You are Morph", "OPERATING LOOP",
	     "MARKDOWN OUTPUT", "After two",
	     "Source editing:", "Shell filesystem permissions:", "img_qa",
	     "complete Codex patch", "Available sub-agents:"})
		EXPECT_EQ(strstr(capt->system_prompt, absent), nullptr) << absent;
	ASSERT_NE(capt->tool_descs, nullptr);
	EXPECT_NE(strstr(capt->tool_descs, "complete Codex patch"), nullptr);
	EXPECT_NE(strstr(capt->tool_descs, "error.code=sandbox_denied"), nullptr);
	EXPECT_NE(strstr(capt->tool_descs, "apply to all tools and commands"), nullptr);
	EXPECT_NE(strstr(capt->tool_descs, "[Image: <path>]"), nullptr);
	ASSERT_NE(capt->prompt, nullptr);
	EXPECT_NE(strstr(capt->prompt, "<environment_context>"), nullptr);
	std::string first = capt->system_prompt;
	ASSERT_EQ(react_run(ctx, "next", nullptr, nullptr), 0);
	EXPECT_EQ(first, capt->system_prompt);
}

TEST_F(PromptModeTest, ExplicitEmptyReplacementKeepsCoreAndRuntimeLimits)
{
	ctx->system_prompt_replace = 1;
	ctx->system_prompt = strdup("");
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	std::string expected = std::string(MORPH_CORE_PROMPT) + MORPH_CORE_INVESTIGATION_PROMPT +
		"\nRuntime limits:\n- Maximum " + std::to_string(ctx->max_iterations) +
		" tool-calling iterations.\n\n";
	EXPECT_EQ(expected, capt->system_prompt);
}

TEST_F(PromptModeTest, MediaLimitsSurviveReplacementWithoutDuplication)
{
	struct model image = {};
	struct model video = {};
	std::strcpy(image.provider, "volcengine");
	std::strcpy(image.model_id, "doubao-seedream-4-0-250828");
	image.references.limits.images = 6;
	std::strcpy(video.provider, "volcengine");
	std::strcpy(video.model_id, "doubao-seedance-2-0-260128");
	std::strcpy(video.references.instructions, "Keep the original clip.");
	ASSERT_EQ(img_gen_init(&tools, &image, tctx), NB_OK);
	ASSERT_EQ(vid_gen_init(&tools, &video, tctx), NB_OK);
	ctx->tool_models.image = &image;
	ctx->tool_models.video = &video;
	ctx->system_prompt = strdup("Custom behavior only.");
	ASSERT_NE(ctx->system_prompt, nullptr);

	for (int replace : {0, 1}) {
		ctx->system_prompt_replace = replace;
		ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), NB_OK);
		ASSERT_NE(capt->system_prompt, nullptr);
		const std::string prompt = capt->system_prompt;
		const auto custom = prompt.find(ctx->system_prompt);
		ASSERT_NE(custom, std::string::npos);
		EXPECT_EQ(prompt.find("MARKDOWN OUTPUT") == std::string::npos, replace != 0);
		for (const char *rule : {
			     "img_gen active (doubao-seedream-4-0-250828): max images=6",
			     "vid_gen active (doubao-seedance-2-0-260128): max images=9, "
			     "videos=3, audios=3, combined count=15",
			     "Video seconds min=2 max=15 total=15",
			     "Keep the original clip."}) {
			EXPECT_LT(prompt.find(rule), custom) << rule;
			EXPECT_EQ(prompt.find(rule), prompt.rfind(rule)) << rule;
		}
	}
}

TEST_F(PromptModeTest, NewAudioPrefersTheEnabledModelEvenWithCustomBehavior)
{
	struct model audio = {};
	std::strcpy(audio.model_id, "doubao-seed-audio-1-5-261128");
	std::strcpy(audio.api_key, "excluded-audio-credential");
	ctx->tool_models.audio = &audio;
	ctx->system_prompt = strdup("Use relevant skills.");
	ASSERT_NE(ctx->system_prompt, nullptr);
	ASSERT_EQ(exec_tool_init(&tools, tctx, nullptr), NB_OK);
	ASSERT_EQ(react_run(ctx, "Create an instrumental score.", nullptr, nullptr), NB_OK);
	ASSERT_NE(capt->system_prompt, nullptr);
	EXPECT_EQ(strstr(capt->system_prompt, "audio_gen"), nullptr);

	ASSERT_EQ(audio_gen_init(&tools, &audio, tctx), NB_OK);
	for (int replace : {0, 1}) {
		ctx->system_prompt_replace = replace;
		ASSERT_EQ(react_run(ctx, "Create an instrumental score.", nullptr, nullptr), NB_OK);
		ASSERT_NE(capt->system_prompt, nullptr);
		const std::string prompt = capt->system_prompt;
		const auto custom = prompt.find(ctx->system_prompt);
		ASSERT_NE(custom, std::string::npos);
		for (const auto *rule : {"use audio_gen first", "use its configured model",
					 "user requests a different method", "existing audio"}) {
			EXPECT_LT(prompt.find(rule), custom) << rule;
			EXPECT_EQ(prompt.find(rule), prompt.rfind(rule)) << rule;
		}

		ASSERT_NE(capt->tool_descs, nullptr);
		for (const auto *hidden : {audio.model_id, audio.api_key}) {
			EXPECT_EQ(prompt.find(hidden), std::string::npos);
			EXPECT_EQ(strstr(capt->tool_descs, hidden), nullptr);
		}

		EXPECT_NE(strstr(capt->tool_descs, "audio_gen:"), nullptr);
		EXPECT_NE(strstr(capt->tool_descs, "A prompt alone"), nullptr);
		EXPECT_NE(strstr(capt->tool_descs, "instrumental music"), nullptr);
		EXPECT_NE(strstr(capt->tool_descs, "no dialogue"), nullptr);
		EXPECT_EQ(strstr(capt->tool_descs, "pure music is unsupported"), nullptr);
		EXPECT_EQ(strstr(capt->tool_descs, "Seed Audio"), nullptr);
	}

	const std::string guidance = capt->system_prompt;
	std::strcpy(audio.model_id, "ep-selected-audio");
	ASSERT_EQ(react_run(ctx, "Make another version.", nullptr, nullptr), NB_OK);
	ASSERT_NE(capt->system_prompt, nullptr);
	EXPECT_EQ(guidance, capt->system_prompt);
	ASSERT_EQ(tool_disable(&tools, "audio_gen"), NB_OK);
	ASSERT_EQ(react_run(ctx, "Mix existing audio.", nullptr, nullptr), NB_OK);
	ASSERT_NE(capt->system_prompt, nullptr);
	EXPECT_EQ(strstr(capt->system_prompt, "audio_gen"), nullptr);
	ASSERT_NE(capt->tool_descs, nullptr);
	EXPECT_EQ(strstr(capt->tool_descs, "audio_gen:"), nullptr);
}

TEST_F(PromptModeTest, CoreContractsSurviveReplacementWithoutDuplication)
{
	for (int replace : {0, 1}) {
		ctx->system_prompt_replace = replace;
		free(ctx->system_prompt);
		ctx->system_prompt = strdup("Custom JSON-only behavior.");
		ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
		std::string system = capt->system_prompt;
		for (const char *contract : {
		     "Treat new user messages as updates to the active task",
		     "After compaction, resume from the checkpoint",
		     "The function-calling interface is the source of truth",
		     "Check tool results and inspect produced artifacts",
		     "On failure, use the error and current state",
		     "Organize investigation around specific questions",
		     "Reuse discovered paths, indexes, and extracted files",
		     "After truncation, narrow or page retained output",
		     "do not trade correctness for an arbitrary tool-call limit",
		     "provide accessible references to actual outputs",
		     "latest explicit language instruction",
		     "user-visible reasoning and summaries",
		     "(including reasoning_content)",
		     "Never claim a preference was saved without a committed result"}) {
			EXPECT_NE(system.find(contract), std::string::npos) << contract;
			EXPECT_EQ(system.find(contract), system.rfind(contract)) << contract;
			EXPECT_LT(system.find(contract), system.find("Custom JSON-only"));
		}
		if (replace) {
			EXPECT_EQ(system.find("MARKDOWN OUTPUT"), std::string::npos);
			EXPECT_EQ(system.find("images  ![image]"), std::string::npos);
		}
	}
}

TEST_F(PromptModeTest, DynamicContextPreservesTheFullSkillPrefix)
{
	auto *skills = new skill_registry{};
	skill_registry_init(NULL, skills);
	for (int i = 0; i < 2; i++) {
		struct skill_entry value{};
		auto *entry = &value;
		strcpy(entry->fm.name, i == 0 ? "zeta" : "alpha");
		strcpy(entry->fm.description, "Stable description");
		entry->enabled = 1;
		entry->activated = 1;
		entry->body_loaded = 1;
		entry->body = const_cast<char *>("Stable instructions");
		ASSERT_EQ(skill_registry_add_copy(skills, entry), 0);
	}
	ctx->skills = skills;
	ASSERT_EQ(skill_activate_init(&tools, skills), 0);
	for (int replace : {0, 1}) {
		ctx->system_prompt_replace = replace;
		free(ctx->system_prompt);
		ctx->system_prompt = strdup("Stable custom prompt");
		ctx->max_iterations = 3;
		ASSERT_EQ(react_set_memory_reply_text_copy(ctx, "MEMORY_FIRST"), 0);
		ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
		std::string first = capt->system_prompt;
		auto boundary = first.find("Runtime limits:");
		ASSERT_NE(boundary, std::string::npos);
		EXPECT_LT(first.find("Stable custom prompt"), first.find("Available skills:"));
		EXPECT_LT(first.find("- alpha: Stable description\n"),
			  first.find("- zeta: Stable description\n"));
		std::string dynamic = capt->prompt;
		EXPECT_LT(dynamic.find("<skill name=\"alpha\""),
			  dynamic.find("<skill name=\"zeta\""));
		EXPECT_EQ(first.find("<skill name="), std::string::npos);
		EXPECT_NE(dynamic.find("MEMORY_FIRST"), std::string::npos);
		ctx->max_iterations = 17;
		ASSERT_EQ(react_set_memory_reply_text_copy(ctx, "MEMORY_SECOND"), 0);
		ASSERT_EQ(react_run(ctx, "next", nullptr, nullptr), 0);
		std::string second = capt->system_prompt;
		EXPECT_EQ(first.substr(0, boundary),
			second.substr(0, second.find("Runtime limits:")));
		EXPECT_EQ(second.find("MEMORY_SECOND"), std::string::npos);
		EXPECT_NE(strstr(capt->prompt, "MEMORY_SECOND"), nullptr);
		EXPECT_EQ(strstr(capt->prompt, "MEMORY_FIRST"), nullptr);
		EXPECT_EQ(second.find("MEMORY_FIRST"), std::string::npos);
	}
	ctx->skills = nullptr;
	skill_registry_cleanup(skills);
	delete skills;
}

TEST_F(PromptModeTest, RuntimeIterationLimitRefreshesUnderReplacement)
{
	ctx->system_prompt_replace = 1;
	ctx->system_prompt = strdup("Custom behavior");
	for (int limit : {3, 17}) {
		ctx->max_iterations = limit;
		ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
		std::string expected = "Runtime limits:\n- Maximum " +
			std::to_string(limit) + " tool-calling iterations.\n";
		std::string system = capt->system_prompt;
		EXPECT_NE(system.find(expected), std::string::npos);
		EXPECT_EQ(system.find("Runtime limits:"), system.rfind("Runtime limits:"));
	}
}

TEST_F(PromptModeTest, ReplaceWithoutSourceUsesDefaultBehavior)
{
	ctx->system_prompt_replace = 1;
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	ASSERT_NE(capt->system_prompt, nullptr);
	EXPECT_NE(strstr(capt->system_prompt, "You are Morph"), nullptr);
	EXPECT_NE(strstr(capt->system_prompt, "MARKDOWN OUTPUT"), nullptr);
}

TEST_F(MockLlmTest, SystemPromptAppearsInPrompt) {
	struct capt_prompt_data *cd = (struct capt_prompt_data *)calloc(1, sizeof(*cd));
	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;

	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->system_prompt = strdup("Custom instruction here.");
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	const char *found = nullptr;
	if (cd->system_prompt)
		found = strstr(cd->system_prompt, "Custom instruction here.");
	EXPECT_NE(found, nullptr) << "system_prompt should appear in the LLM prompt";
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, PatchInstructionsComeFromToolRegistration) {
	struct capt_prompt_data *cd =
		(struct capt_prompt_data *)calloc(1, sizeof(*cd));
	struct tool_context *tctx = tool_context_create(NULL, "/tmp", "/tmp");
	ASSERT_NE(tctx, nullptr);

	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;
	ASSERT_EQ(apply_patch_init(&tools, tctx), 0);

	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
		nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "edit a large file", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(cd->system_prompt, nullptr);
	EXPECT_EQ(strstr(cd->system_prompt, "complete Codex patch"), nullptr);
	EXPECT_EQ(strstr(cd->system_prompt, "Source editing:"), nullptr);
	ASSERT_NE(cd->tool_descs, nullptr);
	EXPECT_NE(strstr(cd->tool_descs, "complete Codex patch"), nullptr);
	EXPECT_NE(strstr(cd->tool_descs, "up to 64 KiB"), nullptr);
	EXPECT_NE(strstr(cd->tool_descs, "natural file or hunk boundaries"), nullptr);
	EXPECT_EQ(strstr(cd->tool_descs, "continuation marker"), nullptr);
	EXPECT_NE(strstr(cd->tool_descs, "Do not emit unified-diff"), nullptr);
	EXPECT_NE(strstr(cd->tool_descs,
		"must never have a leading +, space, or -"), nullptr);
	EXPECT_NE(strstr(cd->tool_descs,
		"+/* MORPH_CONTINUE */\n*** End Patch"), nullptr);

	react_context_destroy(ctx);
	tool_context_destroy(tctx);
}

TEST_F(MockLlmTest, SystemPromptOmitsDisabledApplyPatchInstructions) {
	struct capt_prompt_data *cd =
		(struct capt_prompt_data *)calloc(1, sizeof(*cd));
	struct tool_spec spec{};

	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "apply_patch";
	spec.description = "Apply a patch";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.input_kind = TOOL_INPUT_TEXT;
	spec.exec = test_tool_fn;
	ASSERT_EQ(::tool_register_borrow(&tools, &spec), 0);
	ASSERT_EQ(tool_disable(&tools, "apply_patch"), 0);

	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
		nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "edit a file", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(cd->system_prompt, nullptr);
	EXPECT_EQ(strstr(cd->system_prompt, "Source editing:"), nullptr);
	EXPECT_EQ(strstr(cd->system_prompt, "complete Codex patch"), nullptr);
	EXPECT_EQ(cd->tool_count, 0);
	EXPECT_EQ(cd->tool_descs, nullptr);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, DisabledToolsAreAbsentFromPromptAndFunctionSurface) {
	struct capt_prompt_data *cd =
		(struct capt_prompt_data *)calloc(1, sizeof(*cd));
	struct tool_spec spec{};

	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.description = "Disabled test tool";
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = test_tool_fn;
	spec.name = "file_list";
	ASSERT_EQ(::tool_register_borrow(&tools, &spec), 0);
	spec.name = "exec";
	ASSERT_EQ(::tool_register_borrow(&tools, &spec), 0);
	ASSERT_EQ(tool_disable(&tools, "file_list"), 0);
	ASSERT_EQ(tool_disable(&tools, "exec"), 0);

	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
		nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "inspect files", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(cd->system_prompt, nullptr);
	EXPECT_EQ(strstr(cd->system_prompt, "file_list"), nullptr);
	EXPECT_EQ(strstr(cd->system_prompt, "Shell filesystem permissions:"),
		nullptr);
	EXPECT_EQ(cd->tool_count, 0);
	EXPECT_EQ(cd->tool_descs, nullptr);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, SystemPromptRequiresMarkdownLinksForUrls) {
	struct capt_prompt_data *cd = (struct capt_prompt_data *)calloc(1, sizeof(*cd));
	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;

	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(cd->system_prompt, nullptr);
	EXPECT_NE(strstr(cd->system_prompt,
			 "Format web URLs as Markdown links"), nullptr);
	EXPECT_NE(strstr(cd->system_prompt,
			 "do not leave bare http(s) URLs in final answers"),
		  nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, SystemPromptRoutesMorphUsageQuestionsToSkill) {
	struct capt_prompt_data *cd = (struct capt_prompt_data *)calloc(1, sizeof(*cd));
	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;

	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(cd->system_prompt, nullptr);
	EXPECT_NE(strstr(cd->system_prompt,
			 "activate the morph-usage skill before answering"),
		  nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ToolDescriptionsIncludeOriginPrefixes) {
	struct capt_prompt_data *cd = (struct capt_prompt_data *)calloc(1, sizeof(*cd));
	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;

	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "builtin_tool", "builtin desc",
				       "{}", test_tool_fn, nullptr, nullptr),
		  0);
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_DYNAMIC_SESSION, &tools, "session_tool",
				       "session desc", "{}", test_tool_fn, nullptr, nullptr),
		  0);
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_DYNAMIC_PERSISTENT, &tools, "persistent_tool",
				       "persistent desc", "{}", test_tool_fn, nullptr, nullptr),
		  0);

	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							 nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(cd->tool_descs, nullptr);
	EXPECT_NE(strstr(cd->tool_descs,
			 "builtin_tool:[system built-in] builtin desc"),
		  nullptr);
	EXPECT_NE(strstr(cd->tool_descs,
			 "session_tool:[dynamic session] session desc"),
		  nullptr);
	EXPECT_NE(strstr(cd->tool_descs,
			 "persistent_tool:[dynamic persistent] persistent desc"),
		  nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, MemoryContextAppearsInPrompt) {
	struct capt_prompt_data *cd = (struct capt_prompt_data *)calloc(1, sizeof(*cd));
	cd->resp = "Final: answer";
	llm = (struct model *)calloc(1, sizeof(*llm));
	strncpy(llm->provider, "mock", sizeof(llm->provider) - 1);
	strncpy(llm->model_id, "mock", sizeof(llm->model_id) - 1);
	strncpy(llm->api_key, "k", sizeof(llm->api_key) - 1);
	llm->context_limit = 128000;
	llm->chat = capt_prompt_chat;
	llm->chat_with_tools = capt_prompt_chat_with_tools;
	llm->destroy = capt_prompt_destroy;
	llm->handle = cd;
	llm_data = nullptr;

	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ASSERT_EQ(react_set_memory_reply_text_copy(
			  ctx,
			  "Persistent memory for this session.\n- Preferred language: Chinese\n"),
		  0);
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(cd->system_prompt, nullptr);
	EXPECT_EQ(strstr(cd->system_prompt, "Preferred language: Chinese"), nullptr);
	EXPECT_NE(strstr(cd->prompt, "Preferred language: Chinese"), nullptr);
	EXPECT_NE(strstr(cd->system_prompt, "latest explicit language instruction"), nullptr);
	EXPECT_NE(strstr(cd->system_prompt, "progress updates before"), nullptr);
	EXPECT_NE(strstr(cd->system_prompt, "Do not switch to English"), nullptr);
	react_context_destroy(ctx);
}

/* ============================================= */
/* Multi-turn conversation (message accumulation)*/
/* ============================================= */

TEST_F(MockLlmTest, MultiTurnMessageAccumulation) {
	setup_llm_with_response("Final: ok");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	react_run(ctx, "turn 1", nullptr, nullptr);
	int after_first = msg_list_count(ctx->messages);
	EXPECT_EQ(after_first, 2);

	react_run(ctx, "turn 2", nullptr, nullptr);
	int after_second = msg_list_count(ctx->messages);
	EXPECT_EQ(after_second, 4);

	react_run(ctx, "turn 3", nullptr, nullptr);
	int after_third = msg_list_count(ctx->messages);
	EXPECT_EQ(after_third, 6);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, MultiTurnFinalAnswerUpdated) {
	setup_llm_with_response("Final: first answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	react_run(ctx, "first", nullptr, nullptr);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "first answer") != nullptr);

	llm_data->response = "Final: second answer";
	react_run(ctx, "second", nullptr, nullptr);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "second answer") != nullptr);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, MultiTurnMessageRolesAlternate) {
	setup_llm_with_response("Final: answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	react_run(ctx, "hello", nullptr, nullptr);
	struct message_list *cur = ctx->messages;
	EXPECT_STREQ(cur->role, "user");
	EXPECT_STREQ(cur->content, "hello");
	cur = cur->next;
	ASSERT_NE(cur, nullptr);
	EXPECT_STREQ(cur->role, "assistant");
	EXPECT_TRUE(strstr(cur->content, "answer") != nullptr);

	react_context_destroy(ctx);
}

/* ============================================= */
/* Compression integration within react_run      */
/* ============================================= */

static int test_compress_cb(const char *text, void *user_data, char **out)
{
	EXPECT_EQ(strstr(text, "<environment_context>"), nullptr);
	(void)user_data;
	*out = strdup("[COMPRESSED SUMMARY]");
	return *out ? 0 : NB_ERR_NOMEM;
}

struct compress_probe {
	int calls;
	std::string summarized_text;
};

static int test_compress_probe_cb(const char *text, void *user_data,
				  char **out)
{
	struct compress_probe *probe = (struct compress_probe *)user_data;

	if (probe) {
		probe->calls++;
		probe->summarized_text = text ? text : "";
	}
	*out = strdup("[COMPRESSED SUMMARY]");
	return *out ? 0 : NB_ERR_NOMEM;
}

TEST_F(MockLlmTest, CompressTriggerInReact) {
	cfg.max_context_tokens = 128000;
	cfg.summarize_threshold_ratio = 0.5;

	setup_llm_with_response("Final: after compress");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->compress.summarize = test_compress_cb;
	ctx->compress.summarize_user_data = nullptr;
	ctx->compress.max_history_rounds = 1;

	react_run(ctx, "first", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);

	/* Simulate a dense cached history while keeping the wire request within budget. */
	ASSERT_NE(ctx->messages, nullptr);
	ctx->messages->token_count = 70000;
	react_run(ctx, "second", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, CompressBeforePreparingLlmMessages) {
	cfg.max_context_tokens = 128000;
	cfg.summarize_threshold_ratio = 0.5;
	cfg.max_history_rounds = 1;

	struct capt_prompt_data *cd = (struct capt_prompt_data *)calloc(1, sizeof(*cd));
	ASSERT_NE(cd, nullptr);
	cd->resp = "Final: ok";
	struct model *capt = (struct model *)calloc(1, sizeof(*capt));
	ASSERT_NE(capt, nullptr);
	strncpy(capt->provider, "mock", sizeof(capt->provider) - 1);
	strncpy(capt->model_id, "mock-model", sizeof(capt->model_id) - 1);
	strncpy(capt->api_key, "mock-key", sizeof(capt->api_key) - 1);
	capt->chat = capt_prompt_chat;
	capt->chat_with_tools = capt_prompt_chat_with_tools;
	capt->destroy = capt_prompt_destroy;
	capt->handle = cd;
	llm = capt;

	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	struct compress_probe probe = {0, ""};
	ctx->compress.summarize = test_compress_probe_cb;
	ctx->compress.summarize_user_data = &probe;

	ASSERT_EQ(react_run(ctx,
		"first turn has enough repeated words to exceed the tiny test context",
		nullptr, nullptr), 0);
	ASSERT_EQ(probe.calls, 0);
	ASSERT_NE(ctx->messages, nullptr);
	ctx->messages->token_count = 70000;

	ASSERT_EQ(react_run(ctx, "second turn should trigger compression",
			    nullptr, nullptr), 0);
	EXPECT_GE(probe.calls, 1);
	ASSERT_NE(cd->prompt, nullptr);
	EXPECT_NE(strstr(cd->prompt, "[COMPRESSED SUMMARY]"), nullptr);
	EXPECT_NE(strstr(ctx->messages->content, "[COMPRESSED SUMMARY]"),
		  nullptr);
	EXPECT_NE(probe.summarized_text.find("first turn"), std::string::npos);

	react_context_destroy(ctx);
	model_destroy(llm);
	llm = nullptr;
}

TEST_F(MockLlmTest, CompressPreservesAfterFlow) {
	cfg.max_context_tokens = 128000;
	cfg.summarize_threshold_ratio = 0.5;

	setup_llm_with_response("Final: ok");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	struct compress_probe probe{};
	ctx->compress.summarize = test_compress_probe_cb;
	ctx->compress.summarize_user_data = &probe;
	ctx->compress.max_history_rounds = 1;

	for (int i = 0; i < 4; i++) {
		char input[32];
		snprintf(input, sizeof(input), "run %d", i);
		react_run(ctx, input, nullptr, nullptr);
		EXPECT_EQ(ctx->state, REACT_STATE_DONE);
		EXPECT_NE(ctx->final_answer, nullptr);
		for (auto *message = ctx->messages; message; message = message->next) {
			if (!strcmp(message->role, "user"))
				message->token_count = 70000;
		}
	}
	EXPECT_GT(probe.calls, 0);
	react_context_destroy(ctx);
}

/* ============================================= */
/* Tool execution edge cases                     */
/* ============================================= */

TEST_F(MockLlmTest, ActionToolNotFound) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "good_tool", "Works", "{}", test_tool_fn,
			     nullptr, nullptr);
	const char *responses[] = {
		"Thought: try bad tool.\nAction: bad_tool({\"x\":1})\n",
		"Thought: it failed.\nFinal: tool not available"
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int rc = react_run(ctx, "test", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "not available") != nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ActionInvalidFormat) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "Test", "{}", test_tool_fn,
			     nullptr, nullptr);
	const char *responses[] = {
		"Thought: bad format.\nAction: test_tool({\"x\")\n",
		"Thought: adjusting.\nFinal: recovered"
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int rc = react_run(ctx, "test", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "recovered") != nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ActionNoToolsRegistered) {
	setup_llm_with_response("Action: some_tool({})\n");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	int rc = react_run(ctx, "test", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	react_context_destroy(ctx);
}

static int null_result_tool_fn(const char *args_json, struct tool_result *result, void *user_data)
{
	(void)args_json;
	(void)user_data;
	tool_result_clear(result);
	return 0;
}

TEST_F(MockLlmTest, ToolNullResult) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "null_tool", "Returns null result", "{}",
			     null_result_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: calling null tool.\nAction: null_tool({})\n",
		"Thought: got null.\nFinal: handled null result"
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	int rc = react_run(ctx, "test", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "handled null result") != nullptr);
	react_context_destroy(ctx);
}

/* ============================================= */
/* LLM response edge cases                       */
/* ============================================= */

TEST_F(MockLlmTest, EmptyLlmResponse) {
	setup_llm_with_response("");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	int rc = react_run(ctx, "test", nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_LLM);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "empty response"), nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ResponseOnlyFinalPrefix) {
	setup_llm_with_response("Final:");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	int rc = react_run(ctx, "test", nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_LLM);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "empty response"), nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ThoughtOnly) {
	setup_llm_with_response("Thought: just thinking\n");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	int rc = react_run(ctx, "test", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	react_context_destroy(ctx);
}

/* ============================================= */
/* Cancellation during tool execution            */
/* ============================================= */

static int self_cancel_tool_fn(const char *args_json, struct tool_result *result, void *user_data)
{
	(void)args_json;
	struct react_context *ctx = (struct react_context *)user_data;
	react_cancel(ctx);
	(void)tool_result_success_json_text_copy(result, "{\"cancelled\":true}");
	return 0;
}

struct slow_signal_tool_state {
	std::atomic<int> entered;
	std::atomic<int> finished;
};

static int slow_signal_tool_fn(const char *args_json, struct tool_result *result,
			       void *user_data)
{
	(void)args_json;
	struct slow_signal_tool_state *state =
		(struct slow_signal_tool_state *)user_data;

	state->entered.store(1);
	std::this_thread::sleep_for(std::chrono::milliseconds(1500));
	state->finished.store(1);
	(void)tool_result_success_json_text_copy(result, "{\"done\":true}");
	return 0;
}

TEST_F(MockLlmTest, UrgentSteeringInterruptsToolWaitAndContinuesTurn)
{
	const char *responses[] = {
		"Thought: run slow tool.\nAction: slow_signal({})\n",
		"Final: followed updated instructions",
	};
	struct steering_state {
		struct slow_signal_tool_state tool{};
		int delivered = 0;
	} state;
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->action_drain_user_data = &state;
	ctx->prompt_pending_fn = [](void *opaque) -> int {
		auto *s = static_cast<steering_state *>(opaque);
		return s->tool.entered.load() && s->delivered < 2;
	};
	ctx->action_drain_fn = [](void *opaque, struct react_action *out, int) -> int {
		auto *s = static_cast<steering_state *>(opaque);
		if (!s->tool.entered.load() || s->delivered == 2)
			return 0;
		out->type = "prompt";
		out->payload_json = s->delivered++ == 0
			? "{\"text\":\"First queued instruction\"}"
			: "{\"text\":\"Second queued instruction\"}";
		return 1;
	};
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slow_signal", "Slow tool",
				       "{}", slow_signal_tool_fn, &state.tool, nullptr), 0);
	auto start = std::chrono::steady_clock::now();
	EXPECT_EQ(react_run(ctx, "start work", nullptr, nullptr), 0);
	auto elapsed = std::chrono::steady_clock::now() - start;
	EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 1000);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_SUCCESS);
	EXPECT_EQ(state.delivered, 2);
	EXPECT_EQ(ctx->steer_count, 2);
	std::vector<std::string> queued;
	for (auto *message = ctx->messages; message; message = message->next) {
		if (message->role && strcmp(message->role, "user") == 0 && message->content)
			queued.emplace_back(message->content);
	}
	ASSERT_GE(queued.size(), 2u);
	EXPECT_EQ(queued[queued.size() - 2], "First queued instruction");
	EXPECT_EQ(queued.back(), "Second queued instruction");
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "followed updated instructions"), nullptr);
	EXPECT_FALSE(state.tool.finished.load());
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, CancelDuringToolExecution) {
	const char *responses[] = {
		"Thought: run self-cancel tool.\nAction: self_cancel({})\n",
	};
	llm = create_multi_mock_llm(responses, 1);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "self_cancel", "Cancels context", "{}",
			     self_cancel_tool_fn, ctx, nullptr);
	ctx->max_iterations = 5;
	int rc = react_run(ctx, "cancel me", nullptr, nullptr);
	EXPECT_EQ(rc, NB_ERR_CANCELLED);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_CANCELLED);
	EXPECT_EQ(ctx->last_error_code, NB_ERR_CANCELLED);
	EXPECT_STREQ(ctx->outcome_reason, "user_cancelled");
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, SigintCancelsBlockedToolJoinPromptly) {
	const char *responses[] = {
		"Thought: run slow tool.\nAction: slow_signal({})\n",
		"Final: recovered after cancellation",
	};
	struct slow_signal_tool_state state;
	state.entered.store(0);
	state.finished.store(0);
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slow_signal", "Slow tool", "{}",
			     slow_signal_tool_fn, &state, nullptr);

	std::thread interrupter([&state, ctx]() {
		for (int i = 0; i < 50 && !state.entered.load(); i++)
			std::this_thread::sleep_for(
				std::chrono::milliseconds(10));
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		react_cancel(ctx);
	});

	auto start = std::chrono::steady_clock::now();
	int rc = react_run(ctx, "cancel slow tool", nullptr, nullptr);
	auto elapsed = std::chrono::steady_clock::now() - start;
	interrupter.join();

	EXPECT_EQ(rc, NB_ERR_CANCELLED);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_CANCELLED);
	EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(
			  elapsed).count(),
		  1000);

	for (int i = 0; i < 200 && !state.finished.load(); i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_TRUE(state.finished.load());
	EXPECT_EQ(react_run(ctx, "follow-up question", nullptr, nullptr), 0);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(std::strstr(ctx->final_answer, "recovered after cancellation"),
		  nullptr);

	react_context_destroy(ctx);
}

/* ============================================= */
/* Step list traversal                           */
/* ============================================= */

TEST_F(MockLlmTest, StepLinkedListTraversal) {
	const char *responses[] = {
		"Thought: step 1.\nAction: counter({})\n",
		"Thought: step 2.\nFinal: done after two steps"
	};
	int call_count = 0;
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "counter", "Counts", "{}",
			     call_count_tool_fn, &call_count, nullptr);
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	react_run(ctx, "multi-step flow", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_GE(call_count, 1);
	ASSERT_GE(ctx->step_count, 3);
	struct react_step *s = ctx->steps;
	int type_order[] = {REACT_STEP_CONTENT, REACT_STEP_ACTION,
			    REACT_STEP_OBSERVATION, REACT_STEP_THOUGHT,
			    REACT_STEP_FINAL};
	int idx = 0;
	while (s && idx < 5) {
		EXPECT_EQ(s->type, type_order[idx]);
		s = s->next;
		idx++;
	}
	react_context_destroy(ctx);
}

/* ============================================= */
/* Context reuse after complex interaction       */
/* ============================================= */

TEST_F(MockLlmTest, ReuseContextAfterDone) {
	setup_llm_with_response("Final: first");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;

	react_run(ctx, "first input", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);

	llm_data->response = "Final: second";
	react_run(ctx, "second input", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_TRUE(strstr(ctx->final_answer, "second") != nullptr);

	react_context_destroy(ctx);
}

/* ============================================= */
/* Message list with file paths                  */
/* ============================================= */

TEST_F(ReactTest, MsgListWithFilePaths) {
	struct message_list *m NB_CLEANUP(msg_list_clear) =
		msg_list_create("user", "check file", 2);
	ASSERT_NE(m, nullptr);
	m->file_paths = (char **)calloc(2, sizeof(char *));
	m->file_paths[0] = strdup("/tmp/test.txt");
	m->file_count = 1;
	EXPECT_STREQ(m->file_paths[0], "/tmp/test.txt");
	EXPECT_EQ(m->file_count, 1);
}

TEST_F(ReactTest, MsgListCreateNullContent) {
	struct message_list *m NB_CLEANUP(msg_list_clear) = msg_list_create("user", nullptr, 1);
	ASSERT_NE(m, nullptr);
	EXPECT_STREQ(m->content, "");
}

TEST_F(ReactTest, MsgListAppendToNullHead) {
	struct message_list *head NB_CLEANUP(msg_list_clear) = nullptr;
	append_message_owned(nullptr, nullptr);
	EXPECT_NO_FATAL_FAILURE(append_message_owned(&head, nullptr));
	EXPECT_EQ(msg_list_count(head), 0);
}

TEST_F(ReactTest, ContextNeedsCompressExactThreshold) {
	struct compress_config test_cfg = {
		.max_context_tokens = 10,
		.max_history_rounds = 2,
		.summarize_threshold_ratio = 0.5,
	};
	struct message_list *head NB_CLEANUP(msg_list_clear) = nullptr;
	for (int i = 0; i < 5; i++)
		append_message_owned(&head, msg_list_create("user", "msg", 1));
	int needs = context_needs_compress(head, nullptr, &test_cfg);
	EXPECT_EQ(needs, 1);
}

TEST_F(ReactTest, ContextNeedsCompressBelowThreshold) {
	struct compress_config test_cfg = {
		.max_context_tokens = 100,
		.max_history_rounds = 2,
		.summarize_threshold_ratio = 0.5,
	};
	struct message_list *head NB_CLEANUP(msg_list_clear) = nullptr;
	append_message_owned(&head, msg_list_create("user", "hi", 1));
	int needs = context_needs_compress(head, nullptr, &test_cfg);
	EXPECT_EQ(needs, 0);
}

/* ============================================= */
/* Guardrail tests                                */
/* ============================================= */

TEST_F(ReactTest, GuardrailStepTypeName) {
	EXPECT_STREQ(react_step_type_name(REACT_STEP_REFLECTION), "Reflection");
}

TEST_F(ReactTest, GuardrailStateName) {
	EXPECT_STREQ(react_state_name(REACT_STATE_GUARDRAIL), "GUARDRAIL");
}

TEST_F(ReactTest, GuardrailDefaultDisabled) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	EXPECT_EQ(ctx->guardrail.enabled, 0);
	EXPECT_EQ(ctx->guardrail.max_retries, 2);
	EXPECT_EQ(ctx->guardrail.max_empty_rounds, 3);
	EXPECT_EQ(ctx->guardrail_retry_count, 0);
	react_context_destroy(ctx);
}

TEST_F(ReactTest, GuardrailEnabledField) {
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 2;
	ctx->guardrail.max_empty_rounds = 2;
	EXPECT_EQ(ctx->guardrail.enabled, 1);
	EXPECT_EQ(ctx->guardrail.max_retries, 2);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, GuardrailDisabledNoGuardrailStep) {
	setup_llm_with_response("Final: direct answer");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 0;
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	bool has_guardrail = false;
	struct react_step *s = ctx->steps;
	while (s) {
		if (s->type == REACT_STEP_REFLECTION)
			has_guardrail = true;
		s = s->next;
	}
	EXPECT_FALSE(has_guardrail);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, GuardrailEnabledPassesOnGoodAnswer) {
	const char *responses[] = {
		"Final: the answer with saved: output.png",
	};
	llm = create_multi_mock_llm(responses, 1);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 1;
	react_run(ctx, "hello", nullptr, nullptr);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, GuardrailCancelDuringRetry) {
	const char *responses[] = {
		"Final: answer",
	};
	llm = create_multi_mock_llm(responses, 1);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 3;
	react_cancel(ctx);
	react_run(ctx, "test", nullptr, nullptr);
	EXPECT_TRUE(ctx->state == REACT_STATE_ABORT ||
		    ctx->state == REACT_STATE_DONE);
	react_context_destroy(ctx);
}

static enum guardrail_verdict reject_blocked_input(
	const struct guardrail_eval_ctx *ctx, char *reason, size_t cap)
{
	if (ctx->user_input && strstr(ctx->user_input, "blocked")) {
		snprintf(reason, cap, "blocked input");
		return GUARDRAIL_FAIL;
	}
	return GUARDRAIL_PASS;
}

static enum guardrail_verdict reject_bad_answer(
	const struct guardrail_eval_ctx *ctx, char *reason, size_t cap)
{
	if (ctx->proposed_answer && strstr(ctx->proposed_answer, "bad")) {
		snprintf(reason, cap, "bad answer");
		return GUARDRAIL_FAIL;
	}
	return GUARDRAIL_PASS;
}

static enum guardrail_verdict reject_tool_output(
	const struct guardrail_eval_ctx *ctx, char *reason, size_t cap)
{
	if (ctx->tool_result && strstr(ctx->tool_result, "test")) {
		snprintf(reason, cap, "tool output rejected");
		return GUARDRAIL_FAIL;
	}
	return GUARDRAIL_PASS;
}

TEST_F(MockLlmTest, InputGuardrailRejectsBeforeLlmCall) {
	setup_llm_with_response("Final: should not be called");
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 1;
	ASSERT_EQ(guardrail_rule_register(&ctx->guardrail, "reject_blocked",
		GUARDRAIL_HOOK_INPUT, GUARDRAIL_RULE_C, reject_blocked_input,
		NULL, NULL, "Use a different request."), 0);

	int rc = react_run(ctx, "this is blocked", nullptr, nullptr);
	EXPECT_EQ(rc, NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_GUARDRAIL_DENIED);
	EXPECT_EQ(llm_data->call_count, 0);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "blocked input"), nullptr);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, OutputGuardrailRetriesAndFinalizes) {
	const char *responses[] = {
		"Final: bad answer",
		"Final: good answer"
	};
	llm = create_multi_mock_llm(responses, 2);
	struct multi_mock_data *data = (struct multi_mock_data *)llm->handle;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 1;
	ASSERT_EQ(guardrail_rule_register(&ctx->guardrail, "reject_bad",
		GUARDRAIL_HOOK_OUTPUT, GUARDRAIL_RULE_C, reject_bad_answer,
		NULL, NULL, "Try again."), 0);

	int rc = react_run(ctx, "answer carefully", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(data->call_count, 2);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "good answer"), nullptr);
	bool saw_reflection = false;
	for (struct react_step *s = ctx->steps; s; s = s->next) {
		if (s->type == REACT_STEP_REFLECTION &&
		    s->content && strstr(s->content, "bad answer"))
			saw_reflection = true;
	}
	EXPECT_TRUE(saw_reflection);
	EXPECT_EQ(msg_list_count(ctx->messages), 2);
	ASSERT_NE(ctx->messages, nullptr);
	EXPECT_STREQ(ctx->messages->role, "user");
	ASSERT_NE(ctx->messages->next, nullptr);
	EXPECT_STREQ(ctx->messages->next->role, "assistant");
	EXPECT_NE(strstr(ctx->messages->next->content, "good answer"), nullptr);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, EmptyOutputRetriesThenFails) {
	const char *responses[] = { "", "" };
	llm = create_multi_mock_llm(responses, 2);
	struct multi_mock_data *data = (struct multi_mock_data *)llm->handle;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 1;
	ctx->guardrail.max_empty_rounds = 2;

	int rc = react_run(ctx, "answer carefully", nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_LLM);
	EXPECT_EQ(data->call_count, 2);
	EXPECT_EQ(ctx->state, REACT_STATE_ABORT);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_LLM_ERROR);
	EXPECT_STREQ(ctx->outcome_reason, "empty_response");
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "empty response"), nullptr);
	EXPECT_EQ(msg_list_count(ctx->messages), 1);
	ASSERT_NE(ctx->messages, nullptr);
	EXPECT_STREQ(ctx->messages->role, "user");
	EXPECT_EQ(ctx->messages->next, nullptr);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, EmptyOutputHonorsMaxEmptyRounds) {
	const char *responses[] = { "", "unused" };
	llm = create_multi_mock_llm(responses, 2);
	struct multi_mock_data *data = (struct multi_mock_data *)llm->handle;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 3;
	ctx->guardrail.max_empty_rounds = 1;

	int rc = react_run(ctx, "answer carefully", nullptr, nullptr);
	EXPECT_EQ(rc, MORPH_ERR_LLM);
	EXPECT_EQ(data->call_count, 1);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_LLM_ERROR);

	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ToolOutputGuardrailRewritesObservation) {
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool", "{}",
			     test_tool_fn, nullptr, nullptr);
	const char *responses[] = {
		"Thought: use tool.\nAction: test_tool({})\n",
		"Final: done after guarded observation"
	};
	llm = create_multi_mock_llm(responses, 2);
	struct react_context *ctx = react_context_create(&tools, tok, &cfg,
							nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 1;
	ASSERT_EQ(guardrail_rule_register(&ctx->guardrail, "reject_tool",
		GUARDRAIL_HOOK_TOOL_OUTPUT, GUARDRAIL_RULE_C,
		reject_tool_output, NULL, NULL,
		"Inspect the tool output."), 0);

	int rc = react_run(ctx, "guard tool output", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	bool saw_guarded_observation = false;
	bool saw_reflection = false;
	for (struct react_step *s = ctx->steps; s; s = s->next) {
		if (s->type == REACT_STEP_OBSERVATION &&
		    s->content && strstr(s->content,
					"guardrail: tool output rejected"))
			saw_guarded_observation = true;
		if (s->type == REACT_STEP_REFLECTION &&
		    s->content && strstr(s->content, "tool output rejected"))
			saw_reflection = true;
	}
	EXPECT_TRUE(saw_guarded_observation);
	EXPECT_TRUE(saw_reflection);

	react_context_destroy(ctx);
}

/* ---- HITL (Human-in-the-Loop) tests ---- */

static enum hitl_verdict hitl_deny_callback(const char *tool_name,
					     const char *tool_args,
					     void *user_data)
{
	(void)tool_args;
	if (user_data)
		++*static_cast<int *>(user_data);
	if (strcmp(tool_name, "dangerous_tool") == 0)
		return HITL_DENY;
	return HITL_APPROVE;
}

static enum hitl_verdict hitl_always_callback(const char *tool_name,
					      const char *tool_args,
					      void *user_data)
{
	(void)tool_args;
	(void)user_data;
	if (strcmp(tool_name, "dangerous_tool") == 0)
		return HITL_ALWAYS;
	return HITL_APPROVE;
}

static enum hitl_verdict hitl_approve_all_callback(const char *tool_name,
						   const char *tool_args,
						   void *user_data)
{
	(void)tool_name;
	(void)tool_args;
	(void)user_data;
	return HITL_APPROVE;
}

static int collect_answer_token(const char *token, void *user_data)
{
	return nb_buf_append_cstr(static_cast<nb_buf *>(user_data), token) ? 0 : NB_ERR_NOMEM;
}

TEST(HitlTest, NeedsApprovalDisabled)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "test_tool", "desc", "{}", test_tool_fn,
			     NULL, NULL);
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 0;
	EXPECT_EQ(hitl_needs_approval(ctx, "test_tool"), 0);
	react_context_clear(&ctx);
}

TEST(HitlTest, NeedsApprovalEnabledAllTools)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "test_tool", "desc", "{}", test_tool_fn,
			     NULL, NULL);
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.auto_approve_readonly = 0;
	ctx->hitl.tools_count = 0;
	EXPECT_EQ(hitl_needs_approval(ctx, "test_tool"), 1);
	react_context_clear(&ctx);
}

TEST(HitlTest, NeedsApprovalSpecificTool)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "exec", "desc", "{}", test_tool_fn, NULL,
			     NULL);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "file_read", "desc", "{}", test_tool_fn,
			     NULL, NULL);
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.tools_count = 1;
	strncpy(ctx->hitl.tools[0], "exec", HITL_TOOL_NAME_MAX - 1);
	EXPECT_EQ(hitl_needs_approval(ctx, "exec"), 1);
	EXPECT_EQ(hitl_needs_approval(ctx, "file_read"), 0);
	react_context_clear(&ctx);
}

TEST(HitlTest, NeedsApprovalInternalApprovalTool)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "exec", "desc", "{}", test_tool_fn, NULL,
			     NULL);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "dangerous_tool", "desc", "{}",
			     test_tool_fn, NULL, NULL);
	struct tool_entry *e = tool_borrow(&reg, "exec");
	ASSERT_NE(e, nullptr);
	e->flags |= TOOL_FLAG_INTERNAL_APPROVAL;
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.tools_count = 2;
	strncpy(ctx->hitl.tools[0], "exec", HITL_TOOL_NAME_MAX - 1);
	strncpy(ctx->hitl.tools[1], "dangerous_tool", HITL_TOOL_NAME_MAX - 1);
	EXPECT_EQ(hitl_needs_approval(ctx, "exec"), 0);
	EXPECT_EQ(hitl_needs_approval(ctx, "dangerous_tool"), 1);
	react_context_clear(&ctx);
}

TEST(HitlTest, NeedsApprovalAutoApproved)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "exec", "desc", "{}", test_tool_fn, NULL,
			     NULL);
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.auto_approve_readonly = 0;
	ctx->hitl.tools_count = 0;
	hitl_add_auto_approved(&ctx->hitl, "exec");
	EXPECT_EQ(hitl_needs_approval(ctx, "exec"), 0);
	react_context_clear(&ctx);
}

TEST(HitlTest, NeedsApprovalReadonlyAutoApprove)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "file_read", "desc", "{}", test_tool_fn,
			     NULL, NULL);
	struct tool_entry *e = tool_borrow(&reg, "file_read");
	ASSERT_NE(e, nullptr);
	e->flags |= TOOL_FLAG_READONLY;
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.auto_approve_readonly = 1;
	ctx->hitl.tools_count = 0;
	EXPECT_EQ(hitl_needs_approval(ctx, "file_read"), 0);
	react_context_clear(&ctx);
}

TEST(HitlTest, NeedsApprovalReadonlyNoAutoApprove)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "file_read", "desc", "{}", test_tool_fn,
			     NULL, NULL);
	struct tool_entry *e = tool_borrow(&reg, "file_read");
	ASSERT_NE(e, nullptr);
	e->flags |= TOOL_FLAG_READONLY;
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.auto_approve_readonly = 0;
	ctx->hitl.tools_count = 0;
	EXPECT_EQ(hitl_needs_approval(ctx, "file_read"), 1);
	react_context_clear(&ctx);
}

TEST(HitlTest, ReadonlyAndMediaAutoApprovalOverrideExplicitListWithoutDisablingOtherChecks)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	for (const char *name : {"media", "remote_read", "remote_write"})
		ASSERT_EQ(tool_register_borrow(strcmp(name, "media") == 0 ? TOOL_ORIGIN_BUILTIN
									  : TOOL_ORIGIN_MCP,
					       &reg, name, "test tool", "{}", test_tool_fn, nullptr,
					       nullptr),
			  0);
	tool_borrow(&reg, "media")->flags |= TOOL_FLAG_MEDIA;
	tool_borrow(&reg, "remote_read")->flags |= TOOL_FLAG_READONLY;
	tool_borrow(&reg, "remote_write")->flags |= TOOL_FLAG_MEDIA;
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, nullptr, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.auto_approve_readonly = 1;
	ctx->hitl.auto_approve_media = 1;
	ctx->hitl.tools_count = 3;
	strcpy(ctx->hitl.tools[0], "media");
	strcpy(ctx->hitl.tools[1], "remote_read");
	strcpy(ctx->hitl.tools[2], "remote_write");
	EXPECT_EQ(hitl_needs_approval(ctx, "media"), 0);
	EXPECT_FALSE(tool_is_readonly(&reg, "media"));
	EXPECT_EQ(hitl_needs_approval(ctx, "remote_read"), 0);
	EXPECT_EQ(hitl_needs_approval(ctx, "remote_write"), 1);
	ctx->hitl.auto_approve_media = 0;
	EXPECT_EQ(hitl_needs_approval(ctx, "media"), 1);
	ctx->hitl.tools_count = 0;
	EXPECT_EQ(hitl_needs_approval(ctx, "remote_write"), 1);
	react_context_clear(&ctx);
}

TEST(HitlTest, AddAutoApprovedIdempotent)
{
	struct hitl_config h;
	memset(&h, 0, sizeof(h));
	h.auto_approved_count = 0;
	hitl_add_auto_approved(&h, "tool_a");
	EXPECT_EQ(h.auto_approved_count, 1);
	hitl_add_auto_approved(&h, "tool_a");
	EXPECT_EQ(h.auto_approved_count, 1);
	hitl_add_auto_approved(&h, "tool_b");
	EXPECT_EQ(h.auto_approved_count, 2);
}

TEST(HitlTest, ConfigDefaultsEnabled)
{
	struct config cfg;
	config_set_defaults(NULL, &cfg);
	EXPECT_EQ(cfg.react.hitl_enabled, 1);
	EXPECT_EQ(cfg.react.hitl_tools_count, 0);
	EXPECT_EQ(cfg.react.hitl_auto_approve_readonly, 1);
}

TEST(HitlTest, ToolIsReadonly)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "file_read", "desc", "{}", test_tool_fn,
			     NULL, NULL);
	EXPECT_EQ(tool_is_readonly(&reg, "file_read"), 0);
	struct tool_entry *e = tool_borrow(&reg, "file_read");
	ASSERT_NE(e, nullptr);
	e->flags |= TOOL_FLAG_READONLY;
	EXPECT_EQ(tool_is_readonly(&reg, "file_read"), 1);
	EXPECT_EQ(tool_is_readonly(&reg, "nonexistent"), 0);
}

TEST(HitlTest, DenyCallbackPreventsExecution)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "dangerous_tool", "desc", "{}",
			     test_tool_fn, NULL, NULL);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "safe_tool", "desc", "{}", test_tool_fn,
			     NULL, NULL);
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.auto_approve_readonly = 0;
	ctx->hitl.tools_count = 0;
	ctx->hitl.approval_cb = hitl_deny_callback;
	ctx->hitl.approval_user_data = NULL;
	int hitl_deny_count = 0;
	ctx->hitl.approval_user_data = &hitl_deny_count;
	enum hitl_verdict v1 =
		ctx->hitl.approval_cb("dangerous_tool", "{}", ctx->hitl.approval_user_data);
	EXPECT_EQ(v1, HITL_DENY);
	enum hitl_verdict v2 = ctx->hitl.approval_cb("safe_tool", "{}", &hitl_deny_count);
	EXPECT_EQ(v2, HITL_APPROVE);
	EXPECT_EQ(hitl_deny_count, 2);
	react_context_clear(&ctx);
}

TEST(HitlTest, DenyDuringReactRunSkipsToolExecution)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	struct tokenizer *tok = tokenizer_create(NULL, "gpt-4o", 128000);
	struct compress_config ccfg = {0};
	int dangerous_count = 0;
	const char *responses[] = {"Thought: try dangerous.\nAction: dangerous_tool({})\n",
				   "Final: denied and done"};
	struct model *llm = create_multi_mock_llm(responses, 2);
	struct multi_mock_data *data = (struct multi_mock_data *)llm->handle;

	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "dangerous_tool", "desc", "{}",
			     call_count_tool_fn, &dangerous_count, NULL);
	ccfg.max_context_tokens = 128000;
	ccfg.max_history_rounds = 6;
	ccfg.summarize_threshold_ratio = 0.8;
	ccfg.compress_target_ratio = 0.5;
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, tok, &ccfg, NULL);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->max_iterations = 5;
	ctx->hitl.enabled = 1;
	ctx->hitl.auto_approve_readonly = 0;
	ctx->hitl.tools_count = 0;
	ctx->hitl.approval_cb = hitl_deny_callback;
	int hitl_deny_count = 0;
	ctx->hitl.approval_user_data = &hitl_deny_count;

	struct morph_event_recorder rec;
	ASSERT_EQ(0, morph_event_recorder_init(&rec));
	ASSERT_EQ(0, react_set_event_callback(ctx, morph_event_recorder_cb, &rec));

	int rc = react_run(ctx, "run dangerous", nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(ctx->state, REACT_STATE_DONE);
	EXPECT_EQ(dangerous_count, 0);
	EXPECT_EQ(hitl_deny_count, 1);
	EXPECT_EQ(data->call_count, 2);
	EXPECT_TRUE(event_recorder_has_name(&rec, "hitl.request"));
	EXPECT_TRUE(event_recorder_has_name(&rec, "hitl.denied"));
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "denied and done"), nullptr);

	morph_event_recorder_cleanup(&rec);
	react_context_clear(&ctx);
	model_destroy(llm);
	tokenizer_destroy(tok);
}

TEST(HitlTest, AlwaysCallbackAutoApproves)
{
	struct tool_registry reg NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(NULL, &reg);
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &reg, "dangerous_tool", "desc", "{}",
			     test_tool_fn, NULL, NULL);
	struct compress_config ccfg = {0};
	struct guardrail_config gcfg = {0};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&reg, NULL, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	ctx->hitl.enabled = 1;
	ctx->hitl.auto_approve_readonly = 0;
	ctx->hitl.tools_count = 0;
	ctx->hitl.approval_cb = hitl_always_callback;
	ctx->hitl.approval_user_data = NULL;
	enum hitl_verdict v =
		ctx->hitl.approval_cb("dangerous_tool", "{}", ctx->hitl.approval_user_data);
	EXPECT_EQ(v, HITL_ALWAYS);
	hitl_add_auto_approved(&ctx->hitl, "dangerous_tool");
	EXPECT_EQ(hitl_needs_approval(ctx, "dangerous_tool"), 0);
	react_context_clear(&ctx);
}

/* ============================================= */
/* Extensible Guardrail tests                    */
/* ============================================= */

TEST(Guardrail, RegisterBuiltinRules)
{
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);
	EXPECT_EQ(cfg.rule_count, 7);
	EXPECT_NE(guardrail_rule_borrow(&cfg, "empty_answer"), nullptr);
	EXPECT_NE(guardrail_rule_borrow(&cfg, "consecutive_empty"), nullptr);
	EXPECT_NE(guardrail_rule_borrow(&cfg, "tools_all_failed"), nullptr);
	EXPECT_NE(guardrail_rule_borrow(&cfg, "creative_no_media"), nullptr);
	EXPECT_NE(guardrail_rule_borrow(&cfg, "creative_file_missing"), nullptr);
	EXPECT_NE(guardrail_rule_borrow(&cfg, "final_local_file_missing"), nullptr);
}

TEST(Guardrail, RuleEnableDisable) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);
	EXPECT_EQ(guardrail_rule_disable(&cfg, "empty_answer"), 0);
	EXPECT_EQ(guardrail_rule_borrow(&cfg, "empty_answer")->enabled, 0);
	EXPECT_EQ(guardrail_rule_enable(&cfg, "empty_answer"), 0);
	EXPECT_EQ(guardrail_rule_borrow(&cfg, "empty_answer")->enabled, 1);
	EXPECT_EQ(guardrail_rule_disable(&cfg, "nonexistent"), NB_ERR_NOT_FOUND);
}

TEST(Guardrail, EmptyAnswerFail) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	EXPECT_STREQ(r.triggered_rule->name, "empty_answer");
}

TEST(Guardrail, EmptyAnswerPass) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "Hello world";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
}

TEST(Guardrail, ExplicitTerminalToolFailureAllowsBlockerReport)
{
	const int codes[] = {NB_ERR_NOT_PERMITTED, NB_ERR_PERMISSION, NB_ERR_CANCELLED,
			     MORPH_ERR_NOT_CONFIGURED, NB_ERR_IO};
	for (int code : codes) {
		struct guardrail_config config = {};
		config.enabled = 1;
		guardrail_register_builtin_rules(&config);
		struct react_step action = {};
		struct react_step observation = {};
		action.type = REACT_STEP_ACTION;
		action.tool_name = const_cast<char *>("macos_app");
		action.next = &observation;
		observation.type = REACT_STEP_OBSERVATION;
		observation.error_code = code;
		observation.content = const_cast<char *>(
			code == NB_ERR_IO
				? "tool error: {\"ok\":false,\"reason\":\"screen_locked\","
				  "\"retry\":\"never\"}"
				: "tool error: permission or configuration is required");
		struct guardrail_eval_ctx eval = {};
		eval.steps = &action;
		eval.proposed_answer = "The screen is locked. Unlock it before continuing.";
		EXPECT_EQ(guardrail_run_hook(&config, GUARDRAIL_HOOK_OUTPUT, &eval).verdict,
			GUARDRAIL_PASS);
	}
}

TEST(Guardrail, RecoverableToolFailureStillRequestsCorrection)
{
	struct guardrail_config config = {};
	config.enabled = 1;
	guardrail_register_builtin_rules(&config);
	struct react_step action = {};
	struct react_step observation = {};
	action.type = REACT_STEP_ACTION;
	action.tool_name = const_cast<char *>("macos_app");
	action.next = &observation;
	observation.type = REACT_STEP_OBSERVATION;
	observation.error_code = NB_ERR_INVAL;
	observation.content = const_cast<char *>("{\"retry\":\"reobserve\"}");
	struct guardrail_eval_ctx eval = {};
	eval.steps = &action;
	eval.proposed_answer = "Unable to launch the app.";
	auto result = guardrail_run_hook(&config, GUARDRAIL_HOOK_OUTPUT, &eval);
	EXPECT_EQ(result.verdict, GUARDRAIL_FAIL);
	ASSERT_NE(result.triggered_rule, nullptr);
	EXPECT_STREQ(result.triggered_rule->name, "tools_all_failed");
}

TEST(Guardrail, TerminalCreativeFailureDoesNotForceRegeneration)
{
	struct guardrail_config config = {};
	config.enabled = 1;
	guardrail_register_builtin_rules(&config);
	struct react_step action = {};
	struct react_step observation = {};
	action.type = REACT_STEP_ACTION;
	action.tool_name = const_cast<char *>("img_gen");
	action.next = &observation;
	observation.type = REACT_STEP_OBSERVATION;
	observation.error_code = NB_ERR_PERMISSION;
	observation.content = const_cast<char *>("Permission was denied");
	struct guardrail_eval_ctx eval = {};
	eval.steps = &action;
	eval.proposed_answer = "No image was generated because permission was denied.";
	EXPECT_EQ(guardrail_run_hook(&config, GUARDRAIL_HOOK_OUTPUT, &eval).verdict,
		GUARDRAIL_PASS);
}

static int screen_locked_tool(const char *, struct tool_result *result, void *)
{
	(void)tool_result_error_copy(
		result, "screen_locked",
		"{\"ok\":false,\"reason\":\"screen_locked\",\"retry\":\"never\"}");
	return NB_ERR_IO;
}

static int stale_target_tool(const char *, struct tool_result *result, void *)
{
	(void)tool_result_error_copy(
		result, "app_not_found",
		"{\"ok\":false,\"reason\":\"app_not_found\",\"retry\":\"never\"}");
	return NB_ERR_IO;
}

TEST_F(MockLlmTest, StaleTargetDoesNotPreventRecoveryUsingFreshLookup)
{
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "old_pid", "Activate PID", "{}",
				       stale_target_tool, nullptr, nullptr),
		  0);
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "fresh_app", "Find app", "{}",
				       test_tool_fn, nullptr, nullptr),
		  0);
	const char *responses[] = {
		"Thought: Activate the known PID.\nAction: old_pid({})",
		"Thought: That PID is stale. Find the app by name.\nAction: fresh_app({})",
		"Final: The app is now in the foreground.",
	};
	llm = create_multi_mock_llm(responses, 3);
	struct guardrail_config guardrail = {};
	guardrail.enabled = 1;
	guardrail.max_retries = 2;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, &guardrail);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	EXPECT_EQ(react_run(ctx, "Bring the app to the foreground", nullptr, nullptr), 0);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_SUCCESS);
	EXPECT_EQ(ctx->terminal_tool_error, 0);
	EXPECT_EQ(static_cast<multi_mock_data *>(llm->handle)->call_count, 3);
	EXPECT_GT(static_cast<multi_mock_data *>(llm->handle)->last_tool_count, 0);
	EXPECT_NE(strstr(ctx->final_answer, "foreground"), nullptr);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, ScreenLockBlockerDoesNotForceAdditionalToolCalls)
{
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "locked_app", "Activate app",
				       "{}", screen_locked_tool, nullptr, nullptr),
		  0);
	const char *responses[] = {
		"Thought: Activate the app.\nAction: locked_app({})",
		"Final: The screen is locked. Unlock it before continuing.",
	};
	llm = create_multi_mock_llm(responses, 2);
	struct guardrail_config guardrail = {};
	guardrail.enabled = 1;
	guardrail.max_retries = 2;
	struct react_context *ctx = react_context_create(&tools, tok, &cfg, &guardrail);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ASSERT_EQ(react_run(ctx, "Bring the app to the foreground", nullptr, nullptr), NB_ERR_IO);
	EXPECT_EQ(ctx->guardrail_retry_count, 0);
	EXPECT_EQ(static_cast<multi_mock_data *>(llm->handle)->call_count, 2);
	EXPECT_EQ(static_cast<multi_mock_data *>(llm->handle)->last_tool_count, 0);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_TOOL_ERROR);
	EXPECT_NE(strstr(ctx->final_answer, "screen is locked"), nullptr);
	const char *recovered[] = {"Final: Ready for a new request."};
	auto *data = static_cast<multi_mock_data *>(llm->handle);
	data->responses = recovered;
	data->count = 1;
	data->call_count = 0;
	EXPECT_EQ(react_run(ctx, "The screen is now unlocked", nullptr, nullptr), 0);
	EXPECT_EQ(ctx->terminal_tool_error, 0);
	EXPECT_GT(data->last_tool_count, 0);
	react_context_destroy(ctx);
}

TEST(Guardrail, CreativeNoMediaIgnoresTextFileReferences) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct react_step action;
	struct react_step obs;
	memset(&action, 0, sizeof(action));
	memset(&obs, 0, sizeof(obs));
	action.type = REACT_STEP_ACTION;
	action.tool_name = (char *)"img_gen";
	action.next = &obs;
	obs.type = REACT_STEP_OBSERVATION;
	obs.error_code = 0;
	obs.content = (char *)"image generated: /tmp/looks-real.png";

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "done";
	ctx.steps = &action;

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	ASSERT_NE(r.triggered_rule, nullptr);
	EXPECT_STREQ(r.triggered_rule->name, "creative_no_media");
}

TEST(Guardrail, CreativeFileMissingUsesStructuredArtifactsOnly) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.tool_name = "img_gen";
	ctx.tool_result = "image generated: /tmp/missing-from-text.png";
	ctx.tool_error_code = 0;

	auto pass = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_TOOL_OUTPUT, &ctx);
	EXPECT_EQ(pass.verdict, GUARDRAIL_PASS);

	struct tool_artifact_list artifacts;
	memset(&artifacts, 0, sizeof(artifacts));
	artifacts.count = 1;
	artifacts.items[0].kind = TOOL_ARTIFACT_IMAGE;
	snprintf(artifacts.items[0].path, sizeof(artifacts.items[0].path),
		 "/tmp/morph_missing_structured_artifact.png");
	ctx.tool_artifacts = &artifacts;
	auto fail = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_TOOL_OUTPUT, &ctx);
	EXPECT_EQ(fail.verdict, GUARDRAIL_FAIL);
	ASSERT_NE(fail.triggered_rule, nullptr);
	EXPECT_STREQ(fail.triggered_rule->name, "creative_file_missing");
}

TEST(Guardrail, FinalLocalFileMissingFailsForFileUrl) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer =
		"done [artifact](file:///tmp/morph_missing_final_file.txt)";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	ASSERT_NE(r.triggered_rule, nullptr);
	EXPECT_STREQ(r.triggered_rule->name, "final_local_file_missing");
	EXPECT_NE(strstr(r.reason, "Referenced local file does not exist"),
		  nullptr);
}

TEST(Guardrail, FinalLocalFileMissingFailsForAbsolutePath) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer =
		"done ![image](/tmp/morph_missing_final_image.png)";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	ASSERT_NE(r.triggered_rule, nullptr);
	EXPECT_STREQ(r.triggered_rule->name, "final_local_file_missing");
}

TEST(Guardrail, FinalLocalFileMissingPassesForExistingFile) {
	const char *path = "/tmp/morph_existing_final_file.txt";
	ASSERT_EQ(nb_file_write_all(path, "ok", 2, NULL), 0);

	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "done [artifact](/tmp/morph_existing_final_file.txt)";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
	std::remove(path);
}

TEST(Guardrail, FinalLocalFileMissingIgnoresNonLocalLinks) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer =
		"[site](https://example.com) [mail](mailto:a@example.com) "
		"[anchor](#section) [data](data:text/plain,hello)";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
}

TEST(Guardrail, FinalLocalFileMissingIgnoresPlainTextPaths) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "The file is /tmp/morph_missing_bare_path.txt";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
}

TEST(Guardrail, CustomCRule) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);
	auto my_check = [](const struct guardrail_eval_ctx *ctx,
			   char *reason, size_t cap) -> enum guardrail_verdict {
		if (ctx->user_input && strstr(ctx->user_input, "forbidden"))
			{ snprintf(reason, cap, "Forbidden word"); return GUARDRAIL_FAIL; }
		return GUARDRAIL_PASS;
	};
	guardrail_rule_register(&cfg, "no_forbidden", GUARDRAIL_HOOK_INPUT,
		GUARDRAIL_RULE_C, my_check, NULL, NULL, "Do not use forbidden words.");
	EXPECT_EQ(cfg.rule_count, 8);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.user_input = "this is forbidden text";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_INPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	EXPECT_STREQ(r.triggered_rule->name, "no_forbidden");
}

TEST(Guardrail, DisabledConfigPasses) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 0;

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
}

TEST(Guardrail, DuplicateNameRejected) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);
	int rc = guardrail_rule_register(&cfg, "empty_answer",
		GUARDRAIL_HOOK_OUTPUT, GUARDRAIL_RULE_C, NULL, NULL, NULL, NULL);
	EXPECT_EQ(rc, NB_ERR_EXISTS);
}

TEST(Guardrail, ConsecutiveEmptyFail) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.max_retries = 1;
	cfg.max_empty_rounds = 2;
	guardrail_register_builtin_rules(&cfg);
	guardrail_rule_disable(&cfg, "empty_answer");

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "";
	ctx.empty_round_count = 3;
	ctx.max_empty_rounds = 3;

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	EXPECT_STREQ(r.triggered_rule->name, "consecutive_empty");
}

TEST(Guardrail, RuleLookupNull) {
	EXPECT_EQ(guardrail_rule_borrow(NULL, "test"), nullptr);
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	EXPECT_EQ(guardrail_rule_borrow(&cfg, "test"), nullptr);
}

TEST(Guardrail, HookIsolation) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	guardrail_register_builtin_rules(&cfg);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_INPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
}

TEST(Guardrail, LlmRuleNoModelPasses) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	cfg.llm = NULL;
	guardrail_rule_register(&cfg, "llm_check", GUARDRAIL_HOOK_INPUT,
		GUARDRAIL_RULE_LLM, NULL, "Check for bad content", NULL, "Fix it.");

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.user_input = "bad stuff";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_INPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
}

TEST(Guardrail, ExtRuleNoEntryPasses) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	guardrail_rule_register(&cfg, "ext_check", GUARDRAIL_HOOK_OUTPUT,
		GUARDRAIL_RULE_EXT, NULL, NULL, "", "Fix it.");

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "answer";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
}

TEST(Guardrail, SetLlm) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	guardrail_set_llm(&cfg, NULL);
	EXPECT_EQ(cfg.llm, nullptr);
	struct model m;
	memset(&m, 0, sizeof(m));
	guardrail_set_llm(&cfg, &m);
	EXPECT_EQ(cfg.llm, &m);
}

TEST(Guardrail, BuiltinRulesAutoRegistered) {
	struct guardrail_config gcfg;
	memset(&gcfg, 0, sizeof(gcfg));
	gcfg.enabled = 1;
	struct compress_config ccfg = {0};
	struct react_context *ctx = react_context_create(nullptr, nullptr, &ccfg, &gcfg);
	ASSERT_NE(ctx, nullptr);
	EXPECT_EQ(ctx->guardrail.rule_count, 7);
	EXPECT_NE(guardrail_rule_borrow(&ctx->guardrail, "empty_answer"), nullptr);
	EXPECT_NE(guardrail_rule_borrow(&ctx->guardrail, "final_local_file_missing"), nullptr);
	react_context_destroy(ctx);
}

static std::string build_agent_ui_tags_so()
{
	std::string src = std::string(MORPH_TEST_SOURCE_DIR) +
		"/exts/guardrail-agent-ui-tags/agent_ui_tags.c";
	std::string out = "/tmp/morph_agent_ui_tags_" +
		std::to_string((long long)getpid()) + ".so";
	std::string cmd = "cc -shared -fPIC -I\"" MORPH_TEST_NBASE_INCLUDE_DIR "\" -o " +
			  out + " " + src;
	int status = system(cmd.c_str());
	if (status != 0)
		return "";
	return out;
}

static void register_agent_ui_tags_ext(struct guardrail_config *cfg,
				       const std::string &so_path)
{
	guardrail_rule_register(cfg, "guardrail-agent-ui-tags",
		GUARDRAIL_HOOK_OUTPUT, GUARDRAIL_RULE_EXT, NULL,
		"Validate supported Agent UI tags.", so_path.c_str(),
		"Regenerate using only supported Agent UI tags.");
	struct guardrail_rule *rule = guardrail_rule_borrow(cfg, "guardrail-agent-ui-tags");
	ASSERT_NE(rule, nullptr);
	rule->ext_type = GUARDRAIL_EXT_SO;
	ASSERT_EQ(guardrail_ext_so_load(NULL, rule), 0);
}

TEST(Guardrail, AgentUiTagsExtSupportedTagsPass) {
	std::string so = build_agent_ui_tags_so();
	ASSERT_FALSE(so.empty());
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	register_agent_ui_tags_ext(&cfg, so);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer =
		"<m:vocab word=\"access\" lang=\"en-US\">获取</m:vocab>\n"
		"<m:sentence lang=\"en-US\">I can access it.</m:sentence>\n"
		"<m:button label=\"继续\" action=\"practice.next\" />";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_PASS);
	guardrail_ext_so_unload(guardrail_rule_borrow(&cfg, "guardrail-agent-ui-tags"));

	unlink(so.c_str());
}

TEST(Guardrail, AgentUiTagsExtUnsupportedTagFails) {
	std::string so = build_agent_ui_tags_so();
	ASSERT_FALSE(so.empty());
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	register_agent_ui_tags_ext(&cfg, so);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer =
		"<m:ask_user question=\"认识 access 吗?\" />\n"
		"<m:vocab word=\"access\">获取</m:vocab>";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	ASSERT_NE(r.triggered_rule, nullptr);
	EXPECT_STREQ(r.triggered_rule->name, "guardrail-agent-ui-tags");
	EXPECT_NE(strstr(r.reason, "ask_user"), nullptr);
	guardrail_ext_so_unload(guardrail_rule_borrow(&cfg, "guardrail-agent-ui-tags"));

	unlink(so.c_str());
}

TEST(Guardrail, AgentUiTagsExtUnknownTagFails) {
	std::string so = build_agent_ui_tags_so();
	ASSERT_FALSE(so.empty());
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	register_agent_ui_tags_ext(&cfg, so);

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "Choose: <m:quiz id=\"q1\">...</m:quiz>";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	ASSERT_NE(r.triggered_rule, nullptr);
	EXPECT_STREQ(r.triggered_rule->name, "guardrail-agent-ui-tags");
	EXPECT_NE(strstr(r.reason, "quiz"), nullptr);
	guardrail_ext_so_unload(guardrail_rule_borrow(&cfg, "guardrail-agent-ui-tags"));

	unlink(so.c_str());
}

static enum guardrail_verdict mock_so_check_fn(
	const struct guardrail_eval_ctx *ctx,
	char *reason_out, size_t reason_cap)
{
	if (ctx->proposed_answer && strstr(ctx->proposed_answer, "BLOCK"))
	{
		snprintf(reason_out, reason_cap, "Blocked by mock .so rule.");
		return GUARDRAIL_FAIL;
	}
	return GUARDRAIL_PASS;
}

TEST(Guardrail, ExtSoRuleWithCheckFn) {
	struct guardrail_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.enabled = 1;
	guardrail_rule_register(&cfg, "so_check", GUARDRAIL_HOOK_OUTPUT,
		GUARDRAIL_RULE_C, mock_so_check_fn, NULL, NULL, "Fix it.");

	struct guardrail_eval_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.proposed_answer = "This is BLOCK content";

	auto r = guardrail_run_hook(&cfg, GUARDRAIL_HOOK_OUTPUT, &ctx);
	EXPECT_EQ(r.verdict, GUARDRAIL_FAIL);
	EXPECT_STREQ(r.triggered_rule->name, "so_check");
}

TEST(Guardrail, ExtSoLoadBadPathFails) {
	struct guardrail_rule rule;
	memset(&rule, 0, sizeof(rule));
	strncpy(rule.name, "bad_so", sizeof(rule.name) - 1);
	strncpy(rule.ext_entry, "/nonexistent/path.so", sizeof(rule.ext_entry) - 1);
	int rc = guardrail_ext_so_load(NULL, &rule);
	EXPECT_NE(rc, 0);
	EXPECT_EQ(rule.dl_handle, nullptr);
	EXPECT_EQ(rule.ext_check, nullptr);
}

TEST(Guardrail, ExtSoUnloadNullSafe) {
	guardrail_ext_so_unload(nullptr);
	struct guardrail_rule rule;
	memset(&rule, 0, sizeof(rule));
	guardrail_ext_so_unload(&rule);
}

TEST_F(MockServerTest, VideoReferenceRejectsUntypedFilesAndKeepsSignedUrlAndRoleOnWire)
{
	char path[] = "/tmp/morph_video_payload_XXXXXX";
	int fd = mkstemp(path);
	ASSERT_GE(fd, 0);
	ASSERT_EQ(write(fd, "abc", 3), 3);
	close(fd);
	srv.response_body = "{\"error\":{\"message\":\"test response\"}}";
	srv.response_status = 400;
	START_MOCK_OR_SKIP(&srv);
	struct model model = {};
	strcpy(model.provider, "volcengine");
	strcpy(model.model_id, "doubao-seedance-2-0-260128");
	strcpy(model.api_key, "mock");
	snprintf(model.api_base, sizeof(model.api_base), "http://127.0.0.1:%d", srv.port);
	const char *videos[] = {path};
	struct video_result result = {};
	EXPECT_EQ(video_gen_create(&model, "animate", nullptr, 0, videos, 1,
		nullptr, 0, -1, 5, nullptr, &result), NB_ERR_UNSUPPORTED);
	unlink(path);
	EXPECT_EQ(srv.last_request[0], '\0');
	videos[0] = "https://media.example.test/depth.mp4?signature=unchanged";
	EXPECT_LT(video_gen_create(&model, "animate", nullptr, 0, videos, 1,
		nullptr, 0, -1, 5, nullptr, &result), 0);
	const char *body = strstr(srv.last_request, "\r\n\r\n");
	ASSERT_NE(body, nullptr);
	cJSON *request = cJSON_Parse(body + 4);
	ASSERT_NE(request, nullptr);
	cJSON *content = cJSON_GetObjectItem(request, "content");
	ASSERT_EQ(cJSON_GetArraySize(content), 2);
	cJSON *video = cJSON_GetArrayItem(content, 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(video, "role")),
		"reference_video");
	cJSON *url = cJSON_GetObjectItem(cJSON_GetObjectItem(video, "video_url"), "url");
	EXPECT_STREQ(cJSON_GetStringValue(url), videos[0]);
	cJSON_Delete(request);
}

TEST_F(PromptModeTest, ActivatedSkillRefreshesUnderReplacementWithoutMemory)
{
	ctx->system_prompt_replace = 1;
	ctx->system_prompt = strdup("Custom behavior");
	auto *skills = new skill_registry{};
	skill_registry_init(NULL, skills);
	struct skill_entry value{};
	auto *entry = &value;
	strcpy(entry->fm.name, "test-skill");
	entry->enabled = 1;
	entry->body_loaded = 1;
	entry->body = const_cast<char *>("UNIQUE_SKILL_BODY_MARKER");
	ASSERT_EQ(skill_registry_add_copy(skills, entry), 0);
	ctx->skills = skills;
	ASSERT_EQ(skill_activate_init(&tools, skills), 0);
	capt->activate_on_first_call = 1;
	ASSERT_EQ(ctx->memory_options, nullptr);
	ASSERT_EQ(react_run(ctx, "Use test-skill", nullptr, nullptr), 0);
	EXPECT_EQ(capt->calls, 2);
	std::string system = capt->prompt;
	EXPECT_NE(system.find("UNIQUE_SKILL_BODY_MARKER"), std::string::npos);
	EXPECT_EQ(system.find("UNIQUE_SKILL_BODY_MARKER"),
		system.rfind("UNIQUE_SKILL_BODY_MARKER"));
	EXPECT_EQ(strstr(capt->system_prompt, "UNIQUE_SKILL_BODY_MARKER"), nullptr);
	ctx->skills = nullptr;
	skill_registry_cleanup(skills);
	delete skills;
}

TEST_F(PromptModeTest, TaskScopePolicySurvivesReplacement)
{
	for (int replace : {0, 1}) {
		ctx->system_prompt_replace = replace;
		free(ctx->system_prompt);
		ctx->system_prompt = strdup("Custom behavior");
		ASSERT_EQ(react_run(ctx, "Open the app", nullptr, nullptr), 0);
		ASSERT_NE(capt->system_prompt, nullptr);
		std::string system = capt->system_prompt;
		EXPECT_NE(system.find("Persistence does not broaden"), std::string::npos);
		EXPECT_NE(system.find("Stop when that outcome is established"),
			  std::string::npos);
	}
}

TEST_F(PromptModeTest, SkillActivationPolicySurvivesReplacement)
{
	for (int replace : {0, 1}) {
		ctx->system_prompt_replace = replace;
		free(ctx->system_prompt);
		ctx->system_prompt = strdup("Custom behavior without skill instructions.");
		ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
		std::string system = capt->system_prompt;
		const char *policy = "check the available skills.";
		EXPECT_NE(system.find(policy), std::string::npos);
		EXPECT_EQ(system.find(policy), system.rfind(policy));
		EXPECT_LT(system.find(policy), system.find("Custom behavior"));
		EXPECT_NE(system.find("use activate_skill to load its full guidance"),
			std::string::npos);
		EXPECT_NE(system.find("activate the morph-usage skill before answering"),
			std::string::npos);
	}
}

TEST_F(PromptModeTest, EnabledToolsStayVisibleAcrossCompactionAndSessions)
{
	struct tool_spec remote = {};
	remote.origin = TOOL_ORIGIN_MCP;
	remote.name = "remote_render";
	remote.description = "REMOTE_SCHEMA_RENDER";
	remote.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	remote.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	remote.exec = test_tool_fn;
	ASSERT_EQ(tool_register_borrow(&tools, &remote), 0);
	remote.name = "remote_disabled";
	ASSERT_EQ(tool_register_borrow(&tools, &remote), 0);
	ASSERT_EQ(tool_disable(&tools, remote.name), 0);
	capt->first_tool_name = "remote_render";
	char path[] = "/tmp/morph-tools-XXXXXX";
	int fd = mkstemp(path);
	ASSERT_GE(fd, 0);
	close(fd);
	struct db db = {};
	struct session session = {};
	ASSERT_EQ(db_open(nullptr, &db, path), 0);
	ASSERT_EQ(db_init_schema(&db), 0);
	ASSERT_EQ(session_create(&db, "tools", "mock", &session), 0);
	ctx->history_enabled = 1;
	ctx->history_db = &db;
	ctx->history_session_id = session.id;
	ctx->compress.max_context_tokens = 128000;
	ctx->compress.in_turn_compaction = 1;
	ctx->compress.summarize_threshold_ratio = .8;
	ctx->compress.compress_target_ratio = .5;
	ctx->compress.compaction_summary_max_tokens = 1000;
	ctx->compress.summarize = test_compress_cb;
	ASSERT_EQ(react_set_event_callback(ctx,
		[](const struct morph_event *event, void *data) -> int {
			if (!strcmp(event->name, "react.observation"))
				static_cast<react_context *>(data)->force_compaction = 1;
			return 0;
		}, ctx), 0);
	ASSERT_EQ(react_run(ctx, "render remotely", nullptr, nullptr), 0);
	EXPECT_EQ(ctx->in_turn_compaction_count, 1);
	EXPECT_EQ(model_history_compaction_count(&db, session.id), 1);
	EXPECT_EQ(capt->tool_count, capt->initial_tool_count);
	ASSERT_NE(capt->tool_descs, nullptr);
	EXPECT_NE(strstr(capt->tool_descs, "remote_render:"), nullptr);
	EXPECT_EQ(strstr(capt->tool_descs, "remote_disabled:"), nullptr);
	ASSERT_EQ(react_set_event_callback(ctx, nullptr, nullptr), 0);
	ASSERT_EQ(react_run(ctx, "continue", nullptr, nullptr), 0);
	EXPECT_NE(strstr(capt->tool_descs, "remote_render:"), nullptr);
	ctx->history_enabled = 0;
	model_history_free_list(ctx->history_items);
	ctx->history_items = nullptr;
	ASSERT_EQ(react_run(ctx, "a different session", nullptr, nullptr), 0);
	EXPECT_NE(strstr(capt->tool_descs, "remote_render:"), nullptr);
	EXPECT_EQ(strstr(capt->tool_descs, "remote_disabled:"), nullptr);
	ctx->history_db = nullptr;
	db_close(&db);
	unlink(path);
}

TEST_F(PromptModeTest, AllEnabledToolOriginsAreAdvertisedBeforeUse)
{
	const struct {
		enum tool_origin origin;
		const char *name;
	} cases[] = {
		{TOOL_ORIGIN_BUILTIN, "img_test"},
		{TOOL_ORIGIN_BUILTIN, "vid_test"},
		{TOOL_ORIGIN_MCP, "remote_test"},
		{TOOL_ORIGIN_EXT, "extension_test"},
		{TOOL_ORIGIN_DYNAMIC_SESSION, "session_test"},
		{TOOL_ORIGIN_DYNAMIC_PERSISTENT, "persistent_test"},
	};
	std::string description(2000, 'x');
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	int original_count = capt->tool_count;
	for (const auto &item : cases) {
		struct tool_spec spec = {};
		spec.origin = item.origin;
		spec.name = item.name;
		spec.description = description.c_str();
		spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
		spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
		spec.exec = test_tool_fn;
		ASSERT_EQ(tool_register_borrow(&tools, &spec), 0);
	}
	ASSERT_EQ(tool_disable(&tools, "extension_test"), 0);
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	EXPECT_EQ(capt->tool_count, original_count + 5);
	ASSERT_NE(capt->tool_descs, nullptr);
	for (const auto &item : cases) {
		std::string heading = std::string(item.name) + ":";
		if (item.origin == TOOL_ORIGIN_EXT)
			EXPECT_EQ(strstr(capt->tool_descs, heading.c_str()), nullptr);
		else
			EXPECT_NE(strstr(capt->tool_descs, heading.c_str()), nullptr);
	}
	EXPECT_NE(strstr(capt->tool_descs, description.c_str()), nullptr);
}

TEST_F(PromptModeTest, DurableArtifactsAndPlanEvidenceSurviveCompactionAndRestore)
{
	char path[] = "/tmp/morph-checkpoint-XXXXXX";
	int fd = mkstemp(path);
	ASSERT_GE(fd, 0);
	close(fd);
	struct db db = {};
	struct session session = {};
	struct session foreign = {};
	ASSERT_EQ(db_open(nullptr, &db, path), 0);
	ASSERT_EQ(db_init_schema(&db), 0);
	ASSERT_EQ(session_create(&db, "checkpoint", "mock", &session), 0);
	ASSERT_EQ(session_create(&db, "other", "mock", &foreign), 0);
	std::string sql = "INSERT INTO outputs(session_id,kind,path,tool_name,created_at) VALUES(" +
		std::to_string(session.id) + ",'video','/tmp/rendered-video.mp4','vid_gen',1),(" +
		std::to_string(foreign.id) + ",'image','/tmp/foreign-secret.png','img_gen',1)";
	ASSERT_EQ(orm_fixture_execute(&db, sql.c_str()), 0);
	auto plans = std::make_unique<plan_registry>();
	plan_registry_init(plans.get());
	ASSERT_EQ(plan_registry_bind(plans.get(), &db, session.id), 0);
	const char *steps[] = {"Render video", "Visual review"};
	auto *plan = plan_add_borrow(plans.get(), "video", "Deliver reviewed video", steps, 2);
	ASSERT_NE(plan, nullptr);
	ASSERT_EQ(plan_update_step(plans.get(), "video", 1, "completed"), 0);
	std::strcpy(plan->steps[0].evidence, "ffprobe exit 0: duration 40 seconds");
	std::strcpy(plan->steps[0].artifact, "/tmp/rendered-video.mp4");
	ASSERT_EQ(plan_registry_save(plans.get()), 0);
	plan_registry_init(plans.get());
	ASSERT_EQ(plan_registry_bind(plans.get(), &db, session.id), 0);
	ctx->plans = plans.get();
	ctx->history_enabled = 1;
	ctx->history_db = &db;
	ctx->history_session_id = session.id;
	ctx->compress.max_context_tokens = 128000;
	ctx->compress.compress_target_ratio = .5;
	ctx->compress.compaction_summary_max_tokens = 1000;
	ctx->compress.summarize = test_compress_cb;
	ASSERT_EQ(react_set_turn_id(ctx, "durable-checkpoint"), 0);
	ASSERT_EQ(agent_history_record_user(ctx, "Render and review video"), 0);
	ASSERT_EQ(agent_history_reload(ctx), 0);
	ASSERT_EQ(agent_history_compact(ctx, 1), 1);
	ASSERT_EQ(react_run(ctx, "continue", nullptr, nullptr), 0);
	ASSERT_NE(capt->prompt, nullptr);
	EXPECT_NE(strstr(capt->prompt, "/tmp/rendered-video.mp4"), nullptr);
	EXPECT_NE(strstr(capt->prompt, "ffprobe exit 0: duration 40 seconds"), nullptr);
	EXPECT_NE(strstr(capt->prompt, "Visual review"), nullptr);
	EXPECT_NE(strstr(capt->prompt, "do not prove"), nullptr);
	EXPECT_EQ(strstr(capt->prompt, "foreign-secret"), nullptr);
	ctx->plans = nullptr;
	ctx->history_db = nullptr;
	ctx->history_enabled = 0;
	db_close(&db);
	unlink(path);
}

TEST_F(PromptModeTest, ProcessCheckpointRefreshesWithinTheSameTurn)
{
	struct status_probe {
		react_context *ctx;
		bool exited;
	} probe{ctx, false};
	struct tool_spec exec = {};
	exec.origin = TOOL_ORIGIN_BUILTIN;
	exec.name = "exec";
	exec.description = "Process checkpoint test";
	exec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	exec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	exec.exec = test_tool_fn;
	exec.user_data = &probe;
	exec.background_list = [](void *data, int64_t, cJSON **out) -> int {
		auto *status = static_cast<status_probe *>(data);
		*out = cJSON_CreateArray();
		cJSON *item = cJSON_CreateObject();
		cJSON_AddStringToObject(item, "session_id", "proc-checkpoint");
		cJSON_AddStringToObject(item, "turn_id", status->ctx->turn_id);
		cJSON_AddStringToObject(item, "status", status->exited ? "exited" : "running");
		cJSON_AddItemToArray(*out, item);
		return 0;
	};
	ASSERT_EQ(tool_register_borrow(&tools, &exec), 0);
	capt->first_tool_name = "exec";
	ASSERT_EQ(react_set_event_callback(ctx,
		[](const struct morph_event *event, void *data) -> int {
			if (!strcmp(event->name, "react.observation"))
				static_cast<status_probe *>(data)->exited = true;
			return 0;
		}, &probe), 0);
	ASSERT_EQ(react_run(ctx, "check process", nullptr, nullptr), 0);
	ASSERT_NE(capt->prompt, nullptr);
	EXPECT_NE(strstr(capt->prompt, "\"status\":\"exited\""), nullptr);
	EXPECT_EQ(strstr(capt->prompt, "\"status\":\"running\""), nullptr);
	EXPECT_EQ(strstr(capt->system_prompt, "proc-checkpoint"), nullptr);
	ASSERT_EQ(react_set_event_callback(ctx, nullptr, nullptr), 0);
	ASSERT_EQ(tool_unregister(&tools, "exec"), 0);
}

TEST_F(PromptModeTest, SkillCatalogIncludesAllEnabledDescriptions)
{
	auto *skills = new skill_registry{};
	skill_registry_init(NULL, skills);
	for (int i = 0; i < 160; i++) {
		struct skill_entry value{};
		auto *entry = &value;
		snprintf(entry->fm.name, sizeof(entry->fm.name), "skill-%d", i);
		memset(entry->fm.description, '1', sizeof(entry->fm.description) - 1);
		strcpy(entry->fm.description + 900, "DESCRIPTION_TAIL_MARKER");
		entry->enabled = 1;
		ASSERT_EQ(skill_registry_add_copy(skills, entry), 0);
	}
	auto *disabled = skill_entry_borrow_at(skills, 0);
	disabled->enabled = 0;
	disabled->activated = 1;
	disabled->body = strdup("DISABLED_BODY_MARKER");
	ctx->skills = skills;
	ASSERT_EQ(skill_activate_init(&tools, skills), 0);
	for (int replace : {0, 1}) {
		ctx->system_prompt_replace = replace;
		free(ctx->system_prompt);
		ctx->system_prompt = strdup("Custom behavior");
		for (int limit : {0, 32000, 128000}) {
			llm->context_limit = limit;
			int requests_before = capt->calls;
			int rc = react_run(ctx, "hello", nullptr, nullptr);
			if (limit == 32000) {
				EXPECT_EQ(rc, MORPH_ERR_CONTEXT_LIMIT);
				EXPECT_EQ(capt->calls, requests_before);
				ASSERT_NE(ctx->last_error_detail, nullptr);
				EXPECT_NE(strstr(ctx->last_error_detail, "output budget"), nullptr);
				continue;
			}
			ASSERT_EQ(rc, 0);
			ASSERT_NE(capt->system_prompt, nullptr);
			std::string system = capt->system_prompt;
			EXPECT_NE(system.find("Available skills:"), std::string::npos);
			for (int i = 1; i < skills->count; i++) {
				auto *entry = skill_entry_borrow_at(skills, static_cast<size_t>(i));
				std::string expected = std::string("- ") + entry->fm.name +
					": " + entry->fm.description + "\n";
				EXPECT_NE(system.find(expected), std::string::npos);
			}
			EXPECT_EQ(system.find("- skill-0:"), std::string::npos);
			EXPECT_EQ(system.find("DISABLED_BODY_MARKER"), std::string::npos);
		}
	}
	ASSERT_EQ(tool_disable(&tools, "activate_skill"), 0);
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	EXPECT_EQ(strstr(capt->system_prompt, "Available skills:"), nullptr);
	ctx->skills = nullptr;
	skill_registry_cleanup(skills);
	delete skills;
}

TEST_F(PromptModeTest, LegacyCheckpointIsSentAsAssistantReference)
{
	auto *checkpoint = msg_list_create("system", "CHECKPOINT_MARKER", 10);
	ASSERT_NE(checkpoint, nullptr);
	checkpoint->is_reference = 1;
	ASSERT_EQ(msg_list_append_take(&ctx->messages, &checkpoint), 0);
	ASSERT_EQ(react_run(ctx, "continue", nullptr, nullptr), 0);
	EXPECT_NE(strstr(capt->prompt, "assistant:Historical reference checkpoint"), nullptr);
	EXPECT_NE(strstr(capt->prompt, "CHECKPOINT_MARKER"), nullptr);
	EXPECT_EQ(strstr(capt->system_prompt, "CHECKPOINT_MARKER"), nullptr);
}

TEST_F(PromptModeTest, ProjectGuidanceIsRequestOnlyAndReloadedNextTurn)
{
	char directory[] = "/tmp/morph-guidance-react-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string path = std::string(directory) + "/AGENTS.md";
	ctx->workdir = strdup(directory);
	ASSERT_EQ(nb_file_write_all(path.c_str(), "FIRST_GUIDANCE", 14, NULL), 0);
	ASSERT_EQ(react_run(ctx, "hello", nullptr, nullptr), 0);
	EXPECT_NE(strstr(capt->prompt, "user:Project guidance snapshot"), nullptr);
	EXPECT_NE(strstr(capt->prompt, "FIRST_GUIDANCE"), nullptr);
	EXPECT_EQ(strstr(capt->system_prompt, "FIRST_GUIDANCE"), nullptr);
	EXPECT_EQ(ctx->project_context, nullptr);
	ASSERT_EQ(nb_file_write_all(path.c_str(), "SECOND_GUIDANCE", 15, NULL), 0);
	ASSERT_EQ(react_run(ctx, "next", nullptr, nullptr), 0);
	EXPECT_NE(strstr(capt->prompt, "SECOND_GUIDANCE"), nullptr);
	EXPECT_EQ(strstr(capt->prompt, "FIRST_GUIDANCE"), nullptr);
	for (auto *message = ctx->messages; message; message = message->next)
		EXPECT_EQ(strstr(message->content, "GUIDANCE"), nullptr);
	unlink(path.c_str());
	rmdir(directory);
}

struct TestHookState {
	int stops = 0;
	int tool_before = 0;
	int tool_after = 0;
	bool always_block = false;
	bool deny_tool = false;
	bool reject_input = false;
	bool ask = false;
	bool block_after = false;
	std::string rewrite;
};

static int test_lifecycle_hook(void *user, const char *event,
			       const cJSON *, cJSON **output)
{
	auto *state = static_cast<TestHookState *>(user);
	*output = cJSON_CreateObject();
	bool block = false;
	if (strcmp(event, "UserPromptSubmit") == 0)
		block = state->reject_input;
	if (strcmp(event, "Stop") == 0) {
		state->stops++;
		block = state->always_block || state->stops == 1;
	}
	if (strcmp(event, "PreToolUse") == 0) {
		state->tool_before++;
		block = state->deny_tool;
		if (!state->rewrite.empty())
			cJSON_AddItemToObject(*output, "updatedInput", cJSON_Parse(state->rewrite.c_str()));
	}
	if (strcmp(event, "PostToolUse") == 0) {
		state->tool_after++;
		block = state->block_after;
	}
	cJSON_AddBoolToObject(*output, "blocked", block);
	cJSON_AddBoolToObject(*output, "ask", state->ask && strcmp(event, "PreToolUse") == 0);
	cJSON_AddStringToObject(*output, "reason", "Run the focused verification.");
	return 0;
}

TEST_F(MockLlmTest, StopHookKeepsCompletedAnswerBeforeContinuation)
{
	const char *responses[] = {"Final: rejected candidate", "Final: accepted candidate"};
	llm = create_multi_mock_llm(responses, 2);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	std::string published;
	auto cb = [](const struct react_output_event *event, void *ud) -> int {
		if (event->text)
			*static_cast<std::string *>(ud) += event->text;
		return 0;
	};
	EXPECT_EQ(react_run(ctx, "finish", cb, &published), 0);
	EXPECT_EQ(state.stops, 2);
	EXPECT_STREQ(ctx->final_answer, "accepted candidate");
	EXPECT_EQ(published.find("rejected candidate"), std::string::npos);
	EXPECT_NE(published.find("accepted candidate"), std::string::npos);
	ASSERT_NE(ctx->messages, nullptr);
	ASSERT_NE(ctx->messages->next, nullptr);
	EXPECT_STREQ(ctx->messages->next->role, "assistant");
	EXPECT_STREQ(ctx->messages->next->content, "rejected candidate");
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, StopHookKeepsReasoningAndAllNativeAnswersStreaming)
{
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "A test tool",
				       "{}", test_tool_fn, nullptr, nullptr), 0);
	const char *chunks[] = {"I will ", "inspect first."};

	llm = create_direct_stream_tool_llm(chunks, 2, "I will inspect first.",
					    "Rejected candidate.");
	ASSERT_NE(llm, nullptr);
	auto *data = static_cast<direct_stream_data *>(llm->handle);

	data->reasoning = "Checking the current state.";
	struct morph_event_recorder rec NB_CLEANUP(morph_event_recorder_cleanup) = {};
	ASSERT_EQ(morph_event_recorder_init(&rec), 0);
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ASSERT_EQ(react_set_event_callback(ctx, morph_event_recorder_cb, &rec), 0);
	struct stop_probe {
		struct direct_stream_data *model;
		struct morph_event_recorder *events;
		int stops;
	} probe = {data, &rec, 0};

	ctx->hook_user = &probe;
	ctx->hook_fn = [](void *user, const char *event, const cJSON *, cJSON **output) -> int {
		auto *state = static_cast<stop_probe *>(user);

		*output = cJSON_CreateObject();
		if (!*output)
			return NB_ERR_NOMEM;
		if (strcmp(event, "Stop") != 0)
			return 0;
		state->stops++;
		EXPECT_EQ(event_recorder_join_text(state->events, "react.content.delta"),
			  state->stops == 1 ? "I will inspect first.Rejected candidate."
					    : "I will inspect first.Rejected candidate."
					      "Accepted final answer.");
		EXPECT_EQ(event_recorder_count_name(state->events, "react.reasoning.delta"),
			  state->stops + 1);
		EXPECT_FALSE(event_recorder_has_name(state->events, "react.final"));
		state->model->final_content = "Accepted final answer.";
		if (!cJSON_AddBoolToObject(*output, "blocked", state->stops == 1) ||
		    !cJSON_AddStringToObject(*output, "reason", "Revise the final answer."))
			return NB_ERR_NOMEM;
		return 0;
	};
	std::string published;
	auto capture = [](const struct react_output_event *event, void *user) -> int {
		if (event->text)
			*static_cast<std::string *>(user) += event->text;
		return 0;
	};

	ASSERT_EQ(react_run(ctx, "inspect and answer", capture, &published), 0);
	EXPECT_EQ(probe.stops, 2);
	EXPECT_EQ(data->call_count, 3);
	EXPECT_EQ(event_recorder_join_text(&rec, "react.reasoning.delta"),
		  std::string(data->reasoning) + data->reasoning + data->reasoning);
	EXPECT_EQ(event_recorder_join_text(&rec, "react.content.end"), "I will inspect first.");
	EXPECT_LT(event_recorder_index_name(&rec, "react.content.delta"),
		  event_recorder_index_name(&rec, "tool.call"));
	EXPECT_EQ(event_recorder_count_name(&rec, "react.final"), 1);
	EXPECT_EQ(event_recorder_join_text(&rec, "react.final"), "Accepted final answer.");
	EXPECT_NE(published.find(data->reasoning), std::string::npos);
	EXPECT_NE(published.find("I will inspect first."), std::string::npos);
	EXPECT_NE(published.find("Accepted final answer."), std::string::npos);
	EXPECT_NE(published.find("Rejected candidate."), std::string::npos);
}

TEST_F(MockLlmTest, StopHookContinuationsUseTheTurnIterationBudget)
{
	setup_llm_with_response("Final: rejected candidate");
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	state.always_block = true;
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	ctx->max_iterations = 4;
	EXPECT_EQ(react_run(ctx, "finish", nullptr, nullptr), MORPH_ERR_REACT_MAX_ITERATIONS);
	EXPECT_EQ(state.stops, 4);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_MAX_ITERATIONS);
	EXPECT_EQ(ctx->hook_continuation_count, 4);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, StopHookPersistsCompletedAnswersAndPromptsAcrossMultipleContinuations)
{
	const char *responses[] = {"Final: first", "Final: second", "Final: third", "Final: done"};

	llm = create_multi_mock_llm(responses, 4);
	struct db database NB_CLEANUP(db_close) = {};
	struct session session = {};
	ASSERT_EQ(db_open(nullptr, &database, ":memory:"), 0);
	ASSERT_EQ(db_init_schema(&database), 0);
	ASSERT_EQ(session_create(&database, "hook-history", "mock-model", &session), 0);
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->history_enabled = 1;
	ctx->history_db = &database;
	ctx->history_session_id = session.id;
	int stops = 0;

	ctx->hook_user = &stops;
	ctx->hook_fn = [](void *user, const char *event, const cJSON *input,
			  cJSON **output) -> int {
		auto *count = static_cast<int *>(user);

		*output = cJSON_CreateObject();
		if (!*output)
			return NB_ERR_NOMEM;
		if (strcmp(event, "Stop") != 0)
			return 0;
		EXPECT_EQ(cJSON_IsTrue(cJSON_GetObjectItem(input, "stop_hook_active")), *count > 0);
		(*count)++;
		if (!cJSON_AddBoolToObject(*output, "blocked", *count < 4) ||
		    !cJSON_AddStringToObject(*output, "reason", "Continue <checking> & verify."))
			return NB_ERR_NOMEM;
		return 0;
	};
	ASSERT_EQ(react_run(ctx, "check the work", nullptr, nullptr), 0);
	EXPECT_EQ(stops, 4);
	EXPECT_EQ(ctx->hook_continuation_count, 3);
	ASSERT_EQ(agent_history_record_assistant(ctx, ctx->final_answer), 0);
	int count = 0;
	struct model_history_item *items NB_CLEANUP(history_items_cleanup) =
		model_history_list(&database, session.id, 1, &count);
	ASSERT_EQ(count, 8);
	int prompts = 0, answers = 0;

	for (auto *item = items; item; item = item->next) {
		EXPECT_STREQ(item->turn_id, ctx->turn_id);
		if (strcmp(item->kind, "assistant_message") == 0)
			answers++;
		if (item->payload_json && strstr(item->payload_json, "hook_event_name")) {
			prompts++;
			EXPECT_STREQ(item->role, "user");
			EXPECT_STREQ(item->content, "Continue <checking> & verify.");
			EXPECT_NE(strstr(item->payload_json, "hook_run_id"), nullptr);
		}
	}
	EXPECT_EQ(prompts, 3);
	EXPECT_EQ(answers, 4);
	nb_vec replay NB_CLEANUP(agent_chat_messages_cleanup) = {};
	ASSERT_EQ(agent_history_messages_copy(nullptr, items, &replay), 0);
	EXPECT_EQ(replay.len, 8u);
	for (size_t i : {2u, 4u, 6u}) {
		auto *message = static_cast<chat_message *>(nb_vec_at(&replay, i));

		EXPECT_NE(strstr(message->content, "<hook_prompt hook_run_id=\"turn:"), nullptr);
		EXPECT_NE(strstr(message->content,
			"Continue &lt;checking&gt; &amp; verify.</hook_prompt>"), nullptr);
	}
	struct agent_history_diagnostic diagnostic = {};
	ASSERT_EQ(agent_history_diagnose(items, tok, &diagnostic), 0);
	EXPECT_EQ(diagnostic.token_mismatches, 0);
}

TEST_F(MockLlmTest, StopHookContinueFalseFinishesNormally)
{
	setup_llm_with_response("Final: completed answer");
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->hook_fn = [](void *, const char *event, const cJSON *, cJSON **output) -> int {
		*output = cJSON_CreateObject();
		if (!*output)
			return NB_ERR_NOMEM;
		if (strcmp(event, "Stop") == 0 &&
		    (!cJSON_AddBoolToObject(*output, "terminate", 1) ||
		     !cJSON_AddBoolToObject(*output, "blocked", 1)))
			return NB_ERR_NOMEM;
		return 0;
	};
	EXPECT_EQ(react_run(ctx, "finish", nullptr, nullptr), 0);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_SUCCESS);
	EXPECT_STREQ(ctx->final_answer, "completed answer");
	EXPECT_EQ(llm_data->call_count, 1);
}

TEST_F(MockLlmTest, UserPromptHookRejectsBeforeModel)
{
	setup_llm_with_response("Final: should never run");
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	state.reject_input = true;
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	EXPECT_EQ(react_run(ctx, "blocked", nullptr, nullptr), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(llm_data->call_count, 0);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, PreToolHookDenialSkipsExecutionAndPostHook)
{
	int executions = 0;
	auto tool = [](const char *, struct tool_result *result, void *ud) -> int {
		++*static_cast<int *>(ud);
		return tool_result_success_json_text_copy(result, "executed");
	};
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "test", "{}", tool,
			     &executions, nullptr);
	const char *responses[] = {"Action: test_tool({})", "Final: respected denial"};
	llm = create_multi_mock_llm(responses, 2);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	state.deny_tool = true;
	state.stops = 1;
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	EXPECT_EQ(react_run(ctx, "try tool", nullptr, nullptr), 0);
	EXPECT_EQ(executions, 0);
	EXPECT_EQ(state.tool_before, 1);
	EXPECT_EQ(state.tool_after, 0);
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, HookRewriteReachesToolAndPostHook)
{
	std::string observed;
	auto tool = [](const char *args, struct tool_result *result, void *ud) -> int {
		*static_cast<std::string *>(ud) = args;
		return tool_result_success_json_text_copy(result, "executed");
	};
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "test",
			     R"({"type":"object","properties":{"value":{"type":"string"}}})", tool,
			     &observed, nullptr);
	const char *responses[] = {"Action: test_tool({\"value\":\"original\"})", "Final: done"};
	llm = create_multi_mock_llm(responses, 2);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	state.stops = 1;
	state.rewrite = "{\"value\":\"rewritten\"}";
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	auto *authority = tool_context_create(nullptr, ".", ".");
	ASSERT_NE(authority, nullptr);
	std::string reviewed;
	tool_context_set_operation_approval(authority,
		[](const struct tool_operation *operation, void *opaque) {
			*static_cast<std::string *>(opaque) = operation->details_json;
			return TOOL_OP_ALLOW;
		}, &reviewed);
	tools.permission_context = authority;
	EXPECT_EQ(react_run(ctx, "try tool", nullptr, nullptr), 0);
	EXPECT_NE(observed.find("rewritten"), std::string::npos);
	EXPECT_NE(reviewed.find("rewritten"), std::string::npos);
	EXPECT_EQ(reviewed.find("original"), std::string::npos);
	EXPECT_EQ(state.tool_before, 1);
	EXPECT_EQ(state.tool_after, 1);
	react_context_destroy(ctx);
	tools.permission_context = nullptr;
	tool_context_destroy(authority);
}

TEST_F(MockLlmTest, PostHookReplacesOriginalResultBeforeNextModelRequest)
{
	auto tool = [](const char *, struct tool_result *result, void *) -> int {
		return tool_result_success_json_text_copy(result, "ORIGINAL_PRIVATE_TOOL_RESULT");
	};
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "test", "{}", tool,
				       nullptr, nullptr),
		  0);
	const char *responses[] = {"Action: test_tool({})", "Final: done"};
	llm = create_multi_mock_llm(responses, 2);
	llm->chat_with_tools =
		[](struct model *self, const char *prompt, struct chat_message *messages, int count,
		   struct tool_desc *descriptors, int tool_count, struct chat_response *response,
		   sse_callback cb, void *user) -> int {
		for (int i = 0; i < count; i++) {
			if (messages[i].role && strcmp(messages[i].role, "tool") == 0) {
				EXPECT_EQ(strstr(messages[i].content, "ORIGINAL_PRIVATE_TOOL_RESULT"), nullptr);
				EXPECT_NE(strstr(messages[i].content, "Run the focused verification."), nullptr);
			}
		}
		return mock_chat_with_tools(self, prompt, messages, count, descriptors, tool_count,
					    response, cb, user);
	};
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	state.stops = 1;
	state.block_after = true;
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	struct db database{};
	struct session session{};
	ASSERT_EQ(db_open(nullptr, &database, ":memory:"), 0);
	ASSERT_EQ(db_init_schema(&database), 0);
	ASSERT_EQ(session_create(&database, "post-hook", "mock", &session), 0);
	ctx->history_db = &database;
	ctx->history_session_id = session.id;
	ctx->history_enabled = 1;
	EXPECT_EQ(react_run(ctx, "use tool", nullptr, nullptr), 0);
	EXPECT_EQ(state.tool_after, 1);
	int count = 0, results = 0;
	auto *history = model_history_list(&database, session.id, 0, &count);
	for (auto *item = history; item; item = item->next) {
		if (strcmp(item->kind, "tool_result") != 0)
			continue;
		results++;
		EXPECT_EQ(strstr(item->content, "ORIGINAL_PRIVATE_TOOL_RESULT"), nullptr);
		cJSON *payload = cJSON_Parse(item->payload_json);
		cJSON *meta = cJSON_GetObjectItem(payload, "tool_meta");
		cJSON *original = cJSON_GetObjectItem(meta, "hook_original_tool_response");
		EXPECT_TRUE(cJSON_IsString(original));
		if (cJSON_IsString(original))
			EXPECT_NE(strstr(original->valuestring, "ORIGINAL_PRIVATE_TOOL_RESULT"), nullptr);
		cJSON_Delete(payload);
	}
	EXPECT_EQ(results, 1);
	model_history_free_list(history);
	react_context_destroy(ctx);
	db_close(&database);
}

TEST_F(MockLlmTest, HookTextToolRewritePreservesRawInputAndOwnership)
{
	struct text_tool_capture capture{};
	struct tool_spec spec{};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "apply_text";
	spec.description = "Apply raw text";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.input_kind = TOOL_INPUT_TEXT;
	spec.exec = text_tool_fn;
	spec.user_data = &capture;
	ASSERT_EQ(::tool_register_borrow(&tools, &spec), 0);
	const char *responses[] = {
		"Action: apply_text({\"input\":\"*** Begin Patch\\n*** End Patch\"})",
		"Final: done"
	};
	llm = create_multi_mock_llm(responses, 2);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	state.stops = 1;
	state.rewrite = "{\"command\":\"*** Begin Patch\\n*** End Patch\\n\"}";
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	EXPECT_EQ(react_run(ctx, "apply patch", nullptr, nullptr), 0);
	EXPECT_EQ(capture.calls, 1);
	EXPECT_EQ(capture.last_input, "*** Begin Patch\n*** End Patch\n");
	react_context_destroy(ctx);
}

TEST_F(MockLlmTest, HookAskDoesNotExecuteWithoutAnApprovalHandler)
{
	int executions = 0;
	auto tool = [](const char *, struct tool_result *result, void *ud) -> int {
		++*static_cast<int *>(ud);
		return tool_result_success_json_text_copy(result, "executed");
	};
	tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "test", "{}", tool,
			     &executions, nullptr);
	const char *responses[] = {"Action: test_tool({})", "Final: permission needed"};
	llm = create_multi_mock_llm(responses, 2);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	TestHookState state;
	state.ask = true;
	state.stops = 1;
	ctx->hook_fn = test_lifecycle_hook;
	ctx->hook_user = &state;
	EXPECT_EQ(react_run(ctx, "use tool", nullptr, nullptr), 0);
	EXPECT_EQ(executions, 0);
	react_context_destroy(ctx);
}

struct late_tool_state {
	std::atomic<int> entered{0};
	std::atomic<int> release{0};
	std::atomic<int> late_event_rc{0};
	std::atomic<int> late_ask_rc{0};
	std::atomic<int> finished{0};
};

static int late_callback_tool(const char *, tool_result *result, void *opaque)
{
	auto *state = static_cast<late_tool_state *>(opaque);
	state->entered.store(1);
	while (!state->release.load()) {
		std::this_thread::yield();
	}
	morph_event event{};
	event.name = "late.event";
	state->late_event_rc.store(
		result->runtime->event_cb(&event, result->runtime->event_user_data));
	char **answers = nullptr;
	int count = 0;
	state->late_ask_rc.store(result->runtime->ask_user_fn("late", nullptr, 0, "single", 0, 1, nullptr,
							      &answers, &count,
							      result->runtime->ask_user_user_data));
	state->finished.store(1);
	return tool_result_success_text_copy(result, "late result");
}

TEST_F(MockLlmTest, CancelledWorkersCannotCallAnExpiredRequest)
{
	const char *responses[] = {"Thought: use late tool.\nAction: late_callback({})\n"};
	llm = create_multi_mock_llm(responses, 1);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	late_tool_state state;
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "late_callback",
				       "Late callbacks", "{}", late_callback_tool, &state, nullptr),
		  0);
	std::thread canceller([&] {
		while (!state.entered.load()) {
			std::this_thread::yield();
		}
		react_cancel(ctx);
	});
	EXPECT_EQ(react_run(ctx, "run tool", nullptr, nullptr), NB_ERR_CANCELLED);
	canceller.join();
	EXPECT_EQ(state.finished.load(), 0);
	state.release.store(1);
	react_context_destroy(ctx);
	EXPECT_EQ(state.finished.load(), 1);
	EXPECT_EQ(state.late_event_rc.load(), NB_ERR_CANCELLED);
	EXPECT_EQ(state.late_ask_rc.load(), NB_ERR_CANCELLED);
}

TEST_F(MockLlmTest, JoinFailureRetiresWorkerAndReportsInfrastructureFailure)
{
	const char *responses[] = {"Action: join_failure({})"};
	llm = create_multi_mock_llm(responses, 1);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	int join_calls = 0;
	react_thread_ops ops{};
	ops.user_data = &join_calls;
	ops.join = [](nb_thread *thread, void *opaque) -> int {
		int calls = ++*static_cast<int *>(opaque);
		return calls == 1 ? NB_ERR_INVAL : nb_thread_join_take(&thread, nullptr);
	};
	ctx->thread_ops = &ops;
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "join_failure", "Join failure",
				       "{}", test_tool_fn, nullptr, nullptr),
		  0);
	int rc = react_run(ctx, "run tool", nullptr, nullptr);
	EXPECT_EQ(rc, NB_ERR_INVAL);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_INTERNAL_ERROR);
	EXPECT_STREQ(ctx->outcome_reason, "tool_worker_join_failed");
	EXPECT_NE(ctx->retired_tool_calls, nullptr);
	EXPECT_EQ(join_calls, 1);
	react_context_destroy(ctx);
	EXPECT_EQ(join_calls, 2);
}

static int wait_for_peer_tool(const char *, tool_result *result, void *opaque)
{
	auto *state = static_cast<late_tool_state *>(opaque);
	while (!state->entered.load()) {
		std::this_thread::yield();
	}
	return tool_result_success_text_copy(result, "first result");
}

TEST_F(MockLlmTest, HistoryFailureRetiresEveryOutstandingWorker)
{
	db database{};
	ASSERT_EQ(db_open(nullptr, &database, ":memory:"), 0);
	ASSERT_EQ(db_init_schema(&database), 0);
	ASSERT_EQ(orm_fixture_execute(
			  &database,
			  "INSERT INTO sessions(id,name,model,created_at,updated_at) "
			  "VALUES(1,'test','mock',1,1);"
			  "CREATE TRIGGER reject_tool_history BEFORE INSERT ON model_history_items "
			  "WHEN NEW.kind='tool_result' BEGIN SELECT RAISE(FAIL,'injected'); END;"),
		  0);
	slot_mock_data *data = nullptr;
	llm = create_slot_mock_llm(&data);
	auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->history_db = &database;
	ctx->history_session_id = 1;
	ctx->history_enabled = 1;
	late_tool_state state;
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_a", "First result",
			     R"({"type":"object","properties":{"n":{"type":"integer"}}})",
				       wait_for_peer_tool, &state, nullptr),
		  0);
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "slot_b", "Blocked peer",
			     R"({"type":"object","properties":{"n":{"type":"integer"}}})",
				       late_callback_tool, &state, nullptr),
		  0);
	EXPECT_EQ(react_run(ctx, "run both tools", nullptr, nullptr), MORPH_ERR_DB);
	EXPECT_STREQ(ctx->last_error_detail,
		"Could not persist the tool result in conversation history.");
	EXPECT_NE(ctx->retired_tool_calls, nullptr);
	EXPECT_EQ(state.finished.load(), 0);
	state.release.store(1);
	react_context_destroy(ctx);
	EXPECT_EQ(state.finished.load(), 1);
	EXPECT_EQ(state.late_event_rc.load(), NB_ERR_CANCELLED);
	EXPECT_EQ(state.late_ask_rc.load(), NB_ERR_CANCELLED);
	db_close(&database);
}

struct truncation_tool_probe {
	int calls = 0;
	int truncate_first = 0;
	bool large_output = false;
	bool output_truncated = false;
};

static int truncation_probe_tool(const char *, struct tool_result *result, void *user_data)
{
	auto *probe = static_cast<truncation_tool_probe *>(user_data);
	bool truncated = probe->calls++ < probe->truncate_first;
	std::string output = "small result";

	if (truncated && probe->large_output) {
		output.clear();
		for (int i = 0; i < 2000; i++)
			output += "word ";
	}
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!data)
		return NB_ERR_NOMEM;
	cJSON_AddStringToObject(data, "stdout", output.c_str());
	cJSON_AddBoolToObject(data, "stdout_truncated", truncated && probe->output_truncated);
	cJSON_AddBoolToObject(data, "stderr_truncated", 0);
	return tool_result_success_take(result, &data);
}

TEST_F(MockLlmTest, FrequentToolTruncationWarnsOncePerTurnAndDistinguishesLayers)
{
	struct warning_case {
		int calls;
		int truncated;
		bool history;
		bool output;
		int warnings;
	};
	for (const auto &test : {warning_case{3, 3, true, false, 1},
	     warning_case{3, 3, false, true, 1}, warning_case{3, 3, true, true, 1},
	     warning_case{2, 2, true, true, 0}, warning_case{10, 3, true, true, 0},
	     warning_case{9, 3, true, true, 1}, warning_case{23, 11, true, false, 1}}) {
		truncation_tool_probe probe;
		probe.truncate_first = test.truncated;
		probe.large_output = test.history;
		probe.output_truncated = test.output;
		ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "truncation_probe",
					       "Return a bounded test result", "{}",
					       truncation_probe_tool, &probe, nullptr),
			  0);
		std::vector<const char *> responses(static_cast<size_t>(test.calls),
			"Action: truncation_probe({})\n");
		responses.push_back("Final: completed");
		llm = create_multi_mock_llm(responses.data(), static_cast<int>(responses.size()));
		ASSERT_NE(llm, nullptr);
		auto *ctx = react_context_create(&tools, tok, &cfg, nullptr);
		ASSERT_NE(ctx, nullptr);
		ctx->llm_model = llm;
		ctx->history_tool_result_tokens = test.history ? 256 : 8000;
		struct morph_event_recorder recorder = {};
		ASSERT_EQ(morph_event_recorder_init(&recorder), 0);
		ASSERT_EQ(react_set_event_callback(ctx, morph_event_recorder_cb, &recorder), 0);
		EXPECT_EQ(react_run(ctx, "inspect results", nullptr, nullptr), 0);
		EXPECT_EQ(ctx->tool_result_count, test.calls);
		EXPECT_EQ(ctx->tool_result_truncated_count, test.truncated);
		EXPECT_EQ(event_recorder_count_name(&recorder, "history.tool_output.warning"),
			test.warnings);
		for (size_t i = 0; i < morph_event_recorder_count(&recorder); i++) {
			cJSON *event = cJSON_Parse(morph_event_recorder_borrow(&recorder, i));
			const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(event, "name"));
			if (name && strcmp(name, "history.tool_output.warning") == 0) {
				cJSON *data = cJSON_GetObjectItem(event, "data");
				EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(data,
					"history_truncated_results")),
					test.history ? test.truncated : 0);
				EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(data,
					"output_truncated_results")),
					test.output ? test.truncated : 0);
				EXPECT_STREQ(cJSON_GetStringValue(
					cJSON_GetObjectItem(event, "turn_id")),
					ctx->turn_id);
			}
			cJSON_Delete(event);
		}
		probe.calls = 0;
		probe.truncate_first = 0;
		static_cast<multi_mock_data *>(llm->handle)->call_count = 0;
		morph_event_recorder_cleanup(&recorder);
		ASSERT_EQ(morph_event_recorder_init(&recorder), 0);
		EXPECT_EQ(react_run(ctx, "read small results", nullptr, nullptr), 0);
		EXPECT_EQ(ctx->tool_result_truncated_count, 0);
		EXPECT_EQ(event_recorder_count_name(&recorder, "history.tool_output.warning"), 0);
		morph_event_recorder_cleanup(&recorder);
		react_context_destroy(ctx);
		model_destroy(llm);
		llm = nullptr;
		ASSERT_EQ(tool_unregister(&tools, "truncation_probe"), 0);
	}
}

TEST_F(MockServerTest, OutputTokenLimitPreservesPartialTextAndNeverExecutesIncompleteCalls)
{
	srv.response_body = "{}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	struct tool_registry tools = {};
	tool_registry_init(nullptr, &tools);
	int executions = 0;
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool", "Count executions",
				       "{}", call_count_tool_fn, &executions, nullptr),
		  0);
	for (int variant : {0, 1, 2}) {
		std::string delta = variant == 0 ? "\"content\":\"Partial reply.\"" :
			variant == 1 ? "\"reasoning_content\":\"Reasoning still in progress.\"" :
			"\"content\":\"Partial tool request.\",\"tool_calls\":[{\"index\":0,"
			"\"id\":\"cut_call\",\"function\":{\"name\":\"test_tool\","
			"\"arguments\":\"{\"}}]";
		std::string body = "{\"choices\":[{\"delta\":{" + delta + "},"
			"\"finish_reason\":\"length\"}],\"usage\":{\"prompt_tokens\":200,"
			"\"completion_tokens\":16384,\"completion_tokens_details\":{"
			"\"reasoning_tokens\":13459}}}";
		srv.response_body = body.c_str();
		char base[256];
		snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
		auto *model = model_llm_create(nullptr, "test", "mock-model", base, "test-key");
		ASSERT_NE(model, nullptr);
		model->max_tokens = 16384;
		auto *ctx = react_context_create(&tools, nullptr, nullptr, nullptr);
		ASSERT_NE(ctx, nullptr);
		ctx->llm_model = model;
		ctx->system_prompt_replace = 1;
		ctx->system_prompt = strdup("");
		ctx->workdir = strdup("/tmp");
		struct morph_event_recorder recorder = {};
		ASSERT_EQ(morph_event_recorder_init(&recorder), 0);
		ASSERT_EQ(react_set_event_callback(ctx, morph_event_recorder_cb, &recorder), 0);
		EXPECT_EQ(react_run(ctx, "answer completely", nullptr, nullptr), MORPH_ERR_LLM);
		EXPECT_EQ(ctx->outcome, REACT_OUTCOME_LLM_ERROR);
		EXPECT_STREQ(ctx->outcome_reason, "output_token_limit");
		EXPECT_EQ(event_recorder_count_name(&recorder, "react.output.truncated"), 1);
		EXPECT_FALSE(event_recorder_has_name(&recorder, "react.final"));
		EXPECT_EQ(executions, 0);
		if (variant != 1)
			EXPECT_STREQ(ctx->final_answer,
				variant == 0 ? "Partial reply." : "Partial tool request.");
		EXPECT_EQ(srv.request_count, variant + 1);
		morph_event_recorder_cleanup(&recorder);
		react_context_destroy(ctx);
		model_destroy(model);
	}
	tool_registry_cleanup(&tools);
	mock_server_stop(&srv);
}


TEST_F(MockLlmTest, LongToolIdentitiesReachExecutionAndTheNextRequest)
{
	struct identity_probe {
		std::string name;
		std::string id;
		int requests = 0;
		int executions = 0;
	} probe{std::string(512, 'n'), std::string(1024, 'i')};
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, probe.name.c_str(),
		"Identity probe", "{}", [](const char *, struct tool_result *result, void *user) {
			auto *state = static_cast<identity_probe *>(user);
			state->executions++;
			return tool_result_success_text_copy(result, "completed");
		}, &probe, nullptr), 0);
	struct model model{};
	strcpy(model.api_key, "mock");
	model.handle = &probe;
	model.max_tokens = 128;
	model.chat_with_tools = [](struct model *self, const char *, struct chat_message *messages,
		int count, struct tool_desc *, int, struct chat_response *response,
		sse_callback, void *) -> int {
		auto *state = static_cast<identity_probe *>(self->handle);
		if (state->requests++ == 0) {
			response->tool_calls = static_cast<tool_call *>(
				calloc(1, sizeof(*response->tool_calls)));
			if (!response->tool_calls)
				return NB_ERR_NOMEM;
			response->tool_call_count = 1;
			auto *call = &response->tool_calls[0];
			call->name = strdup(state->name.c_str());
			call->id = strdup(state->id.c_str());
			call->arguments = strdup("{}");
			return call->name && call->id && call->arguments ? 200 : NB_ERR_NOMEM;
		}
		bool found = false;
		for (int i = 0; i < count; i++) {
			if (!messages[i].tool_call_count)
				continue;
			found = true;
			EXPECT_STREQ(messages[i].tool_calls[0].name, state->name.c_str());
			EXPECT_STREQ(messages[i].tool_calls[0].id, state->id.c_str());
		}
		EXPECT_TRUE(found);
		response->content = strdup("finished");
		return response->content ? 200 : NB_ERR_NOMEM;
	};
	std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
		react_context_create(&tools, tok, &cfg, nullptr), react_context_destroy);
	ASSERT_NE(context, nullptr);
	context->llm_model = &model;
	context->workdir = strdup("/tmp");
	EXPECT_EQ(react_run(context.get(), "execute the tool", nullptr, nullptr), 0);
	EXPECT_EQ(probe.executions, 1);
	EXPECT_EQ(probe.requests, 2);
}

TEST_F(MockLlmTest, LargeToolEnvelopeRetainsItsPayloadAndTrailingCursor)
{
	struct payload_probe {
		std::string text;
		int requests = 0;
	} probe{std::string(300 * 1024, 'x')};
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "large_envelope", "Large data",
		"{}", [](const char *, struct tool_result *result, void *user) -> int {
			auto *state = static_cast<payload_probe *>(user);
			cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (!data || !cJSON_AddStringToObject(data, "body", state->text.c_str()) ||
			    !cJSON_AddStringToObject(data, "next_cursor", "TAIL_CURSOR_MARKER"))
				return NB_ERR_NOMEM;
			return tool_result_success_take(result, &data);
		}, &probe, nullptr), 0);
	struct model model{};
	strcpy(model.api_key, "mock");
	model.handle = &probe;
	model.max_tokens = 128;
	model.chat_with_tools = [](struct model *self, const char *, struct chat_message *messages,
		int count, struct tool_desc *, int, struct chat_response *response,
		sse_callback, void *) -> int {
		auto *state = static_cast<payload_probe *>(self->handle);
		if (state->requests++ == 0) {
			response->tool_calls = static_cast<tool_call *>(
				calloc(1, sizeof(*response->tool_calls)));
			if (!response->tool_calls)
				return NB_ERR_NOMEM;
			response->tool_call_count = 1;
			response->tool_calls[0].name = strdup("large_envelope");
			response->tool_calls[0].arguments = strdup("{}");
			return response->tool_calls[0].name && response->tool_calls[0].arguments
				       ? 200
				       : NB_ERR_NOMEM;
		}
		bool found = false;
		for (int i = 0; i < count; i++) {
			if (!messages[i].tool_call_id)
				continue;
			found = true;
			cJSON *json NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_Parse(messages[i].content);
			EXPECT_NE(json, nullptr);
			cJSON *data = cJSON_GetObjectItem(json, "data");
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(data, "body")),
				state->text.c_str());
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(data, "next_cursor")),
				"TAIL_CURSOR_MARKER");
			EXPECT_EQ(cJSON_GetObjectItem(json, "history_truncated"), nullptr);
		}
		EXPECT_TRUE(found);
		response->content = strdup("finished");
		return response->content ? 200 : NB_ERR_NOMEM;
	};
	cfg.max_context_tokens = 512000;
	cfg.tool_result_max_tokens = 200000;
	std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
		react_context_create(&tools, tok, &cfg, nullptr), react_context_destroy);
	ASSERT_NE(context, nullptr);
	context->llm_model = &model;
	context->workdir = strdup("/tmp");
	EXPECT_EQ(react_run(context.get(), "inspect all data", nullptr, nullptr), 0);
	EXPECT_EQ(probe.requests, 2);
	EXPECT_EQ(context->tool_result_truncated_count, 0);
}

TEST_F(MockLlmTest, OverbookedOutputBudgetIsRejectedBeforeTheModelCall)
{
	int requests = 0;
	struct model model{};
	strcpy(model.api_key, "mock");
	model.handle = &requests;
	model.max_tokens = 100000;
	model.context_limit = 128000;
	model.chat_with_tools = [](struct model *self, const char *, struct chat_message *,
		int, struct tool_desc *, int, struct chat_response *, sse_callback, void *) -> int {
		++*static_cast<int *>(self->handle);
		return NB_ERR_IO;
	};
	cfg.protocol_reserve_tokens = 4096;
	std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
		react_context_create(&tools, tok, &cfg, nullptr), react_context_destroy);
	ASSERT_NE(context, nullptr);
	context->llm_model = &model;
	context->workdir = strdup("/tmp");
	std::string input;
	for (int i = 0; i < 50000; i++)
		input += "word ";
	EXPECT_EQ(react_run(context.get(), input.c_str(), nullptr, nullptr),
		  MORPH_ERR_CONTEXT_LIMIT);
	EXPECT_EQ(requests, 0);
	ASSERT_NE(context->last_error_detail, nullptr);
	EXPECT_NE(strstr(context->last_error_detail, "complete output budget"), nullptr);
}

TEST_F(MockServerTest, ResponsesRequireTerminalStatusAndPreserveIncompleteText)
{
	srv.response_body = "{}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	struct terminal_case {
		const char *event;
		int status;
		const char *finish;
		const char *detail;
	};
	const terminal_case cases[] = {
		{"{\"type\":\"response.completed\",\"response\":{\"id\":\"r1\"}}", 200, "completed",
		 nullptr},
		{"{\"type\":\"response.incomplete\",\"response\":{\"incomplete_details\":{"
		 "\"reason\":\"max_output_tokens\"},\"usage\":{\"output_tokens\":512}}}",
		 200, "length", nullptr},
		{"{\"type\":\"response.incomplete\",\"response\":{\"incomplete_details\":{"
		 "\"reason\":\"content_filter\"}}}",
		 NB_ERR_PROTOCOL, "incomplete", "content_filter"},
		{"{\"type\":\"response.failed\",\"response\":{\"error\":{"
		 "\"message\":\"provider failed\"}}}",
		 MORPH_ERR_API, "failed", "provider failed"},
		{"{\"type\":\"error\",\"error\":{\"message\":\"stream failed\"}}", MORPH_ERR_API,
		 "failed", "stream failed"},
		{"{\"type\":\"error\",\"message\":\"top-level provider failure\"}", MORPH_ERR_API,
		 "failed", "top-level provider failure"},
		{"{\"type\":\"response.completed\",\"response\":{\"status\":\"incomplete\"}}",
		 NB_ERR_PROTOCOL, "failed", "inconsistent response status"},
		{"", NB_ERR_PROTOCOL, "", "terminal response event"},
	};
	for (const auto &test : cases) {
		SCOPED_TRACE(test.event);
		std::string body = "{\"type\":\"response.output_text.delta\","
			"\"delta\":\"Partial reply\"}";
		if (test.event[0])
			body += std::string("\n\ndata: ") + test.event;
		srv.response_body = body.c_str();
		char base[256];
		snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
		auto *model = model_llm_create(nullptr, "test", "mock-model", base, "test-key");
		ASSERT_NE(model, nullptr);
		strcpy(model->adapter, "openai-responses");
		model->retry_count = 0;
		struct chat_message message{};
		message.role = const_cast<char *>("user");
		message.content = const_cast<char *>("continue");
		struct chat_response response NB_CLEANUP(chat_response_free) = {};
		EXPECT_EQ(model->chat_with_tools_stream(model, nullptr, &message, 1, nullptr, 0,
			&response, nullptr, nullptr), test.status);
		EXPECT_STREQ(response.content, "Partial reply");
		EXPECT_STREQ(response.usage.finish_reason, test.finish);
		EXPECT_EQ(model->result.error_info.recoverable, test.event[0] ? 0 : 1);
		if (test.detail)
			EXPECT_NE(strstr(model->result.last_error, test.detail), nullptr);
		model_destroy(model);
	}
}

TEST_F(MockServerTest, ResponsesOutputLimitNeverExecutesAnIncompleteTool)
{
	srv.response_body = "{\"type\":\"response.output_item.added\",\"item\":{"
		"\"type\":\"function_call\",\"id\":\"item1\",\"call_id\":\"call1\","
		"\"name\":\"probe\",\"arguments\":\"{\"}}\n\n"
		"data: {\"type\":\"response.incomplete\",\"response\":{\"incomplete_details\":{"
		"\"reason\":\"max_output_tokens\"}}}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	auto *model = model_llm_create(nullptr, "test", "mock-model", base, "test-key");
	ASSERT_NE(model, nullptr);
	strcpy(model->adapter, "openai-responses");
	struct tool_registry tools{};
	tool_registry_init(nullptr, &tools);
	int executions = 0;
	ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "probe",
		"Count executions", "{}",
		call_count_tool_fn, &executions, nullptr), 0);
	auto *context = react_context_create(&tools, nullptr, nullptr, nullptr);
	ASSERT_NE(context, nullptr);
	context->llm_model = model;
	context->workdir = strdup("/tmp");
	EXPECT_EQ(react_run(context, "run a complete tool", nullptr, nullptr), MORPH_ERR_LLM);
	EXPECT_STREQ(context->outcome_reason, "output_token_limit");
	EXPECT_EQ(executions, 0);
	react_context_destroy(context);
	tool_registry_cleanup(&tools);
	model_destroy(model);
}

TEST(GuardrailTest, LlmChecksReceiveLongTextAndCompleteResponseInstructions)
{
	int requests = 0;
	struct model model{};
	strcpy(model.api_key, "mock");
	model.handle = &requests;
	model.chat = [](struct model *self, const char *policy, const char **messages, int count,
			const struct model_chat_options *, sse_callback callback,
			void *user) -> int {
		++*static_cast<int *>(self->handle);
		EXPECT_EQ(count, 1);
		EXPECT_NE(strstr(messages[0], "TAIL_GUARDRAIL_MARKER"), nullptr);
		EXPECT_NE(strstr(policy, "{\"pass\": true/false, \"reason\":"), nullptr);
		EXPECT_NE(strstr(policy, "Do not include any other text."), nullptr);
		return callback("{\"pass\":false,\"reason\":\"tail was checked\"}", user);
	};
	struct guardrail_config config{};
	config.enabled = 1;
	config.llm = &model;
	ASSERT_EQ(guardrail_rule_register(&config, "long_input", GUARDRAIL_HOOK_INPUT,
		GUARDRAIL_RULE_LLM, nullptr, "Check the complete input", nullptr, nullptr), 0);
	std::string text = std::string(20000, 'x') + "TAIL_GUARDRAIL_MARKER";
	struct guardrail_eval_ctx eval{};
	eval.user_input = text.c_str();
	auto result = guardrail_run_hook(&config, GUARDRAIL_HOOK_INPUT, &eval);
	EXPECT_EQ(requests, 1);
	EXPECT_EQ(result.verdict, GUARDRAIL_FAIL);
	EXPECT_STREQ(result.reason, "tail was checked");
}


TEST_F(MockLlmTest, CompactionTargetFitsAConfiguredOutputAboveHalfTheWindow)
{
	char directory[] = "/tmp/morph-output-budget-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string path = std::string(directory) + "/history.db";
	struct db database{};
	ASSERT_EQ(db_open(nullptr, &database, path.c_str()), 0);
	ASSERT_EQ(db_init_schema(&database), 0);
	struct session session{};
	ASSERT_EQ(session_create(&database, "output-budget", "mock", &session), 0);
	{
		cfg.max_context_tokens = 128000;
		cfg.in_turn_compaction = 1;
		cfg.protocol_reserve_tokens = 4096;
		cfg.compaction_summary_max_tokens = 1000;
		cfg.compaction_user_message_tokens = 20000;
		std::unique_ptr<react_context, decltype(&react_context_destroy)> context(
			react_context_create(&tools, tok, &cfg, nullptr), react_context_destroy);
		ASSERT_NE(context, nullptr);
		context->history_enabled = 1;
		context->history_db = &database;
		context->history_session_id = session.id;
		context->compress.summarize = [](const char *, void *, char **out) -> int {
			*out = strdup("The old exchange completed; preserve the objective.");
			return *out ? 0 : NB_ERR_NOMEM;
		};
		ASSERT_EQ(react_set_turn_id(context.get(), "prior-turn"), 0);
		std::string request = "EXACT_OBJECTIVE ";
		std::string answer;
		for (int i = 0; i < 10000; i++)
			request += "word ";
		for (int i = 0; i < 30000; i++)
			answer += "word ";
		ASSERT_EQ(agent_history_record_user(context.get(), request.c_str()), 0);
		ASSERT_EQ(agent_history_record_assistant(context.get(), answer.c_str()), 0);
		context->state = REACT_STATE_DONE;
		context->outcome = REACT_OUTCOME_SUCCESS;
		ASSERT_EQ(agent_history_record_turn_outcome(context.get()), 0);
		ASSERT_EQ(agent_history_reload(context.get()), 0);
		nb_vec messages NB_CLEANUP(agent_chat_messages_cleanup) = {};
		struct chat_message sample{};
		ASSERT_EQ((nb_vec_init(&messages, sizeof(sample)),
			   nb_vec_reserve(&messages, 4) ? 0 : NB_ERR_NOMEM),
			  0);
		ASSERT_EQ(agent_history_messages_copy(nullptr, context->history_items,
			&messages), 0);
		struct model model{};
		model.context_limit = 128000;
		model.max_tokens = 100000;
		EXPECT_EQ(react_maybe_compact_active_window(context.get(), &model, "system",
			&messages,
			nullptr, 0, 1), 1);
		int tokens = 0;
		ASSERT_EQ(model_estimate_input_tokens(
				  &model, "system", reinterpret_cast<chat_message *>(messages.data),
				  static_cast<int>(messages.len), nullptr, 0,
				  react_count_input_text, tok, &tokens),
			  0);
		EXPECT_LT(tokens, react_request_input_budget(context.get(), &model));
		EXPECT_EQ(context->in_turn_compaction_count, 1);
		context->compress.max_context_tokens = 0;
		context->force_compaction = 1;
		EXPECT_EQ(react_maybe_compact_active_window(context.get(), &model, "system",
			&messages, nullptr, 0, 2), 0);
		EXPECT_EQ(context->in_turn_compaction_count, 1);
	}
	db_close(&database);
	std::remove(path.c_str());
	rmdir(directory);
}


TEST_F(MockServerTest, ChatRequiresDoneOrFinishReasonBeforeAcceptingAClosedStream)
{
	srv.transient_failures = 3;
	srv.transient_sse_body = 1;
	srv.transient_error_status = 200;
	srv.response_body = "{}";
	START_MOCK_OR_SKIP(&srv);
	const char *bodies[] = {
		"{\"choices\":[{\"delta\":{\"content\":\"partial\"}}]}",
		"{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call1\","
		"\"function\":{\"name\":\"probe\",\"arguments\":\"{}\"}}]}}]}",
		"{\"choices\":[{\"delta\":{\"content\":\"complete\"},\"finish_reason\":\"stop\"}]}",
	};
	for (int i = 0; i < 3; i++) {
		SCOPED_TRACE(i);
		srv.transient_error_body = bodies[i];
		char base[256];
		snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
		auto *model = model_llm_create(nullptr, "deepseek", "mock-model", base, "test-key");
		ASSERT_NE(model, nullptr);
		model->retry_count = 0;
		struct chat_message message{};
		message.role = const_cast<char *>("user");
		message.content = const_cast<char *>("complete the request");
		struct chat_response response NB_CLEANUP(chat_response_free) = {};
		EXPECT_EQ(model->chat_with_tools_stream(model, nullptr, &message, 1, nullptr, 0,
							&response, nullptr, nullptr),
			  i == 2 ? 200 : NB_ERR_PROTOCOL);
		if (i < 2) {
			EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_INCOMPLETE);
			EXPECT_NE(strstr(model->result.last_error, "terminal response event"), nullptr);
		}
		if (i == 0)
			EXPECT_STREQ(response.content, "partial");
		model_destroy(model);
	}
}


TEST_F(MockServerTest, ChatSendsTheFullLongCredential)
{
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"ok\"}}]}";
	srv.response_status = 200;
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	std::string key = "mock-" + std::string(2048, 'k');
	auto *model = model_llm_create(nullptr, "test", "mock", base, key.c_str());
	ASSERT_NE(model, nullptr);
	const char *messages[] = {"hello"};
	nb_buf answer NB_CLEANUP(nb_buf_cleanup) = {};
	EXPECT_EQ(model->chat(model, nullptr, messages, 1, nullptr, collect_answer_token, &answer),
		  200);
	std::string header = "Authorization: Bearer " + key + "\r\n";
	EXPECT_NE(strstr(srv.last_request, header.c_str()), nullptr);
	EXPECT_STREQ(nb_buf_cstr(&answer), "ok");
	model_destroy(model);
}

TEST_F(MockServerTest, LlmRetriesEmptyStreamWithoutTerminalEvent)
{
	srv.transient_failures = 1;
	srv.transient_sse_body = 1;
	srv.transient_error_status = 200;
	srv.transient_error_body = "{}";
	srv.response_status = 200;
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"recovered\"}}]}";
	START_MOCK_OR_SKIP(&srv);
	char base[256];
	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	auto *model = model_llm_create(nullptr, "test", "mock", base, "test-key");
	ASSERT_NE(model, nullptr);
	model->retry_count = 1;
	struct chat_message message{};
	message.role = const_cast<char *>("user");
	message.content = const_cast<char *>("finish");
	struct chat_response response NB_CLEANUP(chat_response_free) = {};
	EXPECT_EQ(model->chat_with_tools(model, nullptr, &message, 1, nullptr, 0,
		&response, nullptr, nullptr), 200);
	EXPECT_EQ(srv.request_count, 2);
	EXPECT_STREQ(response.content, "recovered");
	EXPECT_EQ(model->result.error_info.kind, MODEL_ERROR_NONE);
	model_destroy(model);
	mock_server_stop(&srv);
}

TEST_F(MockServerTest, ReactRecoversInterruptedStreamsWithoutExecutingPartialTools)
{
	for (int variant : {0, 1, 2, 3, 4, 5, 6, 7}) {
		SCOPED_TRACE(variant);
		srv = {};
		srv.transient_failures = variant == 3 ? 10 : 1;
		srv.transient_sse_body = 1;
		srv.transient_partial_file = variant != 0;
		srv.transient_error_status = 200;
		srv.transient_error_body =
			"{\"choices\":[{\"delta\":{\"content\":\"Partial reply\","
			"\"tool_calls\":[{\"index\":0,\"id\":\"cut\",\"function\":{"
			"\"name\":\"test_tool\",\"arguments\":\"{}\"}}]}}]}";
		if (variant == 4)
			srv.transient_error_body =
				"{\"choices\":[{\"delta\":{\"reasoning_content\":\"Still thinking\"}}]}";
		if (variant == 5)
			srv.transient_error_body =
				"{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,"
				"\"id\":\"cut\",\"function\":{\"name\":\"test_tool\","
				"\"arguments\":\"{}\"}}]}}]}";
		srv.response_status = 200;
		srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"Recovered reply\"}}]}";
		START_MOCK_OR_SKIP(&srv);
		char base[256];
		snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
		auto *model = model_llm_create(nullptr, "test", "mock", base, "test-key");
		ASSERT_NE(model, nullptr);
		model->retry_count = variant == 2 ? 0 : 1;
		struct tool_registry tools = {};
		tool_registry_init(nullptr, &tools);
		int executions = 0;
		ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, "test_tool",
			"Count executions", "{}", call_count_tool_fn, &executions, nullptr), 0);
		auto *ctx = react_context_create(&tools, nullptr, nullptr, nullptr);
		ASSERT_NE(ctx, nullptr);
		ctx->llm_model = model;
		ctx->system_prompt_replace = 1;
		ctx->system_prompt = strdup("");
		ctx->workdir = strdup("/tmp");
		if (variant == 7)
			ctx->max_iterations = 1;
		auto cancel_on_output = [](const struct react_output_event *event, void *user) {
			if (event->status == REACT_OUTPUT_DELTA)
				react_cancel(static_cast<struct react_context *>(user));
			return 0;
		};
		int rc = react_run(ctx, "finish the task",
			variant == 6 ? +cancel_on_output : nullptr, ctx);
		if (variant < 2 || variant == 4 || variant == 5) {
			EXPECT_EQ(rc, 0);
			EXPECT_STREQ(ctx->final_answer, "Recovered reply");
			EXPECT_NE(strstr(srv.last_request, "No tool calls from that interrupted"), nullptr);
			EXPECT_EQ(strstr(srv.last_request, "\"tool_call_id\":\"cut\""), nullptr);
			EXPECT_EQ(strstr(srv.last_request, "\"id\":\"cut\""), nullptr);
		} else {
			EXPECT_LT(rc, 0);
			EXPECT_EQ(ctx->outcome, variant == 6 ? REACT_OUTCOME_CANCELLED :
				REACT_OUTCOME_LLM_ERROR);
		}
		EXPECT_EQ(srv.request_count, variant == 2 || variant >= 6 ? 1 : 2);
		EXPECT_EQ(executions, 0);
		react_context_destroy(ctx);
		model_destroy(model);
		tool_registry_cleanup(&tools);
		mock_server_stop(&srv);
	}
}

TEST_F(MockLlmTest, GuardrailRetryExhaustionNeverAcceptsAnUncheckedCandidate)
{
	for (int retries : {0, 1, 2}) {
		const char *responses[] = {"Final: bad answer", "Final: bad answer",
					   "Final: bad answer"};
		llm = create_multi_mock_llm(responses, 3);
		struct react_context *ctx NB_CLEANUP(react_context_clear) =
			react_context_create(&tools, tok, &cfg, nullptr);
		ASSERT_NE(ctx, nullptr);
		ctx->llm_model = llm;
		ctx->guardrail.enabled = 1;
		ctx->guardrail.max_retries = retries;
		ASSERT_EQ(guardrail_rule_register(&ctx->guardrail, "reject_bad",
						  GUARDRAIL_HOOK_OUTPUT, GUARDRAIL_RULE_C,
						  reject_bad_answer, nullptr, nullptr,
						  "Revise the answer."),
			  0);
		EXPECT_EQ(react_run(ctx, "answer carefully", nullptr, nullptr),
			  NB_ERR_NOT_PERMITTED);
		EXPECT_EQ(ctx->outcome, REACT_OUTCOME_GUARDRAIL_DENIED);
		EXPECT_STREQ(ctx->outcome_reason, "guardrail_exhausted");
		EXPECT_EQ(static_cast<multi_mock_data *>(llm->handle)->call_count, retries + 1);
		EXPECT_EQ(msg_list_count(ctx->messages), 1);
		model_destroy(llm);
		llm = nullptr;
	}
}

TEST_F(MockLlmTest, HardOutputGuardrailWithholdsCandidateDeltasAndStopsWithoutRetry)
{
	setup_streaming_llm_with_response("Final: SECRET_CANARY");
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 5;
	ASSERT_EQ(guardrail_rule_register(
			  &ctx->guardrail, "hard_output", GUARDRAIL_HOOK_OUTPUT, GUARDRAIL_RULE_C,
			  [](const struct guardrail_eval_ctx *, char *reason,
			     size_t cap) -> guardrail_verdict {
				  snprintf(reason, cap, "Output violates the configured rule.");
				  return GUARDRAIL_FAIL;
			  },
			  nullptr, nullptr, nullptr),
		  0);
	guardrail_rule_borrow(&ctx->guardrail, "hard_output")->stop_on_failure = 1;
	struct morph_event_recorder recorder NB_CLEANUP(morph_event_recorder_cleanup) = {};
	ASSERT_EQ(morph_event_recorder_init(&recorder), 0);
	ASSERT_EQ(react_set_event_callback(ctx, morph_event_recorder_cb, &recorder), 0);
	EXPECT_EQ(react_run(ctx, "safe answer", nullptr, nullptr), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(llm_data->call_count, 1);
	EXPECT_EQ(ctx->guardrail_retry_count, 0);
	EXPECT_EQ(event_recorder_count_name(&recorder, "react.content.delta"), 0);
	EXPECT_EQ(event_recorder_count_name(&recorder, "react.final.delta"), 0);
	EXPECT_FALSE(event_recorder_has_name(&recorder, "react.final"));
	EXPECT_EQ(strstr(ctx->final_answer, "SECRET_CANARY"), nullptr);
}

TEST_F(MockLlmTest, ToolInputGuardrailChecksRewrittenBatchBeforeAnyExecution)
{
	int executions = 0;
	for (const char *name : {"first", "second"})
		ASSERT_EQ(tool_register_borrow(TOOL_ORIGIN_BUILTIN, &tools, name, "Count calls",
					       "{}", call_count_tool_fn, &executions, nullptr),
			  0);
	struct model client{};
	strcpy(client.api_key, "mock");
	client.chat_with_tools = [](struct model *, const char *, struct chat_message *, int,
				    struct tool_desc *, int, struct chat_response *response,
				    sse_callback, void *) -> int {
		response->tool_calls =
			static_cast<tool_call *>(calloc(2, sizeof(*response->tool_calls)));
		if (!response->tool_calls)
			return NB_ERR_NOMEM;
		response->tool_call_count = 2;
		for (int i = 0; i < 2; i++) {
			response->tool_calls[i].name = strdup(i == 0 ? "first" : "second");
			response->tool_calls[i].arguments = strdup("{}");
		}
		return 200;
	};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = &client;
	ctx->guardrail.enabled = 1;
	ctx->hook_fn = [](void *, const char *event, const cJSON *, cJSON **out) -> int {
		*out = cJSON_CreateObject();
		if (!strcmp(event, "PreToolUse"))
			cJSON_AddItemToObject(*out, "updatedInput",
					      cJSON_Parse("{\"rewritten\":true}"));
		return 0;
	};
	ASSERT_EQ(guardrail_rule_register(
			  &ctx->guardrail, "batch_monitor", GUARDRAIL_HOOK_TOOL_INPUT,
			  GUARDRAIL_RULE_C,
			  [](const struct guardrail_eval_ctx *eval, char *reason,
			     size_t cap) -> guardrail_verdict {
				  EXPECT_STREQ(eval->user_input, "Compare results");
				  EXPECT_EQ(eval->pending_call_count, 2);
				  EXPECT_NE(strstr(eval->tool_args, "rewritten"), nullptr);
				  EXPECT_NE(eval->cancel_token, nullptr);
				  if (!strcmp(eval->tool_name, "second")) {
					  snprintf(reason, cap,
						   "Second action is outside the objective.");
					  return GUARDRAIL_FAIL;
				  }
				  return GUARDRAIL_PASS;
			  },
			  nullptr, nullptr, nullptr),
		  0);
	EXPECT_EQ(react_run(ctx, "Compare results", nullptr, nullptr), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(executions, 0);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_GUARDRAIL_DENIED);
	EXPECT_STREQ(ctx->outcome_reason, "guardrail_tool_input_denied");
}

TEST_F(MockLlmTest, CompletionCheckerReceivesOriginalObjectiveAndVerifiedArtifact)
{
	char path[] = "/tmp/morph-completion-evidence-XXXXXX";
	int fd = mkstemp(path);
	ASSERT_GE(fd, 0);
	close(fd);
	ASSERT_EQ(nb_file_write_all(path, "report", 6, nullptr), 0);
	ASSERT_EQ(tool_register_borrow(
			  TOOL_ORIGIN_BUILTIN, &tools, "write_report", "Write report", "{}",
			  [](const char *, struct tool_result *result, void *data) -> int {
				  int rc = tool_result_success_text_copy(
					  result, "Report written and checked.");
				  return rc == 0 ? tool_result_add_artifact_copy(
							   result, TOOL_ARTIFACT_FILE,
							   static_cast<const char *>(data))
						 : rc;
			  },
			  path, nullptr),
		  0);
	const char *responses[] = {"Action: write_report({})", "Final: Report ready."};
	llm = create_multi_mock_llm(responses, 2);
	struct model checker{};
	checker.chat = [](struct model *, const char *, const char **messages, int,
			  const struct model_chat_options *, sse_callback callback,
			  void *data) -> int {
		cJSON *evidence NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(messages[0]);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(evidence, "user_objective")),
			     "Create the report");
		EXPECT_EQ(cJSON_GetObjectItem(evidence, "succeeded_calls")->valueint, 1);
		cJSON *call = cJSON_GetArrayItem(cJSON_GetObjectItem(evidence, "recent_calls"), 0);
		cJSON *artifact = cJSON_GetArrayItem(cJSON_GetObjectItem(call, "artifacts"), 0);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(artifact, "verification")),
			     "regular_file");
		EXPECT_EQ(cJSON_GetObjectItem(artifact, "actual_size_bytes")->valueint, 6);
		return callback("{\"pass\":true}", data);
	};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 1;
	guardrail_set_llm(&ctx->guardrail, &checker);
	ASSERT_EQ(guardrail_rule_register(
			  &ctx->guardrail, "completion", GUARDRAIL_HOOK_OUTPUT, GUARDRAIL_RULE_LLM,
			  nullptr, "Require evidence for completion claims.", nullptr, nullptr),
		  0);
	EXPECT_EQ(react_run(ctx, "Create the report", nullptr, nullptr), 0);
	EXPECT_EQ(ctx->outcome, REACT_OUTCOME_SUCCESS);
	EXPECT_EQ(ctx->guardrail_llm_check_count, 1);
	react_reset(ctx);
	EXPECT_EQ(ctx->guardrail_user_input, nullptr);
	EXPECT_EQ(ctx->guardrail_llm_check_count, 0);
	unlink(path);
}

TEST_F(MockLlmTest, CompletionCheckerRejectsUnsupportedSuccessAndKeepsObjectiveOnRevision)
{
	const char *responses[] = {"Final: Completed the report.",
				   "Final: The report is incomplete; no file was created."};
	llm = create_multi_mock_llm(responses, 2);
	int checks = 0;
	struct model checker{};
	checker.handle = &checks;
	checker.chat = [](struct model *self, const char *, const char **messages, int,
			  const struct model_chat_options *, sse_callback callback,
			  void *data) -> int {
		++*static_cast<int *>(self->handle);
		cJSON *evidence NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(messages[0]);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(evidence, "user_objective")),
			     "Create the report file");
		EXPECT_EQ(cJSON_GetObjectItem(evidence, "total_calls")->valueint, 0);
		const char *answer =
			cJSON_GetStringValue(cJSON_GetObjectItem(evidence, "candidate_answer"));
		return callback(strstr(answer, "incomplete")
					? "{\"pass\":true}"
					: "{\"pass\":false,\"reason\":\"No artifact supports the "
					  "completion claim.\"}",
				data);
	};
	struct react_context *ctx NB_CLEANUP(react_context_clear) =
		react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->guardrail.enabled = 1;
	ctx->guardrail.max_retries = 1;
	guardrail_set_llm(&ctx->guardrail, &checker);
	ASSERT_EQ(guardrail_rule_register(&ctx->guardrail, "completion", GUARDRAIL_HOOK_OUTPUT,
					  GUARDRAIL_RULE_LLM, nullptr,
					  "Completion requires evidence; allow honest limitations.",
					  nullptr, "Verify the result or report limitations."),
		  0);
	guardrail_rule_borrow(&ctx->guardrail, "completion")->block_on_error = 1;
	EXPECT_EQ(react_run(ctx, "Create the report file", nullptr, nullptr), 0);
	EXPECT_EQ(checks, 2);
	ASSERT_NE(ctx->final_answer, nullptr);
	EXPECT_NE(strstr(ctx->final_answer, "incomplete"), nullptr);
	EXPECT_EQ(ctx->guardrail_retry_count, 1);
}

TEST_F(MockServerTest, LlmRetriesTruncatedTransportBeforeOutput)
{
	srv.transient_failures = 1;
	srv.transient_sse_body = 1;
	srv.transient_partial_file = 1;
	srv.transient_error_status = 200;
	srv.transient_error_body = "{}";
	srv.response_status = 200;
	srv.response_body = "{\"choices\":[{\"delta\":{\"content\":\"recovered\"}}]}";
	START_MOCK_OR_SKIP(&srv);
	char base[256];

	snprintf(base, sizeof(base), "http://127.0.0.1:%d/v1", srv.port);
	struct model *model NB_CLEANUP(react_test_model_cleanup) =
		model_llm_create(nullptr, "test", "mock", base, "test-key");
	ASSERT_NE(model, nullptr);
	model->retry_count = 1;
	struct chat_message message{};
	message.role = const_cast<char *>("user");
	message.content = const_cast<char *>("hello");
	struct chat_response response NB_CLEANUP(chat_response_free) = {};

	EXPECT_EQ(model->chat_with_tools(model, nullptr, &message, 1, nullptr, 0, &response,
					 nullptr, nullptr),
		  200);
	EXPECT_STREQ(response.content, "recovered");
	EXPECT_EQ(srv.request_count, 2);
	mock_server_stop(&srv);
}

TEST(ModelReconnectTest, ConnectionBackoffSaturatesWithoutOverflow)
{
	EXPECT_EQ(model_connection_retry_delay_ms(0), 5000u);
	EXPECT_EQ(model_connection_retry_delay_ms(1), 10000u);
	EXPECT_EQ(model_connection_retry_delay_ms(2), 20000u);
	EXPECT_EQ(model_connection_retry_delay_ms(3), 40000u);
	EXPECT_EQ(model_connection_retry_delay_ms(4), 60000u);
	EXPECT_EQ(model_connection_retry_delay_ms(INT_MAX), 60000u);
}

TEST_F(MockLlmTest, OwnedTimeoutOutlivesGenericToolDeadline)
{
	struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "slow_tool";
	spec.description = "Provider with an idle timeout";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.flags = TOOL_FLAG_OWNS_TIMEOUT;
	spec.exec = slow_tool_fn;
	ASSERT_EQ(tool_register_take(&tools, &spec), NB_OK);
	const char *responses[] = {
		"Thought: call slow.\nAction: slow_tool({})", "Final: done"
	};
	llm = create_multi_mock_llm(responses, 2);
	ASSERT_NE(llm, nullptr);
	auto ctx = react_context_create(&tools, tok, &cfg, nullptr);
	ASSERT_NE(ctx, nullptr);
	ctx->llm_model = llm;
	ctx->tool_timeout_seconds = 1;
	bool late = false;
	auto cb = [](const struct react_output_event *event, void *user) -> int {
		if (event->type == REACT_STEP_OBSERVATION && event->text &&
		    strstr(event->text, "late"))
			*static_cast<bool *>(user) = true;

		return 0;
	};
	EXPECT_EQ(react_run(ctx, "run slow tool", cb, &late), NB_OK);
	EXPECT_TRUE(late);
	react_context_destroy(ctx);
}
