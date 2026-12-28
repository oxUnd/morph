#include <gtest/gtest.h>
extern "C" {
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/presentation/session_title.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "sapi/fastcgi/services/turn_job_internal.h"
#include "sapi/fastcgi/session_store.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "sapi/fastcgi/services/canvas_execution.h"
#include "sapi/fastcgi/services/canvas_run_document.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include "agent/tool_model.h"
#include "models/llm.h"
#include "models/configured.h"
#include "config/models.h"
#include "persistence/orm/runtime_store.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_quota.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "persistence/orm/database.h"
#include "persistence/orm/session.h"
#include <nb/cleanup.h>
#include <nb/err.h>
}
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

class FastcgiRuntimeTest : public testing::Test
{
      protected:
	std::string root;
	struct session_store *store = nullptr;
	struct fcgi_bridge *bridge = nullptr;

	void SetUp() override
	{
		char path[] = "/tmp/morph-fcgi-runtime-XXXXXX";
		ASSERT_NE(mkdtemp(path), nullptr);
		root = path;
		std::ofstream config(root + "/config.toml");
		config << "[memory]\nenabled = false\n[features]\nhooks = false\n"
		       << "[model.text]\nmodel = \"configured-model\"\n";
		config.close();
		setenv("MORPH_FCGI_RUNTIME_DIR", (root + "/web.db.runtime").c_str(), 1);
		setenv("MORPH_FCGI_CONFIG", (root + "/config.toml").c_str(), 1);
		setenv("MORPH_FCGI_OUTPUT_DIR", (root + "/output").c_str(), 1);
		setenv("MORPH_FCGI_LOG_FILE", (root + "/server.log").c_str(), 1);
		store = session_store_open(nullptr, (root + "/web.db").c_str());
		ASSERT_NE(store, nullptr);
		ASSERT_EQ(fcgi_bridge_init(&bridge, store, (root + "/web.db").c_str()), NB_OK);
	}

	void TearDown() override
	{
		fcgi_bridge_shutdown(bridge);
		session_store_close(store);
		unsetenv("MORPH_FCGI_CONFIG");
		unsetenv("MORPH_FCGI_RUNTIME_DIR");
		unsetenv("MORPH_FCGI_OUTPUT_DIR");
		unsetenv("MORPH_FCGI_LOG_FILE");
		std::filesystem::remove_all(root);
	}
};

TEST_F(FastcgiRuntimeTest, SessionOperationsUseProtocolAndIsolateUserDatabases)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	cJSON_AddStringToObject(params, "name", "Web conversation");
	cJSON_AddStringToObject(params, "model", "requested-model");
	ASSERT_EQ(fcgi_bridge_request(bridge, "alice", "session.create", params, &created), NB_OK);
	const char *display = cJSON_GetStringValue(cJSON_GetObjectItem(created, "display_id"));
	int64_t id = static_cast<int64_t>(cJSON_GetNumberValue(cJSON_GetObjectItem(created, "id")));
	ASSERT_NE(display, nullptr);
	ASSERT_EQ(store_session_attach(store, "alice", display, id), NB_OK);
	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	EXPECT_EQ(fcgi_bridge_session_request(bridge, "bob", display, "session.get", nullptr,
					      &metadata),
		  NB_ERR_NOT_FOUND);
	ASSERT_EQ(fcgi_bridge_session_request(bridge, "alice", display, "model.get", nullptr,
					      &metadata),
		  NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(metadata, "model")),
		     "requested-model");
	cJSON *other NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_request(bridge, "bob", "session.create", params, &other), NB_OK);
	EXPECT_TRUE(std::filesystem::exists(root + "/web.db.runtime/alice/core.db"));
	EXPECT_TRUE(std::filesystem::exists(root + "/web.db.runtime/bob/core.db"));
	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_session_request(bridge, "alice", display, "history.list", nullptr,
					      &history),
		  NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(history, "items")), 0);
}

TEST_F(FastcgiRuntimeTest, RejectsInvalidPrincipalsAndStoppedRequests)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	EXPECT_EQ(fcgi_bridge_request(bridge, "../escape", "session.create", params, nullptr),
		  NB_ERR_INVAL);
	fcgi_bridge_stop(bridge);
	EXPECT_EQ(fcgi_bridge_request(bridge, "alice", "session.create", params, nullptr),
		  NB_ERR_CLOSED);
}

TEST_F(FastcgiRuntimeTest, ChatRetainsCompleteTypeScopedModelChoices)
{
	fcgi_bridge_shutdown(bridge);
	bridge = nullptr;
	std::ofstream config(root + "/config.toml", std::ios::app);
	config << "models=['alternate']\n[model.text.alternate]\n"
		"provider='deepseek'\nadapter='deepseek'\nmodel='chosen-text'\n"
		"api_base='http://127.0.0.1:1/v1'\napi_key='private-text-key'\n"
		"[model.image]\nmodels=['poster']\n[model.image.poster]\n"
		"model='chosen-image'\n"
		"[model.video]\nmodels=['clip']\n[model.video.clip]\nmodel='chosen-video'\n"
		"[model.audio]\nmodels=['voice']\n[model.audio.voice]\n"
		"model='chosen-audio'\nprovider='volcengine'\n"
		"api_base='http://127.0.0.1:1/v1'\napi_key='private-audio-key'\n";
	config.close();
	ASSERT_EQ(fcgi_bridge_init(&bridge, store, (root + "/web.db").c_str()), NB_OK);
	char actor[64] = {0};
	ASSERT_EQ(store_install_user(store, "alias-owner", "model-alias-test-password", actor),
		NB_OK);
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_request(bridge, actor, "session.create", nullptr, &created), NB_OK);
	const char *display = cJSON_GetStringValue(cJSON_GetObjectItem(created, "display_id"));
	int64_t id = static_cast<int64_t>(cJSON_GetNumberValue(cJSON_GetObjectItem(created, "id")));
	ASSERT_EQ(store_session_attach(store, actor, display, id), NB_OK);
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, display, actor, "0",
		"{\"format\":\"morph.canvas\",\"version\":1,\"items\":[]}", &board), NB_OK);
	const char *const types[] = {"text", "image", "video", "audio"};
	const char *const keys[] = {"alternate", "poster", "clip", "voice"};
	for (size_t i = 0; i < 4; i++) {
		cJSON *choice NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON_AddStringToObject(choice, "type", types[i]);
		cJSON_AddStringToObject(choice, "model_key", keys[i]);
		ASSERT_EQ(fcgi_bridge_session_request(bridge, actor, display,
			"model.update", choice, nullptr), NB_OK);
	}

	cJSON *lane NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_session_request(bridge, actor, display, "model.get", nullptr, &lane),
		  NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(lane, "model")), "chosen-text");
	cJSON *selected = cJSON_GetObjectItem(lane, "model_keys");
	for (size_t i = 0; i < 4; i++) {
		const char *key = cJSON_GetStringValue(cJSON_GetObjectItem(selected, types[i]));
		EXPECT_STREQ(key, keys[i]);
	}

	char *encoded NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(lane);
	ASSERT_NE(encoded, nullptr);
	EXPECT_EQ(std::string(encoded).find("private-text-key"), std::string::npos);
	EXPECT_EQ(std::string(encoded).find("private-audio-key"), std::string::npos);
	EXPECT_EQ(std::string(encoded).find("127.0.0.1"), std::string::npos);
}

TEST_F(FastcgiRuntimeTest, CanvasTextClaimRequiresSessionChoiceAndMatchingClient)
{
	struct db core NB_CLEANUP(db_close) = {};
	ASSERT_EQ(db_open(nullptr, &core, ":memory:"), NB_OK);
	ASSERT_EQ(db_init_schema(&core), NB_OK);
	ASSERT_EQ(runtime_store_init(&core), NB_OK);
	struct session session = {};
	ASSERT_EQ(session_create(&core, "canvas", "configured-model", &session), NB_OK);

	const std::string path = root + "/config.toml";
	std::ofstream(path, std::ios::app)
		<< "api_base='http://127.0.0.1:1/v1'\nmodels=['alternate']\n"
		   "[model.text.alternate]\nmodel='chosen-text'\n";
	struct config config = {};
	ASSERT_EQ(config_load(nullptr, &config, path.c_str()), NB_OK);
	struct model *base NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "text", &config.models.text, &base), NB_OK);
	struct tool_runtime_context runtime = {};
	runtime.db = &core;
	runtime.memory_session_id = session.id;
	runtime.config = &config;
	runtime.models.text = base;
	EXPECT_EQ(tool_model_check_text(&runtime, ""), NB_OK);
	EXPECT_EQ(tool_model_check_text(&runtime, "alternate"), NB_ERR_NOT_PERMITTED);

	ASSERT_EQ(runtime_store_model_key_put(&core, session.id, "text", "alternate", nullptr),
		  NB_OK);
	EXPECT_EQ(tool_model_check_text(&runtime, ""), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(tool_model_check_text(&runtime, "alternate"), NB_ERR_NOT_PERMITTED);

	struct config_model_entry entry = {};
	ASSERT_EQ(config_model_resolve(&config, "text", "alternate", &entry), NB_OK);
	struct model *alternate NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "text", &entry, &alternate), NB_OK);
	runtime.models.text = alternate;
	EXPECT_EQ(tool_model_check_text(&runtime, "alternate"), NB_OK);
}

static void runtime_test_tool_context_cleanup(struct tool_context **context)
{
	tool_context_destroy(*context);
	*context = nullptr;
}

TEST_F(FastcgiRuntimeTest, CanvasHtmlUsesAuthorizedWorkspaceFilesAndAtomicBatches)
{
	char actor[64] = {};
	ASSERT_EQ(store_install_user(store, "html-owner", "canvas-test-password", actor), NB_OK);
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_request(bridge, actor, "session.create", nullptr, &created), NB_OK);
	const char *display = cJSON_GetStringValue(cJSON_GetObjectItem(created, "display_id"));
	auto id = static_cast<int64_t>(cJSON_GetNumberValue(cJSON_GetObjectItem(created, "id")));
	ASSERT_EQ(store_session_attach(store, actor, display, id), NB_OK);
	char workspace[PATH_MAX], output[PATH_MAX];
	ASSERT_EQ(fcgi_bridge_file_roots(bridge, actor, workspace, output, sizeof(workspace)),
		  NB_OK);
	const auto site = std::filesystem::path(workspace) / "site";
	std::filesystem::create_directories(site / "directory.html");
	std::ofstream(site / "card.HTML") << "<h1>Card</h1>";
	std::ofstream(site / "info.txt") << "Text";
	std::filesystem::create_symlink(site / "info.txt", site / "link.htm");

	struct tool_context *context NB_CLEANUP(runtime_test_tool_context_cleanup) =
		tool_context_create(nullptr, workspace, output);
	ASSERT_NE(context, nullptr);
	struct canvas_tool_binding binding = {store, bridge};
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	registry.permission_context = context;
	ASSERT_EQ(fcgi_canvas_tools_register(&registry, context, &binding), NB_OK);
	struct tool_runtime_context runtime = {};
	runtime.user_id = actor;
	runtime.memory_session_id = id;
	runtime.permission_context = context;
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	result.runtime = &runtime;
	auto create = [&](const std::string &path) {
		std::string args = R"({"request_id":"page","revision":"0","operations":[)"
			R"({"op":"add_note","text":"Intro"},{"op":"add_html","path":")"
			+ path + R"(","ref":"page","name":"Postcard"}]})";
		return tool_exec(&registry, "canvas_create", args.c_str(), &result);
	};
	for (const permission_policy &policy : std::vector<permission_policy>{
		{PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL}}) {
		ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
		EXPECT_EQ(create("site/card.HTML"), NB_ERR_NOT_PERMITTED);
	}

	const permission_policy full = {PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &full), NB_OK);
	for (auto path : {"", "../outside.html", "/absolute.html", "site/info.txt",
			  "site/link.htm", "site/directory.html", "site/absent.html",
			  "site/card.HTML\\u0000.txt"}) {
		SCOPED_TRACE(path);
		EXPECT_EQ(create(path), NB_ERR_INVAL);
		auto *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			     "invalid_arguments");
		auto *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
		ASSERT_NE(message, nullptr);
		for (auto word : {"canvas_create", "operations[1].path", ".html"})
			EXPECT_NE(strstr(message, word), nullptr);
	}

	struct fcgi_canvas_board before NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, display, actor, &before), NB_OK);
	EXPECT_STREQ(before.revision, "0");
	EXPECT_EQ(std::filesystem::file_size(site / "card.HTML"), 13u);
	ASSERT_EQ(create("site/card.HTML"), NB_OK);
	ASSERT_EQ(create("site/card.HTML"), NB_OK);
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, display, actor, &saved), NB_OK);
	cJSON *board NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(saved.document);
	auto *items = cJSON_GetObjectItem(board, "items");
	ASSERT_EQ(cJSON_GetArraySize(items), 2);
	auto *page = cJSON_GetArrayItem(items, 1);
	auto *file = cJSON_GetObjectItem(page, "file");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(page, "kind")), "file");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(file, "root")), "workspace");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(file, "path")), "site/card.HTML");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(file, "name")), "Postcard");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(file, "mime")),
		     "text/html; charset=utf-8");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(file, "size_bytes")), 13);
	EXPECT_EQ(strstr(saved.document, "<h1>"), nullptr);
	std::string apply = std::string(R"({"request_id":"reuse","revision":")") +
		saved.revision + R"(","operations":[{"op":"add_html","path":"site/card.HTML",)"
		R"("ref":"card"},{"op":"move","node_id":"@card","x":50,"y":100}]})";
	ASSERT_EQ(tool_exec(&registry, "canvas_apply", apply.c_str(), &result), NB_OK);
	struct fcgi_canvas_board moved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, display, actor, &moved), NB_OK);
	cJSON *updated NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(moved.document);
	items = cJSON_GetObjectItem(updated, "items");
	ASSERT_EQ(cJSON_GetArraySize(items), 2);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetArrayItem(items, 1), "x")), 50);
}

TEST_F(FastcgiRuntimeTest, DurableRunToolsRetainFullReadOnlyAndUnavailableReviewerSemantics)
{
	fcgi_bridge_shutdown(bridge);
	bridge = nullptr;
	std::ofstream config(root + "/config.toml", std::ios::app);
	config << "api_base='http://127.0.0.1:1/v1'\nretry_count=0\n";
	config.close();
	ASSERT_EQ(fcgi_bridge_init(&bridge, store, (root + "/web.db").c_str()), NB_OK);
	char actor[64] = {0};
	ASSERT_EQ(store_install_user(store, "policy-owner", "canvas-policy-test-password", actor),
		NB_OK);
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_request(bridge, actor, "session.create", nullptr, &created), NB_OK);
	const char *display = cJSON_GetStringValue(cJSON_GetObjectItem(created, "display_id"));
	int64_t id = static_cast<int64_t>(cJSON_GetNumberValue(cJSON_GetObjectItem(created, "id")));
	ASSERT_EQ(store_session_attach(store, actor, display, id), NB_OK);
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, display, actor, "0",
		R"({"format":"morph.canvas","version":1,"items":[{"id":"brief","kind":"generation",
"modality":"text","prompt":"Brief","x":0,"y":0,"width":360,"height":440}]})", &board), NB_OK);
	struct tool_context *context NB_CLEANUP(runtime_test_tool_context_cleanup) =
		tool_context_create(nullptr, root.c_str(), (root + "/output").c_str());
	ASSERT_NE(context, nullptr);
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	registry.permission_context = context;
	struct canvas_tool_binding binding = {store, bridge};
	ASSERT_EQ(fcgi_canvas_tools_register(&registry, context, &binding), NB_OK);
	ASSERT_EQ(canvas_execution_tools_register(&registry, context, bridge, store), NB_OK);
	struct tool_runtime_context runtime{};
	runtime.user_id = actor;
	runtime.memory_session_id = id;
	runtime.credit_session_id = display;
	runtime.permission_context = context;
	runtime.turn_id = "chat-policy-turn";
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	result.runtime = &runtime;
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON_AddStringToObject(request, "request_id", "durable");
	cJSON_AddStringToObject(request, "revision", board.revision);
	cJSON_AddItemToArray(cJSON_AddArrayToObject(request, "node_ids"),
		cJSON_CreateString("brief"));
	char *input NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(request);
	ASSERT_NE(input, nullptr);
	const char *cancel = R"({"run_id":"durable","node_id":"brief"})";
	const char *create = R"({"request_id":"new","revision":"0","operations":[
		{"op":"add_note","text":"This must not be saved"}]})";
	for (const permission_policy &policy : std::vector<permission_policy>{
		{PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL}}) {
		ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
		EXPECT_EQ(tool_exec(&registry, "canvas_plan", input, &result), NB_OK);
		EXPECT_EQ(tool_exec(&registry, "canvas_run", input, &result), NB_ERR_NOT_PERMITTED);
		EXPECT_EQ(tool_exec(&registry, "canvas_create", create, &result),
			  NB_ERR_NOT_PERMITTED);
		EXPECT_EQ(tool_exec(&registry, "canvas_cancel", cancel, &result),
			  NB_ERR_NOT_PERMITTED);
		EXPECT_EQ(tool_exec(&registry, "canvas_inspect", "{\"view\":\"runs\"}", &result),
			NB_OK);
		EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(result.data, "items")), 0);
	}

	const permission_policy full = {PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &full), NB_OK);
	cJSON *multiple NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(request, true);
	cJSON_AddTrueToObject(multiple, "direct");
	cJSON_AddItemToArray(cJSON_GetObjectItem(multiple, "node_ids"), cJSON_CreateString("other"));
	char *invalid NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(multiple);
	ASSERT_NE(invalid, nullptr);
	ASSERT_EQ(tool_exec(&registry, "canvas_run", invalid, &result), NB_ERR_INVAL);
	const auto *error = cJSON_GetObjectItem(result.envelope, "error");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")), "invalid_arguments");
	EXPECT_NE(strstr(cJSON_GetStringValue(cJSON_GetObjectItem(error, "message")),
			 "Omit direct"), nullptr);
	ASSERT_EQ(tool_exec(&registry, "canvas_inspect", R"({"view":"runs"})", &result), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(result.data, "items")), 0);

	ASSERT_EQ(tool_exec(&registry, "canvas_run", input, &result), NB_OK);
	ASSERT_EQ(tool_exec(&registry, "canvas_cancel", cancel, &result), NB_ERR_NOT_PERMITTED);
	error = cJSON_GetObjectItem(result.envelope, "error");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
		     "canvas_cancel_denied");
	EXPECT_NE(strstr(cJSON_GetStringValue(cJSON_GetObjectItem(error, "message")),
			 "own turn"), nullptr);
	cJSON_SetValuestring(cJSON_GetObjectItem(request, "request_id"), "another");
	char *next NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(request);
	ASSERT_NE(next, nullptr);
	ASSERT_EQ(tool_exec(&registry, "canvas_run", next, &result), NB_ERR_BUSY);
	error = cJSON_GetObjectItem(result.envelope, "error");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")), "canvas_run_busy");
	const char *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
	ASSERT_NE(message, nullptr);
	for (const auto *part : {"canvas_run", "run_id=durable", "0/1", "wait_agent"})
		EXPECT_NE(strstr(message, part), nullptr);

	EXPECT_EQ(tool_exec(&registry, "canvas_inspect", "{\"view\":\"runs\"}", &result), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(result.data, "items")), 1);
	EXPECT_EQ(tool_exec(&registry, "canvas_run", input, &result), NB_OK);
	runtime.agent_id = "/root/brief";
	runtime.agent_depth = 1;
	runtime.root_session_id = id;
	runtime.turn_id = "chat-policy-child-turn";
	EXPECT_EQ(tool_exec(&registry, "canvas_cancel", cancel, &result), NB_ERR_NOT_PERMITTED);
	struct config active_config = {};
	ASSERT_EQ(config_load(nullptr, &active_config, (root + "/config.toml").c_str()), NB_OK);
	runtime.config = &active_config;
	struct model *actual_text NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "text", &active_config.models.text,
		&actual_text), NB_OK);
	std::strcpy(actual_text->model_id, "unselected-raw-model");
	runtime.models.text = actual_text;
	EXPECT_EQ(tool_exec(&registry, "canvas_run", input, &result),
		  NB_ERR_NOT_PERMITTED);
	std::strcpy(actual_text->model_id, "configured-model");
	std::strcpy(actual_text->api_base, "http://127.0.0.1:2/v1");
	EXPECT_EQ(tool_exec(&registry, "canvas_run", input, &result),
		  NB_ERR_NOT_PERMITTED);
	std::strcpy(actual_text->api_base, active_config.models.text.api_base);
	EXPECT_EQ(tool_exec(&registry, "canvas_run", input, &result), NB_OK);
	struct fcgi_canvas_board active NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, display, actor, &active), NB_OK);
	cJSON *changed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(active.document);
	cJSON *node = cJSON_GetArrayItem(cJSON_GetObjectItem(changed, "items"), 0);
	cJSON_DeleteItemFromObjectCaseSensitive(node, "prompt");
	cJSON_AddStringToObject(node, "prompt", "Changed direction during generation");
	char *changed_json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(changed);
	struct fcgi_canvas_board edited NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, display, actor, active.revision, changed_json, &edited),
		  NB_OK);
	EXPECT_EQ(
		tool_exec(
			&registry, "canvas_result",
			R"({"run_id":"durable","node_id":"brief","text":"Retained earlier result"})",
			&result),
		NB_ERR_STALE);
	struct fcgi_canvas_board retained NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, display, actor, &retained), NB_OK);
	cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(retained.document);
	cJSON *step = cJSON_GetArrayItem(cJSON_GetObjectItem(saved, "items"), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(step, "status")), "stale");
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(step, "versions")), 1);
}

TEST_F(FastcgiRuntimeTest, RetouchClaimsSavedPosterWithoutUpstreamAgent)
{
	char actor[64] = {};
	ASSERT_EQ(store_install_user(store, "retouch-owner", "poster-test-password", actor), NB_OK);
	const char *session = "retouch-session";
	ASSERT_EQ(store_session_attach(store, actor, session, 1), NB_OK);
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"poster","kind":"generation","modality":"image","prompt":"Winter",
"x":0,"y":0,"width":360,"height":440},
{"id":"edit","kind":"generation","modality":"image","prompt":"Improve typography",
"x":400,"y":0,"width":360,"height":440}],
"edges":[{"id":"reference","source":"poster","target":"edit","type":"image"}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, session, actor, "0", source, &board), NB_OK);
	char workspace[PATH_MAX], output[PATH_MAX], asset[64] = {}, fingerprint[65];
	ASSERT_EQ(fcgi_bridge_file_roots(bridge, actor, workspace, output, sizeof(output)), NB_OK);
	std::filesystem::create_directories(output);
	const std::string path = std::string(output) + "/poster.png";
	std::ofstream(path) << "fixture";
	ASSERT_EQ(store_artifact_register_generated(store, actor, session, "image", "image/png",
		"poster.png", (std::string(actor) + "/poster.png").c_str(), 7,
		R"({"turn_id":"poster-turn","tool":"img_gen"})", asset), NB_OK);
	cJSON *original NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(source);
	ASSERT_EQ(canvas_run_fingerprint(original, "poster", fingerprint), NB_OK);
	ASSERT_EQ(canvas_run_record(store, session, actor, "poster", "poster-turn", "Done",
		fingerprint, asset, nullptr), NB_OK);

	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_get(store, session, actor, &saved), NB_OK);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(saved.document);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"request_id":"retouch","node_ids":["edit"]})");
	cJSON_AddStringToObject(request, "revision", saved.revision);
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_plan(bridge, actor, document, request, &plan), NB_OK);
	ASSERT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(plan, "completed")), 1);
	cJSON *steps = cJSON_GetObjectItem(plan, "steps");
	ASSERT_EQ(cJSON_GetArraySize(steps), 2);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(steps, 0),
		"status")), "reused");
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, session, actor, "run", "retouch", "0", plan, &run),
		NB_OK);
	char *bound NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_execution_bind(store, session, actor, "retouch", "root-turn", &bound),
		NB_OK);

	struct tool_runtime_context worker = {};
	worker.user_id = actor;
	worker.agent_depth = 1;
	worker.agent_id = "/root/edit";
	worker.turn_id = "edit-turn";
	worker.root_session_id = 1;
	cJSON *claim NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"run_id":"retouch","node_id":"edit"})");
	char *result NB_CLEANUP(nb_charp_cleanup) = nullptr;
	std::filesystem::rename(path, path + ".hidden");
	EXPECT_EQ(canvas_execution_task(bridge, store, session, &worker, claim, false,
		&result, nullptr), NB_ERR_STALE);
	std::filesystem::rename(path + ".hidden", path);
	ASSERT_EQ(canvas_execution_task(bridge, store, session, &worker, claim, false,
		&result, nullptr), NB_OK);
	cJSON *claimed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(result);
	cJSON *value = cJSON_GetObjectItem(claimed, "value");
	cJSON *edit = cJSON_GetArrayItem(cJSON_GetObjectItem(value, "steps"), 1);
	cJSON *contract = cJSON_GetObjectItem(edit, "contract");
	cJSON *args = cJSON_GetObjectItem(contract, "parameters");
	cJSON *images = cJSON_GetObjectItem(args, "reference_images");
	ASSERT_EQ(cJSON_GetArraySize(images), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetArrayItem(images, 0)), path.c_str());

	ASSERT_TRUE(std::filesystem::remove(path));
	cJSON *missing NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_plan(bridge, actor, document, request, &missing), NB_OK);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(missing, "completed")), 0);
}

TEST_F(FastcgiRuntimeTest, VideoWaitsForVisualAndRequiresItsGeneratedImage)
{
	char actor[64] = {};
	ASSERT_EQ(store_install_user(store, "visual-owner", "visual-test-password", actor), NB_OK);
	const char *session = "visual-session";
	ASSERT_EQ(store_session_attach(store, actor, session, 1), NB_OK);
	const char *source = R"({"format":"morph.canvas","version":1,"items":[
{"id":"visual","kind":"generation","modality":"image","prompt":"Rain",
"x":0,"y":0,"width":360,"height":440},
{"id":"film","kind":"generation","modality":"video","prompt":"Animate",
"x":400,"y":0,"width":360,"height":440}],
"edges":[{"id":"guide","source":"visual","target":"film"}]})";
	struct fcgi_canvas_board board NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(store, session, actor, "0", source, &board), NB_OK);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(source);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"request_id":"rain","node_ids":["film","visual"]})");
	cJSON_AddStringToObject(request, "revision", board.revision);
	cJSON *plan NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_plan(bridge, actor, document, request, &plan), NB_OK);
	cJSON *steps = cJSON_GetObjectItem(plan, "steps");
	ASSERT_EQ(cJSON_GetArraySize(steps), 2);
	cJSON *visual = cJSON_GetArrayItem(steps, 0);
	ASSERT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(visual, "node_id")), "visual");
	cJSON_ReplaceItemInObjectCaseSensitive(plan, "status", cJSON_CreateString("running"));
	char *run NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, session, actor, "run", "rain", "0", plan, &run),
		NB_OK);
	struct tool_runtime_context worker = {};
	worker.user_id = actor;
	worker.agent_depth = 1;
	worker.agent_id = "/root/film";
	worker.turn_id = "film-turn";
	worker.root_session_id = 1;
	cJSON *claim NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"run_id":"rain","node_id":"film"})");
	char *result NB_CLEANUP(nb_charp_cleanup) = nullptr;
	struct canvas_reference_error diagnostic = {};
	ASSERT_EQ(canvas_execution_task(bridge, store, session, &worker, claim, false,
		&result, &diagnostic), NB_ERR_IN_PROGRESS);
	EXPECT_NE(std::string(diagnostic.message).find("visual"), std::string::npos);
	EXPECT_EQ(result, nullptr);

	char workspace[PATH_MAX], output[PATH_MAX], asset[64] = {}, fingerprint[65];
	ASSERT_EQ(fcgi_bridge_file_roots(bridge, actor, workspace, output, sizeof(output)), NB_OK);
	std::filesystem::create_directories(output);
	const std::string path = std::string(output) + "/visual.png";
	std::ofstream(path) << "fixture";
	ASSERT_EQ(store_artifact_register_generated(store, actor, session, "image", "image/png",
		"visual.png", (std::string(actor) + "/visual.png").c_str(), 7,
		R"({"turn_id":"visual-turn","tool":"img_gen"})", asset), NB_OK);
	ASSERT_EQ(canvas_run_fingerprint(document, "visual", fingerprint), NB_OK);
	ASSERT_EQ(canvas_run_record(store, session, actor, "visual", "visual-turn", "Done",
		fingerprint, asset, nullptr), NB_OK);
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(run);
	const char *revision = cJSON_GetStringValue(cJSON_GetObjectItem(record, "revision"));
	cJSON_ReplaceItemInObjectCaseSensitive(visual, "status", cJSON_CreateString("completed"));
	cJSON_ReplaceItemInObjectCaseSensitive(plan, "completed", cJSON_CreateNumber(1));
	char *saved NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(canvas_resource_put(store, session, actor, "run", "rain", revision, plan,
		&saved), NB_OK);
	ASSERT_EQ(canvas_execution_task(bridge, store, session, &worker, claim, false,
		&result, nullptr), NB_OK);
	cJSON *claimed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(result);
	cJSON *value = cJSON_GetObjectItem(claimed, "value");
	cJSON *film = cJSON_GetArrayItem(cJSON_GetObjectItem(value, "steps"), 1);
	cJSON *contract = cJSON_GetObjectItem(film, "contract");
	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Duplicate(cJSON_GetObjectItem(contract, "parameters"), true);
	cJSON *images = cJSON_GetObjectItem(args, "reference_images");
	ASSERT_EQ(cJSON_GetArraySize(images), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetArrayItem(images, 0)), path.c_str());
	cJSON_AddStringToObject(args, "prompt", "Animate");
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", args), NB_OK);
	cJSON_DeleteItemFromObjectCaseSensitive(args, "reference_images");
	EXPECT_EQ(canvas_run_contract_validate(contract, "vid_gen", args), NB_ERR_INVAL);
}

TEST_F(FastcgiRuntimeTest, NumberedEditsBindRegionsAndRejectChangedInstructions)
{
	char workspace[PATH_MAX], output[PATH_MAX];
	ASSERT_EQ(fcgi_bridge_file_roots(bridge, "alice", workspace, output, sizeof(output)), NB_OK);
	std::filesystem::create_directories(output);
	std::ofstream(std::string(output) + "/source.png") << "fixture";
	std::ofstream(std::string(output) + "/guide.png") << "fixture";
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
"format":"morph.canvas","version":1,"items":[{"id":"source","kind":"file",
"x":0,"y":0,"width":360,"height":440,"file":{"root":"output","path":"source.png",
"name":"source.png","type":"file","mime":"image/png","size_bytes":7,"modified_at":1}},
{"id":"edit","kind":"generation","modality":"image","prompt":"Preserve face and lighting",
"x":400,"y":0,"width":360,"height":440,"settings":{"operation":"inpaint","count":1,
"model_key":"","source_width":1000,"source_height":500,
"source_sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
"edits":[{"id":"1","region":{"x":10,"y":20,"width":30,"height":40},
"label":"Make jacket blue"},{"id":"2","region":{"x":20,"y":30,"width":10,"height":10},
"label":"Make buttons gold"}]}}],"edges":[{"id":"source-edit","source":"source",
"target":"edit","type":"image","role":"subject"}]})");
	ASSERT_EQ(canvas_document_validate(document), NB_OK);
	cJSON *node = cJSON_GetArrayItem(cJSON_GetObjectItem(document, "items"), 1);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	char *input NB_CLEANUP(nb_charp_cleanup) = nullptr;
	cJSON *contract NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_input(bridge, "alice", document, node, request, &input, &contract), NB_OK);
	EXPECT_NE(std::string(input).find("Preserve face and lighting"), std::string::npos);
	EXPECT_NE(std::string(input).find("one img_gen call"), std::string::npos);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(contract, "tool")), "img_gen");
	cJSON *hard = cJSON_GetObjectItem(contract, "parameters");
	cJSON *images = cJSON_GetObjectItem(hard, "reference_images");
	ASSERT_EQ(cJSON_GetArraySize(images), 1);
	EXPECT_EQ(cJSON_GetStringValue(cJSON_GetArrayItem(images, 0)),
		std::filesystem::canonical(std::string(output) + "/source.png").string());
	for (const char *field : {"source_width", "source_height", "source_sha256"}) {
		EXPECT_FALSE(cJSON_HasObjectItem(hard, field));
		EXPECT_EQ(strstr(input, field), nullptr);
	}

	cJSON *boxes = cJSON_GetObjectItem(hard, "regions");
	ASSERT_EQ(cJSON_GetArraySize(boxes), 2);
	cJSON *first = cJSON_GetArrayItem(boxes, 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(first, "prompt")), "1. Make jacket blue");
	cJSON *bbox = cJSON_GetObjectItem(first, "bbox");
	ASSERT_EQ(cJSON_GetArraySize(bbox), 4);
	EXPECT_DOUBLE_EQ(cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 0)), 100);
	EXPECT_DOUBLE_EQ(cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 1)), 100);
	EXPECT_DOUBLE_EQ(cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 2)), 300);
	EXPECT_DOUBLE_EQ(cJSON_GetNumberValue(cJSON_GetArrayItem(bbox, 3)), 200);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(boxes, 1), "prompt")),
		"2. Make buttons gold");
	EXPECT_EQ(canvas_run_contract_validate(contract, "img_gen", hard), NB_OK);
	for (const char *field : {"regions", "reference_images"}) {
		cJSON *changed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(hard, true);
		cJSON_DeleteItemFromObjectCaseSensitive(changed, field);
		EXPECT_EQ(canvas_run_contract_validate(contract, "img_gen", changed), NB_ERR_INVAL);
	}

	cJSON *changed NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(hard, true);
	cJSON *changed_box = cJSON_GetArrayItem(cJSON_GetObjectItem(changed, "regions"), 0);
	cJSON_ReplaceItemInObjectCaseSensitive(changed_box, "prompt", cJSON_CreateString("Ignored"));
	EXPECT_EQ(canvas_run_contract_validate(contract, "img_gen", changed), NB_ERR_INVAL);
	cJSON *edge = cJSON_GetArrayItem(cJSON_GetObjectItem(document, "edges"), 0);
	cJSON_ReplaceItemInObjectCaseSensitive(edge, "role", cJSON_CreateString("mask"));
	char *masked_input NB_CLEANUP(nb_charp_cleanup) = nullptr;
	cJSON *masked_contract NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	EXPECT_EQ(canvas_run_input(bridge, "alice", document, node, request, &masked_input,
		&masked_contract), NB_ERR_INVAL);

	/* Rebuild the original single-rectangle board without rewriting stored settings. */
	cJSON_ReplaceItemInObjectCaseSensitive(edge, "role", cJSON_CreateString("subject"));
	cJSON *settings = cJSON_GetObjectItem(node, "settings");
	cJSON_DeleteItemFromObjectCaseSensitive(settings, "edits");
	ASSERT_TRUE(cJSON_AddItemToObject(settings, "region",
		cJSON_Parse(R"({"x":10,"y":20,"width":30,"height":40})")));
	ASSERT_EQ(canvas_document_validate(document), NB_OK);
	char *single_input NB_CLEANUP(nb_charp_cleanup) = nullptr;
	cJSON *single_contract NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_input(bridge, "alice", document, node, request, &single_input,
		&single_contract), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(single_contract, "tool")), "img_gen");
	cJSON *parameters = cJSON_GetObjectItem(single_contract, "parameters");
	cJSON *regions = cJSON_GetObjectItem(parameters, "regions");
	ASSERT_EQ(cJSON_GetArraySize(regions), 1);
	cJSON *single = cJSON_GetArrayItem(regions, 0);
	EXPECT_TRUE(cJSON_Compare(cJSON_GetObjectItem(single, "bbox"), bbox, true));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(single, "prompt")),
		"Preserve face and lighting");
	EXPECT_EQ(canvas_run_contract_validate(single_contract, "img_gen", parameters), NB_OK);

	cJSON *items = cJSON_GetObjectItem(document, "items");
	cJSON *guide = cJSON_Duplicate(cJSON_GetArrayItem(items, 0), true);
	ASSERT_TRUE(cJSON_AddItemToArray(items, guide));
	cJSON_ReplaceItemInObject(guide, "id", cJSON_CreateString("guide"));
	cJSON *file = cJSON_GetObjectItem(guide, "file");
	cJSON_ReplaceItemInObject(file, "path", cJSON_CreateString("guide.png"));
	ASSERT_TRUE(cJSON_AddItemToArray(cJSON_GetObjectItem(document, "edges"),
		cJSON_Parse(R"({"id":"guide-edit","source":"guide","target":"edit",
"type":"image","role":"reference"})")));
	ASSERT_EQ(canvas_document_validate(document), NB_OK);
	char *guided_input NB_CLEANUP(nb_charp_cleanup) = nullptr;
	cJSON *guided NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(canvas_run_input(bridge, "alice", document, node, request, &guided_input,
		&guided), NB_OK);
	cJSON *args = cJSON_GetObjectItem(guided, "parameters");
	cJSON *refs = cJSON_GetObjectItem(args, "reference_images");
	ASSERT_EQ(cJSON_GetArraySize(refs), 2);
	EXPECT_TRUE(cJSON_Compare(cJSON_GetArrayItem(refs, 0), cJSON_GetArrayItem(images, 0), true));
	EXPECT_EQ(cJSON_GetStringValue(cJSON_GetArrayItem(refs, 1)),
		std::filesystem::canonical(std::string(output) + "/guide.png").string());
}

TEST_F(FastcgiRuntimeTest, SharingBoundsMemoryHeavyRequestsAndReleasesAdmission)
{
	EXPECT_EQ(fcgi_bridge_share_acquire(bridge), NB_OK);
	EXPECT_EQ(fcgi_bridge_share_acquire(bridge), NB_OK);
	EXPECT_EQ(fcgi_bridge_share_acquire(bridge), NB_ERR_RESOURCE);
	fcgi_bridge_share_release(bridge);
	EXPECT_EQ(fcgi_bridge_share_acquire(bridge), NB_OK);
	fcgi_bridge_share_release(bridge);
	fcgi_bridge_share_release(bridge);
	fcgi_bridge_stop(bridge);
	EXPECT_EQ(fcgi_bridge_share_acquire(bridge), NB_ERR_CLOSED);
}

TEST_F(FastcgiRuntimeTest, RejectsCoreDatabaseAndEscapingSessionWorkspaces)
{
	struct db core NB_CLEANUP(db_close) = {};
	std::string path = root + "/core-sentinel.db";
	ASSERT_EQ(db_open(nullptr, &core, path.c_str()), NB_OK);
	ASSERT_EQ(db_init_schema(&core), NB_OK);
	struct session original{};
	ASSERT_EQ(session_create(&core, "unchanged", "test", &original), NB_OK);
	struct session_store *rejected = session_store_open(nullptr, path.c_str());
	EXPECT_EQ(rejected, nullptr);
	session_store_close(rejected);
	struct session restored{};
	ASSERT_EQ(session_get_by_id(&core, original.id, &restored), NB_OK);
	EXPECT_STREQ(restored.name, "unchanged");
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON_AddStringToObject(params, "name", "escape");
	cJSON_AddStringToObject(params, "workdir", root.c_str());
	EXPECT_EQ(fcgi_bridge_request(bridge, "alice", "session.create", params, nullptr),
		  NB_ERR_NOT_PERMITTED);
}

TEST_F(FastcgiRuntimeTest, LegacyNewChatNameUsesThePersistedDisplayTitle)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	cJSON_AddStringToObject(params, "name", "New chat");
	ASSERT_EQ(fcgi_bridge_request(bridge, "alice", "session.create", params, &created), NB_OK);
	const char *display = cJSON_GetStringValue(cJSON_GetObjectItem(created, "display_id"));
	int64_t id = static_cast<int64_t>(cJSON_GetNumberValue(cJSON_GetObjectItem(created, "id")));
	ASSERT_EQ(store_session_attach(store, "alice", display, id), NB_OK);
	ASSERT_EQ(store_session_title_set_once(store, display, "alice", "Initial task"), NB_OK);
	ASSERT_EQ(fcgi_session_title_add(store, "alice", display, created), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(created, "title")), "Initial task");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(created, "name")), "New chat");
}

TEST_F(FastcgiRuntimeTest, RuntimeNameOverridesLegacyWebTitle)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_request(bridge, "alice", "session.create", params, &created), NB_OK);
	const char *display = cJSON_GetStringValue(cJSON_GetObjectItem(created, "display_id"));
	int64_t id = static_cast<int64_t>(cJSON_GetNumberValue(cJSON_GetObjectItem(created, "id")));
	ASSERT_EQ(store_session_attach(store, "alice", display, id), NB_OK);
	EXPECT_TRUE(fcgi_session_title_is_automatic(created));
	ASSERT_EQ(store_session_title_set_once(store, display, "alice", "Canvas references prefix"),
		NB_OK);
	cJSON_DeleteItemFromObjectCaseSensitive(created, "name");
	cJSON_AddStringToObject(created, "name", "Model task summary");
	EXPECT_FALSE(fcgi_session_title_is_automatic(created));
	ASSERT_EQ(fcgi_session_title_add(store, "alice", display, created), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(created, "title")),
		"Model task summary");
}

TEST_F(FastcgiRuntimeTest, FileLinksKeepOriginalMarkdownWithoutRegisteringReferencedFiles)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_EQ(fcgi_bridge_request(bridge, "alice", "session.create", params, nullptr), NB_OK);
	std::filesystem::create_directories(root + "/output/alice");
	std::string image = root + "/output/alice/image.png";
	std::ofstream(image) << "fixture";
	struct fcgi_turn_job job{};
	job.bridge = bridge;
	job.store = store;
	snprintf(job.user_id, sizeof(job.user_id), "%s", "alice");
	snprintf(job.session_id, sizeof(job.session_id), "%s", "ses_files");
	std::string markdown = "![Image](" + image + ") [Page](demo/page.html)";
	char *rendered NB_CLEANUP(nb_charp_cleanup) =
		fcgi_media_refs_render_copy(&job, markdown.c_str());
	ASSERT_NE(rendered, nullptr);
	EXPECT_EQ(rendered, markdown);
	ASSERT_EQ(job.artifacts_count, 0);
	char *listed NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_artifact_list_json(store, "alice", "ses_files", &listed), NB_OK);
	cJSON *files NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(listed);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(files, "items")), 0);
}

TEST_F(FastcgiRuntimeTest, GeneratedPromptsFollowTheirAgentAndPersistWithArtifacts)
{
	std::filesystem::create_directories(root + "/output/alice");
	std::string image = root + "/output/alice/child.png";
	std::ofstream(image) << "fixture";
	struct fcgi_turn_job job{};
	job.bridge = bridge;
	job.store = store;
	snprintf(job.user_id, sizeof(job.user_id), "%s", "alice");
	snprintf(job.session_id, sizeof(job.session_id), "%s", "ses_generation");
	snprintf(job.turn_id, sizeof(job.turn_id), "%s", "turn_generation");
	cJSON *child NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse("{\"tool\":\"img_gen\",\"tool_call_id\":\"child_call\","
			    "\"turn_id\":\"turn_child_generation\","
			    "\"args\":{\"prompt\":\"Child image prompt\"}}");
	cJSON *parent NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse("{\"tool\":\"img_gen\",\"turn_id\":\"turn_generation\","
			    "\"args\":{\"prompt\":\"Parent image prompt\"}}");
	ASSERT_EQ(fcgi_media_track_event(&job, "tool.result", "/root/child", child), NB_OK);
	cJSON *generations NB_CLEANUP(cJSON_DeleteOwner) = job.generations;
	ASSERT_EQ(fcgi_media_track_event(&job, "tool.result", "/root", parent), NB_OK);
	cJSON *artifact NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON_AddStringToObject(artifact, "path", image.c_str());
	cJSON_AddStringToObject(artifact, "kind", "image");
	cJSON_AddStringToObject(artifact, "source", "img_gen");
	ASSERT_EQ(fcgi_media_track_event(&job, "artifact.ready", "/root/child", artifact), NB_OK);
	ASSERT_EQ(job.artifacts_count, 1);
	EXPECT_EQ(std::string(job.artifacts[0].url)
			  .find("/api/sessions/ses_generation/files/content?artifact=art_"),
		  0U);
	char *json NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_artifact_generation_copy(store, "alice", "alice/child.png", &json), NB_OK);
	cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "prompt")),
		     "Child image prompt");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "turn_id")),
		     "turn_child_generation");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "tool_call_id")),
		     "child_call");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "agent_id")), "/root/child");
	char *foreign NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(store_artifact_generation_copy(store, "bob", "alice/child.png", &foreign),
		  NB_ERR_NOT_FOUND);
}

TEST_F(FastcgiRuntimeTest, AudioArtifactsKeepMimePromptAndTenantIsolation)
{
	std::filesystem::create_directories(root + "/output/alice");
	struct fcgi_turn_job job{};
	job.bridge = bridge;
	job.store = store;
	std::strcpy(job.user_id, "alice");
	std::strcpy(job.session_id, "ses_audio");
	std::strcpy(job.turn_id, "turn_audio");
	cJSON *generation NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"tool":"audio_gen","tool_call_id":"audio_call","args":{"prompt":"Say hello."}})");
	ASSERT_EQ(fcgi_media_track_event(&job, "tool.result", "/root", generation), NB_OK);
	cJSON *generations NB_CLEANUP(cJSON_DeleteOwner) = job.generations;
	const char *extensions[] = {"wav", "mp3", "ogg", "pcm"};
	const char *mimes[] = {"audio/wav", "audio/mpeg", "audio/ogg", "audio/pcm"};
	for (size_t index = 0; index < sizeof(extensions) / sizeof(extensions[0]); index++) {
		std::string relative = "alice/generated." + std::string(extensions[index]);
		std::string path = root + "/output/" + relative;
		std::ofstream(path) << "audio fixture";
		cJSON *event NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON_AddStringToObject(event, "path", path.c_str());
		cJSON_AddStringToObject(event, "kind", "audio");
		cJSON_AddStringToObject(event, "source", "audio_gen");
		ASSERT_EQ(fcgi_media_track_event(&job, "artifact.ready", "/root", event), NB_OK);
		ASSERT_EQ(job.artifacts_count, static_cast<int>(index + 1));
		EXPECT_STREQ(job.artifacts[index].kind, "audio");
		EXPECT_STREQ(job.artifacts[index].mime, mimes[index]);
		struct artifact_record record{};
		ASSERT_EQ(store_artifact_get(store, job.artifacts[index].id, "alice", &record),
			  NB_OK);
		EXPECT_STREQ(record.mime, mimes[index]);
		EXPECT_EQ(store_artifact_get(store, job.artifacts[index].id, "bob", &record),
			  NB_ERR_NOT_FOUND);
		char *json NB_CLEANUP(nb_charp_cleanup) = nullptr;
		ASSERT_EQ(store_artifact_generation_copy(store, "alice", relative.c_str(), &json),
			  NB_OK);
		cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
		ASSERT_NE(saved, nullptr);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "tool")), "audio_gen");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "prompt")),
			     "Say hello.");
	}
}

TEST_F(FastcgiRuntimeTest, HistoryOwnsArtifactPlacementAndRecoversLegacyIdentity)
{
	char old_id[64];
	char new_id[64];
	char child_id[64];
	char orphan_id[64];
	char foreign_id[64];
	ASSERT_EQ(store_artifact_register(store, "alice", "ses_files", "image", "image/png",
					  "old.png", "alice/old.png", 5, old_id),
		  NB_OK);
	ASSERT_EQ(store_artifact_register_generated(
			  store, "alice", "ses_files", "image", "image/png", "new.png",
			  "alice/new.png", 5,
			  "{\"turn_id\":\"new\",\"tool_call_id\":\"call\",\"agent_id\":\"/root\","
			  "\"prompt\":\"New prompt\"}",
			  new_id),
		  NB_OK);
	ASSERT_EQ(store_artifact_register_generated(store, "alice", "ses_files", "image",
						    "image/png", "child.png", "alice/child.png", 5,
						    "{\"turn_id\":\"new\",\"tool_call_id\":"
						    "\"call\",\"agent_id\":\"/root/child\","
						    "\"prompt\":\"Child prompt\"}",
						    child_id),
		  NB_OK);
	ASSERT_EQ(store_artifact_register(store, "alice", "ses_files", "image", "image/png",
					  "orphan.png", "alice/orphan.png", 5, orphan_id),
		  NB_OK);
	ASSERT_EQ(store_artifact_register(store, "bob", "ses_files", "image", "image/png",
					  "foreign.png", "bob/foreign.png", 5, foreign_id),
		  NB_OK);

	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		"{\"items\":["
		"{\"sequence_no\":2,\"turn_id\":\"old\",\"kind\":\"assistant_tool_calls\"},"
		"{\"sequence_no\":3,\"turn_id\":\"old\",\"role\":\"tool\",\"tool_call_id\":"
		"\"call\"},"
		"{\"sequence_no\":4,\"turn_id\":\"old\",\"role\":\"assistant\"},"
		"{\"sequence_no\":7,\"turn_id\":\"new\",\"role\":\"tool\",\"tool_call_id\":"
		"\"call\"},"
		"{\"sequence_no\":8,\"turn_id\":\"new\",\"role\":\"assistant\"}]}");
	cJSON *messages = cJSON_GetObjectItem(history, "items");
	cJSON_AddStringToObject(cJSON_GetArrayItem(messages, 0), "payload_json",
				"{\"calls\":[{\"tool_call_id\":\"call\",\"name\":\"img_gen\","
				"\"arguments\":{\"prompt\":\"Old prompt\"}}]}");
	cJSON *payload NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *paths = cJSON_AddArrayToObject(payload, "artifacts");
	cJSON *path = cJSON_CreateObject();
	std::string native_path =
		std::string(fcgi_artifact_output_dir_borrow(bridge)) + "/alice/old.png";
	cJSON_AddStringToObject(path, "path", native_path.c_str());
	cJSON_AddItemToArray(paths, path);
	char *payload_json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(payload);
	cJSON_AddStringToObject(cJSON_GetArrayItem(messages, 1), "payload_json", payload_json);

	ASSERT_EQ(fcgi_media_history_enrich(bridge, store, "alice", "ses_files", history), NB_OK);
	ASSERT_EQ(fcgi_media_history_enrich(bridge, store, "alice", "ses_files", history), NB_OK);
	cJSON *old_files = cJSON_GetObjectItem(cJSON_GetArrayItem(messages, 1), "artifacts");
	cJSON *new_files = cJSON_GetObjectItem(cJSON_GetArrayItem(messages, 3), "artifacts");
	ASSERT_EQ(cJSON_GetArraySize(old_files), 1);
	ASSERT_EQ(cJSON_GetArraySize(new_files), 1);
	EXPECT_STREQ(
		cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(old_files, 0), "id")),
		old_id);
	EXPECT_STREQ(
		cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(new_files, 0), "id")),
		new_id);
	EXPECT_EQ(cJSON_GetObjectItem(cJSON_GetArrayItem(messages, 2), "artifacts"), nullptr);
	EXPECT_EQ(cJSON_GetObjectItem(cJSON_GetArrayItem(messages, 4), "artifacts"), nullptr);
	char *saved_json NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_artifact_generation_copy(store, "alice", "alice/old.png", &saved_json),
		  NB_OK);
	cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(saved_json);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "turn_id")), "old");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "prompt")), "Old prompt");

	cJSON *page NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *page_items = cJSON_AddArrayToObject(page, "items");
	cJSON_AddItemToArray(page_items, cJSON_Duplicate(cJSON_GetArrayItem(messages, 3), 1));
	ASSERT_EQ(fcgi_media_history_enrich(bridge, store, "alice", "ses_files", page), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(
			  cJSON_GetObjectItem(cJSON_GetArrayItem(page_items, 0), "artifacts")),
		  1);
}

TEST_F(FastcgiRuntimeTest, IdempotentCanvasTurnLookupNeverChargesQuotaTwice)
{
	char user[64] = {};
	ASSERT_EQ(store_install_user(store, "canvas-owner", "canvas-test-password", user), NB_OK);
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_request(bridge, user, "session.create", params, &created), NB_OK);
	int64_t runtime_id =
		static_cast<int64_t>(cJSON_GetNumberValue(cJSON_GetObjectItem(created, "id")));
	ASSERT_EQ(store_session_attach(store, user, "canvas-quota-session", runtime_id), NB_OK);
	cJSON *accepted NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(fcgi_bridge_start_key(bridge, user, "canvas-quota-session", "Generate a brief",
					"Generate a brief", nullptr, "stable-canvas-operation", &accepted),
		  NB_OK);
	std::string turn = cJSON_GetStringValue(cJSON_GetObjectItem(accepted, "turn_id"));
	for (int attempt = 0; attempt < 3; attempt++) {
		cJSON *replayed NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		ASSERT_EQ(fcgi_bridge_start_key(bridge, user, "canvas-quota-session",
						"Generate a brief", "Generate a brief",
						nullptr, "stable-canvas-operation", &replayed),
			  NB_OK);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(replayed, "turn_id")),
			     turn.c_str());
	}

	char *quota NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_user_quota_json(store, user, &quota), NB_OK);
	cJSON *snapshot NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(quota);
	cJSON *turns = cJSON_GetObjectItem(cJSON_GetObjectItem(snapshot, "daily"), "turns");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(turns, "used")), 1);
}
