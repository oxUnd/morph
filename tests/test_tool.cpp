#include "errors.h"
#include <gtest/gtest.h>
#include <stdlib.h>
#include <nb/err.h>
#include "agent/tool.h"
#include "agent/tool_runtime.h"
#include "agent/tool_context.h"
#include "agent/tools/file_read.h"
#include "agent/tools/file_list.h"
#include "agent/tools/file_info.h"
#include <nb/file.h>
#include <nb/cleanup.h>
#include "cJSON.h"
#include <string.h>
#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

static int mock_tool_exec(const char *args_json, struct tool_result *result, void *user_data)
{
	(void)args_json;
	(void)user_data;
	(void)tool_result_success_json_text_copy(result, "{\"status\":\"ok\"}");
	return 0;
}

static int error_tool_exec(const char *args_json, struct tool_result *result, void *user_data)
{
	(void)args_json;
	(void)result;
	(void)user_data;
	return NB_ERR_IO;
}

static int register_test_tool(enum tool_origin origin, struct tool_registry *reg,
			      const char *name, const char *description,
			      const char *input_schema, tool_exec_fn exec,
			      void *user_data,
			      tool_user_data_destroy_fn user_data_destroy)
{
	struct tool_spec spec = {};
	spec.origin = origin;
	spec.name = name;
	spec.description = description;
	if (!input_schema || strcmp(input_schema, "{}") == 0)
		spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	else
		spec.input_schema = input_schema;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = exec;
	spec.user_data = user_data;
	spec.user_data_destroy = user_data_destroy;
	return tool_register_take(reg, &spec);
}

struct DestroyState {
	int calls{};
	void *last{};
};

struct DestroyPayload {
	DestroyState *state;
	int value;
};

class ToolTest : public ::testing::Test {
protected:
  DestroyState destruction;
  struct tool_registry reg;
  void SetUp() override
  {
	  tool_registry_init(NULL, &reg);
  }
	void TearDown() override { tool_registry_cleanup(&reg); }
};

TEST_F(ToolTest, Init) {
	EXPECT_EQ(reg.count, 0);
}

TEST_F(ToolTest, ContextRefreshRetainsCopiedBindingDuringSelfRemoval)
{
	struct RefreshState {
		struct tool_registry *owner;
		int calls = 0;
		bool destroyed = false;
		bool alive_during_callback = false;
	} state{nullptr};
	struct Payload {
		RefreshState *state;
	};
	struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "refreshable";
	spec.description = "Refresh domain prompt context";
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = mock_tool_exec;
	spec.refresh_context = [](void *user_data) -> int {
		auto *payload = static_cast<Payload *>(user_data);
		auto *observed = payload->state;
		observed->calls++;
		EXPECT_EQ(tool_unregister(observed->owner, "refreshable"), NB_OK);
		observed->alive_during_callback = !observed->destroyed;
		return NB_ERR_STALE;
	};
	spec.user_data = new Payload{&state};
	spec.user_data_destroy = [](void *user_data) {
		auto *payload = static_cast<Payload *>(user_data);
		payload->state->destroyed = true;
		delete payload;
	};
	ASSERT_EQ(tool_register_take(&reg, &spec), NB_OK);
	struct tool_registry copied NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &copied);
	ASSERT_EQ(tool_registry_copy(&copied, &reg), NB_OK);
	ASSERT_EQ(tool_unregister(&reg, "refreshable"), NB_OK);
	EXPECT_FALSE(state.destroyed);
	state.owner = &copied;
	EXPECT_EQ(tool_refresh_context(&copied, "refreshable"), NB_ERR_STALE);
	EXPECT_EQ(state.calls, 1);
	EXPECT_TRUE(state.alive_during_callback);
	EXPECT_TRUE(state.destroyed);
	EXPECT_EQ(tool_refresh_context(&copied, "refreshable"), NB_OK);
}

TEST_F(ToolTest, RegisterAndLookup) {
	int rc = register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "test_tool", "A test tool",
			       TOOL_EMPTY_INPUT_SCHEMA, mock_tool_exec, nullptr, nullptr);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(reg.count, 1);
	struct tool_entry *e = tool_borrow(&reg, "test_tool");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "test_tool");
	EXPECT_EQ(nb_map_get_cstr(reg.by_name, "test_tool"), e);
}

TEST_F(ToolTest, RegisterStoresOptionalTitle) {
	struct tool_spec spec = {};
	spec.origin = TOOL_ORIGIN_MCP;
	spec.name = "mcp_test";
	spec.title = "Friendly MCP title";
	spec.description = "A titled tool";
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = mock_tool_exec;

	ASSERT_EQ(tool_register_borrow(&reg, &spec), 0);
	struct tool_entry *e = tool_borrow(&reg, "mcp_test");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.title, "Friendly MCP title");
}

TEST_F(ToolTest, RegisterStoresFreeformInputContract) {
	struct tool_spec spec = {};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "text_tool";
	spec.description = "Accept raw text";
	spec.input_kind = TOOL_INPUT_TEXT;
	spec.input_format =
		"{\"type\":\"grammar\",\"syntax\":\"regex\","
		"\"definition\":\"^ok$\"}";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = mock_tool_exec;

	ASSERT_EQ(tool_register_borrow(&reg, &spec), 0);
	struct tool_entry *entry = tool_borrow(&reg, "text_tool");
	ASSERT_NE(entry, nullptr);
	EXPECT_EQ(entry->desc.input_kind, TOOL_INPUT_TEXT);
	EXPECT_STREQ(entry->desc.input_format, spec.input_format);
}

TEST_F(ToolTest, RegisterMultiple) {
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "tool1", "First", nullptr, mock_tool_exec, nullptr, nullptr);
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "tool2", "Second", nullptr, mock_tool_exec, nullptr, nullptr);
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "tool3", "Third", nullptr, mock_tool_exec, nullptr, nullptr);
	EXPECT_EQ(reg.count, 3);
}

TEST_F(ToolTest, DuplicateName) {
	int rc1 = register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "dup", "First", nullptr, mock_tool_exec, nullptr, nullptr);
	EXPECT_EQ(rc1, 0);
	int rc2 = register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "dup", "Second", nullptr, mock_tool_exec, nullptr, nullptr);
	EXPECT_NE(rc2, 0);
}

TEST_F(ToolTest, DisableUsesNameIndex) {
	EXPECT_EQ(tool_disable(&reg, "blocked"), 0);
	EXPECT_TRUE(tool_is_disabled(&reg, "blocked"));
	EXPECT_TRUE(nb_map_has_cstr(reg.disabled_by_name, "blocked"));
	EXPECT_EQ(tool_disable(&reg, "blocked"), 0);
	EXPECT_EQ(reg.disabled_count, 1);
}

TEST_F(ToolTest, LookupNotFound) {
	struct tool_entry *e = tool_borrow(&reg, "nonexistent");
	EXPECT_EQ(e, nullptr);
}

TEST_F(ToolTest, ExecTool) {
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "exec_test", "Exec test", nullptr, mock_tool_exec, nullptr, nullptr);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "exec_test", "{}", &result);
	EXPECT_EQ(rc, 0);
	EXPECT_NE(result.text.ptr, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ToolTest, ExecNotFound) {
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "nonexistent", "{}", &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
}

TEST_F(ToolTest, UnknownReadReportsTheAvailableFileToolWithoutRunningIt)
{
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "file_read", "Read a file",
		nullptr, mock_tool_exec, nullptr, nullptr), 0);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&reg, "read", "{}", &result), NB_ERR_NOT_FOUND);
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(result.envelope, "error");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(error, "code")),
		"tool_not_found");
	const char *message = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(error, "message"));
	ASSERT_NE(message, nullptr);
	EXPECT_NE(strstr(message, "'read' is not registered"), nullptr);
	EXPECT_NE(strstr(message, "Use file_read"), nullptr);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "tool_not_found"), nullptr);
}

TEST_F(ToolTest, ExecError) {
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "error_tool", "Error tool", nullptr, error_tool_exec, nullptr, nullptr);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "error_tool", "{}", &result);
	EXPECT_EQ(rc, NB_ERR_IO);
	ASSERT_NE(result.envelope, nullptr);
	cJSON *ok = cJSON_GetObjectItem(result.envelope, "ok");
	cJSON *error = cJSON_GetObjectItem(result.envelope, "error");
	cJSON *code = cJSON_GetObjectItem(error, "code");
	cJSON *message = cJSON_GetObjectItem(error, "message");
	EXPECT_TRUE(cJSON_IsFalse(ok));
	ASSERT_TRUE(cJSON_IsString(code));
	EXPECT_STREQ(code->valuestring, "tool_failed");
	ASSERT_TRUE(cJSON_IsString(message));
	EXPECT_STREQ(message->valuestring, "I/O error");
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "\"ok\":false"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ToolTest, TimeoutCanBeConfiguredPerTool) {
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "timed_tool",
				"Timed tool", nullptr, mock_tool_exec, nullptr,
				nullptr), 0);
	EXPECT_EQ(tool_timeout_seconds(&reg, "timed_tool"), 0);
	EXPECT_EQ(tool_set_timeout(&reg, "timed_tool", 42), 0);
	EXPECT_EQ(tool_timeout_seconds(&reg, "timed_tool"), 42);
	EXPECT_EQ(tool_set_timeout(&reg, "timed_tool", 0), 0);
	EXPECT_EQ(tool_timeout_seconds(&reg, "timed_tool"), 0);
	EXPECT_NE(tool_set_timeout(&reg, "missing", 42), 0);
}

TEST_F(ToolTest, StructuredResultFieldsAreOwnedAndCleared) {
	struct tool_result result;
	tool_result_init(&result);

	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(data, nullptr);
	ASSERT_NE(cJSON_AddStringToObject(data, "kind", "test"), nullptr);

	cJSON *ui NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(ui, nullptr);
	ASSERT_NE(cJSON_AddStringToObject(ui, "component", "test"), nullptr);

	ASSERT_EQ(tool_result_success_take(&result, &data), 0);
	ASSERT_EQ(tool_result_set_ui_take(&result, &ui), 0);
	EXPECT_EQ(data, nullptr);
	EXPECT_EQ(ui, nullptr);
	ASSERT_EQ(tool_result_add_image_copy(&result, "/tmp/out.png", 320, 240), 0);
	ASSERT_EQ(tool_result_finalize(&result), 0);
	ASSERT_NE(result.data, nullptr);
	ASSERT_NE(result.ui, nullptr);
	ASSERT_EQ(result.artifacts.count, 1);
	EXPECT_STREQ(result.artifacts.items[0].path, "/tmp/out.png");
	EXPECT_EQ(result.artifacts.items[0].kind, TOOL_ARTIFACT_IMAGE);
	EXPECT_EQ(result.artifacts.items[0].width, 320);

	tool_result_clear(&result);
	EXPECT_EQ(result.data, nullptr);
	EXPECT_EQ(result.ui, nullptr);
	EXPECT_EQ(result.artifacts.count, 0);

	tool_result_cleanup(&result);
}

TEST_F(ToolTest, NullParams) {
	EXPECT_NE(register_test_tool(TOOL_ORIGIN_BUILTIN, nullptr, "x", "x", nullptr, mock_tool_exec, nullptr, nullptr), 0);
	EXPECT_NE(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, nullptr, "x", nullptr, mock_tool_exec, nullptr, nullptr), 0);
	EXPECT_EQ(tool_borrow(nullptr, "x"), nullptr);
	EXPECT_EQ(tool_borrow(&reg, nullptr), nullptr);
	EXPECT_NE(tool_exec(nullptr, "x", "{}", nullptr), 0);
}

TEST_F(ToolTest, GrowsBeyondOldEntryLimit) {
	for (int i = 0; i < TOOL_REGISTRY_INITIAL_CAP * 2; i++) {
		char name[32];
		snprintf(name, sizeof(name), "tool_%d", i);
		int rc = register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, name, "desc", nullptr, mock_tool_exec, nullptr, nullptr);
		EXPECT_EQ(rc, 0);
	}
	int rc = register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "overflow", "desc", nullptr, mock_tool_exec, nullptr, nullptr);
	EXPECT_EQ(rc, 0);
}

/* ---- user_data_destroy tests ---- */

static void counting_destroy(void *ud)
{
	auto *payload = static_cast<DestroyPayload *>(ud);
	payload->state->calls++;
	payload->state->last = ud;
	free(ud);
}

static void dummy_dtor(void *ud)
{
	(void)ud;
}

TEST_F(ToolTest, UserDataDestroyCalled) {
	destruction.calls = 0;
	destruction.last = nullptr;
	auto *val = static_cast<DestroyPayload *>(malloc(sizeof(DestroyPayload)));
	ASSERT_NE(val, nullptr);
	*val = {&destruction, 42};
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "dtor_tool", "has dtor", nullptr, mock_tool_exec,
		      val, counting_destroy);
	tool_registry_cleanup(&reg);
	EXPECT_EQ(destruction.calls, 1);
	EXPECT_EQ(destruction.last, val);
}

TEST_F(ToolTest, RetainedHandleSurvivesRegistryGrowthAndUnregistration)
{
	auto *payload = static_cast<DestroyPayload *>(malloc(sizeof(DestroyPayload)));
	ASSERT_NE(payload, nullptr);
	*payload = {&destruction, 42};
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "retained", "test",
		nullptr, mock_tool_exec, payload, counting_destroy), 0);
	struct tool_handle handle{};

	ASSERT_EQ(tool_registry_acquire(&reg, "retained", &handle), 0);
	for (int i = 0; i < 128; i++) {
		std::string name = "growth-" + std::to_string(i);

		ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, name.c_str(), "test",
			nullptr, mock_tool_exec, nullptr, nullptr), 0);
	}
	ASSERT_EQ(tool_unregister(&reg, "retained"), 0);
	EXPECT_EQ(destruction.calls, 0);
	EXPECT_EQ(static_cast<DestroyPayload *>(handle.user_data)->value, 42);
	struct tool_result result{};

	tool_result_init(&result);
	EXPECT_EQ(handle.exec("{}", &result, handle.user_data), 0);
	tool_result_cleanup(&result);
	tool_handle_release(&handle);
	EXPECT_EQ(destruction.calls, 1);
	tool_handle_release(&handle);
	EXPECT_EQ(destruction.calls, 1);
}

TEST_F(ToolTest, RetainedHandleKeepsItsOriginalBindingAfterReplacement)
{
	auto *payload = static_cast<DestroyPayload *>(malloc(sizeof(DestroyPayload)));
	ASSERT_NE(payload, nullptr);
	*payload = {&destruction, 7};
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "replace", "old",
		nullptr, mock_tool_exec, payload, counting_destroy), 0);
	struct tool_handle original{}, replacement{};

	ASSERT_EQ(tool_registry_acquire(&reg, "replace", &original), 0);
	struct tool_spec spec{};

	spec.name = "replace";
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = error_tool_exec;
	ASSERT_EQ(tool_register_replace_borrow(&reg, &spec, 0), 1);
	ASSERT_EQ(tool_registry_acquire(&reg, "replace", &replacement), 0);
	EXPECT_EQ(original.exec, mock_tool_exec);
	EXPECT_EQ(replacement.exec, error_tool_exec);
	EXPECT_EQ(static_cast<DestroyPayload *>(original.user_data)->value, 7);
	EXPECT_EQ(destruction.calls, 0);
	tool_handle_release(&replacement);
	tool_handle_release(&original);
	EXPECT_EQ(destruction.calls, 1);
}

TEST_F(ToolTest, HandleAcquisitionReportsDisabledToolsAndClearsFailedOutputs)
{
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "disabled", "test",
		nullptr, mock_tool_exec, nullptr, nullptr), 0);
	ASSERT_EQ(tool_disable(&reg, "disabled"), 0);
	struct tool_handle handle{};

	ASSERT_EQ(tool_registry_acquire(&reg, "disabled", &handle), 0);
	EXPECT_EQ(handle.disabled, 1);
	tool_handle_release(&handle);
	EXPECT_EQ(tool_registry_acquire(&reg, "missing", &handle), NB_ERR_NOT_FOUND);
	EXPECT_EQ(handle.exec, nullptr);
	EXPECT_EQ(handle.binding, nullptr);
	EXPECT_EQ(tool_registry_acquire(nullptr, "missing", &handle), NB_ERR_INVAL);
	struct tool_registry uninitialized{};

	EXPECT_EQ(tool_registry_acquire(&uninitialized, "missing", &handle),
		MORPH_ERR_NOT_INITIALIZED);
	uninitialized.init_error = NB_ERR_NOMEM;
	EXPECT_EQ(tool_registry_acquire(&uninitialized, "missing", &handle), NB_ERR_NOMEM);
	tool_handle_release(&handle);
}

TEST_F(ToolTest, UserDataDestroyNullUd) {
	destruction.calls = 0;
	destruction.last = nullptr;
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "null_ud", "null ud", nullptr, mock_tool_exec,
		      nullptr, counting_destroy);
	tool_registry_cleanup(&reg);
	EXPECT_EQ(destruction.calls, 0);
}

TEST_F(ToolTest, UserDataDestroyFnNull) {
	int *val = (int *)malloc(sizeof(int));
	*val = 99;
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "no_dtor", "no dtor", nullptr, mock_tool_exec,
		      val, nullptr);
	tool_registry_cleanup(&reg);
	free(val);
}

TEST_F(ToolTest, RegisterStoresUserDataDestroy) {
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "stored", "test", nullptr, mock_tool_exec,
		      nullptr, dummy_dtor);
	struct tool_entry *e = tool_borrow(&reg, "stored");
	ASSERT_NE(e, nullptr);
	EXPECT_EQ(e->user_data_destroy, dummy_dtor);
}

TEST_F(ToolTest, MixedUserDataDestroyTypes) {
	destruction.calls = 0;

	int *mcp_ud = (int *)calloc(1, sizeof(int));
	*mcp_ud = 1;
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "mcp_tool", "mcp", nullptr, mock_tool_exec,
		      mcp_ud, (tool_user_data_destroy_fn)free);

	auto *ext_ud = static_cast<DestroyPayload *>(malloc(sizeof(DestroyPayload)));
	ASSERT_NE(ext_ud, nullptr);
	*ext_ud = {&destruction, 2};
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "ext_tool", "ext", nullptr, mock_tool_exec,
		      ext_ud, counting_destroy);

	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "builtin", "builtin", nullptr, mock_tool_exec,
		      nullptr, nullptr);

	tool_registry_cleanup(&reg);
	EXPECT_EQ(destruction.calls, 1);
	EXPECT_EQ(destruction.last, ext_ud);
}

TEST_F(ToolTest, RegisterStoresOrigin) {
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_MCP, &reg, "mcp_tool", "mcp",
				nullptr, mock_tool_exec, nullptr, nullptr), 0);
	struct tool_entry *e = tool_borrow(&reg, "mcp_tool");
	ASSERT_NE(e, nullptr);
	EXPECT_EQ(e->origin, TOOL_ORIGIN_MCP);
	EXPECT_STREQ(tool_origin_name(TOOL_ORIGIN_DYNAMIC_SESSION),
		     "dynamic session");
}

TEST_F(ToolTest, UnregisterRemovesEntryAndRebuildsIndex) {
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "first", "first",
				nullptr, mock_tool_exec, nullptr, nullptr), 0);
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "middle", "middle",
				nullptr, mock_tool_exec, nullptr, nullptr), 0);
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "last", "last",
				nullptr, mock_tool_exec, nullptr, nullptr), 0);
	ASSERT_EQ(tool_unregister(&reg, "middle"), 0);
	EXPECT_EQ(reg.count, 2);
	EXPECT_EQ(tool_borrow(&reg, "middle"), nullptr);
	ASSERT_NE(tool_borrow(&reg, "last"), nullptr);
	EXPECT_EQ(nb_map_get_cstr(reg.by_name, "last"), tool_borrow(&reg, "last"));

	struct tool_result result;
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&reg, "last", "{}", &result), 0);
	tool_result_cleanup(&result);
}

TEST_F(ToolTest, UnregisterCallsDestroyAndClearsDisabled) {
	destruction.calls = 0;
	destruction.last = nullptr;
	auto *val = static_cast<DestroyPayload *>(malloc(sizeof(DestroyPayload)));
	ASSERT_NE(val, nullptr);
	*val = {&destruction, 7};
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "drop_me", "drop",
				nullptr, mock_tool_exec, val,
				counting_destroy), 0);
	ASSERT_EQ(tool_disable(&reg, "drop_me"), 0);
	ASSERT_EQ(tool_unregister(&reg, "drop_me"), 0);
	EXPECT_EQ(destruction.calls, 1);
	EXPECT_EQ(destruction.last, val);
	EXPECT_FALSE(tool_is_disabled(&reg, "drop_me"));
	EXPECT_EQ(reg.disabled_count, 0);
	EXPECT_EQ(tool_unregister(&reg, "drop_me"), NB_ERR_NOT_FOUND);
}

TEST_F(ToolTest, CleanupIdempotent) {
	int *val = (int *)malloc(sizeof(int));
	register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "once", "once", nullptr, mock_tool_exec,
		      val, (tool_user_data_destroy_fn)free);
	tool_registry_cleanup(&reg);
	tool_registry_cleanup(&reg);
}

TEST_F(ToolTest, FileReadUsesWorkdirPolicy) {
	const char *work = "/tmp/morph_tool_work";
	const char *path = "/tmp/morph_tool_work/read.txt";
	nb_file_mkdir(work, true, NULL);
	nb_file_write_all(path, "hello\n", 6, NULL);
	struct tool_context *tctx = tool_context_create(NULL, work, "/tmp/morph_tool_out");
	ASSERT_NE(tctx, nullptr);
	ASSERT_EQ(file_read_init(&reg, tctx), 0);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "file_read",
			   "{\"file_path\":\"read.txt\"}", &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "hello"), nullptr);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	std::remove(path);
	rmdir(work);
}

TEST_F(ToolTest, FileReadDeniesSymlinkEscape) {
	const char *work = "/tmp/morph_tool_work";
	const char *secret = "/tmp/morph_tool_secret.txt";
	const char *link_path = "/tmp/morph_tool_work/link.txt";
	nb_file_mkdir(work, true, NULL);
	nb_file_write_all(secret, "secret\n", 7, NULL);
	std::remove(link_path);
	ASSERT_EQ(symlink(secret, link_path), 0);
	struct tool_context *tctx = tool_context_create(NULL, work, "/tmp/morph_tool_out");
	ASSERT_NE(tctx, nullptr);
	ASSERT_EQ(file_read_init(&reg, tctx), 0);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "file_read",
			   "{\"file_path\":\"link.txt\"}", &result);
	EXPECT_EQ(rc, NB_ERR_NOT_PERMITTED);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "permission denied"), nullptr);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	std::remove(link_path);
	std::remove(secret);
	rmdir(work);
}

TEST_F(ToolTest, FileListDeniesParentTraversal) {
	const char *work = "/tmp/morph_tool_work";
	const char *outside = "/tmp/morph_tool_outside";
	nb_file_mkdir(work, true, NULL);
	nb_file_mkdir(outside, true, NULL);
	struct tool_context *tctx = tool_context_create(NULL, work, "/tmp/morph_tool_out");
	ASSERT_NE(tctx, nullptr);
	ASSERT_EQ(file_list_init(&reg, tctx), 0);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "file_list",
			   "{\"dir_path\":\"../morph_tool_outside\"}",
			   &result);
	EXPECT_EQ(rc, NB_ERR_NOT_PERMITTED);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "permission denied"), nullptr);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	rmdir(outside);
	rmdir(work);
}

TEST_F(ToolTest, FileListAllowsOutputDir) {
	const char *work = "/tmp/morph_tool_work";
	const char *out = "/tmp/morph_tool_out";
	const char *artifact = "/tmp/morph_tool_out/artifact.txt";
	nb_file_mkdir(work, true, NULL);
	nb_file_mkdir(out, true, NULL);
	nb_file_write_all(artifact, "artifact", 8, NULL);
	struct tool_context *tctx = tool_context_create(NULL, work, out);
	ASSERT_NE(tctx, nullptr);
	ASSERT_EQ(file_list_init(&reg, tctx), 0);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "file_list",
			   "{\"dir_path\":\"/tmp/morph_tool_out\"}",
			   &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "artifact.txt"), nullptr);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	std::remove(artifact);
	rmdir(out);
	rmdir(work);
}

TEST_F(ToolTest, FileInfoUsesResolvedWorkdirPath) {
	const char *work = "/tmp/morph_tool_work";
	const char *path = "/tmp/morph_tool_work/info.txt";
	nb_file_mkdir(work, true, NULL);
	nb_file_write_all(path, "info", 4, NULL);
	struct tool_context *tctx = tool_context_create(NULL, work, "/tmp/morph_tool_out");
	ASSERT_NE(tctx, nullptr);
	ASSERT_EQ(file_info_init(&reg, tctx), 0);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "file_info",
			   "{\"file_path\":\"info.txt\"}", &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "\"type\":\"file\""), nullptr);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	std::remove(path);
	rmdir(work);
}

TEST_F(ToolTest, DescriptorOwnsExactStringsAcrossGrowthAndRemoval)
{
	std::string description(24000, 'd');
	struct tool_spec spec = {};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "owned_tool";
	spec.description = description.c_str();
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = mock_tool_exec;
	ASSERT_EQ(tool_register_borrow(&reg, &spec), 0);
	description.assign(24000, 'z');
	for (int i = 0; i < 40; i++) {
		std::string name = "growth_" + std::to_string(i);
		spec.name = name.c_str();
		spec.description = "small";
		ASSERT_EQ(tool_register_borrow(&reg, &spec), 0);
	}
	auto *entry = tool_borrow(&reg, "owned_tool");
	ASSERT_NE(entry, nullptr);
	EXPECT_EQ(std::string(entry->desc.description), std::string(24000, 'd'));
	ASSERT_EQ(tool_unregister(&reg, "growth_2"), 0);
	ASSERT_NE(tool_borrow(&reg, "growth_39"), nullptr);
	EXPECT_EQ(tool_borrow(&reg, "growth_2"), nullptr);
	entry = tool_borrow(&reg, "owned_tool");
	ASSERT_NE(entry, nullptr);
	EXPECT_EQ(tool_unregister(&reg, entry->desc.name), 0);
	EXPECT_EQ(tool_borrow(&reg, "owned_tool"), nullptr);
}

TEST(ToolResultOwnershipTest, BorrowedJsonTextRemainsUsableAfterSettingTheResult)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	const char *text = "{\"answer\":42}";

	ASSERT_EQ(tool_result_success_json_text_copy(&result, text), 0);
	EXPECT_STREQ(text, "{\"answer\":42}");
	ASSERT_EQ(tool_result_finalize(&result), 0);
	ASSERT_NE(result.data, nullptr);
	EXPECT_EQ(cJSON_GetObjectItem(result.data, "answer")->valueint, 42);
}

TEST(ToolResultOwnershipTest, TakingJsonMovesTheNodeAndClearsTheSource)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{\"answer\":42}");
	cJSON *original = data;

	ASSERT_NE(data, nullptr);
	ASSERT_EQ(tool_result_success_take(&result, &data), 0);
	EXPECT_EQ(data, nullptr);
	EXPECT_EQ(result.data, original);
	ASSERT_EQ(tool_result_finalize(&result), 0);
	EXPECT_EQ(cJSON_GetObjectItem(result.data, "answer")->valueint, 42);
}

TEST(ToolResultOwnershipTest, JsonTakeFailurePreservesTheSourceAndExistingResult)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{\"answer\":42}");
	ASSERT_EQ(tool_result_success_text_copy(&result, "previous"), 0);
	cJSON *original = data;
	cJSON *previous = result.envelope;
	cJSON_Hooks hooks = {};

	hooks.malloc_fn = [](size_t) -> void * { return nullptr; };
	hooks.free_fn = free;
	cJSON_InitHooks(&hooks);
	int rc = tool_result_success_take(&result, &data);
	cJSON_InitHooks(nullptr);

	EXPECT_EQ(rc, NB_ERR_NOMEM);
	EXPECT_EQ(data, original);
	EXPECT_EQ(result.envelope, previous);
	EXPECT_STREQ(cJSON_GetObjectItem(result.data, "text")->valuestring, "previous");
}

TEST(ToolResultOwnershipTest, TextTakePreservesFailuresAndClearsSuccessfulOwners)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	char *text NB_CLEANUP(nb_charp_cleanup) = strdup("{\"answer\":42}");
	char *original = text;

	ASSERT_NE(text, nullptr);
	EXPECT_EQ(tool_result_success_json_text_take(nullptr, &text), NB_ERR_INVAL);
	EXPECT_EQ(text, original);
	ASSERT_EQ(tool_result_success_json_text_take(&result, &text), 0);
	EXPECT_EQ(text, nullptr);
	EXPECT_EQ(cJSON_GetObjectItem(result.data, "answer")->valueint, 42);
}

TEST(ToolResultOwnershipTest, UiTakeFailurePreservesBothOwnersAndSuccessMovesTheNode)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	cJSON *ui NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{\"component\":\"test\"}");
	ASSERT_EQ(tool_result_success_text_copy(&result, "previous"), 0);
	cJSON *original = ui;
	cJSON *previous = result.envelope;
	cJSON_Hooks hooks = {};

	hooks.malloc_fn = [](size_t) -> void * { return nullptr; };
	hooks.free_fn = free;
	cJSON_InitHooks(&hooks);
	int rc = tool_result_set_ui_take(&result, &ui);
	cJSON_InitHooks(nullptr);

	EXPECT_EQ(rc, NB_ERR_NOMEM);
	EXPECT_EQ(ui, original);
	EXPECT_EQ(result.envelope, previous);
	ASSERT_EQ(tool_result_set_ui_take(&result, &ui), 0);
	EXPECT_EQ(ui, nullptr);
	EXPECT_EQ(result.ui, original);
	ASSERT_EQ(tool_result_finalize(&result), 0);
	EXPECT_STREQ(cJSON_GetObjectItem(result.ui, "component")->valuestring, "test");
}

TEST(ToolResultOwnershipTest, BorrowedMetaIsCopiedAndDoesNotDependOnItsSource)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{\"source\":\"caller\"}");

	ASSERT_EQ(tool_result_set_meta_copy(&result, meta), 0);
	ASSERT_NE(result.meta, meta);
	cJSON_DeleteOwner(&meta);
	ASSERT_EQ(tool_result_finalize(&result), 0);
	EXPECT_STREQ(cJSON_GetObjectItem(result.meta, "source")->valuestring, "caller");
}

TEST(ToolResultOwnershipTest, TakingAnExistingResultFieldIsRejectedWithoutMutation)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	ASSERT_EQ(tool_result_success_text_copy(&result, "previous"), 0);
	cJSON *previous = result.envelope;
	cJSON *data = result.data;

	EXPECT_EQ(tool_result_success_take(&result, &result.data), NB_ERR_INVAL);
	EXPECT_EQ(result.envelope, previous);
	EXPECT_EQ(result.data, data);
}

TEST(ToolResultOwnershipTest, ArtifactTakeFailurePreservesSourceAndExistingArtifacts)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	cJSON *artifacts NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	ASSERT_EQ(tool_result_add_image_copy(&result, "/tmp/previous.png", 10, 20), 0);
	ASSERT_NE(artifacts, nullptr);
	for (int i = 0; i <= TOOL_ARTIFACT_MAX; i++) {
		cJSON *item = cJSON_CreateObject();
		ASSERT_NE(item, nullptr);
		ASSERT_NE(cJSON_AddStringToObject(item, "path", "/tmp/new.png"), nullptr);
		ASSERT_TRUE(cJSON_AddItemToArray(artifacts, item));
	}
	cJSON *original = artifacts;

	EXPECT_EQ(tool_result_set_artifacts_take(&result, &artifacts), NB_ERR_NO_SPACE);
	EXPECT_EQ(artifacts, original);
	ASSERT_EQ(result.artifacts.count, 1);
	EXPECT_STREQ(result.artifacts.items[0].path, "/tmp/previous.png");
}

TEST(ToolResultOwnershipTest, AttachedDescendantsCannotBePassedAsIndependentOwners)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	ASSERT_EQ(tool_result_success_json_text_copy(&result, "{\"nested\":{\"answer\":42}}"), 0);
	cJSON *previous = result.envelope;
	cJSON *nested = cJSON_GetObjectItem(result.data, "nested");
	cJSON *source = nested;
	ASSERT_NE(nested, nullptr);

	EXPECT_EQ(tool_result_success_take(&result, &source), NB_ERR_INVAL);
	EXPECT_EQ(source, nested);
	EXPECT_EQ(tool_result_set_ui_take(&result, &source), NB_ERR_INVAL);
	EXPECT_EQ(tool_result_set_meta_take(&result, &source), NB_ERR_INVAL);
	EXPECT_EQ(tool_result_set_artifacts_take(&result, &source), NB_ERR_INVAL);
	EXPECT_EQ(result.envelope, previous);
	EXPECT_EQ(cJSON_GetObjectItem(nested, "answer")->valueint, 42);
	EXPECT_EQ(source, nested);
}

TEST_F(ToolTest, ConcurrencyMetadataSurvivesChildRegistryCopyAndUnregistration)
{
	struct tool_spec spec{};
	spec.origin = TOOL_ORIGIN_EXT;
	spec.name = "depth";
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = mock_tool_exec;
	spec.concurrency = {"group/invalid", 1};
	EXPECT_EQ(tool_register_borrow(&reg, &spec), NB_ERR_INVAL);
	memset(spec.concurrency.group, 'x', sizeof(spec.concurrency.group));
	EXPECT_EQ(tool_register_borrow(&reg, &spec), NB_ERR_INVAL);
	spec.concurrency = {"gpu", TOOL_CONCURRENCY_LIMIT + 1};
	EXPECT_EQ(tool_register_borrow(&reg, &spec), NB_ERR_RANGE);
	spec.concurrency = {"gpu", 1};
	ASSERT_EQ(tool_register_borrow(&reg, &spec), NB_OK);
	spec.concurrency = {};
	struct tool_registry child NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &child);
	ASSERT_EQ(tool_registry_copy(&child, &reg), NB_OK);
	struct tool_handle handle NB_CLEANUP(tool_handle_release) = {};
	ASSERT_EQ(tool_registry_acquire(&child, "depth", &handle), NB_OK);
	ASSERT_EQ(tool_unregister(&reg, "depth"), NB_OK);
	ASSERT_EQ(tool_unregister(&child, "depth"), NB_OK);
	EXPECT_STREQ(handle.concurrency.group, "gpu");
	EXPECT_EQ(handle.concurrency.max_concurrency, 1);
}

TEST_F(ToolTest, RejectsInvalidArgumentsBeforeExecution)
{
	int calls = 0;
	auto execute = [](const char *, struct tool_result *result, void *data) {
		++*static_cast<int *>(data);
		return tool_result_success_json_text_copy(result, "{}");
	};
	const char *schema = R"({"type":"object","required":["rows"],"properties":{
		"rows":{"type":"array","minItems":1,"items":{"type":"object",
		"properties":{"size":{"type":"integer","minimum":1,"maximum":4},
		"kind":{"type":"string","enum":["short","long"]}},
		"additionalProperties":false}}}})";
	ASSERT_EQ(register_test_tool(TOOL_ORIGIN_BUILTIN, &reg, "sample", "test", schema,
		execute, &calls, nullptr), NB_OK);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	for (const char *input : {"{}", R"({"rows":[]})", R"({"rows":[{"size":5}]})",
				  R"({"rows":[{"size":1.5}]})", R"({"rows":[{"extra":true}]})",
				  R"({"rows":[{"kind":"secret-input"}]})"}) {
		ASSERT_EQ(tool_exec(&reg, "sample", input, &result), NB_ERR_INVAL);
		const cJSON *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			"invalid_arguments");
		const char *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
		ASSERT_NE(message, nullptr);
		EXPECT_NE(strstr(message, "sample: rows"), nullptr);
		EXPECT_EQ(strstr(message, "secret-input"), nullptr);
	}

	EXPECT_EQ(calls, 0);
	EXPECT_EQ(tool_exec(&reg, "sample", R"({"rows":[{"size":4,"kind":"short"}]})",
		&result), NB_OK);
	EXPECT_EQ(calls, 1);
}
