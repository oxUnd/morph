#include <atomic>
#include <cstring>
#include <gtest/gtest.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
extern "C" {
#include "agent/tool.h"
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
	struct tool_runtime_context runtime = {};
	struct tool_result result = {};
	void SetUp() override
	{
		FastcgiCanvasTest::SetUp();
		context = tool_context_create(nullptr, "/tmp", "/tmp");
		ASSERT_NE(context, nullptr);
		tool_registry_init(nullptr, &registry);
		registry.permission_context = context;
		ASSERT_EQ(fcgi_canvas_tools_register(&registry, context, store), NB_OK);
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
{"op":"configure","node_id":"@poster","settings":{"model":"image-model","seed":42,"count":3}},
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
	ASSERT_EQ(canvas_run_plan(parsed, request, &plan), NB_OK);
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
