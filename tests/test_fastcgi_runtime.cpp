#include <gtest/gtest.h>
extern "C" {
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/presentation/session_title.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "sapi/fastcgi/services/turn_job_internal.h"
#include "sapi/fastcgi/session_store.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/database.h"
#include "persistence/orm/session.h"
#include <nb/cleanup.h>
#include <nb/err.h>
}
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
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
	ASSERT_EQ(fcgi_session_title_add(bridge, store, "alice", display, created), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(created, "title")), "Initial task");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(created, "name")), "New chat");
}

TEST_F(FastcgiRuntimeTest, FileLinksKeepOriginalMarkdownAndUseFileManagerMediaUrls)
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
	ASSERT_EQ(job.artifacts_count, 1);
	EXPECT_EQ(std::string(job.artifacts[0].url).find(
			  "/api/sessions/ses_files/files/content?artifact=art_"), 0U);
}
