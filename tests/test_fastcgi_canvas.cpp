#include <atomic>
#include <cstring>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
extern "C" {
#include "agent/tool.h"
#include "agent/guardrail_recovery.h"
#include "errors.h"
#include "agent/react.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include "canvas/layout.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "sapi/fastcgi/services/canvas_execution.h"
#include "sapi/fastcgi/services/canvas_run_document.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_users.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "sapi/fastcgi/session_store.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
}

class FastcgiCanvasTest : public testing::Test
{
      protected:
	struct session_store *store = nullptr;
	char owner[64] = {}, editor[64] = {}, viewer[64] = {};
	const char *empty = "{\"format\":\"morph.canvas\",\"version\":1,\"items\":[]}";
	const char *note = "{\"format\":\"morph.canvas\",\"version\":1,\"items\":[{"
			   "\"id\":\"brief\",\"kind\":\"note\",\"text\":\"Creative direction\","
			   "\"x\":0,\"y\":0,\"width\":280,\"height\":220}]}";
	void SetUp() override
	{
		store = session_store_open(nullptr, ":memory:");
		ASSERT_NE(store, nullptr);
		ASSERT_EQ(store_install_user(store, "owner", "canvas-test-password", owner), NB_OK);
		ASSERT_EQ(
		    store_create_user(store, "editor", "canvas-test-password", "user", editor),
		    NB_OK);
		ASSERT_EQ(
		    store_create_user(store, "viewer", "canvas-test-password", "user", viewer),
		    NB_OK);
		ASSERT_EQ(store_session_attach(store, owner, "canvas-session", 1), NB_OK);
	}
	void TearDown() override { session_store_close(store); }
};

class FastcgiCanvasToolTest : public FastcgiCanvasTest
{
      protected:
	struct tool_context *context = nullptr;
	struct tool_registry registry = {};
	struct canvas_tool_binding binding = {};
	struct tool_runtime_context runtime = {};
	struct tool_result result = {};
	void SetUp() override
	{
		FastcgiCanvasTest::SetUp();
		context = tool_context_create(nullptr, "/tmp", "/tmp");
		ASSERT_NE(context, nullptr);
		tool_registry_init(nullptr, &registry);
		registry.permission_context = context;
		binding.store = store;
		ASSERT_EQ(fcgi_canvas_tools_register(&registry, context, &binding), NB_OK);
		const struct permission_policy policy = {PERMISSION_FULL, PERMISSION_NEVER,
							 PERMISSION_USER};
		ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
		runtime.user_id = owner;
		runtime.memory_session_id = 1;
		runtime.credit_session_id = "independent-runtime-display-id";
		tool_result_init(&result);
		result.runtime = &runtime;
	}
	void TearDown() override
	{
		tool_result_cleanup(&result);
		tool_registry_cleanup(&registry);
		tool_context_destroy(context);
		FastcgiCanvasTest::TearDown();
	}
	std::string Revision()
	{
		struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
		if (canvas_board_get(store, "canvas-session", owner, &board))
			return "unavailable";
		return board.revision;
	}
	std::string Document()
	{
		struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
		if (canvas_board_get(store, "canvas-session", owner, &board))
			return "unavailable";
		return board.document;
	}
	int Apply(const std::string &request, const std::string &revision,
		  const std::string &operations)
	{
		std::string input = "{\"request_id\":\"" + request + "\",\"revision\":\"" +
				    revision + "\",\"operations\":" + operations + "}";
		return tool_exec(&registry, "canvas_apply", input.c_str(), &result);
	}
};

TEST_F(FastcgiCanvasToolTest, LayoutCannotRemoveRetainedImages)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"poster","kind":"generation","modality":"image","prompt":"Poster",
"x":0,"y":0,"width":320,"height":400,"status":"completed",
"versions":[{"id":"a","file_id":"old","prompt":"First","created_at":1},
{"id":"b","file_id":"photo","prompt":"Second","created_at":2}],
"active_version":"b","output_ids":["photo"]},
{"id":"old","kind":"file","x":0,"y":0,"width":320,"height":400,
"file":{"root":"output","path":"a.jpg","name":"a.jpg","type":"file",
"mime":"image/jpeg","size_bytes":80,"modified_at":1}},
{"id":"photo","kind":"file","x":0,"y":0,"width":320,"height":400,
"file":{"root":"output","path":"b.jpg","name":"b.jpg","type":"file",
"mime":"image/jpeg","size_bytes":80,"modified_at":2}}]})";
	struct fcgi_canvas_board initial NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &initial), NB_OK);
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", R"({"node_id":"photo"})", &result),
		  NB_OK);
	const auto *item = cJSON_GetArrayItem(cJSON_GetObjectItem(result.data, "items"), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(item, "retained_by")), "poster");

	const std::string move = R"({"op":"move","node_id":"poster","x":25,"y":75})";
	const auto original = Document();
	for (const auto *id : {"photo", "old"}) {
		const auto operations = "[" + move + R"(,{"op":"remove","node_id":")" + id +
					R"("}])";
		ASSERT_EQ(Apply("tidy", initial.revision, operations), NB_ERR_INVAL);
		const auto *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			     "invalid_arguments");
		EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(error, "operation_index")), 1);
		const char *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
		ASSERT_NE(message, nullptr);
		for (auto word : {"canvas_apply", "operations[1].node_id", "remove", "poster"})
			EXPECT_NE(std::strstr(message, word), nullptr);

		EXPECT_EQ(Revision(), initial.revision);
		EXPECT_EQ(Document(), original);
	}

	ASSERT_EQ(Apply("tidy", initial.revision, "[" + move + "]"), NB_OK);
	EXPECT_NE(Document().find(R"("x":25)"), std::string::npos);
	ASSERT_EQ(Apply("clear", Revision(), R"([{"op":"remove","node_id":"photo"},
{"op":"remove","node_id":"poster"},{"op":"remove","node_id":"old"}])"), NB_OK);
	EXPECT_EQ(Document(), empty);
}

TEST_F(FastcgiCanvasToolTest, SharedLegacyOutputMustKeepItsFileUntilLastOwnerIsRemoved)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"first","kind":"generation","modality":"image","prompt":"First",
"x":0,"y":0,"width":320,"height":400,"output_ids":["image"]},
{"id":"second","kind":"generation","modality":"image","prompt":"Second",
"x":350,"y":0,"width":320,"height":400,"output_ids":["image"]},
{"id":"image","kind":"file","x":0,"y":0,"width":320,"height":400,
"file":{"root":"output","path":"image.jpg","name":"image.jpg","type":"file",
"mime":"image/jpeg","size_bytes":80,"modified_at":1}}]})";
	struct fcgi_canvas_board initial NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &initial), NB_OK);
	ASSERT_EQ(Apply("delete", initial.revision, R"([{"op":"remove","node_id":"first"},
{"op":"remove","node_id":"image"}])"), NB_ERR_INVAL);
	EXPECT_EQ(Revision(), initial.revision);

	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(source);
	cJSON *items = cJSON_GetObjectItem(document, "items");
	cJSON_DeleteItemFromArray(items, 2);
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(document);
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, initial.revision, json, &saved),
		  MORPH_ERR_CANVAS_OUTPUT_IN_USE);
	EXPECT_EQ(Revision(), initial.revision);
	ASSERT_EQ(Apply("remove-first", Revision(), R"([{"op":"remove","node_id":"first"}])"),
		  NB_OK);
	ASSERT_EQ(Apply("remove-both", Revision(), R"([{"op":"remove","node_id":"second"},
{"op":"remove","node_id":"image"}])"), NB_OK);
}

TEST_F(FastcgiCanvasToolTest, LegacyProvenanceProtectsOnlyTheReferencedFile)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"art","kind":"generation","modality":"image","prompt":"First",
"x":0,"y":0,"width":320,"height":400},
{"id":"result","kind":"file","x":0,"y":0,"width":320,"height":400,
"provenance":{"parent_id":"art"},
"file":{"root":"output","path":"art.jpg","name":"art.jpg","type":"file",
"mime":"image/jpeg","size_bytes":80,"modified_at":1}},
{"id":"copy","kind":"file","x":0,"y":0,"width":320,"height":400,
"file":{"root":"output","path":"art.jpg","name":"art.jpg","type":"file",
"mime":"image/jpeg","size_bytes":80,"modified_at":1}}]})";
	struct fcgi_canvas_board initial NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &initial), NB_OK);
	EXPECT_EQ(Apply("remove-result", initial.revision,
			R"([{"op":"remove","node_id":"result"}])"), NB_ERR_INVAL);
	EXPECT_EQ(Revision(), initial.revision);
	EXPECT_EQ(Apply("remove-copy", initial.revision,
			R"([{"op":"remove","node_id":"copy"}])"), NB_OK);
	EXPECT_NE(Document().find(R"("id":"result")"), std::string::npos);
	EXPECT_EQ(Document().find(R"("id":"copy")"), std::string::npos);
}

TEST_F(FastcgiCanvasToolTest, InvalidImageSettingsAreAtomicAndCorrectable)
{
	auto configured = std::make_unique<struct config>();
	auto &image = configured->models.image;
	std::strcpy(image.provider, "volcengine");
	std::strcpy(image.adapter, "volcengine-images");
	std::strcpy(image.model, "doubao-seedream-5-0-pro-260628");
	runtime.config = configured.get();
	const std::string prefix =
		R"([{"op":"add_generation","modality":"image","ref":"art","prompt":"Waves"},)"
		R"({"op":"configure","node_id":"@art","settings":)";
	EXPECT_EQ(Apply("bad", "0", prefix + R"({"size":"2048x1152","ratio":"16:9"}}])"),
		  NB_ERR_INVAL);
	const auto *error = cJSON_GetObjectItem(result.envelope, "error");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
		     "invalid_arguments");
	const char *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
	ASSERT_NE(message, nullptr);
	for (auto field : {"canvas_apply", "operations[1]", "settings.size", "2816x1584"})
		EXPECT_NE(std::strstr(message, field), nullptr);

	EXPECT_EQ(Revision(), "0");
	ASSERT_EQ(Apply("fixed", "0", prefix + R"({"size":"2816x1584"}}])"), NB_OK);
	EXPECT_NE(Document().find("2816x1584"), std::string::npos);
	runtime.config = nullptr;
}

TEST_F(FastcgiCanvasToolTest, CreateOnlyTargetsNewCardsAndReplaysWithoutExecution)
{
	runtime.permission_context = context;
	auto create = [&](const std::string &actions) {
		std::string input = R"({"request_id":"new","revision":"0","operations":[)" +
				    actions + "]}";
		return tool_exec(&registry, "canvas_create", input.c_str(), &result);
	};
	const std::string cards =
		R"({"op":"add_note","ref":"brief","text":"Brief"},)"
		R"({"op":"add_generation","ref":"art","modality":"text","prompt":"Draft"},)";
	for (auto op : {R"({"op":"remove","node_id":"existing"})",
			R"({"op":"configure","node_id":"existing","settings":{}})",
			R"({"op":"connect","source":"@brief","target":"existing"})"}) {
		ASSERT_EQ(create(cards + op), NB_ERR_INVAL);
		const auto *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			     "invalid_arguments");
		const char *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
		ASSERT_NE(message, nullptr);
		EXPECT_NE(strstr(message, "canvas_create"), nullptr);
		EXPECT_NE(strstr(message, "operations[2]"), nullptr);
		EXPECT_EQ(Revision(), "0");
	}

	const std::string batch = cards +
		R"({"op":"configure","node_id":"@art","settings":{"count":1}},)"
		R"({"op":"connect","source":"@brief","target":"@art"})";
	ASSERT_EQ(create(batch), NB_OK);
	const auto revision = Revision();
	const auto document = Document();
	ASSERT_NE(revision, "0");
	ASSERT_EQ(create(batch), NB_OK);
	EXPECT_EQ(Revision(), revision);
	EXPECT_EQ(Document(), document);
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", R"({"view":"runs"})", &result), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(result.data, "items")), 0);
}

TEST_F(FastcgiCanvasToolTest, ExecutionSchemasRejectMixedArgumentsBeforeMutation)
{
	ASSERT_EQ(canvas_execution_tools_register(&registry, context, nullptr, store), NB_OK);
	runtime.turn_id = "owner";
	runtime.permission_context = context;
	auto reject = [&](const char *name, const std::string &args, const char *hint) {
		ASSERT_EQ(tool_exec(&registry, name, args.c_str(), &result), NB_ERR_INVAL);
		const auto *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			     "invalid_arguments");
		const auto *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
		ASSERT_NE(message, nullptr);
		EXPECT_NE(std::strstr(message, name), nullptr);
		EXPECT_NE(std::strstr(message, hint), nullptr) << message;
		EXPECT_EQ(std::strstr(message, "sensitive-value"), nullptr);
	};
	const std::string submit = R"({"request_id":"r","revision":"0","node_ids":["n"])";
	const std::string step = R"({"run_id":"r","node_id":"n")";
	reject("canvas_run", submit + R"(,"direct":true})", "Omit direct");
	reject("canvas_run", submit + R"(,"cancel_run":"sensitive-value"})", "Allowed fields");
	reject("canvas_run", step + "}", "request_id");
	reject("canvas_plan", submit + R"(,"cancel_run":"r"})", "Allowed fields");
	reject("canvas_run", submit + R"(,"run_id":"r"})", "Allowed fields");
	reject("canvas_run", R"({"request_id":"r","revision":"0"})", "node_ids");
	reject("canvas_run", R"({"request_id":"r","revision":"0","node_ids":[")" +
		std::string(201, 'x') + R"("]})", "200");
	reject("canvas_cancel", R"({"run_id":")" + std::string(97, 'x') +
		R"(","node_id":"n"})", "96");
	reject("canvas_cancel", R"({"run_id":"r"})", "node_id");
	reject("canvas_cancel", step + R"(,"node_ids":["n"]})", "Allowed fields");
	reject("canvas_result", step + R"(,"text":"sensitive-value","asset_id":"a"})",
	       "exactly one");
	reject("canvas_run", R"({"request_id":"r","revision":"0","node_ids":[]})", "node_ids");
	reject("canvas_run", submit + R"(,"revision_node":"n"})", "revision_version");
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", R"({"view":"runs"})", &result), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(result.data, "items")), 0);
	EXPECT_EQ(Revision(), "0");
}

TEST_F(FastcgiCanvasToolTest, RunPollingYieldsToWorkersWithoutBlockingPagination)
{
	ASSERT_EQ(canvas_execution_tools_register(&registry, context, nullptr, store), NB_OK);
	struct tool_handle handle NB_CLEANUP(tool_handle_release) = {};
	ASSERT_EQ(tool_registry_task_acquire(&registry, &handle), NB_OK);
	auto guard = handle.task_adapter->retry_blocker;
	ASSERT_NE(guard, nullptr);
	char run[] = "canvas_run";
	char inspect[] = "canvas_inspect";
	char wait[] = "wait_agent";
	char page[] = R"({"view":"runs"})";
	struct react_step steps[4] = {};
	for (auto &step : steps) {
		step.type = REACT_STEP_OBSERVATION;
		step.tool_name = inspect;
		step.tool_args = page;
	}

	char request[] = R"({"request_id":"batch"})";
	char active[] = R"({"data":{"items":[{"id":"batch","status":"running"}]}})";
	char done[] = R"({"data":{"items":[{"id":"batch","status":"failed"}]}})";
	steps[0].tool_args = request;
	steps[1].content = active;
	steps[2].content = active;
	steps[0].tool_name = run;
	steps[0].next = &steps[1];
	bool stop = false;
	EXPECT_EQ(guard(steps, inspect, page, &stop), nullptr);
	steps[1].next = &steps[2];
	EXPECT_NE(guard(steps, inspect, page, &stop), nullptr);
	EXPECT_NE(guard(steps, "exec", R"({"command":"sleep 15"})", &stop), nullptr);
	EXPECT_EQ(guard(steps, inspect, R"({"view":"runs","offset":10})", &stop), nullptr);
	EXPECT_EQ(guard(steps, inspect, R"({"view":"assets"})", &stop), nullptr);
	EXPECT_FALSE(stop);
	steps[2].content = done;
	EXPECT_EQ(guard(steps, "exec", "{}", &stop), nullptr);
	steps[2].content = active;
	steps[2].next = &steps[3];
	steps[3].tool_name = wait;
	EXPECT_EQ(guard(steps, inspect, page, &stop), nullptr);
}

TEST_F(FastcgiCanvasToolTest, RetryGuardAllowsCorrectedDispatch)
{
	ASSERT_EQ(canvas_execution_tools_register(&registry, context, nullptr, store), NB_OK);
	struct tool_handle handle NB_CLEANUP(tool_handle_release) = {};
	ASSERT_EQ(tool_registry_task_acquire(&registry, &handle), NB_OK);
	auto guard = handle.task_adapter->retry_blocker;
	ASSERT_NE(guard, nullptr);
	char name[] = "canvas_run";
	char args[] = R"({"node_ids":["a","b"],"direct":true})";
	struct react_step failure = {};
	failure.type = REACT_STEP_OBSERVATION;
	failure.tool_name = name;
	failure.tool_args = args;
	failure.error_code = NB_ERR_INVAL;
	bool stop = false;
	EXPECT_EQ(guard(&failure, name, R"({"node_ids":["a","b"]})", &stop), nullptr);
	EXPECT_EQ(guard(&failure, name,
		R"({"request_id":"job","revision":"0","node_ids":["a"]})", &stop), nullptr);
	EXPECT_NE(guard(&failure, "memory", "{}", &stop), nullptr);
	struct react_step success = {};
	success.type = REACT_STEP_OBSERVATION;
	success.tool_name = name;
	failure.next = &success;
	EXPECT_EQ(guard(&failure, "memory", "{}", &stop), nullptr);
}

TEST_F(FastcgiCanvasToolTest, LayoutIsAtomicReplayableUndoableAndPreservesGenerationState)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"a","kind":"note","text":"# Original Markdown","x":0,"y":0,"width":280,"height":220},
{"id":"b","kind":"note","text":"Reference B","x":0,"y":300,"width":280,"height":220},
{"id":"c","kind":"generation","modality":"text","prompt":"C","x":700,"y":0,"width":360,"height":440,
"status":"completed","versions":[{"id":"v","text":"# Result","prompt":"C","created_at":1}],"final_version":"v"},
{"id":"d","kind":"generation","modality":"text","prompt":"D","x":700,"y":500,"width":360,"height":440}],
"edges":[{"id":"ad","source":"a","target":"d"},{"id":"bc","source":"b","target":"c"}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &board), NB_OK);
	std::string before = Document();
	const std::string layout = "[{\"op\":\"layout\",\"node_ids\":[\"a\",\"b\",\"d\",\"c\"]}]";
	ASSERT_EQ(Apply("tidy", board.revision, layout), NB_OK);
	cJSON *after NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(Document().c_str());
	cJSON *items = cJSON_GetObjectItemCaseSensitive(after, "items");
	cJSON *a = cJSON_GetArrayItem(items, 0), *b = cJSON_GetArrayItem(items, 1);
	cJSON *c = cJSON_GetArrayItem(items, 2), *d = cJSON_GetArrayItem(items, 3);
	auto number = [](const cJSON *item, const char *key) {
		return cJSON_GetObjectItemCaseSensitive(item, key)->valuedouble;
	};
	EXPECT_LT(number(a, "x") + number(a, "width"), number(d, "x"));
	EXPECT_GT((number(a, "y") - number(b, "y")) * (number(d, "y") - number(c, "y")), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "status")),
		     "completed");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(c, "final_version")),
		     "v");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(a, "text")),
		     "# Original Markdown");
	std::string arranged = Document();
	EXPECT_EQ(Apply("tidy", board.revision, layout), NB_OK);
	EXPECT_EQ(Document(), arranged);
	const struct permission_policy readonly_policy = {PERMISSION_READ_ONLY, PERMISSION_NEVER,
							  PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &readonly_policy), NB_OK);
	EXPECT_NE(Apply("denied-layout", Revision(), "[{\"op\":\"layout\"}]"), NB_OK);
	EXPECT_EQ(Document(), arranged);
	const struct permission_policy full_policy = {PERMISSION_FULL, PERMISSION_NEVER,
						      PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &full_policy), NB_OK);
	ASSERT_EQ(Apply("undo-layout", Revision(), "[{\"op\":\"undo\",\"request_id\":\"tidy\"}]"),
		  NB_OK);
	EXPECT_EQ(Document(), before);
	EXPECT_NE(Apply("invalid-layout", Revision(),
			"[{\"op\":\"rename\",\"node_id\":\"a\",\"name\":\"Discard\"},{\"op\":"
			"\"layout\",\"direction\":\"invalid\"}]"),
		  NB_OK);
	EXPECT_EQ(Document(), before);
	EXPECT_NE(Apply("unknown-layout", Revision(),
			"[{\"op\":\"layout\",\"node_ids\":[\"missing\"]}]"),
		  NB_OK);
	EXPECT_EQ(Document(), before);
}

static void canvas_image_fixture_cleanup(nb_buf *path)
{
	if (!nb_buf_empty(path))
		nb_file_remove(nb_buf_cstr(path), nullptr);

	nb_buf_destroy(path);
}

TEST_F(FastcgiCanvasToolTest, LayoutReservesImageAspectRatioWithoutChangingSavedSizes)
{
	nb_buf path NB_CLEANUP(canvas_image_fixture_cleanup) = {};
	nb_buf bytes NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(nb_file_temp_in(&path, "/tmp", nullptr, nullptr), NB_OK);
	ASSERT_EQ(nb_base64_decode(NB_STR_LIT("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwC"
					      "AAAAC0lEQVR42mP8/x8AAwMCAO+jF6kAAAAASUVORK5CYII="),
				   NB_B64_STD, &bytes, nullptr),
		  NB_OK);
	ASSERT_EQ(nb_file_write_all(nb_buf_cstr(&path), nb_buf_cstr(&bytes), bytes.len, nullptr),
		  NB_OK);
	const char *filename = strrchr(nb_buf_cstr(&path), '/') + 1;
	std::string recorded_path = std::string(owner) + "/" + filename;
	char asset[64] = {};
	ASSERT_EQ(store_artifact_register(store, owner, "canvas-session", "image", "image/png",
					  "Pixel.png", recorded_path.c_str(),
					  static_cast<int64_t>(bytes.len), asset),
		  NB_OK);
	std::string operations =
		std::string("[{\"op\":\"add_file\",\"asset_id\":\"") + asset +
		"\",\"ref\":\"picture\"},{\"op\":\"add_generation\",\"modality\":\"text\","
		"\"prompt\":\"Describe\",\"ref\":\"caption\"},"
		"{\"op\":\"connect\",\"source\":\"@picture\",\"target\":\"@caption\"},"
		"{\"op\":\"layout\",\"direction\":\"down\",\"node_ids\":[\"@picture\",\"@caption\"]"
		"}]";
	ASSERT_EQ(Apply("image-layout", "0", operations), NB_OK);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(Document().c_str());
	cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	cJSON *picture = cJSON_GetArrayItem(items, 0), *caption = cJSON_GetArrayItem(items, 1);
	double y = cJSON_GetObjectItemCaseSensitive(picture, "y")->valuedouble;
	double width = cJSON_GetObjectItemCaseSensitive(picture, "width")->valuedouble;
	EXPECT_GE(cJSON_GetObjectItemCaseSensitive(caption, "y")->valuedouble, y + width + 400);
	EXPECT_EQ(cJSON_GetObjectItemCaseSensitive(picture, "height")->valuedouble, 240);
}

TEST(CanvasLayoutTest, HandlesTheMaximumVisibleGraphWithoutMutatingItsInput)
{
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(document, nullptr);
	cJSON *items = cJSON_AddArrayToObject(document, "items");
	cJSON *edges = cJSON_AddArrayToObject(document, "edges");
	cJSON *options NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_NE(options, nullptr);
	ASSERT_NE(items, nullptr);
	ASSERT_NE(edges, nullptr);
	for (int index = 0; index < 300; index++) {
		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		ASSERT_NE(item, nullptr);
		ASSERT_NE(cJSON_AddStringToObject(item, "id",
						  ("node-" + std::to_string(index)).c_str()),
			  nullptr);
		ASSERT_NE(cJSON_AddStringToObject(item, "kind", "generation"), nullptr);
		for (const auto &key : {"x", "y"}) {
			ASSERT_NE(cJSON_AddNumberToObject(item, key, 0), nullptr);
		}

		ASSERT_NE(cJSON_AddNumberToObject(item, "width", 280), nullptr);
		ASSERT_NE(cJSON_AddNumberToObject(item, "height", 220), nullptr);
		ASSERT_TRUE(cJSON_AddItemToArray(items, item));
		item = nullptr;
	}

	for (int index = 0; index < 900; index++) {
		cJSON *edge NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		ASSERT_NE(edge, nullptr);
		ASSERT_NE(cJSON_AddStringToObject(edge, "id",
						  ("edge-" + std::to_string(index)).c_str()),
			  nullptr);
		ASSERT_NE(cJSON_AddStringToObject(edge, "source",
						  ("node-" + std::to_string(index % 150)).c_str()),
			  nullptr);
		ASSERT_NE(
			cJSON_AddStringToObject(
				edge, "target",
				("node-" + std::to_string(150 + (index % 150 + index / 150) % 150))
					.c_str()),
			nullptr);
		ASSERT_TRUE(cJSON_AddItemToArray(edges, edge));
		edge = nullptr;
	}

	ASSERT_EQ(canvas_layout_compute(document, options, &result), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(result, "positions")), 300);
	EXPECT_EQ(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(items, 0), "x")->valuedouble,
		  0);
	cJSON_DeleteItemFromObjectCaseSensitive(document, "edges");
	edges = cJSON_AddArrayToObject(document, "edges");
	ASSERT_NE(edges, nullptr);
	for (int index = 0; index < 299; index++) {
		cJSON *edge NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		ASSERT_NE(edge, nullptr);
		std::string id = "edge-" + std::to_string(index);
		std::string source = "node-" + std::to_string(index);
		std::string target = "node-" + std::to_string(index + 1);
		ASSERT_NE(cJSON_AddStringToObject(edge, "id", id.c_str()), nullptr);
		ASSERT_NE(cJSON_AddStringToObject(edge, "source", source.c_str()), nullptr);
		ASSERT_NE(cJSON_AddStringToObject(edge, "target", target.c_str()), nullptr);
		ASSERT_TRUE(cJSON_AddItemToArray(edges, edge));
		edge = nullptr;
	}

	cJSON_Delete(result);
	result = nullptr;
	ASSERT_EQ(canvas_layout_compute(document, options, &result), NB_OK);
}

TEST(CanvasLayoutTest, KeepsEquivalentCardsInReadingOrder)
{
	const char *source = R"({"items":[
{"id":"z","kind":"generation","x":0,"y":0,"width":280,"height":220},
{"id":"a","kind":"generation","x":0,"y":0,"width":280,"height":220},
{"id":"m","kind":"generation","x":0,"y":0,"width":280,"height":220},
{"id":"sink","kind":"generation","x":0,"y":0,"width":280,"height":220}],
"edges":[{"id":"third","source":"z","target":"sink"},
{"id":"second","source":"a","target":"sink"},{"id":"first","source":"m","target":"sink"}]})";
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(source);
	cJSON *options NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_NE(document, nullptr);
	ASSERT_NE(options, nullptr);
	ASSERT_EQ(canvas_layout_compute(document, options, &result), NB_OK);
	auto y = [&](const char *id) {
		const cJSON *positions = cJSON_GetObjectItemCaseSensitive(result, "positions");
		for (const cJSON *position = positions->child; position;
		     position = position->next) {
			if (!strcmp(cJSON_GetStringValue(
					    cJSON_GetObjectItemCaseSensitive(position, "id")),
				    id))
				return cJSON_GetObjectItemCaseSensitive(position, "y")->valuedouble;
		}

		return 0.0;
	};
	EXPECT_LT(y("z"), y("a"));
	EXPECT_LT(y("a"), y("m"));
}

TEST_F(FastcgiCanvasToolTest, ToolsRespectFullAskAutoAndReadOnlyIncludingMissingAdapters)
{
	ASSERT_EQ(Apply("create", "0", "[{\"op\":\"add_note\",\"text\":\"Creative direction\"}]"),
		  NB_OK);
	std::string revision = Revision(), original = Document();
	cJSON *change =
		cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(result.data, "changes"), 0);
	std::string id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(change, "node_id"));
	std::string operations =
		"[{\"op\":\"rename\",\"node_id\":\"" + id + "\",\"name\":\"Brief\"}]";
	const std::vector<permission_policy> policies = {
		{PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL},
	};
	for (const auto &policy : policies) {
		ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
		EXPECT_NE(Apply("rename", revision, operations), NB_OK);
		EXPECT_EQ(Document(), original);
		EXPECT_EQ(tool_exec(&registry, "canvas_inspect", "{}", &result), NB_OK);
	}

	struct permission_policy ask = {PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST,
					PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &ask), NB_OK);
	tool_context_set_review_adapters(
	    context,
	    [](const struct tool_operation *, struct permission_review *review, void *) -> int {
		    review->verdict = TOOL_OP_DENY;
		    return NB_OK;
	    },
	    nullptr, nullptr, nullptr);
	EXPECT_NE(Apply("rename", revision, operations), NB_OK);
	EXPECT_EQ(Document(), original);
	tool_context_set_review_adapters(
	    context,
	    [](const struct tool_operation *, struct permission_review *review, void *) -> int {
		    review->verdict = TOOL_OP_ALLOW;
		    return NB_OK;
	    },
	    nullptr, nullptr, nullptr);
	ASSERT_EQ(Apply("rename", revision, operations), NB_OK);
	revision = Revision();
	ask.reviewer = PERMISSION_MODEL;
	ASSERT_EQ(tool_context_set_permission_policy(context, &ask), NB_OK);
	tool_context_set_review_adapters(
	    context, nullptr, nullptr,
	    [](const struct tool_operation *, struct permission_review *review, void *) -> int {
		    review->verdict = TOOL_OP_ALLOW;
		    return NB_OK;
	    },
	    nullptr);
	EXPECT_EQ(Apply("rename-auto", revision, operations), NB_OK);
}

TEST_F(FastcgiCanvasToolTest, ResolvesTrustedBindingsAndRemovesLegacyTools)
{
	EXPECT_EQ(tool_borrow(&registry, "canvas_read"), nullptr);
	EXPECT_EQ(tool_borrow(&registry, "canvas_update"), nullptr);
	ASSERT_NE(tool_borrow(&registry, "canvas_inspect"), nullptr);
	ASSERT_NE(tool_borrow(&registry, "canvas_apply"), nullptr);
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", "{}", &result), NB_OK);
	EXPECT_EQ(cJSON_GetObjectItemCaseSensitive(result.data, "nodes"), nullptr);
	EXPECT_STREQ(
	    cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result.data, "revision")), "0");
	ASSERT_EQ(store_session_attach(store, editor, "another-owner-session", 1), NB_OK);
	runtime.user_id = editor;
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", "{}", &result), NB_OK);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(result.data, "item_count")),
		  0);
	runtime.user_id = owner;
	runtime.memory_session_id = 99;
	EXPECT_EQ(tool_exec(&registry, "canvas_inspect", "{}", &result), NB_ERR_NOT_FOUND);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
			 cJSON_GetObjectItemCaseSensitive(result.envelope, "error"), "code")),
		     "canvas_unavailable");
	runtime.agent_depth = 1;
	runtime.root_session_id = 1;
	EXPECT_EQ(tool_exec(&registry, "canvas_inspect", "{}", &result), NB_OK);
	runtime.root_session_id = 0;
	EXPECT_EQ(tool_exec(&registry, "canvas_inspect", "{}", &result), NB_ERR_NOT_FOUND);
}

TEST_F(FastcgiCanvasToolTest, BatchesAreStrictAtomicIdempotentAndUndoable)
{
	const std::string create = R"([{"op":"add_note","text":"Original","ref":"brief"},
{"op":"rename","node_id":"@brief","name":"Scene one"},
{"op":"add_generation","modality":"video","prompt":"A scene","ref":"render"},
{"op":"connect","source":"@brief","target":"@render"}])";
	ASSERT_EQ(Apply("create-scene", "0", create), NB_OK);
	const std::string saved = Document(), revision = Revision();
	EXPECT_EQ(Apply("create-scene", "0", create), NB_OK);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.data, "replayed")));
	EXPECT_EQ(Document(), saved);
	EXPECT_EQ(Apply("create-scene", revision, "[{\"op\":\"add_note\",\"text\":\"Other\"}]"),
		  NB_ERR_EXISTS);
	EXPECT_EQ(Apply("stale", "0", create), NB_ERR_AGAIN);
	for (const auto *operations :
	     {"[{\"op\":\"add_note\",\"text\":\"Discard\"},{\"op\":\"move\",\"node_id\":"
	      "\"missing\",\"x\":0,\"y\":0}]",
	      "[{\"op\":\"add_note\",\"text\":\"Discard\",\"versions\":[]}]",
	      "[{\"op\":\"add_note\",\"text\":\"Discard\",\"x\":-100001}]",
	      "[{\"op\":\"unknown\"}]", "[{\"op\":\"add_note\",\"text\":3}]",
	      "[{\"op\":\"add_note\",\"text\":\"Discard\",\"ref\":\"same\"},{\"op\":\"add_note\","
	      "\"text\":\"Discard\",\"ref\":\"same\"}]",
	      "[{\"op\":\"undo\",\"request_id\":\"create-scene\"},{\"op\":\"add_note\",\"text\":"
	      "\"Other\"}]"}) {
		EXPECT_NE(Apply("invalid", revision, operations), NB_OK);
		EXPECT_EQ(Document(), saved);
	}

	ASSERT_EQ(
	    Apply("undo-scene", revision, "[{\"op\":\"undo\",\"request_id\":\"create-scene\"}]"),
	    NB_OK);
	cJSON *undone NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(Document().c_str());
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(undone, "items")), 0);
	ASSERT_EQ(
	    Apply("redo-scene", Revision(), "[{\"op\":\"undo\",\"request_id\":\"undo-scene\"}]"),
	    NB_OK);
	EXPECT_EQ(Document(), saved);
	ASSERT_EQ(
	    Apply("later-edit", Revision(), "[{\"op\":\"add_note\",\"text\":\"Keep later edit\"}]"),
	    NB_OK);
	const std::string later = Document();
	EXPECT_EQ(
	    Apply("unsafe-undo", Revision(), "[{\"op\":\"undo\",\"request_id\":\"create-scene\"}]"),
	    NB_ERR_AGAIN);
	EXPECT_EQ(Document(), later);
}

TEST_F(FastcgiCanvasToolTest, ServerResolvesAssetsAndPreventsForgedMetadataOrDuplicateFiles)
{
	char asset[64] = {}, foreign[64] = {}, unrelated[64] = {};
	const std::string path = std::string(owner) + "/result.mp4";
	ASSERT_EQ(store_artifact_register(store, owner, "canvas-session", "video", "video/mp4",
					  "result.mp4", path.c_str(), 1000, asset),
		  NB_OK);
	ASSERT_EQ(store_artifact_register(store, editor, "other", "video", "video/mp4",
					  "foreign.mp4", "foreign.mp4", 1000, foreign),
		  NB_OK);
	ASSERT_EQ(store_artifact_register(store, owner, "other", "video", "video/mp4", "other.mp4",
					  "other.mp4", 1000, unrelated),
		  NB_OK);
	const std::string operations = std::string("[{\"op\":\"add_file\",\"asset_id\":\"") +
				       asset + "\",\"name\":\"Fight scene\"}]";
	ASSERT_EQ(Apply("add-video", "0", operations), NB_OK);
	const std::string saved = Document();
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(saved.c_str());
	cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	cJSON *file = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(items, 0), "file");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(file, "path")),
		     "result.mp4");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(file, "artifact")),
		     asset);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(file, "name")),
		     "Fight scene");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(file, "size_bytes")), 1000);
	ASSERT_EQ(Apply("reuse-video", Revision(), operations), NB_OK);
	EXPECT_EQ(Document(), saved);
	for (const char *id : {foreign, unrelated}) {
		const std::string invalid =
		    std::string("[{\"op\":\"add_file\",\"asset_id\":\"") + id + "\"}]";
		EXPECT_NE(Apply("invalid-asset", Revision(), invalid), NB_OK);
		EXPECT_EQ(Document(), saved);
	}

	EXPECT_NE(Apply("forge-metadata", Revision(),
			std::string("[{\"op\":\"add_file\",\"asset_id\":\"") + asset +
			    "\",\"file\":{\"path\":\"private.mp4\"}}]"),
		  NB_OK);
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", "{\"view\":\"assets\"}", &result), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(result.data, "items")), 1);
	for (const auto *input : {"{\"limit\":0}", "{\"offset\":-1}", "{\"view\":\"versions\"}",
				  "{\"document\":{}}", "{\"limit\":21}", "{\"offset\":1.5}"})
		EXPECT_EQ(tool_exec(&registry, "canvas_inspect", input, &result), NB_ERR_INVAL);

	std::string display_name;
	for (int count = 0; count < 100; count++)
		display_name += "场";

	const char *node = cJSON_GetStringValue(
	    cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(items, 0), "id"));
	EXPECT_EQ(Apply("unicode-name", Revision(),
			std::string("[{\"op\":\"rename\",\"node_id\":\"") + node +
			    "\",\"name\":\"" + display_name + "\"}]"),
		  NB_OK);
}

TEST_F(FastcgiCanvasToolTest, CommandsRetainVersionsAndInvalidateDependents)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[{
"id":"script","kind":"generation","modality":"text","prompt":"Original",
"x":0,"y":0,"width":360,"height":440,"status":"completed","output_text":"First",
"versions":[{"id":"first","text":"First","prompt":"Original","created_at":1,
"internal_payload":"Retain in storage only"},
{"id":"second","text":"Second","prompt":"Original","created_at":2}],
"active_version":"first","final_version":"first"},
{"id":"render","kind":"generation","modality":"video","prompt":"Render",
"x":400,"y":0,"width":360,"height":440,"status":"completed","versions":[]}],
"edges":[{"id":"wire","source":"script","target":"render","type":"text"}]})";
	struct fcgi_canvas_board initial NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &initial), NB_OK);
	ASSERT_EQ(
	    Apply("choose-version", initial.revision,
		  "[{\"op\":\"select_version\",\"node_id\":\"script\",\"version_id\":\"second\"},{"
		  "\"op\":\"rename\",\"node_id\":\"script\",\"name\":\"Scene one\"}]"),
	    NB_OK);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(Document().c_str());
	cJSON *items = cJSON_GetObjectItemCaseSensitive(document, "items");
	cJSON *script = cJSON_GetArrayItem(items, 0), *render = cJSON_GetArrayItem(items, 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(script, "output_text")),
		     "Second");
	EXPECT_STREQ(
	    cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(script, "final_version")),
	    "first");
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(script, "versions")), 2);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(render, "status")),
		     "stale");
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect",
			    "{\"view\":\"versions\",\"node_id\":\"script\",\"limit\":1}", &result),
		  NB_OK);
	EXPECT_EQ(cJSON_GetObjectItemCaseSensitive(
		      cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(result.data, "items"), 0),
		      "internal_payload"),
		  nullptr);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.data, "has_more")));
	EXPECT_EQ(
	    cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(result.data, "next_offset")), 1);
	const std::string saved = Document();
	EXPECT_EQ(Apply("cyclic", Revision(),
			"[{\"op\":\"connect\",\"source\":\"render\",\"target\":\"script\"}]"),
		  NB_ERR_INVAL);
	EXPECT_EQ(Document(), saved);
	ASSERT_EQ(
	    Apply("disconnect", Revision(), "[{\"op\":\"disconnect\",\"connection_id\":\"wire\"}]"),
	    NB_OK);
	ASSERT_EQ(Apply("remove", Revision(), "[{\"op\":\"remove\",\"node_id\":\"render\"}]"),
		  NB_OK);
	ASSERT_EQ(
	    Apply("mark-final", Revision(),
		  "[{\"op\":\"mark_final\",\"node_id\":\"script\",\"version_id\":\"second\"}]"),
	    NB_OK);
}

TEST_F(FastcgiCanvasTest, AtomicRevisionRejectsStaleWritersAndSurvivesReload)
{
	struct fcgi_canvas_board initial NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &initial), NB_OK);
	EXPECT_STREQ(initial.revision, "0");
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", note, &saved), NB_OK);
	EXPECT_EQ(strlen(saved.revision), 64u);
	struct fcgi_canvas_board rejected NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, "0", empty, &rejected),
		  NB_ERR_AGAIN);
	struct fcgi_canvas_board read NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &read), NB_OK);
	EXPECT_STREQ(read.document, note);
	EXPECT_STREQ(read.revision, saved.revision);
}

TEST_F(FastcgiCanvasTest, CreativeVersionsPersistAndInvalidChoicesLeaveTheBoardUnchanged)
{
	const std::string document = R"({"format":"morph.canvas","version":1,"items":[{
"id":"creation","kind":"generation","modality":"text","prompt":"A headline",
"x":0,"y":0,"width":360,"height":440,"output_text":"First draft",
"versions":[{"id":"first","text":"First draft","prompt":"Warm","created_at":1},
{"id":"second","text":"Second draft","prompt":"Shorter","created_at":2}],
"active_version":"first","final_version":"first"}]})";
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", document.c_str(), &saved),
		  NB_OK);
	struct fcgi_canvas_board read NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &read), NB_OK);
	EXPECT_STREQ(read.document, document.c_str());
	const std::vector<std::pair<std::string, std::string>> invalid_fields = {
	    {"\"final_version\":\"first\"", "\"final_version\":\"missing\""},
	    {"\"id\":\"second\"", "\"id\":\"first\""},
	    {"\"created_at\":2", "\"created_at\":-1"},
	    {"\"text\":\"Second draft\"", "\"text\":\"Second draft\",\"file_id\":\"file\""},
	    {"\"text\":\"Second draft\"", "\"file_id\":\"\""},
	};
	for (const auto &field : invalid_fields) {
		std::string invalid = document;
		invalid.replace(invalid.find(field.first), field.first.size(), field.second);
		struct fcgi_canvas_board rejected NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
		EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, saved.revision,
					   invalid.c_str(), &rejected),
			  NB_ERR_INVAL);
	}

	struct fcgi_canvas_board unchanged NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &unchanged), NB_OK);
	EXPECT_STREQ(unchanged.document, document.c_str());
	EXPECT_STREQ(unchanged.revision, saved.revision);
	cJSON *legacy NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(document.c_str());
	ASSERT_NE(legacy, nullptr);
	cJSON *creation = cJSON_GetArrayItem(cJSON_GetObjectItem(legacy, "items"), 0);
	cJSON_DeleteItemFromObject(creation, "versions");
	cJSON_DeleteItemFromObject(creation, "active_version");
	cJSON_DeleteItemFromObject(creation, "final_version");
	char *legacy_json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(legacy);
	ASSERT_NE(legacy_json, nullptr);
	struct fcgi_canvas_board stale NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	EXPECT_EQ(
	    canvas_board_put(store, "canvas-session", owner, saved.revision, legacy_json, &stale),
	    NB_ERR_STALE);
}

TEST_F(FastcgiCanvasTest, ExactlyOneConcurrentCreatorCommits)
{
	std::atomic<int> success{0}, conflict{0};
	std::vector<std::thread> writers;
	for (int index = 0; index < 8; index++) {
		writers.emplace_back([&]() {
			struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
			int rc =
			    canvas_board_put(store, "canvas-session", owner, "0", note, &board);
			if (rc == NB_OK)
				success++;
			else if (rc == NB_ERR_AGAIN)
				conflict++;
		});
	}

	for (auto &writer : writers)
		writer.join();

	EXPECT_EQ(success, 1);
	EXPECT_EQ(conflict, 7);
}

TEST_F(FastcgiCanvasTest, MembersCannotExpandAuthorityAndRevocationTakesEffect)
{
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", note, &saved), NB_OK);
	struct fcgi_canvas_board denied NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	EXPECT_EQ(canvas_board_get(store, "canvas-session", editor, &denied), NB_ERR_NOT_PERMITTED);
	ASSERT_EQ(canvas_board_members(store, "canvas-session", owner, "editor", "editor"), NB_OK);
	ASSERT_EQ(canvas_board_members(store, "canvas-session", owner, "viewer", "viewer"), NB_OK);
	EXPECT_EQ(canvas_board_members(store, "canvas-session", editor, "viewer", "editor"),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(canvas_board_put(store, "canvas-session", viewer, saved.revision, empty, &denied),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(canvas_board_put(store, "canvas-session", editor, saved.revision, empty, &denied),
		  NB_OK);
	ASSERT_EQ(canvas_board_members(store, "canvas-session", owner, "editor", "remove"), NB_OK);
	struct fcgi_canvas_board revoked NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	EXPECT_EQ(canvas_board_get(store, "canvas-session", editor, &revoked),
		  NB_ERR_NOT_PERMITTED);
}

TEST_F(FastcgiCanvasTest, ViewerCommentsAreAttributedAndFileAccessRequiresAnExactCard)
{
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", note, &saved), NB_OK);
	ASSERT_EQ(canvas_board_members(store, "canvas-session", owner, "viewer", "viewer"), NB_OK);
	ASSERT_EQ(canvas_board_comment(store, "canvas-session", viewer, "brief", "Looks good"),
		  NB_OK);
	char *snapshot NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_board_snapshot(store, "canvas-session", viewer, &snapshot), NB_OK);
	EXPECT_NE(std::string(snapshot).find("\"author\":\"viewer\""), std::string::npos);
	char user[64], root[16];
	char *path NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(
	    canvas_board_file(store, "canvas-session", viewer, "not-a-card", user, root, &path),
	    NB_ERR_NOT_FOUND);
	EXPECT_EQ(path, nullptr);
}

TEST_F(FastcgiCanvasTest, InvalidOrDuplicateItemsLeaveTheBoardUnchanged)
{
	struct fcgi_canvas_board rejected NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, "0", "{}", &rejected),
		  NB_ERR_INVAL);
	const char *invalid = "{\"format\":\"morph.canvas\",\"version\":2,\"items\":[]}";
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, "0", invalid, &rejected),
		  NB_ERR_INVAL);
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &board), NB_OK);
	EXPECT_STREQ(board.revision, "0");
}

TEST_F(FastcgiCanvasTest, GraphValidationRejectsMismatchedTypesAndCycles)
{
	const char *nodes = "{\"format\":\"morph.canvas\",\"version\":1,\"items\":["
			    "{\"id\":\"text\",\"kind\":\"generation\",\"modality\":\"text\","
			    "\"prompt\":\"Brief\","
			    "\"x\":0,\"y\":0,\"width\":280,\"height\":240},"
			    "{\"id\":\"image\",\"kind\":\"generation\",\"modality\":\"image\","
			    "\"prompt\":\"Poster\","
			    "\"x\":320,\"y\":0,\"width\":280,\"height\":240}],\"edges\":";
	std::string invalid =
	    std::string(nodes) +
	    "[{\"id\":\"a\",\"source\":\"text\",\"target\":\"image\",\"type\":\"video\"}]}";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, "0", invalid.c_str(), &board),
		  NB_ERR_INVAL);
	invalid = std::string(nodes) + "[{\"id\":\"a\",\"source\":\"text\",\"target\":\"image\"},"
				       "{\"id\":\"b\",\"source\":\"image\",\"target\":\"text\"}]}";
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, "0", invalid.c_str(), &board),
		  NB_ERR_INVAL);
	std::string valid =
	    std::string(nodes) +
	    "[{\"id\":\"a\",\"source\":\"text\",\"target\":\"image\",\"type\":\"text\"}]}";
	invalid = valid;
	invalid.insert(invalid.find("\"prompt\":\"Brief\""), "\"status\":123,");
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, "0", invalid.c_str(), &board),
		  NB_ERR_INVAL);
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, "0", valid.c_str(), &board),
		  NB_OK);
}

TEST_F(FastcgiCanvasTest, CommentsAreBoundedAndCannotTargetMissingItems)
{
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", note, &saved), NB_OK);
	EXPECT_EQ(canvas_board_comment(store, "canvas-session", owner, "missing", "Review"),
		  NB_ERR_NOT_FOUND);
	for (int index = 0; index < 500; index++) {
		ASSERT_EQ(canvas_board_comment(store, "canvas-session", owner, "brief", "Review"),
			  NB_OK);
	}

	EXPECT_EQ(canvas_board_comment(store, "canvas-session", owner, "brief", "Overflow"),
		  NB_ERR_RANGE);
}

TEST_F(FastcgiCanvasToolTest, ConcurrentIdenticalRequestsCreateOnlyOneNode)
{
	const std::string input = R"({"request_id":"concurrent-create","revision":"0",
"operations":[{"op":"add_note","text":"One node"}]})";
	std::atomic<bool> start{false};
	int statuses[2] = {NB_ERR_STATE, NB_ERR_STATE};
	std::string ids[2];
	std::vector<std::thread> workers;
	for (size_t index = 0; index < 2; index++) {
		workers.emplace_back([&, index] {
			while (!start.load())
				std::this_thread::yield();

			struct tool_result response NB_CLEANUP(tool_result_cleanup) = {};
			tool_result_init(&response);
			response.runtime = &runtime;
			statuses[index] =
			    tool_exec(&registry, "canvas_apply", input.c_str(), &response);
			cJSON *change = cJSON_GetArrayItem(
			    cJSON_GetObjectItemCaseSensitive(response.data, "changes"), 0);
			const char *id = cJSON_GetStringValue(
			    cJSON_GetObjectItemCaseSensitive(change, "node_id"));
			if (id)
				ids[index] = id;
		});
	}

	start.store(true);
	for (auto &worker : workers)
		worker.join();

	EXPECT_EQ(statuses[0], NB_OK);
	EXPECT_EQ(statuses[1], NB_OK);
	EXPECT_FALSE(ids[0].empty());
	EXPECT_EQ(ids[0], ids[1]);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(Document().c_str());
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(document, "items")), 1);
}

TEST_F(FastcgiCanvasToolTest, RetainsTheLatestSixteenBatchesWithoutLosingCurrentReplay)
{
	const std::string operations = "[{\"op\":\"add_note\",\"text\":\"A retained note\"}]";
	std::string latest_base;
	for (int index = 0; index < 18; index++) {
		latest_base = Revision();
		ASSERT_EQ(Apply("batch-" + std::to_string(index), latest_base, operations), NB_OK);
	}

	const std::string saved = Document();
	EXPECT_EQ(Apply("batch-0", "0", operations), NB_ERR_AGAIN);
	EXPECT_EQ(Apply("batch-17", latest_base, operations), NB_OK);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.data, "replayed")));
	EXPECT_EQ(
	    Apply("expired-undo", Revision(), "[{\"op\":\"undo\",\"request_id\":\"batch-0\"}]"),
	    NB_ERR_NOT_FOUND);
	EXPECT_EQ(Document(), saved);
}

static void canvas_file_store_cleanup(struct session_store **store)
{
	session_store_close(*store);
	*store = nullptr;
}

TEST_F(FastcgiCanvasTest, CommandReplayAndUndoSurviveStoreReopen)
{
	char path[] = "/tmp/morph-canvas-command-XXXXXX";
	int descriptor = mkstemp(path);
	ASSERT_GE(descriptor, 0);
	ASSERT_EQ(close(descriptor), 0);
	struct session_store *file_store NB_CLEANUP(canvas_file_store_cleanup) =
	    session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	char actor[64] = {};
	ASSERT_EQ(store_install_user(file_store, "owner", "canvas-test-password", actor), NB_OK);
	ASSERT_EQ(store_session_attach(file_store, actor, "durable", 1), NB_OK);
	cJSON *changes NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	ASSERT_NE(changes, nullptr);
	const char *request = "{\"revision\":\"0\",\"request_id\":\"persisted\",\"operations\":[]}";
	char *saved NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_command_commit(file_store, "durable", actor, "persisted", request, "0",
					note, changes, &saved),
		  NB_OK);
	session_store_close(file_store);
	file_store = session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	char *replayed NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(
	    canvas_command_replay(file_store, "durable", actor, "persisted", request, &replayed),
	    NB_OK);
	ASSERT_NE(replayed, nullptr);
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(file_store, "durable", actor, &board), NB_OK);
	char *restored NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_command_undo_document(file_store, "durable", actor, "persisted",
					       board.revision, &restored),
		  NB_OK);
	EXPECT_STREQ(restored, empty);
	ASSERT_EQ(store_session_forget(file_store, "durable", actor), NB_OK);
	ASSERT_EQ(store_session_attach(file_store, actor, "durable", 1), NB_OK);
	char *forgotten NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(
	    canvas_command_replay(file_store, "durable", actor, "persisted", request, &forgotten),
	    NB_OK);
	EXPECT_EQ(forgotten, nullptr);
	canvas_file_store_cleanup(&file_store);
	EXPECT_EQ(unlink(path), 0);
}

TEST_F(FastcgiCanvasToolTest, CreativeSettingsGroupsAndReferenceIntentAreAtomic)
{
	ASSERT_EQ(
		Apply("setup-creative", "0", R"([{"op":"add_frame","name":"Campaign","ref":"frame"},
{"op":"add_note","text":"Brief","ref":"brief"},
{"op":"add_generation","modality":"image","prompt":"Poster","ref":"poster"},
{"op":"set_group","node_id":"@poster","group_id":"@frame"},
{"op":"configure","node_id":"@poster","settings":{"model_key":"image-model","seed":42,"count":3}},
{"op":"connect","source":"@brief","target":"@poster"}])"),
		NB_OK);
	cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(Document().c_str());
	cJSON *items = cJSON_GetObjectItem(saved, "items");
	const char *frame =
		cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(items, 0), "id"));
	cJSON *poster = cJSON_GetArrayItem(items, 2);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(poster, "group")), frame);
	cJSON *edge = cJSON_GetArrayItem(cJSON_GetObjectItem(saved, "edges"), 0);
	std::string edge_id = cJSON_GetStringValue(cJSON_GetObjectItem(edge, "id"));
	ASSERT_EQ(Apply("reference-role", Revision(),
			"[{\"op\":\"set_reference\",\"connection_id\":\"" + edge_id +
				"\",\"role\":\"style\",\"strength\":0.4}]"),
		  NB_OK);
	std::string before = Document();
	EXPECT_NE(Apply("invalid-role", Revision(),
			"[{\"op\":\"set_reference\",\"connection_id\":\"" + edge_id +
				"\",\"role\":\"invented\",\"strength\":0.4}]"),
		  NB_OK);
	EXPECT_EQ(Document(), before);
}

TEST_F(FastcgiCanvasTest, SyncedTemplatesRespectPrivacyAcrossBoardsAndResourceRevisions)
{
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", note, &board), NB_OK);
	ASSERT_EQ(canvas_board_members(store, "canvas-session", owner, "editor", "editor"), NB_OK);
	ASSERT_EQ(store_session_attach(store, owner, "other-board", 2), NB_OK);
	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"name":"Private template","visibility":"personal","document":{"format":"morph.canvas","version":1,"items":[]}})");
	char *created NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", editor, "template", "private", "0",
				      value, &created),
		  NB_OK);
	cJSON *resource NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(created);
	std::string revision = cJSON_GetStringValue(cJSON_GetObjectItem(resource, "revision"));
	char *read NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(canvas_resource_get(store, "canvas-session", owner, "template", "private", &read),
		  NB_ERR_NOT_FOUND);
	EXPECT_NE(canvas_resource_remove(store, "canvas-session", owner, "template", "private",
					 revision.c_str()),
		  NB_OK);
	EXPECT_EQ(canvas_resource_put(store, "canvas-session", editor, "template", "private", "0",
				      value, nullptr),
		  NB_ERR_AGAIN);
	cJSON_ReplaceItemInObject(value, "visibility", cJSON_CreateString("board"));
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", editor, "template", "shared", "0",
				      value, nullptr),
		  NB_OK);
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "template", "shared", &read),
		  NB_OK);
	char *personal NB_CLEANUP(nb_charp_cleanup) = nullptr;
	cJSON_ReplaceItemInObject(value, "visibility", cJSON_CreateString("personal"));
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "template", "owner-private",
				      "0", value, nullptr),
		  NB_OK);
	ASSERT_EQ(canvas_resource_get(store, "other-board", owner, "template", "owner-private",
				      &personal),
		  NB_OK);
	char *history NB_CLEANUP(nb_charp_cleanup) = nullptr;
	struct fcgi_canvas_board next NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, board.revision, empty, &next),
		  NB_OK);
	ASSERT_EQ(canvas_resource_list(store, "canvas-session", owner, "history", &history), NB_OK);
	cJSON *snapshots NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(history);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(snapshots, "items")), 1);
	ASSERT_EQ(canvas_lane_attach(store, "canvas-session", owner, 1, 99), NB_OK);
	int64_t lane = 0;
	ASSERT_EQ(canvas_lane_get(store, "canvas-session", owner, 1, &lane), NB_OK);
	EXPECT_EQ(lane, 99);
	EXPECT_EQ(canvas_lane_get(store, "canvas-session", editor, 1, &lane), NB_ERR_NOT_PERMITTED);
	char root[64] = {};
	ASSERT_EQ(canvas_lane_root(store, owner, 99, root, sizeof(root)), NB_OK);
	EXPECT_STREQ(root, "canvas-session");
}

TEST_F(FastcgiCanvasTest, TasksUseOnlyMaterializedInputsInGenerationPlans)
{
	const char *document = R"({"format":"morph.canvas","version":1,"items":[
{"id":"source","kind":"generation","modality":"video","prompt":"Keep",
"x":0,"y":0,"width":360,"height":440},
{"id":"task","kind":"generation","modality":"audio","prompt":"Extract audio",
"settings":{"operation":"extract_audio"},"output_ids":["sound"],
"x":400,"y":0,"width":360,"height":440},
{"id":"sound","kind":"file","file":{"root":"workspace","path":"sound.m4a",
"name":"sound.m4a","mime":"audio/mp4","type":"file","size_bytes":99,"modified_at":10},
"x":400,"y":0,"width":360,"height":440},
{"id":"next","kind":"generation","modality":"text","prompt":"Describe",
"x":800,"y":0,"width":360,"height":440}],
"edges":[{"id":"input","source":"source","target":"task","type":"video"},
{"id":"output","source":"task","target":"next","type":"audio"}]})";
	cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(document);
	ASSERT_EQ(canvas_document_validate(parsed), NB_OK);
	cJSON *direct NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"node_ids":["task"]})");
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"node_ids":["next"]})");
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	EXPECT_EQ(canvas_run_plan(nullptr, owner, parsed, direct, &plan), NB_ERR_INVAL);
	ASSERT_EQ(canvas_run_plan(nullptr, owner, parsed, request, &plan), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(plan, "steps")), 1);
	cJSON *task = cJSON_GetArrayItem(cJSON_GetObjectItem(parsed, "items"), 1);
	cJSON_DeleteItemFromObject(task, "output_ids");
	cJSON *missing NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	EXPECT_EQ(canvas_run_plan(nullptr, owner, parsed, request, &missing), NB_ERR_NOT_FOUND);
	cJSON *settings = cJSON_GetObjectItem(task, "settings");
	ASSERT_TRUE(cJSON_AddStringToObject(settings, "model_key", "video"));
	EXPECT_EQ(canvas_document_validate(parsed), NB_ERR_INVAL);
}

TEST_F(FastcgiCanvasTest, DurablePlanAndResultSelectionRetainTheChosenTurnAsset)
{
	const char *document = R"({"format":"morph.canvas","version":1,"items":[
{"id":"image","kind":"generation","modality":"image","prompt":"Poster","x":0,"y":0,"width":360,"height":440,"settings":{"seed":42}},
{"id":"next","kind":"generation","modality":"text","prompt":"Describe it","x":400,"y":0,"width":360,"height":440}],
"edges":[{"id":"edge","source":"image","target":"next","role":"subject","strength":1}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", document, &board), NB_OK);
	cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(document);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"node_ids":["next"]})");
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_plan(nullptr, owner, parsed, request, &plan), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(plan, "steps")), 2);
	char fingerprint[65];
	ASSERT_EQ(canvas_run_fingerprint(parsed, "image", fingerprint), NB_OK);
	char first[64] = {}, second[64] = {};
	std::string prefix = std::string(owner) + "/";
	ASSERT_EQ(store_artifact_register_generated(
			  store, owner, "canvas-session", "image", "image/png", "first.png",
			  (prefix + "first.png").c_str(), 5,
			  R"({"turn_id":"owned-turn","tool":"img_gen"})", first),
		  NB_OK);
	ASSERT_EQ(store_artifact_register_generated(
			  store, owner, "canvas-session", "image", "image/png", "second.png",
			  (prefix + "second.png").c_str(), 5,
			  R"({"turn_id":"owned-turn","tool":"img_gen"})", second),
		  NB_OK);
	ASSERT_EQ(canvas_run_record(store, "canvas-session", owner, "image", "owned-turn", "Done",
				    fingerprint, first, nullptr),
		  NB_OK);
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &saved), NB_OK);
	cJSON *after NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(saved.document);
	cJSON *image = cJSON_GetArrayItem(cJSON_GetObjectItem(after, "items"), 0);
	cJSON *versions = cJSON_GetObjectItem(image, "versions");
	ASSERT_EQ(cJSON_GetArraySize(versions), 1);
	std::string active = cJSON_GetStringValue(cJSON_GetObjectItem(image, "active_version"));
	const char *file_id = nullptr;
	for (cJSON *version = versions->child; version; version = version->next) {
		if (active == cJSON_GetStringValue(cJSON_GetObjectItem(version, "id")))
			file_id = cJSON_GetStringValue(cJSON_GetObjectItem(version, "file_id"));
	}

	ASSERT_NE(file_id, nullptr);
	for (cJSON *item = cJSON_GetObjectItem(after, "items")->child; item; item = item->next) {
		if (!strcmp(file_id, cJSON_GetStringValue(cJSON_GetObjectItem(item, "id"))))
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
					     cJSON_GetObjectItem(item, "file"), "artifact")),
				     first);
	}

	EXPECT_EQ(canvas_document_object_count(cJSON_GetObjectItem(after, "items")), 2);
	ASSERT_EQ(canvas_run_record(store, "canvas-session", owner, "image", "owned-turn", "Done",
				    fingerprint, first, nullptr),
		  NB_OK);
	struct fcgi_canvas_board replay NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &replay), NB_OK);
	EXPECT_STREQ(saved.document, replay.document);
}

TEST(CanvasContractTest, RejectsChangedOrOmittedHardParametersAndUnselectedReferences)
{
	cJSON *contract NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"tool":"vid_gen",
"parameters":{"model_key":"movie","resolution":"720p","ratio":"16:9","duration":12,
"reference_images":["/tmp/pinned.png"]}})");
	cJSON *correct NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"model_key":"movie",
"resolution":"720p","ratio":"16:9","duration":12,"reference_images":["/tmp/pinned.png"],"prompt":"Animate"})");
	ASSERT_NE(contract, nullptr);
	ASSERT_NE(correct, nullptr);
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", correct), NB_OK);
	cJSON *resume NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(correct, true);
	cJSON_AddStringToObject(resume, "action", "resume");
	cJSON_AddStringToObject(resume, "task_id", "unrelated");
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", resume), NB_ERR_INVAL);
	EXPECT_EQ(canvas_run_contract_validate(contract, "img_gen", correct), NB_ERR_INVAL);
	const char *const keys[] = {"model_key", "resolution", "ratio", "duration", "reference_images"};
	for (const char *key : keys) {
		cJSON *missing NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(correct, true);
		cJSON_DeleteItemFromObjectCaseSensitive(missing, key);
		EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", missing), NB_ERR_INVAL);
	}

	cJSON *changed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(correct, true);
	cJSON_ReplaceItemInObjectCaseSensitive(changed, "model_key", cJSON_CreateString("other"));
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", changed), NB_ERR_INVAL);
	cJSON_ReplaceItemInObjectCaseSensitive(changed, "model_key", cJSON_CreateString("movie"));
	cJSON_AddStringToObject(changed, "mask", "/tmp/unselected.png");
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", changed), NB_ERR_INVAL);
}

TEST(CanvasContractTest, KeepsConfiguredDefaultsAndRequiresThePinnedMask)
{
	cJSON *defaults NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"tool":"img_gen","parameters":{}})");
	cJSON *prompt NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"prompt":"Create"})");
	EXPECT_EQ(canvas_run_contract_validate(defaults, "img_gen", prompt), NB_OK);
	cJSON_AddStringToObject(prompt, "size", "4096x4096");
	EXPECT_EQ(canvas_run_contract_validate(defaults, "img_gen", prompt), NB_ERR_INVAL);
	cJSON *masked NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"tool":"img_gen",
"parameters":{"mask":"/tmp/pinned-mask.png","reference_images":["/tmp/pinned-source.png"]}})");
	cJSON *wrong NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"prompt":"Change",
"reference_images":["/tmp/pinned-source.png"]})");
	EXPECT_EQ(canvas_run_contract_validate(masked, "img_gen", wrong), NB_ERR_INVAL);
	cJSON_AddStringToObject(wrong, "mask", "/tmp/replacement-mask.png");
	EXPECT_EQ(canvas_run_contract_validate(masked, "img_gen", wrong), NB_ERR_INVAL);
	cJSON_ReplaceItemInObjectCaseSensitive(wrong, "mask",
					       cJSON_CreateString("/tmp/pinned-mask.png"));
	EXPECT_EQ(canvas_run_contract_validate(masked, "img_gen", wrong), NB_OK);
}

TEST(CanvasContractTest, RejectsAmbiguousAndCaseVariantHardParameters)
{
	cJSON *contract NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"tool":"img_gen","parameters":{"size":"1024x1024"}})");
	const char *const ambiguous[] = {
		R"({"SIZE":"4096x4096","size":"1024x1024","prompt":"Create"})",
		R"({"size":"1024x1024","SIZE":"4096x4096","prompt":"Create"})",
		R"({"size":"1024x1024","size":"4096x4096","prompt":"Create"})",
		R"({"size":"1024x1024","REFERENCE_IMAGES":["/tmp/unselected.png"]})",
		R"({"size":"1024x1024","MODEL":"unselected-provider-model"})",
	};
	for (const char *input : ambiguous) {
		cJSON *parameters NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(input);
		EXPECT_EQ(canvas_run_contract_validate(contract, "img_gen", parameters),
			NB_ERR_INVAL);
	}

	cJSON *rectangle NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"tool":"img_gen",
"parameters":{"regions":[{"prompt":"Change","bbox":[0,0,10,10]}]}})");
	cJSON *duplicate NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"regions":[{
"prompt":"Change","bbox":[0,0,10,10],"BBOX":[0,0,100,100]}],"prompt":"Change"})");
	EXPECT_EQ(canvas_run_contract_validate(rectangle, "img_gen", duplicate), NB_ERR_INVAL);
}

TEST(CanvasContractTest, PreservesTextReferenceIntentAndPinnedSourceHashInCanonicalParameters)
{
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"items":[
{"id":"brief","kind":"note","text":"Keep the blue background"},
{"id":"image","kind":"generation","modality":"image","prompt":"Poster","settings":{
"source_sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"}}],
"edges":[{"source":"brief","target":"image","role":"style","strength":0.75}]})");
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	char *input NB_CLEANUP(nb_charp_cleanup) = nullptr;
	cJSON *contract NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_input(nullptr, "owner", document,
		cJSON_GetArrayItem(cJSON_GetObjectItem(document, "items"), 1), request,
		&input, &contract), NB_OK);
	ASSERT_NE(input, nullptr);
	EXPECT_NE(std::string(input).find("source_node_id=brief; role=style; strength=0.75"),
		std::string::npos);
	EXPECT_NE(std::string(input).find("Keep the blue background"), std::string::npos);
	cJSON *hard = cJSON_GetObjectItem(contract, "parameters");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(hard, "model_key")), "");
	EXPECT_FALSE(cJSON_HasObjectItem(hard, "source_sha256"));
	cJSON *parameters NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(hard, true);
	EXPECT_EQ(canvas_run_contract_validate(contract, "img_gen", parameters), NB_OK);
	cJSON_AddStringToObject(parameters, "source_sha256",
		"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
	EXPECT_EQ(canvas_run_contract_validate(contract, "img_gen", parameters), NB_ERR_INVAL);
}

TEST_F(FastcgiCanvasTest, AtomicResultCommitRejectsCancellationAndRollsBackRunOnBoardConflict)
{
	const char *document = R"({"format":"morph.canvas","version":1,"items":[
{"id":"text","kind":"generation","modality":"text","prompt":"Original",
"x":0,"y":0,"width":360,"height":440}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", document, &board), NB_OK);
	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"status":"running",
"request":{"request_id":"atomic-result","node_ids":["text"]},
"steps":[{"node_id":"text","status":"running","agent_id":"/root/text",
"turn_id":"child","prompt":"Original"}]})");
	cJSON_AddStringToObject(cJSON_GetObjectItem(value, "request"), "revision", board.revision);
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "atomic-result", "0",
		value, &run), NB_OK);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(run);
	const char *revision = cJSON_GetStringValue(cJSON_GetObjectItem(record, "revision"));
	cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(document);
	char fingerprint[65] = {};
	ASSERT_EQ(canvas_run_fingerprint(parsed, "text", fingerprint), NB_OK);
	struct fcgi_canvas_board before NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	char *prepared NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_run_prepare(store, "canvas-session", owner, "text", "child", "Result",
		fingerprint, "", cJSON_GetArrayItem(cJSON_GetObjectItem(value, "steps"), 0),
		&before, &prepared), NB_OK);
	cJSON *cancelled NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(value, true);
	cJSON_ReplaceItemInObjectCaseSensitive(cancelled, "status",
		cJSON_CreateString("cancelled"));
	cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(
		cJSON_GetObjectItem(cancelled, "steps"), 0), "status",
		cJSON_CreateString("cancelled"));
	char *stopped NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "atomic-result",
		revision, cancelled, &stopped), NB_OK);
	char *rejected NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(canvas_run_commit_result(store, "canvas-session", owner, "atomic-result",
		revision, value, before.revision, prepared, &rejected), NB_ERR_AGAIN);
	struct fcgi_canvas_board retained NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &retained), NB_OK);
	EXPECT_STREQ(retained.document, board.document);
	cJSON *stopped_record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(stopped);
	char *restarted NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "atomic-result",
		cJSON_GetStringValue(cJSON_GetObjectItem(stopped_record, "revision")), value,
		&restarted), NB_OK);
	cJSON *restarted_record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(restarted);
	cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(
		cJSON_GetObjectItem(parsed, "items"), 0), "prompt",
		cJSON_CreateString("New direction"));
	char *changed NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(parsed);
	struct fcgi_canvas_board edited NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, board.revision,
		changed, &edited), NB_OK);
	EXPECT_EQ(canvas_run_commit_result(store, "canvas-session", owner, "atomic-result",
		cJSON_GetStringValue(cJSON_GetObjectItem(restarted_record, "revision")), value,
		before.revision, prepared, &rejected), NB_ERR_AGAIN);
	char *unchanged NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "run", "atomic-result",
		&unchanged), NB_OK);
	EXPECT_STREQ(unchanged, restarted);
}

static int canvas_contract_media_call(const char *, struct tool_result *result, void *data)
{
	EXPECT_STREQ(result->runtime->image_source->sha256,
		"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
	EXPECT_EQ(result->runtime->image_source->width, 800);
	EXPECT_EQ(result->runtime->image_source->height, 600);
	int *calls = static_cast<int *>(data);
	(*calls)++;
	if (!strcmp(result->runtime->tool_call_id, "refused-image")) {
		result->failure.kind = TOOL_FAILURE_CONCURRENCY_LIMIT;
		return MORPH_ERR_API;
	}

	return tool_result_success_text_copy(result, "Generated");
}

TEST_F(FastcgiCanvasToolTest, ClaimedMediaGuardsSurviveChildCopiesAndBindActualCallProvenance)
{
	const char *document = R"({"format":"morph.canvas","version":1,"items":[
{"id":"image","kind":"generation","modality":"image","prompt":"Poster",
"x":0,"y":0,"width":360,"height":440}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", document, &board), NB_OK);
	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"status":"running",
"turn_id":"parent","completed":0,"total":1,"request":{"node_ids":["image"]},
"steps":[{"node_id":"image","status":"running","agent_id":"/root/image",
"turn_id":"child","tool_call_ids":[],"settings":{"source_width":800,"source_height":600,
"source_sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"contract":{"tool":"img_gen","modality":"image",
"model_key":"picture","parameters":{"model_key":"picture","size":"1024x1024"}}}]})");
	cJSON *request = cJSON_GetObjectItem(value, "request");
	cJSON_AddStringToObject(request, "request_id", "contract-run");
	cJSON_AddStringToObject(request, "revision", board.revision);
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "contract-run", "0",
				    value, &run), NB_OK);
	ASSERT_EQ(canvas_execution_tools_register(&registry, context, nullptr, store), NB_OK);
	int calls = 0;
	struct tool_spec spec = {};
	spec.name = "img_gen";
	spec.exec = canvas_contract_media_call;
	spec.input_schema = "{\"type\":\"object\"}";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.flags = TOOL_FLAG_MEDIA | TOOL_FLAG_MANAGED_STATE;
	spec.user_data = &calls;
	ASSERT_EQ(tool_register_borrow(&registry, &spec), NB_OK);
	struct tool_registry child NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &child);
	ASSERT_EQ(tool_registry_copy(&child, &registry), NB_OK);
	runtime.turn_id = "child";
	runtime.agent_id = "/root/image";
	runtime.agent_depth = 1;
	runtime.root_session_id = 1;
	runtime.tool_call_id = "approved-image";
	EXPECT_EQ(tool_exec(&child, "img_gen", R"({"prompt":"Poster","size":"1024x1024"})",
			    &result), NB_ERR_INVAL);
	EXPECT_EQ(tool_exec(&child, "img_gen",
		R"({"prompt":"Poster","size":"1024x1024","model_key":"other"})",
		&result), NB_ERR_INVAL);
	EXPECT_EQ(calls, 0);
	EXPECT_EQ(tool_exec(&child, "img_gen",
		R"({"prompt":"Poster","model_key":"picture","source_sha256":"fake"})", &result),
		NB_ERR_INVAL);
	const struct permission_policy readonly = {PERMISSION_READ_ONLY, PERMISSION_NEVER,
						   PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &readonly), NB_OK);
	EXPECT_LT(tool_exec(&child, "img_gen",
		R"({"prompt":"Poster","size":"1024x1024","model_key":"picture"})", &result), 0);
	EXPECT_EQ(calls, 0);
	char *denied NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "run", "contract-run",
				     &denied), NB_OK);
	EXPECT_STREQ(run, denied);
	const struct permission_policy full = {PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &full), NB_OK);
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	ASSERT_NE(state, nullptr);
	runtime.recovery = state.get();
	runtime.tool_call_id = "refused-image";
	const char *args = R"({"prompt":"Poster","size":"1024x1024","model_key":"picture"})";
	ASSERT_EQ(tool_exec(&child, "img_gen", args, &result), MORPH_ERR_API);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CONCURRENCY_LIMIT);
	EXPECT_EQ(tool_exec(&child, "img_gen", args, &result), NB_ERR_EXISTS);
	runtime.tool_call_id = "approved-image";
	EXPECT_EQ(tool_exec(&child, "img_gen",
		R"({"prompt":"Poster","size":"1024x1024","model_key":"other"})",
		&result), NB_ERR_INVAL);
	EXPECT_EQ(calls, 1);
	ASSERT_EQ(tool_exec(&child, "img_gen",
		R"({"prompt":"Poster","size":"1024x1024","model_key":"picture"})",
		&result), NB_OK);
	EXPECT_EQ(calls, 2);
	for (const char *id : {"approved-image", "second-attempt"}) {
		runtime.tool_call_id = id;
		EXPECT_EQ(tool_exec(&child, "img_gen",
			R"({"prompt":"Poster","size":"1024x1024","model_key":"picture"})",
			&result), NB_ERR_EXISTS);
		const auto *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			     "duplicate_submission");
		EXPECT_EQ(calls, 2);
	}

	char *stored NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "run", "contract-run",
				     &stored), NB_OK);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(stored);
	cJSON *saved_value = cJSON_GetObjectItem(record, "value");
	cJSON *step = cJSON_GetArrayItem(cJSON_GetObjectItem(saved_value, "steps"), 0);
	ASSERT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(step, "tool_call_ids")), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetArrayItem(
		cJSON_GetObjectItem(step, "tool_call_ids"), 0)), "approved-image");

	char wrong[64] = {}, changed_hash[64] = {}, correct[64] = {};
	std::string prefix = std::string(owner) + "/";
	ASSERT_EQ(store_artifact_register_generated(store, owner, "canvas-session",
		"image", "image/png",
		"wrong.png", (prefix + "wrong.png").c_str(), 5,
		R"({"turn_id":"child","agent_id":"/root/image","tool_call_id":"other-node",
"tool":"img_gen","parameters":{"model_key":"picture","size":"1024x1024"}})",
		wrong), NB_OK);
	ASSERT_EQ(store_artifact_register_generated(store, owner, "canvas-session",
		"image", "image/png", "changed.png", (prefix + "changed.png").c_str(), 5,
		R"({"turn_id":"child","agent_id":"/root/image","tool_call_id":"approved-image",
"tool":"img_gen","parameters":{"model_key":"picture","size":"1024x1024",
"source_sha256":"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"}})",
		changed_hash), NB_OK);
	ASSERT_EQ(store_artifact_register_generated(store, owner, "canvas-session",
		"image", "image/png",
		"correct.png", (prefix + "correct.png").c_str(), 5,
		R"({"turn_id":"child","agent_id":"/root/image","tool_call_id":"approved-image",
"tool":"img_gen","parameters":{"model_key":"picture","size":"1024x1024"}})",
		correct), NB_OK);
	cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(document);
	char fingerprint[65];
	ASSERT_EQ(canvas_run_fingerprint(parsed, "image", fingerprint), NB_OK);
	EXPECT_EQ(canvas_run_record(store, "canvas-session", owner, "image", "child", "",
		fingerprint, wrong, step), NB_ERR_NOT_FOUND);
	EXPECT_EQ(canvas_run_record(store, "canvas-session", owner, "image", "child", "",
		fingerprint, changed_hash, step), NB_ERR_NOT_FOUND);
	EXPECT_EQ(Document(), document);
	ASSERT_EQ(canvas_run_record(store, "canvas-session", owner, "image", "child", "",
		fingerprint, correct, step), NB_OK);
	EXPECT_NE(Document().find(correct), std::string::npos);
}

TEST_F(FastcgiCanvasToolTest, DispatchRevalidatesPendingVideoAndRetainsOnlyItsApprovedAsset)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"film","kind":"generation","modality":"video","prompt":"Animate",
"x":0,"y":0,"width":360,"height":440}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &board), NB_OK);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(source);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"request_id":"video-run","node_ids":["film"]})");
	cJSON_AddStringToObject(request, "revision", board.revision);
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_plan(nullptr, owner, document, request, &plan), NB_OK);
	auto *step = cJSON_GetArrayItem(cJSON_GetObjectItem(plan, "steps"), 0);
	cJSON_AddStringToObject(step, "dispatch", "direct");
	cJSON_AddItemToObject(step, "follow_controls", cJSON_Parse(R"({
"ratios":["9:16","3:4"],"sizes":[{"value":"720p"}],"duration_mode":"exact",
"min_duration":4,"max_duration":15})"));
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "video-run",
		"0", plan, &run), NB_OK);
	char *bound NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_execution_bind(store, "canvas-session", owner, "video-run",
		"parent", &bound), NB_OK);
	ASSERT_EQ(Apply("set-format", board.revision, R"([{"op":"configure","node_id":"film",
"settings":{"model_key":"","count":1,"ratio":"9:16","duration":10,"size":"720p"}}])"), NB_OK);

	runtime.turn_id = "parent";
	const char *diagnostic = nullptr;
	EXPECT_EQ(canvas_execution_check_spawn(store, &runtime, "video-run", "film",
					       &diagnostic), NB_ERR_INVAL);
	ASSERT_NE(diagnostic, nullptr);
	EXPECT_NE(strstr(diagnostic, "canvas_run"), nullptr);
	runtime.agent_id = "/root/film";
	runtime.agent_depth = 1;
	runtime.root_session_id = 1;
	runtime.turn_id = "child";
	runtime.permission_context = context;
	cJSON *wrong NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"run_id":"video-run","node_id":"film","owner_turn":"other"})");
	ASSERT_NE(wrong, nullptr);
	runtime.task = wrong;
	nb_buf input NB_CLEANUP(nb_buf_destroy) = {};
	EXPECT_EQ(canvas_execution_dispatch(nullptr, store, &runtime, &input), NB_ERR_NOT_PERMITTED);
	cJSON *correct NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"run_id":"video-run","node_id":"film","owner_turn":"parent"})");
	ASSERT_NE(correct, nullptr);
	runtime.task = correct;
	const permission_policy readonly = {PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST,
		PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &readonly), NB_OK);
	EXPECT_EQ(canvas_execution_dispatch(nullptr, store, &runtime, &input), NB_ERR_NOT_PERMITTED);
	const permission_policy automatic = {PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST,
		PERMISSION_MODEL};
	ASSERT_EQ(tool_context_set_permission_policy(context, &automatic), NB_OK);
	nb_buf_clear(&input);
	ASSERT_EQ(canvas_execution_dispatch(nullptr, store, &runtime, &input), NB_OK);
	EXPECT_NE(std::string(nb_buf_cstr(&input)).find("9:16"), std::string::npos);
	runtime.tool_call_id = "approved-film";
	const char *args = R"({"prompt":"Animate","model_key":"","duration":10,
"ratio":"9:16","resolution":"720p"})";
	cJSON *approval NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"agent_id":"/root/film","source_turn_id":"child"})");
	canvas_approval_source(store, "canvas-session", owner, approval);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(approval, "canvas_node_id")), "film");
	cJSON *unrelated NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"agent_id":"/root/film","source_turn_id":"another"})");
	canvas_approval_source(store, "canvas-session", owner, unrelated);
	EXPECT_FALSE(cJSON_HasObjectItem(unrelated, "canvas_node_id"));
	ASSERT_EQ(canvas_execution_validate_call(store, &runtime, "vid_gen", args, true), NB_OK);
	runtime.tool_call_id = "different-call";
	EXPECT_EQ(canvas_execution_validate_call(store, &runtime, "vid_gen", args, true),
		  NB_ERR_EXISTS);
	ASSERT_EQ(canvas_execution_finish(nullptr, store, &runtime, nullptr, nullptr),
		  NB_ERR_IN_PROGRESS);
	char *waiting NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "run", "video-run",
				     &waiting), NB_OK);
	cJSON *pending NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(waiting);
	ASSERT_NE(pending, nullptr);
	ASSERT_NE(strstr(waiting, "verify_until"), nullptr);
	EXPECT_EQ(canvas_execution_reconcile(nullptr, store, pending), NB_ERR_IN_PROGRESS);
	char asset[64] = {};
	ASSERT_EQ(store_artifact_register_generated(store, owner, "canvas-session", "video",
		"video/mp4", "film.mp4", (std::string(owner) + "/film.mp4").c_str(), 5,
		R"({"turn_id":"child","agent_id":"/root/film","tool_call_id":"approved-film",
"tool":"vid_gen","parameters":{"model_key":"","duration":10,"ratio":"9:16","resolution":"720p"}})",
		asset), NB_OK);
	ASSERT_EQ(canvas_execution_reconcile(nullptr, store, pending), NB_ERR_IN_PROGRESS);
	ASSERT_EQ(canvas_execution_finish(nullptr, store, &runtime, "Ready", nullptr), NB_OK);
	EXPECT_NE(Document().find(asset), std::string::npos);
	std::string retained = Document();
	ASSERT_EQ(canvas_execution_finish(nullptr, store, &runtime, "Again", nullptr), NB_OK);
	EXPECT_EQ(Document(), retained);
}

TEST_F(FastcgiCanvasToolTest, ExpiredVerificationDoesNotGenerateOrPublishAnotherResult)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"film","kind":"generation","modality":"video","prompt":"Animate",
"x":0,"y":0,"width":360,"height":440}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &board), NB_OK);
	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"status":"running",
"turn_id":"parent","completed":0,"total":1,"request":{"node_ids":["film"]},
"steps":[{"node_id":"film","status":"running","agent_id":"/root/film","dependencies":[],
"turn_id":"child","tool_call_ids":["approved"],"verify_until":1,"automatic":true,
"contract":{"tool":"vid_gen","modality":"video","parameters":{}}}]})");
	auto *request = cJSON_GetObjectItem(value, "request");
	cJSON_AddStringToObject(request, "revision", board.revision);
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "expired", "0",
				      value, &run), NB_OK);
	cJSON *pending NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(run);
	ASSERT_EQ(canvas_execution_reconcile(nullptr, store, pending), NB_ERR_IN_PROGRESS);
	char *saved NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "run", "expired",
				      &saved), NB_OK);
	EXPECT_NE(strstr(saved, "output_timeout"), nullptr);
	EXPECT_EQ(Document(), source);
}

TEST_F(FastcgiCanvasToolTest, MissingMediaFailsTheBranchWithoutClaimingAnotherWorkersFiles)
{
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"cover","kind":"generation","modality":"image","prompt":"Cover",
"x":0,"y":0,"width":360,"height":440},
{"id":"film","kind":"generation","modality":"video","prompt":"Film",
"x":400,"y":0,"width":360,"height":440}],
"edges":[{"id":"guide","source":"cover","target":"film","type":"image"}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", source, &board), NB_OK);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(source);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"request_id":"incomplete","node_ids":["film"]})");
	cJSON_AddStringToObject(request, "revision", board.revision);
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_plan(nullptr, owner, document, request, &plan), NB_OK);
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "incomplete",
		"0", plan, &run), NB_OK);
	char *bound NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_execution_bind(store, "canvas-session", owner, "incomplete",
		"parent", &bound), NB_OK);
	runtime.agent_id = "/root/cover";
	runtime.agent_depth = 1;
	runtime.root_session_id = 1;
	runtime.turn_id = "cover-turn";
	runtime.permission_context = context;
	cJSON *assigned NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"run_id":"incomplete","node_id":"cover","owner_turn":"parent"})");
	ASSERT_NE(assigned, nullptr);
	runtime.task = assigned;
	nb_buf input NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(canvas_execution_dispatch(nullptr, store, &runtime, &input), NB_OK);
	runtime.agent_id = "/root/sibling";
	EXPECT_EQ(canvas_execution_finish(nullptr, store, &runtime, "Done", nullptr), NB_OK);
	runtime.agent_id = "/root/cover";
	struct react_step observation = {};
	observation.type = REACT_STEP_OBSERVATION;
	observation.error_code = NB_ERR_PERMISSION;
	char tool[] = "img_gen";
	observation.tool_name = tool;
	EXPECT_EQ(canvas_execution_finish(nullptr, store, &runtime, "Done", &observation),
		  NB_ERR_PERMISSION);
	char *saved NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "run", "incomplete",
		&saved), NB_OK);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(saved);
	auto *value = cJSON_GetObjectItem(record, "value");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(value, "status")), "failed");
	auto *steps = cJSON_GetObjectItem(value, "steps");
	ASSERT_EQ(cJSON_GetArraySize(steps), 2);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(steps->child, "error_code")),
		     "permission_denied");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(steps->child->next, "error_code")),
		     "dependency_blocked");
	for (auto *step = steps->child; step; step = step->next) {
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(step, "retry")), "never");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(step, "status")), "failed");
	}


	EXPECT_EQ(Document(), source);
}

TEST_F(FastcgiCanvasTest, NumberedImageEditsValidateBoundsIdentityAndPinnedSourceSettings)
{
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
"format":"morph.canvas","version":1,"items":[{"id":"edit","kind":"generation",
"modality":"image","prompt":"Preserve face and lighting","x":0,"y":0,
"width":360,"height":440,"settings":{"operation":"inpaint","count":1,
"source_width":1000,"source_height":500,
"source_sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
"edits":[{"id":"1","region":{"x":10,"y":20,"width":30,"height":40},
"label":"Make jacket blue"},{"id":"2","region":{"x":20,"y":30,"width":10,"height":10},
"label":"Make buttons gold"}]}}]})");
	ASSERT_NE(document, nullptr);
	EXPECT_EQ(canvas_document_validate(document), NB_OK);
	auto invalid = [&](auto change) {
		cJSON *changed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(document, true);
		cJSON *node = cJSON_GetArrayItem(cJSON_GetObjectItem(changed, "items"), 0);
		cJSON *settings = cJSON_GetObjectItem(node, "settings");
		cJSON *edits = cJSON_GetObjectItem(settings, "edits");
		change(node, settings, edits);
		EXPECT_EQ(canvas_document_validate(changed), NB_ERR_INVAL);
	};
	for (const char *key : {"source_sha256", "source_width", "source_height"})
		invalid([&](cJSON *, cJSON *settings, cJSON *) {
			cJSON_DeleteItemFromObjectCaseSensitive(settings, key);
		});

	invalid([](cJSON *, cJSON *settings, cJSON *) {
		cJSON_ReplaceItemInObjectCaseSensitive(settings, "edits", cJSON_CreateArray());
	});
	invalid([](cJSON *, cJSON *, cJSON *edits) {
		for (int index = 2; index < 9; index++)
			cJSON_AddItemToArray(edits, cJSON_Duplicate(cJSON_GetArrayItem(edits, 0), true));
	});
	invalid([](cJSON *, cJSON *, cJSON *edits) {
		cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(edits, 0), "id",
			cJSON_CreateString("2"));
	});
	invalid([](cJSON *, cJSON *, cJSON *edits) {
		cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(edits, 0), "label",
			cJSON_CreateString(" \t\n"));
	});
	invalid([](cJSON *, cJSON *, cJSON *edits) {
		cJSON_AddStringToObject(cJSON_GetArrayItem(edits, 0), "id", "1");
	});
	for (const auto &change : std::vector<std::pair<const char *, double>>{
		{"x", -1}, {"width", 0}, {"x", 80}, {"height", 90}})
		invalid([&](cJSON *, cJSON *, cJSON *edits) {
			cJSON *region = cJSON_GetObjectItem(cJSON_GetArrayItem(edits, 0), "region");
			cJSON_ReplaceItemInObjectCaseSensitive(region, change.first,
				cJSON_CreateNumber(change.second));
		});

	invalid([](cJSON *, cJSON *settings, cJSON *) {
		cJSON_ReplaceItemInObjectCaseSensitive(settings, "operation",
			cJSON_CreateString("expand"));
	});
	invalid([](cJSON *, cJSON *settings, cJSON *edits) {
		cJSON_AddItemToObject(settings, "region", cJSON_Duplicate(
			cJSON_GetObjectItem(cJSON_GetArrayItem(edits, 0), "region"), true));
	});
	invalid([](cJSON *, cJSON *settings, cJSON *) {
		cJSON_ReplaceItemInObjectCaseSensitive(settings, "count", cJSON_CreateNumber(2));
	});
	invalid([](cJSON *node, cJSON *, cJSON *) {
		cJSON_ReplaceItemInObjectCaseSensitive(node, "modality", cJSON_CreateString("video"));
	});
}

TEST_F(FastcgiCanvasTest, ReuseRequiresAnUnbrokenChainAndNeverSkipsExplicitTargets)
{
	cJSON *doc NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
"format":"morph.canvas","version":1,"items":[
{"id":"a","kind":"generation","modality":"text","prompt":"A","status":"completed",
"output_text":"First","x":0,"y":0,"width":360,"height":440},
{"id":"b","kind":"generation","modality":"text","prompt":"B","status":"completed",
"output_text":"Second","x":400,"y":0,"width":360,"height":440},
{"id":"c","kind":"generation","modality":"text","prompt":"C","status":"completed",
"output_text":"Third","x":800,"y":0,"width":360,"height":440}],
"edges":[{"id":"ab","source":"a","target":"b","type":"text"},
{"id":"bc","source":"b","target":"c","type":"text"}]})");
	cJSON *items = cJSON_GetObjectItem(doc, "items");
	for (cJSON *item = items->child; item; item = item->next) {
		char fingerprint[65];
		const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(item, "id"));
		ASSERT_EQ(canvas_run_fingerprint(doc, id, fingerprint), NB_OK);
		ASSERT_NE(cJSON_AddStringToObject(item, "fingerprint", fingerprint), nullptr);
	}

	auto check = [&](const char *targets, int completed) {
		cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(targets);
		cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		ASSERT_EQ(canvas_run_plan(nullptr, owner, doc, request, &plan), NB_OK);
		EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(plan, "completed")), completed);
		cJSON *steps = cJSON_GetObjectItem(plan, "steps");
		ASSERT_EQ(cJSON_GetArraySize(steps), 3);
		if (completed == 2) {
			cJSON *target = cJSON_GetArrayItem(steps, 2);
			ASSERT_EQ(canvas_run_check_inputs(nullptr, owner, doc, steps, target),
				NB_OK);
			cJSON *parent = cJSON_GetArrayItem(items, 1);
			ASSERT_NE(cJSON_AddStringToObject(parent, "active_version", "changed"),
				nullptr);
			EXPECT_EQ(canvas_run_check_inputs(nullptr, owner, doc, steps, target),
				NB_ERR_STALE);
			cJSON_DeleteItemFromObject(parent, "active_version");
		}

		int index = 0;
		for (cJSON *step = steps->child; step; step = step->next) {
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(step, "status")),
				index < completed ? "reused" : "pending");
			index++;
		}
	};

	const char *last = R"({"node_ids":["c"]})";
	check(last, 2);
	check(R"({"node_ids":["c","b"]})", 1);
	check(R"({"node_ids":["c","a"]})", 0);
	cJSON *first = cJSON_GetArrayItem(items, 0);
	ASSERT_TRUE(cJSON_SetValuestring(cJSON_GetObjectItem(first, "prompt"), "Changed"));
	check(last, 0);
	ASSERT_TRUE(cJSON_SetValuestring(cJSON_GetObjectItem(first, "prompt"), "A"));
	cJSON_DeleteItemFromObject(first, "output_text");
	check(last, 0);
}

TEST_F(FastcgiCanvasTest, FrozenDependenciesKeepCancellationScopeWhenBoardConnectionsChange)
{
	const char *document = R"({"format":"morph.canvas","version":1,"items":[
{"id":"first","kind":"generation","modality":"text","prompt":"A",
"x":0,"y":0,"width":360,"height":440},
{"id":"dependent","kind":"generation","modality":"text","prompt":"B",
"x":400,"y":0,"width":360,"height":440},
{"id":"independent","kind":"generation","modality":"text","prompt":"C",
"x":0,"y":500,"width":360,"height":440}],
"edges":[{"id":"edge","source":"first","target":"dependent","type":"text"}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", document, &board), NB_OK);
	cJSON *parsed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(document);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
"request_id":"frozen-run","node_ids":["dependent","independent"]})");
	cJSON_AddStringToObject(request, "revision", board.revision);
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_plan(nullptr, owner, parsed, request, &plan), NB_OK);
	cJSON *planned_steps = cJSON_GetObjectItem(plan, "steps");
	ASSERT_EQ(cJSON_GetArraySize(planned_steps), 3);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetArrayItem(planned_steps, 0),
		"dependencies")), 0);
	cJSON *dependencies = cJSON_GetObjectItem(cJSON_GetArrayItem(planned_steps, 1),
		"dependencies");
	ASSERT_EQ(cJSON_GetArraySize(dependencies), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetArrayItem(dependencies, 0)), "first");
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetArrayItem(planned_steps, 2),
		"dependencies")), 0);
	cJSON_ReplaceItemInObjectCaseSensitive(plan, "status", cJSON_CreateString("running"));
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "frozen-run",
		"0", plan, &run), NB_OK);
	cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(
		cJSON_GetObjectItem(parsed, "edges"), 0), "target", cJSON_CreateString("independent"));
	char *changed NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(parsed);
	struct fcgi_canvas_board edited NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, board.revision,
		changed, &edited), NB_OK);
	struct tool_runtime_context runtime = {};
	runtime.user_id = owner;
	runtime.agent_id = "/root/worker";
	runtime.agent_depth = 1;
	runtime.root_session_id = 1;
	runtime.turn_id = "worker-turn";
	cJSON *claim NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"run_id":"frozen-run","node_id":"dependent"})");
	char *blocked NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(canvas_execution_task(nullptr, store, "canvas-session", &runtime, claim,
		false, &blocked, nullptr), NB_ERR_IN_PROGRESS);
	cJSON_ReplaceItemInObjectCaseSensitive(claim, "node_id", cJSON_CreateString("independent"));
	EXPECT_EQ(canvas_execution_task(nullptr, store, "canvas-session", &runtime, claim,
		false, &blocked, nullptr), NB_ERR_STALE);
	char *cancelled NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_execution_cancel_step(nullptr, store, "canvas-session", owner,
		"frozen-run", "first", nullptr, &cancelled), NB_OK);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(cancelled);
	cJSON *value = cJSON_GetObjectItem(record, "value");
	cJSON *steps = cJSON_GetObjectItem(value, "steps");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(steps, 0),
		"status")), "cancelled");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(steps, 1),
		"status")), "cancelled");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(steps, 2),
		"status")), "pending");
	for (cJSON *step = steps->child; step; step = step->next)
		cJSON_DeleteItemFromObjectCaseSensitive(step, "dependencies");

	char *legacy NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "frozen-run",
		cJSON_GetStringValue(cJSON_GetObjectItem(record, "revision")), value, &legacy), NB_OK);
	EXPECT_EQ(canvas_execution_cancel_step(nullptr, store, "canvas-session", owner,
		"frozen-run", "independent", nullptr, &blocked), NB_ERR_UNSUPPORTED);
	EXPECT_EQ(canvas_execution_task(nullptr, store, "canvas-session", &runtime, claim,
		false, &blocked, nullptr), NB_ERR_UNSUPPORTED);
	char *retained NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_get(store, "canvas-session", owner, "run", "frozen-run",
		&retained), NB_OK);
	EXPECT_STREQ(retained, legacy);
}

TEST_F(FastcgiCanvasToolTest, CancelPendingBranchKeepsIndependentStepsAndRejectsRootIsolation)
{
	const char *document = R"({"format":"morph.canvas","version":1,"items":[
{"id":"first","kind":"generation","modality":"text","prompt":"A",
"x":0,"y":0,"width":360,"height":440},
{"id":"dependent","kind":"generation","modality":"text","prompt":"B",
"x":400,"y":0,"width":360,"height":440},
{"id":"independent","kind":"generation","modality":"text","prompt":"C",
"x":0,"y":500,"width":360,"height":440}],
"edges":[{"id":"edge","source":"first","target":"dependent","type":"text"}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, "canvas-session", owner, "0", document, &board), NB_OK);
	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
"status":"running","turn_id":"root",
"steps":[{"node_id":"first","status":"pending","dependencies":[]},
{"node_id":"dependent","status":"pending","dependencies":["first"]},
{"node_id":"independent","status":"running","agent_id":"/root","turn_id":"root",
"dependencies":[]}]})");
	cJSON *request = cJSON_AddObjectToObject(value, "request");
	cJSON_AddStringToObject(request, "request_id", "branch-run");
	cJSON_AddStringToObject(request, "revision", board.revision);
	cJSON *targets = cJSON_AddArrayToObject(request, "node_ids");
	cJSON_AddItemToArray(targets, cJSON_CreateString("first"));
	cJSON_AddItemToArray(targets, cJSON_CreateString("dependent"));
	cJSON_AddItemToArray(targets, cJSON_CreateString("independent"));
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, "canvas-session", owner, "run", "branch-run",
				    "0", value, &run), NB_OK);
	ASSERT_EQ(canvas_execution_tools_register(&registry, context, nullptr, store), NB_OK);
	runtime.permission_context = context;
	const char *cancel = R"({"run_id":"branch-run","node_id":"first"})";
	runtime.turn_id = "another";
	EXPECT_EQ(tool_exec(&registry, "canvas_cancel", cancel, &result), NB_ERR_NOT_PERMITTED);
	runtime.turn_id = "root";
	ASSERT_EQ(tool_exec(&registry, "canvas_cancel", cancel, &result), NB_OK);
	cJSON *steps = cJSON_GetObjectItem(cJSON_GetObjectItem(result.data, "value"), "steps");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
		cJSON_GetArrayItem(steps, 0), "status")), "cancelled");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
		cJSON_GetArrayItem(steps, 1), "status")), "cancelled");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
		cJSON_GetArrayItem(steps, 2), "status")), "running");
	char *unsupported NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(canvas_execution_cancel_step(nullptr, store, "canvas-session", owner,
		"branch-run",
		"independent", nullptr, &unsupported), NB_ERR_UNSUPPORTED);
	EXPECT_EQ(unsupported, nullptr);
}

TEST(CanvasContractTest, DepthRequiresExactLocalVideoAndInterval)
{
	cJSON *contract NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({"tool":"vid_depth",
"parameters":{"video":"/source.mp4","resolution":"480p","start_time":2.5,"duration":7}})");
	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Duplicate(cJSON_GetObjectItem(contract, "parameters"), true);
	ASSERT_EQ(canvas_run_contract_validate(contract, "vid_depth", args), NB_OK);
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", args), NB_ERR_INVAL);
	cJSON_AddStringToObject(args, "model_key", "");
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_depth", args), NB_ERR_INVAL);
	cJSON_DeleteItemFromObject(args, "model_key");
	cJSON_SetNumberValue(cJSON_GetObjectItem(args, "duration"), 9);
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_depth", args), NB_ERR_INVAL);
	cJSON_SetNumberValue(cJSON_GetObjectItem(args, "duration"), 7);
	cJSON_SetValuestring(cJSON_GetObjectItem(args, "video"), "/other.mp4");
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_depth", args), NB_ERR_INVAL);
}

TEST_F(FastcgiCanvasToolTest, RejectsInvalidArgumentsWithCorrectableDiagnostics)
{
	auto error_message = [&]() {
		const cJSON *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			"invalid_arguments");
		const char *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
		return std::string(message ? message : "");
	};
	const auto before = Document();
	for (const char *input : {R"({"view":"items","limit":50})", R"({"limit":30})",
				  R"({"limit":0})"}) {
		ASSERT_EQ(tool_exec(&registry, "canvas_inspect", input, &result), NB_ERR_INVAL);
		const auto message = error_message();
		EXPECT_NE(message.find("canvas_inspect"), std::string::npos);
		EXPECT_NE(message.find("limit"), std::string::npos);
		EXPECT_NE(message.find("20"), std::string::npos);
		EXPECT_NE(message.find("offset"), std::string::npos);
		EXPECT_EQ(message.find("canvas_apply"), std::string::npos);
	}

	for (const char *input : {"{}", R"({"limit":1})", R"({"limit":20})"})
		EXPECT_EQ(tool_exec(&registry, "canvas_inspect", input, &result), NB_OK);

	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", R"({"view":"versions"})", &result),
		NB_ERR_INVAL);
	EXPECT_NE(error_message().find("node_id"), std::string::npos);
	ASSERT_EQ(Apply("poster", "0", R"([{"op":"add_note","text":"a"},
		{"op":"add_note","text":"b","ref":"@poster"}])"), NB_ERR_INVAL);
	EXPECT_NE(error_message().find("operations[1].ref"), std::string::npos);
	EXPECT_EQ(Document(), before);
	ASSERT_EQ(Apply("poster", "0", R"([{"op":"add_note","text":"a","ref":"poster"},
		{"op":"rename","node_id":"@poster","name":"Title"}])"), NB_OK);
	EXPECT_NE(Document(), before);
}

TEST(FastcgiCanvasQuestions, RestoresOriginalBatchWithoutReadingEditedPrompt)
{
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
		"items":[{"id":"cover","modality":"image","prompt":"Changed later",
			"versions":[{"turn_id":"worker","prompt":"Original cover",
				     "settings":{"count":1}}]}]})");
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
		"request":{"node_ids":["cover"]},
		"steps":[{"node_id":"cover","turn_id":"worker","variant_total":3}]})");
	ASSERT_NE(document, nullptr);
	ASSERT_NE(plan, nullptr);
	ASSERT_EQ(canvas_run_questions(document, plan, true), NB_OK);
	const cJSON *questions = cJSON_GetObjectItemCaseSensitive(plan, "questions");
	ASSERT_EQ(cJSON_GetArraySize(questions), 1);
	const cJSON *entry = questions->child;
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "prompt")),
		     "Original cover");
	const cJSON *settings = cJSON_GetObjectItemCaseSensitive(entry, "settings");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(settings, "count")), 3);
}

TEST(FastcgiCanvasQuestions, SnapshotsFixedReferencesAndSkipsStaleInputs)
{
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
		"items":[{"id":"cover","kind":"generation","modality":"image",
			  "prompt":"Cover","settings":{"count":3}},
			 {"id":"ref","kind":"file","file":{"name":"ref.png"}},
			 {"id":"source","kind":"generation","output_ids":["old"]},
			 {"id":"old","kind":"file","file":{"name":"old.png"}}],
		"edges":[{"source":"ref","target":"cover"},{"source":"source","target":"cover"}]
	})");
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
		"request":{"node_ids":["cover"]},
		"steps":[{"node_id":"source","status":"pending"},{"node_id":"cover"}]})");
	ASSERT_NE(document, nullptr);
	ASSERT_NE(plan, nullptr);
	ASSERT_EQ(canvas_run_questions(document, plan, false), NB_OK);
	const cJSON *questions = cJSON_GetObjectItemCaseSensitive(plan, "questions");
	ASSERT_EQ(cJSON_GetArraySize(questions), 2);
	const cJSON *entry = cJSON_GetArrayItem(questions, 1);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "target")));
	const cJSON *refs = cJSON_GetObjectItemCaseSensitive(entry, "references");
	ASSERT_EQ(cJSON_GetArraySize(refs), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refs->child, "name")),
		     "ref.png");
}
