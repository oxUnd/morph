#include "errors.h"
#include "runtime_test_support.hpp"
#include <nb/err.h>

extern "C" {
#include "agent/tool.h"
#include "agent/history.h"
#include "agent/turn.h"
#include "persistence/orm/scheduled_task.h"
#include "runtime/runtime_internal.h"
#include "runtime/jobs_service.h"
#include "runtime/recap.h"
#include "runtime/sync.h"
#include "runtime/tasks.h"
#include "cJSON.h"
#include "persistence/orm/history_store.h"
#include <nb/cleanup.h>
#include "cJSON.h"
}

#include "persistence/orm/test_fixture.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>

static void runtime_test_model_history_cleanup(struct model_history_item **items)
{
	model_history_free_list(*items);
	*items = nullptr;
}

TEST_F(RuntimeFacadeTest, DeferredSessionPollingIsEmptyAndSilent)
{
	struct runtime_options options{};
	options.create_new_session = 1;
	Open(&options);
	ASSERT_EQ(instance->context.current_session.id, 0);
	int active = -1, tokens = -1, tools = -1, compactions = -1, limit = -1;
	struct runtime_recap_progress progress{};
	int stats_rc, recap_rc;
	testing::internal::CaptureStderr();
	stats_rc = runtime_session_model_context_stats(instance, &active, &tokens,
		&tools, &compactions, &limit);
	recap_rc = runtime_recap_progress(instance, &progress);
	std::string diagnostics = testing::internal::GetCapturedStderr();
	EXPECT_EQ(stats_rc, 0);
	EXPECT_EQ(recap_rc, 0);
	EXPECT_TRUE(diagnostics.empty()) << diagnostics;
	EXPECT_EQ(active, 0);
	EXPECT_EQ(tokens, 0);
	EXPECT_EQ(tools, 0);
	EXPECT_EQ(compactions, 0);
	EXPECT_EQ(limit, instance->context.tokenizer ?
		instance->context.tokenizer->context_limit : 0);
	EXPECT_EQ(progress.session_id, 0);
	EXPECT_EQ(progress.history_id, 0);
	EXPECT_EQ(progress.completed_turns, 0);
	struct session *sessions = nullptr;
	int count = -1;
	ASSERT_EQ(runtime_session_list_all(instance, &sessions, &count, 0), 0);
	EXPECT_EQ(count, 0);
	runtime_session_list_free(sessions);
	sessions = nullptr;
}

TEST_F(RuntimeFacadeTest, DeferredSessionExportsReportNoDataWithoutCreatingASession)
{
	struct runtime_options options{};
	char *answer = nullptr;
	cJSON *document = nullptr;

	options.create_new_session = 1;
	Open(&options);
	ASSERT_EQ(instance->context.current_session.id, 0);
	EXPECT_EQ(runtime_session_last_answer_copy(instance, &answer), NB_ERR_NO_DATA);
	EXPECT_EQ(answer, nullptr);
	EXPECT_EQ(runtime_session_share_current(instance, &document), NB_ERR_NO_DATA);
	EXPECT_EQ(document, nullptr);
	EXPECT_EQ(runtime_session_last_request_copy(instance, &document), NB_ERR_NO_DATA);
	EXPECT_EQ(document, nullptr);
	EXPECT_EQ(instance->context.current_session.id, 0);
}

TEST_F(RuntimeFacadeTest, ManualCompactionRunsTrustedHooksAndHonorsVeto)
{
	WriteConfig("[memory]\nenabled=false\n");
	std::ofstream(directory + "/hooks.json") << R"({"hooks":{
		"PreCompact":[{"matcher":"manual|auto","hooks":[{"type":"command",
		"command":"printf '{\"continue\":false,\"stopReason\":\"Manual compaction blocked\"}'"}]}]}})";
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	Open(&options);
	ASSERT_EQ(runtime_session_create_and_select(instance, "compact-hooks", nullptr), 0);
	auto *react = instance->context.react;
	ASSERT_NE(react, nullptr);
	struct model_history_insert history{};
	history.session_id = instance->context.current_session.id;
	history.kind = "user_message";
	history.role = "user";
	history.content = "History to compact";
	history.token_count = 10;
	history.active = 1;
	ASSERT_EQ(model_history_add(&instance->context.database, &history, nullptr), 0);
	cJSON *rows NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(runtime_hooks_snapshot_copy(instance, &rows), 0);
	const cJSON *row = cJSON_GetArrayItem(rows, 0);
	ASSERT_NE(row, nullptr);
	ASSERT_EQ(runtime_hooks_manage(instance, "trust-all", "workspace",
		cJSON_GetObjectItem(row, "review_digest")->valuestring), 0);
	cJSON_DeleteOwner(&rows);
	int summaries = 0;
	react->compress.summarize_user_data = &summaries;
	react->compress.summarize = [](const char *, void *user, char **out) -> int {
		++*static_cast<int *>(user);
		*out = strdup("Checkpoint");
		return 0;
	};
	EXPECT_EQ(runtime_session_compress(instance, nullptr, nullptr, nullptr),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(summaries, 0);
	EXPECT_EQ(react->hook_fn, nullptr);
	ASSERT_NE(react->last_error_detail, nullptr);
	EXPECT_NE(strstr(react->last_error_detail, "Manual compaction blocked"), nullptr);
	react->compress.max_context_tokens = 100;
	react->compress.summarize_threshold_ratio = 0.01;
	struct runtime_request request{};
	struct runtime_result result{};
	request.session_id = instance->context.current_session.id;
	request.model_input = "Continue after automatic compaction";
	request.turn_id = "hook-auto-compact";
	EXPECT_EQ(runtime_execute_turn(instance, &request, &result), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(summaries, 0);
	EXPECT_EQ(react->outcome, REACT_OUTCOME_GUARDRAIL_DENIED);
	EXPECT_EQ(react->hook_fn, nullptr);
}

TEST_F(RuntimeFacadeTest, ProjectSkillsTakePrecedenceOverConfiguredUserSkills)
{
	std::string project = directory + "/.agents/skills/review";
	std::string user = directory + "/user-skills/review";
	std::filesystem::create_directories(project);
	std::filesystem::create_directories(user);
	{
		std::ofstream file(project + "/SKILL.md");
		file << "---\nname: review\ndescription: Project review.\n---\nProject body.\n";
	}
	{
		std::ofstream file(user + "/SKILL.md");
		file << "---\nname: review\ndescription: User review.\n---\nUser body.\n";
	}
	WriteConfig("[memory]\nenabled=false\n[skill]\ndir=\"" +
		directory + "/user-skills\"\n");
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	options.allocate_skill_registry = 1;
	Open(&options);
	struct skill_entry entry{};
	ASSERT_EQ(runtime_skill_find_borrow(instance, "review", &entry), 0);
	EXPECT_STREQ(entry.fm.description, "Project review.");
	EXPECT_EQ(std::filesystem::canonical(entry.skill_dir),
		std::filesystem::canonical(project));
	ASSERT_EQ(runtime_skill_set_active(instance, "review", 1, nullptr), 0);
}

static void create_session_import_fixture(const std::string &path, const char *name)
{
	struct db source{};
	struct session session{};
	ASSERT_EQ(db_open(NULL, &source, path.c_str()), 0);
	ASSERT_EQ(db_init_schema(&source), 0);
	ASSERT_EQ(session_create(&source, name, "import-model", &session), 0);
	ASSERT_EQ(session.id, 1);
	ASSERT_EQ(message_add(&source, session.id, "user", "imported question", 3), 0);
	ASSERT_EQ(message_add(&source, session.id, "assistant", "imported answer", 3), 0);
	ASSERT_EQ(orm_fixture_execute(&source,
		"INSERT INTO model_history_items(session_id,sequence_no,kind,role,content,created_at) "
		"VALUES(1,1,'user_message','user','imported question',1),"
		"(1,2,'assistant_message','assistant','imported answer',2);"
		"CREATE TABLE sync_ui_messages(session_id,turn_id,core_message_id,seq,type,content,"
		"attachments_json,structured_data,agent_ui_ir,hitl_verdict,created_at,updated_at);"
		"INSERT INTO sync_ui_messages VALUES(1,'turn',1,0,'user','imported question',"
		"NULL,NULL,NULL,NULL,1000,1000),"
		"(1,'turn',NULL,1,'thought','working',NULL,NULL,NULL,NULL,1000,1000),"
		"(1,'turn',2,2,'final','imported answer',NULL,NULL,NULL,NULL,2000,2000);"), 0);
	db_close(&source);
}

static void seed_session_import_errors(const std::string &path, bool legacy)
{
	struct db source NB_CLEANUP(db_close) = {};
	nb_buf sql NB_CLEANUP(nb_buf_cleanup) = {};

	ASSERT_EQ(db_open(nullptr, &source, path.c_str()), 0);
	if (legacy) {
		ASSERT_EQ(orm_fixture_execute(&source,
				  "DELETE FROM schema_migrations WHERE version=3;"
				  "ALTER TABLE memory_jobs DROP COLUMN legacy_error_code;"
				  "ALTER TABLE sub_agent_tasks DROP COLUMN legacy_error_code;"
				  "ALTER TABLE agent_threads DROP COLUMN legacy_error_code;"
				  "ALTER TABLE history_compaction_attempts DROP COLUMN "
				  "legacy_error_code;"),
			  0);
	}
	ASSERT_TRUE(nb_buf_printf(
		&sql,
		"INSERT INTO sub_agent_tasks(task_id,parent_session_id,agent_name,description,"
		"mode,status,started_at,error_code) "
		"VALUES('error-task',1,'agent','scope','auto',3,1,%d);"
		"INSERT INTO sub_agent_events(task_id,event_json,created_at) "
		"VALUES('error-task','{\"error_code\":-261}',1);"
		"INSERT INTO agent_threads(root_session_id,agent_id,parent_agent_id,session_id,"
		"model,effort,depth,description,status,started_at,error_code) "
		"VALUES(1,'/root/error','/root',1,'test','',1,'scope',3,1,%d);"
		"INSERT INTO "
		"history_compaction_attempts(session_id,trigger_kind,status,created_at,error_code) "
		"VALUES(1,'manual','failed',1,%d);",
		legacy ? -261 : NB_ERR_CANCELLED, legacy ? -1 : NB_ERR_NOT_PERMITTED,
		legacy ? -35 : NB_ERR_AGAIN));
	ASSERT_EQ(orm_fixture_execute(&source, nb_buf_cstr(&sql)), 0);
	if (!legacy) {
		ASSERT_EQ(orm_fixture_execute(&source,
				  "UPDATE sub_agent_tasks SET legacy_error_code=-89;"
				  "UPDATE agent_threads SET legacy_error_code=-1;"
				  "UPDATE history_compaction_attempts SET legacy_error_code=-35;"),
			  0);
	}
}

static int64_t import_fixture_integer(struct db *database, const std::string &query)
{
	int64_t value = 0;

	EXPECT_EQ(orm_fixture_integer(database, query.c_str(), &value), 0);
	return value;
}

static std::string import_fixture_text(struct db *database, const std::string &query)
{
	char *value NB_CLEANUP(nb_charp_cleanup) = nullptr;

	EXPECT_EQ(orm_fixture_text_copy(database, query.c_str(), &value), 0);
	return value ? value : "";
}

static void expect_session_import_errors(struct runtime *runtime, bool legacy)
{
	const char *const tables[] = {"sub_agent_tasks", "agent_threads", "history_compaction_attempts"};
	const int expected_codes[] = {
		legacy ? NB_ERR_PARSE : NB_ERR_CANCELLED,
		NB_ERR_NOT_PERMITTED,
		legacy ? NB_ERR_OS : NB_ERR_AGAIN,
	};
	const int expected_audits[] = {legacy ? -261 : -89, -1, -35};

	for (size_t index = 0; index < sizeof(tables) / sizeof(tables[0]); index++) {
		std::string table = tables[index];
		size_t count = 0;

		ASSERT_EQ(orm_fixture_row_count(&runtime->context.database,
			("SELECT error_code,legacy_error_code FROM " + table).c_str(), &count), 0);
		EXPECT_EQ(count, 1u);
		EXPECT_EQ(import_fixture_integer(&runtime->context.database,
			"SELECT error_code FROM " + table), expected_codes[index]);
		EXPECT_EQ(import_fixture_integer(&runtime->context.database,
			"SELECT legacy_error_code FROM " + table), expected_audits[index]);
	}

	EXPECT_EQ(import_fixture_text(&runtime->context.database,
		"SELECT event_json FROM sub_agent_events"), "{\"error_code\":-261}");
}

TEST_F(RuntimeFacadeTest, SessionImportMigratesLegacyErrorsWithoutChangingBackup)
{
	Open();
	std::string source = directory + "/legacy-errors.db";
	create_session_import_fixture(source, "legacy-errors");
	seed_session_import_errors(source, true);
	nb_buf before NB_CLEANUP(nb_buf_cleanup) = {};
	nb_buf after NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ(nb_file_read_all(source.c_str(), &before, 0, nullptr), NB_OK);
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "legacy-device", &result),
		  0);
	EXPECT_EQ(result.imported, 1);
	expect_session_import_errors(instance, true);
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "legacy-device", &result),
		  0);
	EXPECT_EQ(result.imported, 0);
	EXPECT_EQ(result.unchanged, 1);
	ASSERT_EQ(nb_file_read_all(source.c_str(), &after, 0, nullptr), NB_OK);
	EXPECT_TRUE(nb_str_eq(nb_buf_str(&before), nb_buf_str(&after)));
}

TEST_F(RuntimeFacadeTest, SessionImportPreservesNativeErrorsAndLegacyAudit)
{
	Open();
	std::string source = directory + "/native-errors.db";
	create_session_import_fixture(source, "native-errors");
	seed_session_import_errors(source, false);
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "native-device", &result),
		  0);
	EXPECT_EQ(result.imported, 1);
	expect_session_import_errors(instance, false);
}

TEST_F(RuntimeFacadeTest, SessionImportLegacyErrorFailureRollsBackAllRowsAndReceipts)
{
	Open();
	std::string source = directory + "/legacy-errors.db";
	create_session_import_fixture(source, "legacy-errors");
	seed_session_import_errors(source, true);
	ASSERT_EQ(orm_fixture_execute(&instance->context.database,
			  "CREATE TRIGGER reject_error_import BEFORE INSERT ON agent_threads "
			  "BEGIN SELECT RAISE(ABORT,'injected error import failure'); END;"),
		  0);
	struct runtime_session_import_result result{};
	EXPECT_EQ(runtime_session_import_file(instance, source.c_str(), "legacy-device", &result),
		  MORPH_ERR_DB);
	EXPECT_EQ(result.imported, 0);
	const char *const tables[] = {"sub_agent_tasks", "sub_agent_events", "agent_threads",
				      "history_compaction_attempts"};
	for (const char *table : tables) {
		nb_buf query NB_CLEANUP(nb_buf_cleanup) = {};

		ASSERT_TRUE(nb_buf_printf(&query, "SELECT count(*) FROM %s", table));
		EXPECT_EQ(import_fixture_integer(&instance->context.database, nb_buf_cstr(&query)), 0)
			<< table;
	}

	EXPECT_FALSE(orm_fixture_has_column(&instance->context.database, "main",
		"sync_import_receipts", "origin"));
	ASSERT_EQ(orm_fixture_execute(&instance->context.database, "DROP TRIGGER reject_error_import"), 0);
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "legacy-device", &result),
		  0);
	EXPECT_EQ(result.imported, 1);
	expect_session_import_errors(instance, true);
}

TEST_F(RuntimeFacadeTest, SessionImportPreservesLocalHistoryAndRemapsDisplayAndModelHistory)
{
	Open();
	struct session current{};
	ASSERT_EQ(runtime_session_current(instance, &current), 0);
	ASSERT_EQ(message_add(&instance->context.database, current.id, "user", "local question", 2), 0);
	std::string source = directory + "/incoming.db";
	create_session_import_fixture(source, current.name);
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 1);
	EXPECT_EQ(result.unchanged, 0);
	struct session *sessions = nullptr;
	int count = 0;
	ASSERT_EQ(runtime_session_list_all(instance, &sessions, &count, 0), 0);
	ASSERT_EQ(count, 2);
	int64_t imported = sessions[0].id == current.id ? sessions[1].id : sessions[0].id;
	runtime_session_list_free(sessions);
	sessions = nullptr;
	EXPECT_EQ(message_count(&instance->context.database, current.id), 1);
	EXPECT_EQ(message_count(&instance->context.database, imported), 2);
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = nullptr;
	ASSERT_EQ(runtime_session_transcript_json_copy(instance, imported, &json), 0);
	cJSON *root = cJSON_Parse(json);
	cJSON_FreeTextOwner(&json);
	ASSERT_NE(root, nullptr);
	cJSON *messages = cJSON_GetObjectItem(root, "messages");
	cJSON *display = cJSON_GetObjectItem(root, "display");
	EXPECT_EQ(cJSON_GetArraySize(display), 3);
	EXPECT_EQ(cJSON_GetObjectItem(cJSON_GetArrayItem(messages, 0), "id")->valueint,
		cJSON_GetObjectItem(cJSON_GetArrayItem(display, 0), "core_message_id")->valueint);
	cJSON_Delete(root);
	ASSERT_EQ(runtime_session_select_existing(instance, imported, nullptr), 0);
	ASSERT_EQ(runtime_session_reload_current(instance), 0);
	ASSERT_NE(instance->context.react->history_items, nullptr);
	EXPECT_STREQ(instance->context.react->history_items->content, "imported question");
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 0);
	EXPECT_EQ(result.unchanged, 1);
}

TEST_F(RuntimeFacadeTest, SessionImportBranchesChangedHistoryAndRollsBackOnMalformedData)
{
	Open();
	std::string source = directory + "/incoming.db";
	create_session_import_fixture(source, "remote");
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	struct db changed{};
	ASSERT_EQ(db_open(NULL, &changed, source.c_str()), 0);
	ASSERT_EQ(message_add(&changed, 1, "user", "second question", 2), 0);
	db_close(&changed);
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 1);
	struct session *sessions = nullptr;
	int before = 0;
	ASSERT_EQ(runtime_session_list_all(instance, &sessions, &before, 0), 0);
	EXPECT_EQ(before, 3);
	runtime_session_list_free(sessions);
	sessions = nullptr;
	ASSERT_EQ(db_open(NULL, &changed, source.c_str()), 0);
	ASSERT_EQ(orm_fixture_execute(&changed, "DROP TABLE messages; CREATE TABLE messages(session_id INTEGER, content TEXT); INSERT INTO messages VALUES(1,'broken');"), 0);
	db_close(&changed);
	EXPECT_NE(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 0);
	int after = 0;
	ASSERT_EQ(runtime_session_list_all(instance, &sessions, &after, 0), 0);
	EXPECT_EQ(after, before);
	runtime_session_list_free(sessions);
	sessions = nullptr;
}

TEST_F(RuntimeFacadeTest, SessionImportWriteFailureRollsBackReceiptAndSession)
{
	Open();
	std::string source = directory + "/incoming.db";
	create_session_import_fixture(source, "remote");
	ASSERT_EQ(orm_fixture_execute(&instance->context.database,
		"CREATE TRIGGER reject_import BEFORE INSERT ON messages "
		"BEGIN SELECT RAISE(ABORT,'injected write failure'); END;"), 0);
	struct runtime_session_import_result result{};
	EXPECT_NE(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 0);
	struct session *sessions = nullptr;
	int count = 0;
	ASSERT_EQ(runtime_session_list_all(instance, &sessions, &count, 0), 0);
	EXPECT_EQ(count, 1);
	runtime_session_list_free(sessions);
	sessions = nullptr;
	ASSERT_EQ(orm_fixture_execute(&instance->context.database, "DROP TRIGGER reject_import"), 0);
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 1);
	EXPECT_EQ(result.unchanged, 0);
}

TEST_F(RuntimeFacadeTest, SessionImportFromPublishedBackupIsAtomicAndRepeatable)
{
	Open();
	const auto source_dir = directory + "/source";
	const auto remote = directory + "/remote";
	std::filesystem::create_directories(source_dir);
	std::filesystem::create_directories(remote);
	create_session_import_fixture(source_dir + "/data.db", "remote snapshot");
	struct morph_sync_config cfg{};
	cfg.enabled = 1;
	cfg.retention_days = 30;
	snprintf(cfg.source_dir, sizeof(cfg.source_dir), "%s", source_dir.c_str());
	snprintf(cfg.sync_dir, sizeof(cfg.sync_dir), "%s", remote.c_str());
	snprintf(cfg.include[0], sizeof(cfg.include[0]), "%s", "data.db");
	cfg.include_count = 1;
	struct morph_sync_status status{};
	ASSERT_EQ(morph_sync_once(&cfg, &status), 0) << status.last_error;
	struct morph_sync_backup *backups = nullptr;
	int count = 0;
	ASSERT_EQ(morph_sync_backups(&cfg, "data.db", &backups, &count), 0);
	ASSERT_EQ(count, 1);
	std::string snapshot = backups[0].snapshot_id;
	morph_sync_backups_free(backups);
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_sync_import_backup(instance, &cfg, snapshot.c_str(), &result), 0);
	EXPECT_EQ(result.imported, 1);
	ASSERT_EQ(runtime_sync_import_backup(instance, &cfg, snapshot.c_str(), &result), 0);
	EXPECT_EQ(result.imported, 0);
	EXPECT_EQ(result.unchanged, 1);
	EXPECT_NE(runtime_sync_import_backup(instance, &cfg, "missing", &result), 0);
	EXPECT_EQ(result.imported, 0);
}

TEST_F(RuntimeFacadeTest, SessionImportPreservesSubagentRelationsAndRejectsOrphans)
{
	Open();
	std::string source = directory + "/incoming.db";
	create_session_import_fixture(source, "parent");
	struct db changed{};
	struct session child{};
	ASSERT_EQ(db_open(NULL, &changed, source.c_str()), 0);
	ASSERT_EQ(session_create(&changed, "child", "model", &child), 0);
	ASSERT_EQ(orm_fixture_execute(&changed,
		"INSERT INTO sub_agent_tasks(task_id,parent_session_id,child_session_id,"
		"agent_name,description,mode,status,started_at) "
		"VALUES('task-a',1,2,'researcher','find evidence','delegate',2,1);"
		"INSERT INTO sub_agent_events(task_id,event_json,created_at) "
		"VALUES('task-a','{}',1);"), 0);
	db_close(&changed);
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 2);
	const std::string mapping = " FROM sub_agent_tasks t JOIN sessions p ON p.id=t.parent_session_id "
		"JOIN sessions c ON c.id=t.child_session_id WHERE t.task_id='task-a'";

	EXPECT_EQ(import_fixture_text(&instance->context.database, "SELECT p.name" + mapping), "parent");
	EXPECT_EQ(import_fixture_text(&instance->context.database, "SELECT c.name" + mapping), "child");
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 0);
	EXPECT_EQ(result.unchanged, 2);
	ASSERT_EQ(db_open(NULL, &changed, source.c_str()), 0);
	ASSERT_EQ(orm_fixture_execute(&changed, "CREATE TEMP TABLE invalid_messages AS SELECT * FROM messages;"
		"DROP TABLE messages;CREATE TABLE messages(id INTEGER PRIMARY KEY,"
		"session_id INTEGER NOT NULL,role TEXT NOT NULL,content TEXT NOT NULL,"
		"turn_id TEXT,token_count INTEGER NOT NULL,compressed INTEGER DEFAULT 0,"
		"created_at INTEGER NOT NULL);"
		"INSERT INTO messages SELECT id,session_id,role,content,turn_id,token_count,"
		"compressed,created_at FROM invalid_messages;DROP TABLE invalid_messages;"
		"UPDATE messages SET session_id=999;"), 0);
	db_close(&changed);
	EXPECT_NE(runtime_session_import_file(instance, source.c_str(), "device-a", &result), 0);
	EXPECT_EQ(result.imported, 0);
}

static int facade_test_tool(const char *, struct tool_result *result, void *)
{
	return tool_result_success_text_copy(result, "ok");
}

TEST_F(RuntimeFacadeTest, TranscriptReadsDetachedSessionWithoutSelectingIt)
{
	Open();
	struct session current{};
	struct session imported{};
	ASSERT_EQ(runtime_session_current(instance, &current), 0);
	ASSERT_EQ(runtime_session_create_detached(instance, "imported", &imported), 0);
	ASSERT_EQ(message_add(&instance->context.database, imported.id,
		"user", "Imported question", 3), 0);
	ASSERT_EQ(message_add(&instance->context.database, imported.id,
		"assistant", "Imported answer", 3), 0);
	const char *steps = "[{\"type\":\"Thought\",\"content\":\"Working\"},"
		"{\"type\":\"Final\",\"content\":\"Imported answer\"}]";
	ASSERT_EQ(trace_save(&instance->context.database, imported.id, 1,
		steps, 0), 0);
	ASSERT_EQ(trace_save(&instance->context.database, imported.id, 2,
		"[]", 1), 0);
	ASSERT_EQ(trace_save(&instance->context.database, current.id, 1,
		"[]", 0), 0);
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = nullptr;
	ASSERT_EQ(runtime_session_transcript_json_copy(instance, imported.id, &json), 0);
	cJSON *root = cJSON_Parse(json);
	cJSON_FreeTextOwner(&json);
	ASSERT_NE(root, nullptr);
	EXPECT_STREQ(cJSON_GetObjectItem(root, "identity")->valuestring,
		imported.display_id);
	cJSON *items = cJSON_GetObjectItem(root, "messages");
	ASSERT_EQ(cJSON_GetArraySize(items), 2);
	EXPECT_STREQ(cJSON_GetObjectItem(cJSON_GetArrayItem(items, 0),
		"content")->valuestring, "Imported question");
	cJSON *traces = cJSON_GetObjectItem(root, "traces");
	ASSERT_EQ(cJSON_GetArraySize(traces), 1);
	EXPECT_STREQ(cJSON_GetObjectItem(cJSON_GetArrayItem(traces, 0),
		"steps_json")->valuestring, steps);
	cJSON_Delete(root);
	int64_t selected = 0;
	ASSERT_EQ(runtime_session_current_id(instance, &selected), 0);
	EXPECT_EQ(selected, current.id);
	json = nullptr;
	EXPECT_NE(runtime_session_transcript_json_copy(instance, imported.id + 100, &json), 0);
	EXPECT_EQ(json, nullptr);
	ASSERT_EQ(runtime_session_transcript_json_copy(instance, current.id, &json), 0);
	root = cJSON_Parse(json);
	cJSON_FreeTextOwner(&json);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(root, "messages")), 0);
	cJSON_Delete(root);
}

static int facade_task_runner(const struct scheduled_task *,
			      struct scheduled_task_action_result *result, void *)
{
	result->completed = 1;
	result->body = strdup("task completed");
	return result->body ? 0 : NB_ERR_NOMEM;
}

static void facade_notification_counter(const struct notification *, void *user)
{
	(*static_cast<int *>(user))++;
}

TEST_F(RuntimeFacadeTest, SessionCrudAndLookupAreConsistent)
{
	struct session first{};
	struct session second{};
	struct session found{};
	struct session selected{};
	int created = 0;

	Open();
	ASSERT_EQ(runtime_session_current(instance, &first), 0);
	ASSERT_GT(first.id, 0);
	ASSERT_EQ(runtime_session_select(instance, "alpha", &second, &created), 0);
	EXPECT_EQ(created, 1);
	EXPECT_STREQ(runtime_session_current_name_borrow(instance), "alpha");
	EXPECT_EQ(runtime_session_find_ref(instance, second.display_id, &found), 0);
	EXPECT_EQ(found.id, second.id);
	EXPECT_EQ(runtime_session_find_ref(instance,
		std::to_string(second.id).c_str(), &found), 0);
	EXPECT_EQ(found.id, second.id);
	ASSERT_EQ(runtime_session_rename_and_update(instance, second.id, "renamed"), 0);
	EXPECT_STREQ(runtime_session_current_name_borrow(instance), "renamed");
	ASSERT_EQ(runtime_session_select_existing(instance, first.id, &selected), 0);
	EXPECT_EQ(selected.id, first.id);
	EXPECT_EQ(runtime_session_delete_and_update(instance, second.id), 0);
	EXPECT_EQ(runtime_session_find_ref(instance, "renamed", &found), NB_ERR_NOT_FOUND);
}

TEST_F(RuntimeFacadeTest, DetachedSessionDoesNotChangeCurrentSession)
{
	struct session current{};
	struct session detached{};
	int64_t current_id = 0;

	Open();
	ASSERT_EQ(runtime_session_current(instance, &current), 0);
	ASSERT_EQ(runtime_session_create_detached(instance, "background", &detached), 0);
	ASSERT_NE(detached.id, current.id);
	ASSERT_EQ(runtime_session_current_id(instance, &current_id), 0);
	EXPECT_EQ(current_id, current.id);
}

TEST_F(RuntimeFacadeTest, SessionSelectionDefersModelHistoryLoadingUntilTurn)
{
	struct session first{};
	struct session second{};
	struct db db NB_CLEANUP(db_close) = {};
	int created = 0;

	Open();
	ASSERT_EQ(runtime_session_current(instance, &first), 0);
	ASSERT_EQ(runtime_session_select(instance, "second", &second, &created), 0);
	ASSERT_EQ(db_open_plain(nullptr, &db, database.c_str()), 0);
	const std::string sql =
		"INSERT INTO messages(session_id,role,content,token_count,compressed,created_at) "
		"VALUES(" + std::to_string(first.id) + ",'user','saved history',2,0,1)";
	ASSERT_EQ(orm_fixture_execute(&db, sql.c_str()), 0);
	db_close(&db);
	db = {};

	ASSERT_EQ(runtime_session_select(instance, first.name, &first, &created), 0);
	EXPECT_EQ(instance->context.react->messages, nullptr);
	EXPECT_EQ(instance->context.react->history_items, nullptr);
	ASSERT_EQ(runtime_session_reload_current(instance), 0);
	ASSERT_NE(instance->context.react->messages, nullptr);
	EXPECT_STREQ(instance->context.react->messages->content, "saved history");
}

TEST_F(RuntimeFacadeTest, ExistingSessionNavigationDefersReplayUntilNextTurn)
{
	struct session first{}, second{}, selected{};

	Open();
	ASSERT_EQ(runtime_session_current(instance, &first), 0);
	ASSERT_EQ(message_add_with_turn_id(&instance->context.database, first.id,
		"user", "old session question", 3, "old-turn"), 0);
	ASSERT_EQ(message_add_with_turn_id(&instance->context.database, first.id,
		"assistant", "old session answer", 3, "old-turn"), 0);
	ASSERT_EQ(runtime_session_reload_current(instance), 0);
	ASSERT_NE(instance->context.react->messages, nullptr);
	ASSERT_NE(instance->context.react->history_items, nullptr);
	ASSERT_EQ(runtime_session_create_detached(instance, "incoming", &second), 0);
	ASSERT_EQ(message_add_with_turn_id(&instance->context.database, second.id,
		"user", "incoming question", 4, "incoming-turn"), 0);
	ASSERT_EQ(message_add_with_turn_id(&instance->context.database, second.id,
		"assistant", "incoming answer", 4, "incoming-turn"), 0);
	ASSERT_EQ(model_history_count(&instance->context.database, second.id, 0), 0);

	ASSERT_EQ(runtime_session_select_existing(instance, second.id, &selected), 0);
	EXPECT_EQ(selected.id, second.id);
	EXPECT_EQ(instance->context.react->messages, nullptr);
	EXPECT_EQ(instance->context.react->history_items, nullptr);
	EXPECT_EQ(model_history_count(&instance->context.database, second.id, 0), 0);
	EXPECT_EQ(message_count(&instance->context.database, second.id), 2);

	struct agent_session_runtime runtime{};
	runtime.db = &instance->context.database;
	runtime.session_id = selected.id;
	runtime.react = instance->context.react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY;
	struct agent_turn_input input{};
	input.model_input = "Continue selected session";
	struct agent_turn turn{};
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	const struct message_list *message = instance->context.react->messages;
	ASSERT_NE(message, nullptr);
	EXPECT_STREQ(message->content, "incoming question");
	ASSERT_NE(message->next, nullptr);
	EXPECT_STREQ(message->next->content, "incoming answer");
	EXPECT_EQ(message->next->next, nullptr);
	ASSERT_NE(instance->context.react->history_items, nullptr);
	EXPECT_EQ(instance->context.react->history_items->session_id, second.id);
	EXPECT_EQ(model_history_count(&instance->context.database, second.id, 0), 2);
	EXPECT_EQ(message_count(&instance->context.database, second.id), 2);
	EXPECT_EQ(agent_turn_finish(&turn, nullptr), 0);
}

TEST_F(RuntimeFacadeTest, StartupResumeDefersModelHistoryUntilNextTurn)
{
	struct session stored{};
	Open();
	ASSERT_EQ(runtime_session_current(instance, &stored), 0);
	ASSERT_NE(stored.display_id[0], '\0');
	ASSERT_EQ(message_add_with_turn_id(&instance->context.database, stored.id,
		"user", "startup question", 3, "startup-turn"), 0);
	ASSERT_EQ(message_add_with_turn_id(&instance->context.database, stored.id,
		"assistant", "startup answer", 3, "startup-turn"), 0);
	ASSERT_EQ(model_history_count(&instance->context.database, stored.id, 0), 0);
	runtime_close(instance);
	instance = nullptr;
	struct runtime_options options{};
	options.resume_session_ref = stored.display_id;
	Open(&options);
	EXPECT_EQ(instance->context.current_session.id, stored.id);
	EXPECT_EQ(instance->context.react->messages, nullptr);
	EXPECT_EQ(instance->context.react->history_items, nullptr);
	EXPECT_EQ(model_history_count(&instance->context.database, stored.id, 0), 0);

	struct agent_session_runtime runtime{};
	runtime.db = &instance->context.database;
	runtime.session_id = stored.id;
	runtime.react = instance->context.react;
	runtime.flags = AGENT_TURN_LOAD_HISTORY;
	struct agent_turn_input input{};
	input.model_input = "Continue startup session";
	struct agent_turn turn{};
	ASSERT_EQ(agent_turn_begin(&turn, &runtime, &input), 0);
	const struct message_list *message = instance->context.react->messages;
	ASSERT_NE(message, nullptr);
	EXPECT_STREQ(message->content, "startup question");
	ASSERT_NE(message->next, nullptr);
	EXPECT_STREQ(message->next->content, "startup answer");
	EXPECT_EQ(message->next->next, nullptr);
	EXPECT_EQ(model_history_count(&instance->context.database, stored.id, 0), 2);
	EXPECT_EQ(message_count(&instance->context.database, stored.id), 2);
	EXPECT_EQ(agent_turn_finish(&turn, nullptr), 0);
}

TEST_F(RuntimeFacadeTest, SessionListFilterModelAndStatsUseRuntimeDatabase)
{
	struct session created{};
	struct session *sessions = nullptr;
	struct session current{};
	int count = 0;
	int messages = -1;
	int tokens = -1;
	int limit = -1;

	Open();
	ASSERT_EQ(runtime_session_create_and_select(instance, "needle-session", &created), 0);
	ASSERT_EQ(runtime_session_list_query(instance, &sessions, &count, 20,
		"needle"), 0);
	ASSERT_EQ(count, 1);
	EXPECT_EQ(sessions[0].id, created.id);
	runtime_session_list_free(sessions);
	sessions = nullptr;
	EXPECT_GE(runtime_session_count_all(instance), 2);
	ASSERT_EQ(runtime_session_set_model(instance, "test-model"), 0);
	ASSERT_EQ(runtime_session_current(instance, &current), 0);
	EXPECT_STREQ(current.model, "test-model");
	EXPECT_EQ(runtime_session_context_stats(instance, &messages, &tokens, &limit), 0);
	EXPECT_EQ(messages, 0);
	EXPECT_EQ(tokens, 0);
	EXPECT_GT(limit, 0);
}

TEST_F(RuntimeFacadeTest, ModelContextStatsMatchReplayRulesWithoutLoadingBodies)
{
	Open();
	const int64_t session_id = instance->context.current_session.id;
	const std::string large(1024 * 1024, 'x');
	struct record {
		const char *kind, *content, *payload;
		int tokens, active;
	} records[] = {
		{"user_message", "question", nullptr, 2, 1},
		{"assistant_message", large.c_str(), nullptr, 3, 1},
		{"assistant_tool_calls", "calling", large.c_str(), 5, 1},
		{"tool_result", large.c_str(), nullptr, 7, 1},
		{"compaction_summary", "summary", nullptr, 11, 1},
		{"background_receipt", "result", R"({"task":"build"})", 13, 1},
		{"background_receipt", "internal", R"({"task":"memory_consolidation"})", 17, 1},
		{"background_receipt", "[Background receipt] memory_consolidation: done",
		 nullptr, 19, 1},
		{"background_receipt", "malformed payload", "{broken", 23, 1},
		{"background_receipt", nullptr, nullptr, 29, 1},
		{"turn_outcome", "done", nullptr, 31, 1},
		{"unknown", "not replayed", nullptr, 37, 1},
		{"assistant_message", "inactive answer", nullptr, 41, 0},
		{"tool_result", "inactive result", nullptr, 43, 0},
	};
	int64_t summary_id = 0;
	for (const auto &record : records) {
		struct model_history_insert insert{};
		insert.session_id = session_id;
		insert.kind = record.kind;
		insert.role = "system";
		insert.content = record.content;
		insert.payload_json = record.payload;
		insert.token_count = record.tokens;
		insert.active = record.active;
		int64_t id = 0;
		ASSERT_EQ(model_history_add(&instance->context.database, &insert, &id), 0);
		if (std::strcmp(record.kind, "compaction_summary") == 0)
			summary_id = id;
	}
	const std::string compaction =
		"INSERT INTO history_compactions(session_id,turn_id,cutoff_sequence_no,"
		"summary_item_id,input_tokens,output_tokens,trigger_kind,created_at) VALUES(" +
		std::to_string(session_id) + ",'compact',0," + std::to_string(summary_id) +
		",100,11,'manual',1)";
	ASSERT_EQ(orm_fixture_execute(&instance->context.database, compaction.c_str()), 0);
	for (int pass = 0; pass < 2; pass++) {
		int count = 0;
		struct model_history_item *items NB_CLEANUP(runtime_test_model_history_cleanup) =
			model_history_list(&instance->context.database, session_id, 1, &count);
		ASSERT_GT(count, 0);
		ASSERT_NE(items, nullptr);
		int expected_count = 0, expected_tokens = 0, expected_tools = 0;
		for (const struct model_history_item *item = items; item; item = item->next) {
			if (!agent_history_item_replayable(item))
				continue;
			expected_count++;
			expected_tokens += item->token_count;
			if (std::strcmp(item->kind, "tool_result") == 0)
				expected_tools += item->token_count;
		}
		int active = -1, tokens = -1, tools = -1, compactions = -1, limit = -1;
		ASSERT_EQ(runtime_session_model_context_stats(instance, &active, &tokens,
			&tools, &compactions, &limit), 0);
		EXPECT_EQ(active, expected_count);
		EXPECT_EQ(tokens, expected_tokens);
		EXPECT_EQ(tools, expected_tools);
		EXPECT_EQ(compactions, pass + 1);
		EXPECT_EQ(limit, instance->context.tokenizer->context_limit);
		ASSERT_EQ(orm_fixture_execute(&instance->context.database,
			"UPDATE model_history_items SET active=0 WHERE kind='tool_result';"), 0);
		ASSERT_EQ(orm_fixture_execute(&instance->context.database, compaction.c_str()), 0);
	}
}

TEST_F(RuntimeFacadeTest, ModelContextStatsRejectUnrepresentableTotals)
{
	Open();
	struct model_history_insert insert{};
	insert.session_id = instance->context.current_session.id;
	insert.kind = "user_message";
	insert.role = "user";
	insert.content = "question";
	insert.active = 1;
	insert.token_count = std::numeric_limits<int>::max();
	ASSERT_EQ(model_history_add(&instance->context.database, &insert, nullptr), 0);
	insert.kind = "assistant_message";
	insert.role = "assistant";
	insert.content = "answer";
	insert.token_count = 1;
	ASSERT_EQ(model_history_add(&instance->context.database, &insert, nullptr), 0);
	int active = -7, tokens = -7, tools = -7, compactions = -7, limit = -7;
	EXPECT_EQ(runtime_session_model_context_stats(instance, &active, &tokens, &tools,
						      &compactions, &limit),
		  NB_ERR_RANGE);
	EXPECT_EQ(active, -7);
	EXPECT_EQ(tokens, -7);
	EXPECT_EQ(tools, -7);
	EXPECT_EQ(compactions, -7);
	EXPECT_EQ(limit, -7);
}

TEST_F(RuntimeFacadeTest, ToolRegistrationIsVisibleThroughFacade)
{
	struct tool_spec spec{};
	struct tool_desc desc{};
	enum tool_origin origin;
	int enabled;
	int before;

	Open();
	before = runtime_tool_count(instance);
	spec.origin = TOOL_ORIGIN_EXT;
	spec.name = "facade_test";
	spec.description = "Runtime facade test tool";
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = facade_test_tool;
	ASSERT_EQ(runtime_register_tool_borrow(instance, &spec), 0);
	EXPECT_EQ(runtime_tool_count(instance), before + 1);
	ASSERT_EQ(runtime_tool_find_borrow(instance, "facade_test", &desc), 0);
	EXPECT_STREQ(desc.name, "facade_test");
	ASSERT_EQ(runtime_tool_enabled(instance, before, &enabled), 0);
	EXPECT_EQ(enabled, 1);
	ASSERT_EQ(runtime_tool_origin(instance, before, &origin), 0);
	EXPECT_EQ(origin, TOOL_ORIGIN_EXT);
	EXPECT_NE(runtime_register_tool_borrow(instance, &spec), 0);
	EXPECT_EQ(runtime_tool_find_borrow(instance, "missing", &desc), NB_ERR_NOT_FOUND);
}

TEST_F(RuntimeFacadeTest, CanvasToolsRequireFrontendRegistration)
{
	Open();
	struct tool_desc descriptor = {};
	EXPECT_EQ(runtime_tool_find_borrow(instance, "canvas_read", &descriptor), NB_ERR_NOT_FOUND);
	EXPECT_EQ(runtime_tool_find_borrow(instance, "canvas_update", &descriptor), NB_ERR_NOT_FOUND);
}

TEST_F(RuntimeFacadeTest, McpRegistryReturnsCopiedStatusWithoutConnecting)
{
	struct mcp_server_config server{};
	struct runtime_mcp_status status{};

	Open();
	std::strncpy(server.name, "offline", sizeof(server.name) - 1);
	server.transport = MCP_TRANSPORT_STREAMABLE_HTTP;
	std::strncpy(server.http_url, "http://127.0.0.1:1/mcp",
		sizeof(server.http_url) - 1);
	ASSERT_EQ(runtime_add_mcp_server(instance, &server), 0);
	EXPECT_EQ(runtime_mcp_count(instance), 1);
	ASSERT_EQ(runtime_mcp_find(instance, "offline", &status), 0);
	EXPECT_STREQ(status.config.name, "offline");
	EXPECT_EQ(status.connected, 0);
	EXPECT_EQ(runtime_mcp_info(instance, 1, &status), NB_ERR_INVAL);
	EXPECT_EQ(runtime_mcp_find(instance, "missing", &status), NB_ERR_NOT_FOUND);
}

TEST_F(RuntimeFacadeTest, MediaCreditsAreAttributedToCurrentSession)
{
	struct credit_summary before{};
	struct credit_summary after{};

	Open();
	ASSERT_EQ(runtime_credit_summary_current_get(instance, &before), 0);
	ASSERT_EQ(runtime_credit_record_media(instance, "image_output", 2, 0,
		"test", "image-model", "{\"test\":true}"), 0);
	ASSERT_EQ(runtime_credit_summary_current_get(instance, &after), 0);
	EXPECT_EQ(after.event_count, before.event_count + 1);
	EXPECT_GE(after.credits, before.credits);
}

TEST_F(RuntimeFacadeTest, TaskCrudRunsEntirelyThroughFacade)
{
	struct session current{};
	struct scheduled_task_input input{};
	struct scheduled_task created NB_CLEANUP(scheduled_task_cleanup) = {};
	struct scheduled_task loaded NB_CLEANUP(scheduled_task_cleanup) = {};
	struct scheduled_task updated NB_CLEANUP(scheduled_task_cleanup) = {};
	struct scheduled_task *items = nullptr;
	int count = 0;

	Open();
	ASSERT_EQ(runtime_session_current(instance, &current), 0);
	input.source_session_id = current.id;
	input.title = "runtime task";
	input.kind = "reminder";
	input.trigger_type = "once";
	input.next_run_at = std::time(nullptr) + 3600;
	input.max_attempts = 1;
	input.action_type = "notify";
	input.payload_json = "{}";
	input.policy_json = "{}";
	input.notify_json = "{}";
	ASSERT_EQ(runtime_task_create(instance, &input, &created), 0);
	ASSERT_GT(created.id, 0);
	ASSERT_EQ(runtime_task_copy(instance, created.id, &loaded), 0);
	EXPECT_STREQ(loaded.title, "runtime task");
	input.title = "updated task";
	ASSERT_EQ(runtime_task_update(instance, created.id, &input, &updated), 0);
	EXPECT_STREQ(updated.title, "updated task");
	ASSERT_EQ(runtime_task_list(instance, nullptr, 20, &items, &count), 0);
	EXPECT_EQ(count, 1);
	scheduled_task_free_list(items, count);
	ASSERT_EQ(runtime_task_cancel(instance, created.id), 0);
	scheduled_task_cleanup(&loaded);
	ASSERT_EQ(runtime_task_copy(instance, created.id, &loaded), 0);
	EXPECT_STREQ(loaded.status, "cancelled");
	scheduled_task_cleanup(&created);
	scheduled_task_cleanup(&loaded);
	scheduled_task_cleanup(&updated);
}

TEST_F(RuntimeFacadeTest, DueTaskCreatesAndAcknowledgesNotification)
{
	struct session current{};
	struct scheduled_task_input input{};
	struct scheduled_task created NB_CLEANUP(scheduled_task_cleanup) = {};
	struct notification *notifications = nullptr;
	int count = 0;
	int delivered = 0;

	Open();
	ASSERT_EQ(runtime_session_current(instance, &current), 0);
	input.source_session_id = current.id;
	input.title = "due reminder";
	input.kind = "reminder";
	input.trigger_type = "once";
	input.next_run_at = std::time(nullptr) - 1;
	input.max_attempts = 1;
	input.action_type = "notify";
	input.payload_json = "{\"prompt\":\"remember\"}";
	input.policy_json = "{}";
	input.notify_json = "{}";
	ASSERT_EQ(runtime_task_create(instance, &input, &created), 0);
	ASSERT_GE(runtime_tasks_run_due_for_runtime(instance, 10,
		facade_task_runner, nullptr, facade_notification_counter,
		&delivered), 0);
	ASSERT_EQ(runtime_notification_list(instance, 10, &notifications, &count), 0);
	ASSERT_EQ(count, 1);
	EXPECT_EQ(delivered, 1);
	EXPECT_STREQ(notifications[0].title, "due reminder");
	ASSERT_EQ(runtime_notification_mark_read(instance, notifications[0].id), 0);
	notification_free_list(notifications, count);
	notifications = nullptr;
	ASSERT_EQ(runtime_notification_list(instance, 10, &notifications, &count), 0);
	EXPECT_EQ(count, 0);
	notification_free_list(notifications, count);
	scheduled_task_cleanup(&created);
}

TEST_F(RuntimeFacadeTest, EmptyMemoryCanBeRenderedAndCleared)
{
	Open();
	char *rendered = runtime_memory_render_current_copy(instance, 10);
	ASSERT_NE(rendered, nullptr);
	std::free(rendered);
	EXPECT_EQ(runtime_memory_clear_current(instance, MEMORY_CLEAR_ALL), 0);
}

TEST_F(RuntimeFacadeTest, PersistentPermissionsCanBeListedAndCleared)
{
	struct runtime_permission_grant *grants = nullptr;
	int count = -1;
	int deleted = -1;

	Open();
	ASSERT_EQ(runtime_permission_list(instance, &grants, &count), 0);
	EXPECT_EQ(count, 0);
	runtime_permission_list_free(grants);
	EXPECT_EQ(runtime_permission_revoke_id(instance, 123, &deleted), 0);
	EXPECT_EQ(deleted, 0);
	EXPECT_EQ(runtime_permission_clear(instance, 0, &deleted), 0);
	EXPECT_EQ(deleted, 0);
}

TEST(RuntimeFacadeValidationTest, RejectsInvalidFacadeArguments)
{
	struct session session{};
	struct tool_desc tool{};
	enum tool_origin origin;
	int enabled;
	struct credit_summary credits{};
	struct runtime_turn_status status{};

	EXPECT_EQ(runtime_session_current(nullptr, &session), NB_ERR_INVAL);
	EXPECT_EQ(runtime_session_current_id(nullptr, nullptr), NB_ERR_INVAL);
	EXPECT_EQ(runtime_session_find_ref(nullptr, "x", &session), NB_ERR_INVAL);
	EXPECT_EQ(runtime_tool_info_borrow(nullptr, 0, &tool), NB_ERR_INVAL);
	EXPECT_EQ(runtime_tool_enabled(nullptr, 0, &enabled), NB_ERR_INVAL);
	EXPECT_EQ(runtime_tool_origin(nullptr, 0, &origin), NB_ERR_INVAL);
	EXPECT_EQ(runtime_turn_status_copy(nullptr, &status), NB_ERR_INVAL);
	EXPECT_EQ(runtime_credit_summary_today_get(nullptr, &credits), NB_ERR_INVAL);
	EXPECT_EQ(runtime_task_cancel(nullptr, 1), NB_ERR_INVAL);
	EXPECT_EQ(runtime_sync_status_instance(nullptr, nullptr), NB_ERR_INVAL);
	EXPECT_EQ(runtime_permission_list(nullptr, nullptr, nullptr), NB_ERR_INVAL);
	EXPECT_EQ(runtime_permission_clear(nullptr, 0, nullptr), NB_ERR_INVAL);
	runtime_turn_status_cleanup(nullptr);
	runtime_session_list_free(nullptr);
	runtime_mcp_list_free(nullptr);
}

TEST_F(RuntimeFacadeTest, RequestSnapshotRejectsAnOccupiedOwnerWithoutDiscardingItsData)
{
	Open();
	struct history_request_snapshot snapshot NB_CLEANUP(history_request_snapshot_cleanup) = {};
	snapshot.turn_id = strdup("owned-turn");
	ASSERT_NE(snapshot.turn_id, nullptr);
	char *original = snapshot.turn_id;

	EXPECT_EQ(history_store_request_snapshot(&instance->context.database, 1, &snapshot),
		  NB_ERR_EXISTS);
	EXPECT_EQ(snapshot.turn_id, original);
	EXPECT_STREQ(snapshot.turn_id, "owned-turn");
}

TEST_F(RuntimeFacadeTest, TurnStatusCopyOwnsStringsAndStepsIndependentlyOfTheRuntime)
{
	Open();
	struct react_context *react = instance->context.react;
	ASSERT_NE(react, nullptr);
	react_steps_clear(&react->steps);
	react->steps = react_step_create(REACT_STEP_THOUGHT, "original step", "tool", "{}", "call");
	ASSERT_NE(react->steps, nullptr);
	react->step_count = 1;
	free(react->final_answer);
	react->final_answer = strdup("original answer");
	ASSERT_NE(react->final_answer, nullptr);
	struct runtime_turn_status status NB_CLEANUP(runtime_turn_status_cleanup) = {};

	ASSERT_EQ(runtime_turn_status_copy(instance, &status), 0);
	ASSERT_EQ(status.step_count, 1);
	EXPECT_NE(status.final_answer, react->final_answer);
	EXPECT_NE(status.steps[0].content, react->steps->content);
	react_steps_clear(&react->steps);
	react->step_count = 0;
	free(react->final_answer);
	react->final_answer = nullptr;
	EXPECT_STREQ(status.final_answer, "original answer");
	EXPECT_STREQ(status.steps[0].content, "original step");
	EXPECT_STREQ(status.steps[0].tool_name, "tool");
}

TEST_F(RuntimeFacadeTest, TurnStatusCopyRejectsOccupiedOutputWithoutDroppingTheOwner)
{
	Open();
	struct runtime_turn_status status NB_CLEANUP(runtime_turn_status_cleanup) = {};
	status.final_answer = strdup("already owned");
	ASSERT_NE(status.final_answer, nullptr);
	char *original = status.final_answer;

	EXPECT_EQ(runtime_turn_status_copy(instance, &status), NB_ERR_EXISTS);
	EXPECT_EQ(status.final_answer, original);
	EXPECT_STREQ(status.final_answer, "already owned");
}

TEST_F(RuntimeFacadeTest, TurnStatusCopyRejectsInvalidCountsWithoutPublishingPartialState)
{
	Open();
	struct react_context *react = instance->context.react;
	ASSERT_NE(react, nullptr);
	int original_count = react->step_count;
	react->step_count = -1;
	struct runtime_turn_status status NB_CLEANUP(runtime_turn_status_cleanup) = {};
	int rc = runtime_turn_status_copy(instance, &status);
	react->step_count = original_count;
	EXPECT_EQ(rc, NB_ERR_RANGE);
	EXPECT_EQ(status.steps, nullptr);
	EXPECT_EQ(status.final_answer, nullptr);
	EXPECT_EQ(status.outcome_reason, nullptr);
	EXPECT_EQ(status.step_count, 0);
}

struct runtime_tool_payload {
	int *destroyed;
};

static void runtime_tool_payload_destroy(void *data)
{
	auto *payload = static_cast<struct runtime_tool_payload *>(data);

	++*payload->destroyed;
	delete payload;
}

TEST_F(RuntimeFacadeTest, RegisterToolTakeClearsTheSourceAndReleasesItWithTheRuntime)
{
	Open();
	int destroyed = 0;
	struct tool_spec source NB_CLEANUP(tool_spec_cleanup) = {};
	source.origin = TOOL_ORIGIN_EXT;
	source.name = "owned-facade-tool";
	source.description = "Owned runtime facade test";
	source.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	source.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	source.exec = facade_test_tool;
	source.user_data = new runtime_tool_payload{&destroyed};
	source.user_data_destroy = runtime_tool_payload_destroy;

	ASSERT_EQ(runtime_register_tool_take(instance, &source), 0);
	EXPECT_EQ(source.user_data, nullptr);
	EXPECT_EQ(source.user_data_destroy, nullptr);
	EXPECT_EQ(destroyed, 0);
	runtime_close(instance);
	instance = nullptr;
	EXPECT_EQ(destroyed, 1);
}

TEST_F(RuntimeFacadeTest, RegisterToolTakeFailurePreservesTheSourceOwner)
{
	Open();
	struct tool_spec borrowed{};
	borrowed.origin = TOOL_ORIGIN_EXT;
	borrowed.name = "existing-facade-tool";
	borrowed.description = "Borrowed runtime facade test";
	borrowed.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	borrowed.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	borrowed.exec = facade_test_tool;
	ASSERT_EQ(runtime_register_tool_borrow(instance, &borrowed), 0);
	int destroyed = 0;
	struct tool_spec source NB_CLEANUP(tool_spec_cleanup) = borrowed;
	source.user_data = new runtime_tool_payload{&destroyed};
	source.user_data_destroy = runtime_tool_payload_destroy;
	void *original = source.user_data;

	EXPECT_EQ(runtime_register_tool_take(instance, &source), NB_ERR_EXISTS);
	EXPECT_EQ(source.user_data, original);
	EXPECT_EQ(source.user_data_destroy, runtime_tool_payload_destroy);
	EXPECT_EQ(destroyed, 0);
	tool_spec_cleanup(&source);
	EXPECT_EQ(destroyed, 1);
}

TEST_F(RuntimeFacadeTest, ProcessServiceRetainsItsBindingAfterToolsAreUnregistered)
{
	WriteConfig("[memory]\nenabled=false\n");
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	options.enable_exec = 1;
	Open(&options);
	ASSERT_NE(instance->jobs, nullptr);
	EXPECT_EQ(instance->jobs, instance->jobs_owner.jobs);
	ASSERT_EQ(tool_unregister(&instance->context.tools, "exec"), 0);
	ASSERT_EQ(tool_unregister(&instance->context.tools, "background"), 0);
	cJSON *jobs NB_CLEANUP(cJSON_DeleteOwner) = nullptr;

	ASSERT_EQ(runtime_process_list(instance, &jobs), 0);
	EXPECT_TRUE(cJSON_IsArray(jobs));
	EXPECT_EQ(cJSON_GetArraySize(jobs), 0);
}

class RuntimeJobsEventTest : public RuntimeFacadeTest
{
      protected:
	struct {
		int count = 0, result = 0;
		const struct morph_event *last = nullptr;
	} events;

	void Start()
	{
		WriteConfig("[memory]\nenabled=false\n");
		struct runtime_options options{};

		options.config_path = config_path.c_str();
		options.event_user_data = this;
		options.event_cb = [](const struct morph_event *event, void *data) {
			auto *self = static_cast<RuntimeJobsEventTest *>(data);
			self->events.count++;
			self->events.last = event;
			return self->events.result;
		};
		Open(&options);
		ASSERT_EQ(runtime_session_create_and_select(instance, "job-owner-a", nullptr), 0);
		events.count = 0;
	}
	void Emit(enum morph_event_type type, const char *name, cJSON *data)
	{
		struct morph_event event{};
		int previous = events.count;

		event.type = type;
		event.name = name;
		event.data = data;
		EXPECT_EQ(runtime_jobs_event(&event, instance), events.result);
		EXPECT_EQ(events.count, previous + 1);
		EXPECT_EQ(events.last, &event);
	}
	void ExpectCount(int count)
	{
		cJSON *jobs NB_CLEANUP(cJSON_DeleteOwner) = nullptr;

		ASSERT_EQ(runtime_process_list(instance, &jobs), 0);
		EXPECT_EQ(cJSON_GetArraySize(jobs), count);
	}
};

TEST_F(RuntimeJobsEventTest, WaitAndUnrelatedEventsAreForwardedWithoutPersisting)
{
	Start();
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"session_id":"proc_wait","status":"running"})");
	ASSERT_NE(data, nullptr);
	events.result = NB_ERR_AGAIN;
	Emit(MORPH_EVENT_BACKGROUND, "background.wait.begin", data);
	Emit(MORPH_EVENT_BACKGROUND, "background.wait.end", data);
	Emit(MORPH_EVENT_BACKGROUND, "process.started", nullptr);
	ASSERT_NE(cJSON_AddNumberToObject(data, "owner_session_id",
		static_cast<double>(instance->context.current_session.id)), nullptr);
	Emit(MORPH_EVENT_TOOL, "process.started", data);
	Emit(MORPH_EVENT_BACKGROUND, "process.updated", data);
	Emit(MORPH_EVENT_BACKGROUND, nullptr, data);
	cJSON_DeleteItemFromObjectCaseSensitive(data, "session_id");
	Emit(MORPH_EVENT_BACKGROUND, "process.started", data);
	ExpectCount(0);
	events.result = 0;
}

TEST_F(RuntimeJobsEventTest, InvalidOwnerNumbersAndTypesCannotCreateRetainedJobs)
{
	Start();
	for (const char *owner : {"null", "true", "[]", "{}", "\"1\""}) {
		std::string json = std::string("{\"session_id\":\"proc_invalid\",\"owner_session_id\":")
			+ owner + "}";
		cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json.c_str());

		ASSERT_NE(data, nullptr);
		Emit(MORPH_EVENT_BACKGROUND, "process.started", data);
	}
	const double owners[] = {std::numeric_limits<double>::quiet_NaN(),
		std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
		0.0, -1.0, .5, 1.5, 0x1p63, 1e100};
	for (double owner : owners) {
		cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();

		ASSERT_NE(data, nullptr);
		ASSERT_NE(cJSON_AddStringToObject(data, "session_id", "proc_invalid"), nullptr);
		cJSON *number = cJSON_AddNumberToObject(data, "owner_session_id", 0);

		ASSERT_NE(number, nullptr);
		/* Inject invalid producer data without cJSON's constructor int cast. */
		number->valuedouble = owner;
		Emit(MORPH_EVENT_BACKGROUND, "process.completed", data);
	}
	cJSON *missing NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(R"({"session_id":"proc_invalid"})");
	ASSERT_NE(missing, nullptr);
	Emit(MORPH_EVENT_BACKGROUND, "process.started", missing);
	ExpectCount(0);
}

TEST_F(RuntimeJobsEventTest, ProcessUpdatesKeepTheirOwnerAcrossCurrentSessionChanges)
{
	Start();
	int64_t first = instance->context.current_session.id;
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"session_id":"proc_retained","status":"running","stdout":"started"})");
	ASSERT_NE(data, nullptr);
	ASSERT_NE(cJSON_AddNumberToObject(data, "owner_session_id", static_cast<double>(first)),
		nullptr);
	Emit(MORPH_EVENT_BACKGROUND, "process.started", data);
	ExpectCount(1);
	ASSERT_EQ(runtime_session_create_and_select(instance, "job-owner-b", nullptr), 0);
	int64_t second = instance->context.current_session.id;
	ExpectCount(0);
	cJSON_SetValuestring(cJSON_GetObjectItem(data, "status"), "exited");
	cJSON_SetValuestring(cJSON_GetObjectItem(data, "stdout"), "finished");
	Emit(MORPH_EVENT_BACKGROUND, "process.completed", data);
	ExpectCount(0);
	cJSON_SetNumberValue(cJSON_GetObjectItem(data, "owner_session_id"),
		static_cast<double>(second));
	cJSON_SetValuestring(cJSON_GetObjectItem(data, "stdout"), "wrong owner overwrite");
	Emit(MORPH_EVENT_BACKGROUND, "process.completed", data);
	cJSON *job NB_CLEANUP(cJSON_DeleteOwner) = nullptr;

	EXPECT_EQ(runtime_process_read(instance, "proc_retained", &job), NB_ERR_NOT_FOUND);
	EXPECT_EQ(job, nullptr);
	ASSERT_EQ(runtime_session_select(instance, "job-owner-a", nullptr, nullptr), 0);
	ExpectCount(1);
	ASSERT_EQ(runtime_process_read(instance, "proc_retained", &job), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(job, "status")), "exited");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(job, "stdout")), "finished");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(job, "owner_session_id")),
		static_cast<double>(first));
}

TEST_F(RuntimeFacadeTest, CopiedHistoryAndHooksRejectOccupiedOwnersWithoutDiscardingThem)
{
	Open();
	char *text NB_CLEANUP(nb_charp_cleanup) = strdup("caller-owned text");
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{\"caller\":true}");
	ASSERT_NE(text, nullptr);
	ASSERT_NE(document, nullptr);
	char *original_text = text;
	cJSON *original_document = document;
	int64_t session_id = instance->context.current_session.id;

	EXPECT_EQ(runtime_session_last_answer_copy(instance, &text), NB_ERR_EXISTS);
	EXPECT_EQ(runtime_session_transcript_json_copy(instance, session_id, &text), NB_ERR_EXISTS);
	EXPECT_EQ(history_store_last_answer_copy(&instance->context.database, session_id, &text),
		  NB_ERR_EXISTS);
	EXPECT_EQ(history_store_previous_question_copy(&instance->context.database, session_id, 1,
						       &text),
		  NB_ERR_EXISTS);
	EXPECT_EQ(text, original_text);
	EXPECT_STREQ(text, "caller-owned text");
	EXPECT_EQ(runtime_session_share_current(instance, &document), NB_ERR_EXISTS);
	EXPECT_EQ(runtime_process_list(instance, &document), NB_ERR_EXISTS);
	EXPECT_EQ(runtime_process_read(instance, "proc_missing", &document), NB_ERR_EXISTS);
	EXPECT_EQ(runtime_session_history_inspect_copy(instance, &document), NB_ERR_EXISTS);
	EXPECT_EQ(runtime_session_history_entry_input_copy(instance, 1, &document), NB_ERR_EXISTS);
	EXPECT_EQ(runtime_session_last_request_copy(instance, &document), NB_ERR_EXISTS);
	EXPECT_EQ(runtime_hooks_snapshot_copy(instance, &document), NB_ERR_EXISTS);
	EXPECT_EQ(
		hook_manager_dispatch(&instance->context.hooks, "SessionStart", nullptr, &document),
		NB_ERR_EXISTS);
	EXPECT_EQ(document, original_document);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(document, "caller")));
}

TEST_F(RuntimeFacadeTest, HistoryCopyLeavesEmptyOutputsOnDatabaseFailure)
{
	Open();
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(orm_fixture_execute(&instance->context.database, "DROP TABLE model_request_snapshots"), 0);

	EXPECT_EQ(runtime_session_last_request_copy(instance, &document), MORPH_ERR_DB);
	EXPECT_EQ(document, nullptr);
}

TEST_F(RuntimeFacadeTest, HooksCopyRejectsAllocationFailureWithinARowWithoutPublishingIt)
{
	WriteConfig("[memory]\nenabled=false\n");
	std::ofstream(directory + "/hooks.json") << R"({"hooks":{"PreToolUse":[{"matcher":"*",
		"hooks":[{"type":"command","command":"printf ok"}]}]}})";
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	Open(&options);
	cJSON *snapshot NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(runtime_hooks_snapshot_copy(instance, &snapshot), 0);
	ASSERT_GT(cJSON_GetArraySize(snapshot), 0);
	cJSON_DeleteOwner(&snapshot);
	cJSON_Hooks hooks{};
	hooks.malloc_fn = [](size_t bytes) -> void * {
		return bytes == 65 ? nullptr : malloc(bytes);
	};
	hooks.free_fn = free;
	cJSON_InitHooks(&hooks);
	int rc = runtime_hooks_snapshot_copy(instance, &snapshot);
	cJSON_InitHooks(nullptr);

	EXPECT_EQ(rc, NB_ERR_NOMEM);
	EXPECT_EQ(snapshot, nullptr);
	ASSERT_EQ(runtime_hooks_snapshot_copy(instance, &snapshot), 0);
	EXPECT_GT(cJSON_GetArraySize(snapshot), 0);
}

TEST_F(RuntimeFacadeTest, OccupiedRuntimeAndSessionListOwnersRemainUsable)
{
	Open();
	struct runtime *original = instance;
	struct runtime_options options{};
	options.db_path = database.c_str();
	EXPECT_EQ(runtime_open(&options, &instance), NB_ERR_EXISTS);
	EXPECT_EQ(instance, original);
	struct session *sessions = nullptr;
	int count = 0;
	ASSERT_EQ(runtime_session_list_all(instance, &sessions, &count, 0), 0);
	ASSERT_NE(sessions, nullptr);
	struct session *retained = sessions;
	int retained_count = count;
	EXPECT_EQ(runtime_session_list_query(instance, &sessions, &count, 0, nullptr),
		  NB_ERR_EXISTS);
	EXPECT_EQ(sessions, retained);
	EXPECT_EQ(count, retained_count);
	runtime_session_list_free(sessions);
}

TEST_F(RuntimeFacadeTest, ProcessAndTaskFailuresKeepOutputsEmptyAndPreserveErrorCodes)
{
	Open();
	ASSERT_EQ(tool_unregister(&instance->context.tools, "tasks"), 0);
	char *task_json NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(runtime_tasks_execute(instance, "{}", 0, &task_json), NB_ERR_NOT_FOUND);
	EXPECT_EQ(task_json, nullptr);
	std::string sql = "INSERT INTO process_jobs(process_id,session_id,data_json,updated_at) "
			  "VALUES('proc_broken'," +
			  std::to_string(instance->context.current_session.id) + ",'not-json',0)";
	ASSERT_EQ(orm_fixture_execute(&instance->context.database, sql.c_str()), 0);
	cJSON *document NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	EXPECT_EQ(runtime_process_list(instance, &document), NB_ERR_PARSE);
	EXPECT_EQ(document, nullptr);
	EXPECT_EQ(runtime_process_read(instance, "proc_broken", &document), NB_ERR_PARSE);
	EXPECT_EQ(document, nullptr);
}

TEST_F(RuntimeFacadeTest, SessionImportPreservesCollaborationWithoutStartingAgents)
{
	Open();
	std::string source = directory + "/agents.db";
	create_session_import_fixture(source, "parent");
	struct db incoming{};
	struct session child{};
	ASSERT_EQ(db_open(nullptr, &incoming, source.c_str()), 0);
	ASSERT_EQ(session_create(&incoming, "agent-child", "model", &child), 0);
	ASSERT_EQ(orm_fixture_execute(&incoming,
		"INSERT INTO agent_threads(root_session_id,agent_id,parent_agent_id,session_id,"
		"model,effort,depth,description,status,started_at) "
		"VALUES(1,'/root/reader','/root',2,'model','',1,'read files',1,1);"
		"UPDATE agent_threads SET assignment_json='"
		"{\"scope\":\"text\",\"parent_task\":\"\",\"expected_evidence\":\"repro\","
		"\"stop_condition\":\"report\"}';"
		"INSERT INTO agent_mailbox(root_session_id,sender,recipient,kind,body,consumed) "
		"VALUES(1,'/root/reader','/root','FINAL_ANSWER','finding',0);"
		"INSERT INTO agent_events(root_session_id,agent_id,event_json) "
		"VALUES(1,'/root/reader','{}');"), 0);
	db_close(&incoming);
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "agent-device", &result), 0);
	EXPECT_EQ(result.imported, 2);
	const std::string joined = " FROM agent_threads a JOIN sessions p ON p.id=a.root_session_id "
		"JOIN sessions c ON c.id=a.session_id JOIN agent_mailbox m "
		"ON m.root_session_id=a.root_session_id";

	EXPECT_EQ(import_fixture_text(&instance->context.database, "SELECT p.name" + joined), "parent");
	EXPECT_EQ(import_fixture_text(&instance->context.database, "SELECT c.name" + joined), "agent-child");
	EXPECT_EQ(import_fixture_integer(&instance->context.database, "SELECT a.status" + joined),
		AGENT_CANCELLED);
	EXPECT_EQ(import_fixture_text(&instance->context.database, "SELECT m.body" + joined), "finding");
	EXPECT_NE(import_fixture_text(&instance->context.database, "SELECT a.assignment_json" + joined)
		.find("\"scope\":\"text\""), std::string::npos);
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "agent-device", &result), 0);
	EXPECT_EQ(result.imported, 0);
}

TEST_F(RuntimeFacadeTest, SessionImportAndDeletionPreserveBudgetUpperBound)
{
	Open();
	std::string source = directory + "/budget-import.db";
	create_session_import_fixture(source, "budget-parent");
	struct db incoming{};
	ASSERT_EQ(db_open(nullptr, &incoming, source.c_str()), 0);
	ASSERT_EQ(orm_fixture_execute(&incoming,
		"INSERT INTO agent_budget_state(root_session_id,used,input_tokens,cached_tokens,"
		"output_tokens,reminder_level) VALUES(1,123,200,100,23,1);"), 0);
	db_close(&incoming);
	struct runtime_session_import_result result{};
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "budget-device", &result), 0);
	int64_t imported = import_fixture_integer(&instance->context.database,
		"SELECT b.root_session_id FROM agent_budget_state b JOIN sessions s "
		"ON s.id=b.root_session_id WHERE s.name='budget-parent'");

	EXPECT_EQ(import_fixture_integer(&instance->context.database,
		"SELECT b.used FROM agent_budget_state b JOIN sessions s "
		"ON s.id=b.root_session_id WHERE s.name='budget-parent'"), 123);
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "budget-device", &result), 0);
	ASSERT_EQ(db_open(nullptr, &incoming, source.c_str()), 0);
	ASSERT_EQ(orm_fixture_execute(&incoming,
		"UPDATE agent_budget_state SET used=500 WHERE root_session_id=1;"), 0);
	db_close(&incoming);
	ASSERT_EQ(runtime_session_import_file(instance, source.c_str(), "budget-device", &result), 0);
	EXPECT_EQ(import_fixture_integer(&instance->context.database,
		"SELECT used FROM agent_budget_state WHERE root_session_id=" + std::to_string(imported)), 500);
	ASSERT_EQ(runtime_session_delete_and_update(instance, imported), 0);
	EXPECT_EQ(import_fixture_integer(&instance->context.database,
		"SELECT count(*) FROM agent_budget_state WHERE root_session_id=" + std::to_string(imported)), 0);

}

TEST_F(RuntimeFacadeTest, DeprecatedProcessDisableStillRejectsBackgroundExecution)
{
	std::string config = "[react]\ndisabled_tools=[\"process\"";
	for (int i = 1; i < DISABLED_TOOLS_MAX; i++)
		config += ",\"unused_" + std::to_string(i) + "\"";
	config += "]\n";
	WriteConfig(config);
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	options.enable_exec = 1;
	Open(&options);
	EXPECT_TRUE(tool_is_disabled(&instance->context.tools, "background"));
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	EXPECT_EQ(
		tool_exec(&instance->context.tools, "background", R"({"action":"list"})", &result),
		NB_ERR_NOT_PERMITTED);
}
