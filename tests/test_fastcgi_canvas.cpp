#include <gtest/gtest.h>
#include <atomic>
#include <string>
#include <thread>
#include <vector>
extern "C" {
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_sessions.h"
#include "sapi/fastcgi/session_store.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "agent/tool.h"
#include "agent/tool_runtime.h"
#include "agent/tool_context.h"
#include <nb/cleanup.h>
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
	void TearDown() override
	{
		session_store_close(store);
	}
};

static void canvas_permission_cleanup(struct tool_context **owner)
{
	tool_context_destroy(*owner);
}

TEST_F(FastcgiCanvasTest, ToolsRespectFullAskAutoAndReadOnlyIncludingMissingAdapters)
{
	struct tool_context *context NB_CLEANUP(canvas_permission_cleanup) =
		tool_context_create(nullptr, "/tmp", "/tmp");
	ASSERT_NE(context, nullptr);
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	registry.permission_context = context;
	ASSERT_EQ(fcgi_canvas_tools_register(&registry, context, store), NB_OK);
	struct tool_runtime_context runtime = {};
	runtime.user_id = owner;
	runtime.memory_session_id = 1;
	runtime.credit_session_id = "internal-display-id";
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	result.runtime = &runtime;
	struct permission_policy policy = {PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	std::string arguments = std::string("{\"revision\":\"0\",\"document\":") + note + "}";
	ASSERT_EQ(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
	ASSERT_EQ(tool_exec(&registry, "canvas_read", "{}", &result), NB_OK);
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &saved), NB_OK);
	arguments =
		std::string("{\"revision\":\"") + saved.revision + "\",\"document\":" + empty + "}";
	policy = {PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	EXPECT_NE(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
	EXPECT_EQ(tool_exec(&registry, "canvas_read", "{}", &result), NB_OK);
	policy = {PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	EXPECT_NE(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
	tool_context_set_review_adapters(
		context,
		[](const struct tool_operation *, struct permission_review *review, void *) -> int {
			review->verdict = TOOL_OP_DENY;
			return NB_OK;
		},
		nullptr, nullptr, nullptr);
	EXPECT_NE(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
	struct fcgi_canvas_board unchanged NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &unchanged), NB_OK);
	EXPECT_STREQ(unchanged.document, note);
	tool_context_set_review_adapters(
		context,
		[](const struct tool_operation *, struct permission_review *review, void *) -> int {
			review->verdict = TOOL_OP_ALLOW;
			return NB_OK;
		},
		nullptr, nullptr, nullptr);
	ASSERT_EQ(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
	struct fcgi_canvas_board reviewed NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &reviewed), NB_OK);
	arguments = std::string("{\"revision\":\"") + reviewed.revision +
		    "\",\"document\":" + note + "}";
	tool_context_set_review_adapters(context, nullptr, nullptr, nullptr, nullptr);
	policy.reviewer = PERMISSION_MODEL;
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	EXPECT_NE(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
	tool_context_set_review_adapters(
		context, nullptr, nullptr,
		[](const struct tool_operation *, struct permission_review *review, void *) -> int {
			review->verdict = TOOL_OP_ALLOW;
			return NB_OK;
		},
		nullptr);
	EXPECT_EQ(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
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

TEST_F(FastcgiCanvasTest, ToolsResolveWebIdsFromTheAuthenticatedRuntimeSession)
{
	struct tool_context *context NB_CLEANUP(canvas_permission_cleanup) =
		tool_context_create(nullptr, "/tmp", "/tmp");
	ASSERT_NE(context, nullptr);
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	registry.permission_context = context;
	ASSERT_EQ(fcgi_canvas_tools_register(&registry, context, store), NB_OK);
	struct permission_policy policy = {PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	struct tool_runtime_context runtime = {};
	runtime.user_id = owner;
	runtime.memory_session_id = 1;
	runtime.credit_session_id = "runtime-display-differs-from-web-id";
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	result.runtime = &runtime;
	ASSERT_EQ(tool_exec(&registry, "canvas_read", "{}", &result), NB_OK);
	std::string arguments = std::string("{\"revision\":\"0\",\"document\":") + note + "}";
	ASSERT_EQ(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_OK);
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, "canvas-session", owner, &saved), NB_OK);
	EXPECT_STREQ(saved.document, note);
	arguments = std::string("{\"revision\":\"") + saved.revision +
		    "\",\"document\":{\"format\":\"morph.canvas\",\"version\":2,\"items\":[]}}";
	EXPECT_EQ(tool_exec(&registry, "canvas_update", arguments.c_str(), &result), NB_ERR_INVAL);
	EXPECT_NE(std::string(result.text.ptr, result.text.len).find("validation failed"),
		  std::string::npos);
	ASSERT_EQ(store_session_attach(store, editor, "another-user-web-id", 1), NB_OK);
	runtime.user_id = editor;
	ASSERT_EQ(tool_exec(&registry, "canvas_read", "{}", &result), NB_OK);
	EXPECT_NE(std::string(result.text.ptr, result.text.len).find("\"items\":[]"),
		  std::string::npos);
	runtime.memory_session_id = 99;
	runtime.credit_session_id = "canvas-session";
	EXPECT_EQ(tool_exec(&registry, "canvas_read", "{}", &result), NB_ERR_NOT_FOUND);
	EXPECT_NE(std::string(result.text.ptr, result.text.len).find("Stop retrying"),
		  std::string::npos);
	runtime.agent_depth = 1;
	runtime.root_session_id = 1;
	runtime.credit_session_id = "unrelated-display-id";
	ASSERT_EQ(tool_exec(&registry, "canvas_read", "{}", &result), NB_OK);
	runtime.root_session_id = 0;
	EXPECT_EQ(tool_exec(&registry, "canvas_read", "{}", &result), NB_ERR_NOT_FOUND);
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
					   invalid.c_str(), &rejected), NB_ERR_INVAL);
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
	EXPECT_EQ(canvas_board_put(store, "canvas-session", owner, saved.revision,
				   legacy_json, &stale), NB_ERR_STALE);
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
