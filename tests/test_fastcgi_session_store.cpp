#include <gtest/gtest.h>
#include "persistence/orm/test_fixture.h"
#include <nb/err.h>

extern "C" {
#include "persistence/orm/fcgi_quota.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_uploads.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_canvas.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "persistence/orm/fcgi_tokens.h"
#include "persistence/orm/fcgi_users.h"
#include <nb/file.h>
#include <nb/cleanup.h>
#include "cJSON.h"

#include "sapi/fastcgi/session_store_internal.h"
}

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <csignal>
#include <cstring>
#include <limits>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

class FastcgiLoginTokenTest : public testing::Test
{
      protected:
	struct session_store *store = nullptr;
	void SetUp() override
	{
		store = session_store_open(nullptr, ":memory:");
		ASSERT_NE(store, nullptr);
	}

	void TearDown() override
	{
		session_store_close(store);
	}
};

TEST_F(FastcgiLoginTokenTest, PersistsOnlyHashAndRevokesThroughOrm)
{
	char token[64];
	ASSERT_EQ(login_token_create(store, "user", "alice", "user", 24, token), NB_OK);
	char user[64], name[64], role[24];
	int64_t expires = 0;
	ASSERT_EQ(login_token_verify(store, token, user, name, role, &expires), 1);
	EXPECT_STREQ(user, "user");
	EXPECT_STREQ(name, "alice");
	EXPECT_STREQ(role, "user");
	EXPECT_GT(expires, fcgi_store_now());
	int64_t length = 0;
	ASSERT_EQ(orm_fixture_integer(&store->db,
				      "SELECT length(token_hash) FROM fcgi_login_tokens", &length),
		  NB_OK);
	EXPECT_EQ(length, 64);
	EXPECT_LT(strlen(token), 64u);
	ASSERT_EQ(login_token_revoke(store, token), NB_OK);
	EXPECT_EQ(login_token_verify(store, token, user, name, role, nullptr), 0);
}

TEST_F(FastcgiLoginTokenTest, ExpiryAndPruningUseTheWebDatabase)
{
	char expired[64], active[64];
	ASSERT_EQ(login_token_create(store, "old", "alice", "user", 1, expired), NB_OK);
	ASSERT_EQ(orm_fixture_execute(&store->db, "UPDATE fcgi_login_tokens SET expires_at=1"),
		  NB_OK);
	ASSERT_EQ(login_token_create(store, "new", "bob", "user", 1, active), NB_OK);
	EXPECT_EQ(login_token_verify(store, expired, nullptr, nullptr, nullptr, nullptr), 0);
	ASSERT_EQ(login_token_prune(store), NB_OK);
	EXPECT_EQ(login_token_verify(store, active, nullptr, nullptr, nullptr, nullptr), 1);
	int64_t rows = 0;
	ASSERT_EQ(orm_fixture_integer(&store->db, "SELECT count(*) FROM fcgi_login_tokens", &rows),
		  NB_OK);
	EXPECT_EQ(rows, 1);
}

TEST_F(FastcgiLoginTokenTest, FailedInsertNeverPublishesACredential)
{
	ASSERT_EQ(orm_fixture_execute(&store->db, "DROP TABLE fcgi_login_tokens"), NB_OK);
	char token[64] = "unchanged";
	EXPECT_NE(login_token_create(store, "user", "alice", "user", 24, token), NB_OK);
	EXPECT_STREQ(token, "unchanged");
	EXPECT_EQ(login_token_verify(store, "../invalid", nullptr, nullptr, nullptr, nullptr), 0);
}

class FastcgiSessionStoreTest : public ::testing::Test
{
      protected:
	struct session_store *store = nullptr;

	void SetUp() override
	{
		store = session_store_open(nullptr, ":memory:");
		ASSERT_NE(store, nullptr);
		ASSERT_EQ(orm_fixture_execute(
				  &store->db,
				  "INSERT INTO fcgi_user_quota(user_id,profile) "
				  "VALUES('user','admin');"
				  "UPDATE fcgi_quota_profiles SET max_concurrent_turns=-1 "
				  "WHERE name='admin'"),
			  0);
	}

	void TearDown() override
	{
		session_store_close(store);
	}

	int register_artifact()
	{
		return store_artifact_register(store, "user", "session", "image", "image/png",
					       "test.png", "test.png", 10, nullptr);
	}

	int64_t query(const char *sql)
	{
		int64_t value = -1;

		EXPECT_EQ(orm_fixture_integer(&store->db, sql, &value), 0);
		return value;
	}

	template <typename Function> void concurrently(int count, Function function)
	{
		std::mutex mutex;
		std::condition_variable condition;
		int ready = 0;
		bool start = false;
		std::vector<std::thread> threads;

		for (int i = 0; i < count; i++) {
			threads.emplace_back([&, i] {
				{
					std::unique_lock<std::mutex> lock(mutex);

					ready++;
					condition.notify_all();
					condition.wait(lock, [&] { return start; });
				}
				function(i);
			});
		}
		{
			std::unique_lock<std::mutex> lock(mutex);

			condition.wait(lock, [&] { return ready == count; });
			start = true;
		}
		condition.notify_all();
		for (auto &thread : threads)
			thread.join();
	}
};

TEST_F(FastcgiSessionStoreTest, CanvasListsEmptyAndPopulatedSessions)
{
	char *text = nullptr;
	char id[40];

	ASSERT_EQ(canvas_list_json(store, "session", &text), 0);
	cJSON *document = cJSON_Parse(text);
	free(text);
	ASSERT_NE(document, nullptr);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(document, "nodes")), 0);
	cJSON_Delete(document);
	ASSERT_EQ(canvas_add_node(store, "session", "{\"label\":\"first\"}", id), 0);
	ASSERT_EQ(canvas_add_node(store, "other", "{}", id), 0);
	ASSERT_EQ(canvas_list_json(store, "session", &text), 0);
	document = cJSON_Parse(text);
	free(text);
	ASSERT_NE(document, nullptr);
	cJSON *nodes = cJSON_GetObjectItem(document, "nodes");
	ASSERT_EQ(cJSON_GetArraySize(nodes), 1);
	cJSON *meta = cJSON_GetObjectItem(cJSON_GetArrayItem(nodes, 0), "meta");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(meta, "label")), "first");
	cJSON_Delete(document);
}

TEST_F(FastcgiSessionStoreTest, CanvasReadFailureDoesNotReturnPartialOutput)
{
	char id[40];
	char *text = nullptr;

	ASSERT_EQ(canvas_add_node(store, "session", "{}", id), 0);
	orm_fixture_progress_hook(&store->db, 1, [](void *) { return 1; }, nullptr);
	EXPECT_NE(canvas_list_json(store, "session", &text), 0);
	EXPECT_EQ(text, nullptr);
	orm_fixture_progress_hook(&store->db, 0, nullptr, nullptr);
	EXPECT_EQ(orm_fixture_statement_count(&store->db), 0u);
	ASSERT_EQ(canvas_list_json(store, "session", &text), 0);
	free(text);
}

TEST_F(FastcgiSessionStoreTest, ConcurrentArtifactsPreserveAllUsage)
{
	std::atomic<int> failures{0};

	concurrently(8, [&](int) {
		for (int i = 0; i < 100; i++) {
			if (register_artifact() != 0)
				failures++;
		}
	});
	EXPECT_EQ(failures.load(), 0);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_artifacts"), 800);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage "
			"WHERE user_id='user'"),
		  8000);
	EXPECT_EQ(query("SELECT images FROM fcgi_usage_daily "
			"WHERE user_id='user' AND day=date('now')"),
		  800);
}

TEST_F(FastcgiSessionStoreTest, MentionsMergeSessionUploadsAndArtifactsOnce)
{
	ASSERT_EQ(store_session_attach(store, "user", "session", 1), NB_OK);
	ASSERT_EQ(store_session_attach(store, "user", "other", 2), NB_OK);
	int64_t cursor = -1;
	ASSERT_EQ(store_upload_cursor(store, "user", "session", &cursor), NB_OK);
	EXPECT_EQ(cursor, 0);
	const session_upload earlier = {"workspace", "input/a.jpg", "identity-a", 1};
	const session_upload later = {"workspace", "input/b.jpg", "identity-b", 3};
	ASSERT_EQ(store_session_upload(store, "user", "session", &earlier), NB_OK);
	ASSERT_EQ(store_session_upload(store, "user", "session", &later), NB_OK);
	ASSERT_EQ(store_session_upload(store, "user", "session", &later), NB_OK);
	ASSERT_EQ(store_session_upload(store, "user", "other", &later), NB_OK);
	EXPECT_EQ(store_session_upload(store, "stranger", "session", &later), NB_ERR_NOT_FOUND);
	ASSERT_EQ(register_artifact(), NB_OK);
	ASSERT_EQ(orm_fixture_execute(&store->db, "UPDATE fcgi_artifacts SET created_at=2"), NB_OK);

	mention_page page = {0, 0, 2, 0};
	cJSON *head NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	ASSERT_NE(head, nullptr);
	ASSERT_EQ(store_mention_page(store, "user", "session", &page, head), NB_OK);
	ASSERT_EQ(cJSON_GetArraySize(head), 2);
	EXPECT_STREQ(cJSON_GetStringValue(
			     cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(head, 0), "path")),
		     later.path);
	EXPECT_TRUE(cJSON_HasObjectItem(cJSON_GetArrayItem(head, 1), "artifact"));
	EXPECT_EQ(page.uploads, 1);
	EXPECT_EQ(page.artifacts, 1);
	EXPECT_TRUE(page.more);

	cJSON *tail NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	ASSERT_NE(tail, nullptr);
	ASSERT_EQ(store_mention_page(store, "user", "session", &page, tail), NB_OK);
	ASSERT_EQ(cJSON_GetArraySize(tail), 1);
	EXPECT_STREQ(cJSON_GetStringValue(
			     cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(tail, 0), "path")),
		     earlier.path);
	EXPECT_FALSE(page.more);
	ASSERT_EQ(store_session_forget(store, "session", "user"), NB_OK);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_session_uploads"), 1);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_session_uploads WHERE session_id='other'"), 1);
}

TEST_F(FastcgiSessionStoreTest, ArtifactPagesAreBoundedStableAndSessionScoped)
{
	for (int index = 0; index < 5; index++)
		ASSERT_EQ(register_artifact(), NB_OK);

	ASSERT_EQ(store_artifact_register(store, "user", "other", "file", "text/plain",
					 "other.txt", "other.txt", 1, nullptr), NB_OK);
	ASSERT_EQ(orm_fixture_execute(&store->db, "UPDATE fcgi_artifacts SET created_at=1"), NB_OK);
	char *all_json NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_artifact_list_json(store, "user", "session", &all_json), NB_OK);
	cJSON *all NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(all_json);
	ASSERT_NE(all, nullptr);
	cJSON *expected = cJSON_GetObjectItemCaseSensitive(all, "items");
	ASSERT_EQ(cJSON_GetArraySize(expected), 5);
	for (int offset = 0; offset < 6; offset += 2) {
		char *page_json NB_CLEANUP(nb_charp_cleanup) = nullptr;
		ASSERT_EQ(store_artifact_page_json(store, "user", "session", 2, offset,
						  &page_json), NB_OK);
		cJSON *page NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(page_json);
		ASSERT_NE(page, nullptr);
		cJSON *items = cJSON_GetObjectItemCaseSensitive(page, "items");
		EXPECT_EQ(cJSON_GetArraySize(items), offset < 4 ? 2 : 1);
		EXPECT_EQ(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(page, "has_more")),
			  offset < 4);
		for (int index = 0; index < cJSON_GetArraySize(items); index++) {
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
					     cJSON_GetArrayItem(items, index), "id")),
				     cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
					     cJSON_GetArrayItem(expected, offset + index), "id")));
		}
	}

	char *invalid NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(store_artifact_page_json(store, "user", "session", 201, 0, &invalid),
		  NB_ERR_INVAL);
	EXPECT_EQ(store_artifact_page_json(store, "user", "session", 2, -1, &invalid),
		  NB_ERR_INVAL);
	EXPECT_EQ(invalid, nullptr);
}

TEST_F(FastcgiSessionStoreTest, ConcurrentArtifactsRespectImageAndStorageQuotas)
{
	for (const char *limit : {"daily_images=7", "storage_bytes=75"}) {
		std::string sql = "DELETE FROM fcgi_artifacts;"
				  "DELETE FROM fcgi_usage_daily;DELETE FROM fcgi_usage_storage;"
				  "UPDATE fcgi_quota_profiles SET daily_images=-1,"
				  "storage_bytes=-1 WHERE name='admin';"
				  "UPDATE fcgi_quota_profiles SET " +
				  std::string(limit) + " WHERE name='admin'";
		ASSERT_EQ(orm_fixture_execute(&store->db, sql.c_str()), 0);
		std::atomic<int> successes{0}, rejected{0}, failures{0};

		concurrently(8, [&](int) {
			for (int i = 0; i < 10; i++) {
				int rc = register_artifact();

				if (rc == 0)
					successes++;
				else if (rc == NB_ERR_NO_SPACE)
					rejected++;
				else
					failures++;
			}
		});
		EXPECT_EQ(successes.load(), 7) << limit;
		EXPECT_EQ(rejected.load(), 73) << limit;
		EXPECT_EQ(failures.load(), 0) << limit;
		EXPECT_EQ(query("SELECT count(*) FROM fcgi_artifacts"), 7);
		EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage "
				"WHERE user_id='user'"),
			  70);
		EXPECT_EQ(query("SELECT images FROM fcgi_usage_daily "
				"WHERE user_id='user' AND day=date('now')"),
			  7);
	}
}

TEST_F(FastcgiSessionStoreTest, UploadStorageReservationsRespectQuotaAndReleaseUnusedBytes)
{
	ASSERT_EQ(orm_fixture_execute(&store->db,
		"UPDATE fcgi_quota_profiles SET storage_bytes=16 WHERE name='admin'"), NB_OK);
	int64_t reserved = -1;
	EXPECT_EQ(store_quota_reserve_storage(store, "missing", 1, 1, &reserved),
		NB_ERR_NOT_FOUND);
	EXPECT_EQ(reserved, -1);
	EXPECT_EQ(store_quota_reserve_storage(store, "user", 17, 17, &reserved), NB_ERR_NO_SPACE);
	EXPECT_EQ(reserved, -1);
	ASSERT_EQ(store_quota_reserve_storage(store, "user", 4, 64, &reserved), NB_OK);
	EXPECT_EQ(reserved, 16);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), 16);
	EXPECT_EQ(register_artifact(), NB_ERR_NO_SPACE);
	ASSERT_EQ(store_quota_release_storage(store, "user", 12), NB_OK);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), 4);
	ASSERT_EQ(register_artifact(), NB_OK);
	ASSERT_EQ(store_quota_reserve_storage(store, "user", 2, 2, &reserved), NB_OK);
	EXPECT_EQ(reserved, 2);
	EXPECT_EQ(store_quota_reserve_storage(store, "user", 1, 1, &reserved), NB_ERR_NO_SPACE);
	EXPECT_EQ(reserved, 2);
	ASSERT_EQ(store_quota_reserve_storage(store, "user", 0, 0, &reserved), NB_OK);
	EXPECT_EQ(reserved, 0);
	EXPECT_EQ(store_quota_release_storage(store, "user", 17), NB_ERR_RANGE);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), 16);
}

TEST_F(FastcgiSessionStoreTest, ConcurrentUploadsAndArtifactsShareStorageLimit)
{
	ASSERT_EQ(orm_fixture_execute(&store->db,
		"UPDATE fcgi_quota_profiles SET storage_bytes=75 WHERE name='admin'"), NB_OK);
	std::atomic<int> accepted{0}, rejected{0}, failures{0};
	concurrently(8, [&](int worker) {
		int64_t reserved = 0;
		int rc = worker % 2 ? register_artifact()
			: store_quota_reserve_storage(store, "user", 10, 10, &reserved);
		if (rc == NB_OK)
			accepted++;
		else if (rc == NB_ERR_NO_SPACE)
			rejected++;
		else
			failures++;
	});
	EXPECT_EQ(accepted.load(), 7);
	EXPECT_EQ(rejected.load(), 1);
	EXPECT_EQ(failures.load(), 0);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), 70);
}

TEST_F(FastcgiSessionStoreTest, UploadStorageFailuresPreserveAccountingAndOutput)
{
	ASSERT_EQ(orm_fixture_execute(&store->db,
		"CREATE TRIGGER reject_storage BEFORE INSERT ON fcgi_usage_storage "
		"BEGIN SELECT RAISE(FAIL,'test storage failure'); END"), NB_OK);
	int64_t reserved = -1;
	EXPECT_EQ(store_quota_reserve_storage(store, "user", 10, 10, &reserved), NB_ERR_IO);
	EXPECT_EQ(reserved, -1);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_usage_storage"), 0);
	ASSERT_EQ(orm_fixture_execute(&store->db, "DROP TRIGGER reject_storage"), NB_OK);
	orm_fixture_commit_hook(&store->db, [](void *) { return 1; }, nullptr);
	EXPECT_EQ(store_quota_reserve_storage(store, "user", 10, 10, &reserved), NB_ERR_IO);
	orm_fixture_commit_hook(&store->db, nullptr, nullptr);
	EXPECT_EQ(reserved, -1);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_usage_storage"), 0);
	ASSERT_EQ(store_quota_reserve_storage(store, "user", 10, 10, &reserved), NB_OK);
	orm_fixture_commit_hook(&store->db, [](void *) { return 1; }, nullptr);
	EXPECT_EQ(store_quota_release_storage(store, "user", 10), NB_ERR_IO);
	orm_fixture_commit_hook(&store->db, nullptr, nullptr);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), 10);
	EXPECT_EQ(orm_fixture_transaction_idle(&store->db), 1);
	ASSERT_EQ(store_quota_release_storage(store, "user", 10), NB_OK);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), 0);
}

TEST_F(FastcgiSessionStoreTest, UploadStorageRejectsInvalidSizesAndIntegerOverflow)
{
	int64_t reserved = -1;
	EXPECT_EQ(store_quota_reserve_storage(store, "user", -1, 0, &reserved), NB_ERR_INVAL);
	EXPECT_EQ(store_quota_reserve_storage(store, "user", 2, 1, &reserved), NB_ERR_INVAL);
	EXPECT_EQ(store_quota_release_storage(store, "user", -1), NB_ERR_INVAL);
	EXPECT_EQ(reserved, -1);
	int64_t maximum = std::numeric_limits<int64_t>::max();
	ASSERT_EQ(store_quota_reserve_storage(store, "user", maximum, maximum, &reserved), NB_OK);
	EXPECT_EQ(reserved, maximum);
	EXPECT_EQ(store_quota_reserve_storage(store, "user", 1, 1, &reserved), NB_ERR_NO_SPACE);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), maximum);
	ASSERT_EQ(store_quota_release_storage(store, "user", maximum), NB_OK);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage WHERE user_id='user'"), 0);
}

TEST_F(FastcgiSessionStoreTest, ArtifactFailureRollsBackUsageAndReleasesConnection)
{
	ASSERT_EQ(
		orm_fixture_execute(&store->db,
				    "CREATE TRIGGER reject_usage BEFORE INSERT ON fcgi_usage_daily "
				    "BEGIN SELECT RAISE(FAIL,'test usage failure'); END"),
		0);
	EXPECT_EQ(register_artifact(), NB_ERR_IO);
	EXPECT_EQ(orm_fixture_transaction_idle(&store->db), 1);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_artifacts"), 0);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_usage_storage"), 0);
	ASSERT_EQ(orm_fixture_execute(&store->db, "DROP TRIGGER reject_usage"), 0);
	orm_fixture_commit_hook(&store->db, [](void *) { return 1; }, nullptr);
	EXPECT_EQ(register_artifact(), NB_ERR_IO);
	orm_fixture_commit_hook(&store->db, nullptr, nullptr);
	EXPECT_EQ(orm_fixture_transaction_idle(&store->db), 1);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_artifacts"), 0);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_usage_storage"), 0);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_usage_daily"), 0);
	concurrently(1, [&](int) { EXPECT_EQ(register_artifact(), 0); });
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_artifacts"), 1);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage"), 10);
}

TEST_F(FastcgiSessionStoreTest, FailedBeginPreservesTheExistingTransaction)
{
	ASSERT_EQ(orm_fixture_execute(&store->db, "BEGIN IMMEDIATE"), 0);
	EXPECT_EQ(register_artifact(), NB_ERR_IO);
	EXPECT_EQ(store_quota_begin_turn(store, "user", "session", nullptr), NB_ERR_IO);
	EXPECT_EQ(store_session_forget(store, "session", "user"), NB_ERR_IO);
	EXPECT_EQ(orm_fixture_transaction_idle(&store->db), 0);
	ASSERT_EQ(orm_fixture_execute(&store->db, "ROLLBACK"), 0);
	concurrently(1, [&](int) { EXPECT_EQ(register_artifact(), 0); });
}

TEST_F(FastcgiSessionStoreTest, ArtifactTransactionsCoexistWithOtherStoreOperations)
{
	std::vector<std::string> sessions;

	for (int i = 0; i < 100; i++) {
		std::string name = "session-" + std::to_string(i);
		ASSERT_EQ(store_session_attach(store, "user", name.c_str(), i + 1), NB_OK);
		sessions.emplace_back(name);
	}
	concurrently(5, [&](int worker) {
		for (int i = 0; i < 100; i++) {
			if (worker == 0) {
				EXPECT_EQ(register_artifact(), 0);
			} else if (worker == 1) {
				char turn_id[64];
				int rc = store_quota_begin_turn(store, "user", "session", turn_id);

				EXPECT_EQ(rc, 0);
				if (rc == 0)
					store_quota_end_turn(store, turn_id);
			} else if (worker == 2) {
				int64_t runtime_id = 0;
				EXPECT_EQ(store_session_resolve(store, "session-0", "stranger",
								&runtime_id),
					  NB_ERR_NOT_FOUND);
			} else if (worker == 3) {
				EXPECT_EQ(store_session_forget(
						  store, sessions[static_cast<size_t>(i)].c_str(),
						  "user"),
					  0);
			} else {
				EXPECT_EQ(events_publish(store, "events", "test", "{}"), 0);
			}
		}
	});
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_artifacts"), 100);
	EXPECT_EQ(query("SELECT used_bytes FROM fcgi_usage_storage"), 1000);
	EXPECT_EQ(query("SELECT images FROM fcgi_usage_daily"), 100);
	EXPECT_EQ(query("SELECT turns FROM fcgi_usage_daily"), 100);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_running_turns"), 0);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_web_sessions"), 0);
	EXPECT_EQ(query("SELECT count(*) FROM sqlite_master WHERE name IN "
			"('sessions','messages','credit_events','fcgi_events','fcgi_actions')"),
		  0);
}

TEST_F(FastcgiSessionStoreTest, MemoryReplayIsBoundedAndIndependentOfOrmTransactions)
{
	ASSERT_EQ(orm_fixture_execute(&store->db, "BEGIN IMMEDIATE"), NB_OK);
	for (int i = 0; i < 4200; i++)
		ASSERT_EQ(events_publish(store, "live", "thought", "{\"text\":\"x\"}"), NB_OK);

	EXPECT_EQ(query("SELECT count(*) FROM sqlite_master WHERE name='fcgi_events'"), 0);
	ASSERT_EQ(orm_fixture_execute(&store->db, "ROLLBACK"), NB_OK);
	struct event_record event{};
	EXPECT_EQ(events_wait_after(store, "live", store->event_epoch, 0, &event), NB_ERR_STALE);
	ASSERT_EQ(events_wait_after(store, "live", 0, 0, &event), 1);
	EXPECT_STREQ(event.type, "thought");
	free(event.payload_json);
	EXPECT_LE(store->event_count, 4096u);
	EXPECT_LE(store->event_bytes, 16u * 1024u * 1024u);
}

TEST_F(FastcgiSessionStoreTest, RejectedAdmissionRefundsOnlyItsOwnReservation)
{
	char turn[64];
	ASSERT_EQ(store_quota_begin_turn(store, "user", "session", turn), NB_OK);
	EXPECT_EQ(query("SELECT turns FROM fcgi_usage_daily"), 1);
	ASSERT_EQ(store_quota_abort_turn(store, turn), NB_OK);
	EXPECT_EQ(query("SELECT turns FROM fcgi_usage_daily"), 0);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_running_turns"), 0);
	EXPECT_EQ(store_quota_abort_turn(store, turn), NB_ERR_NOT_FOUND);
	EXPECT_EQ(query("SELECT turns FROM fcgi_usage_daily"), 0);
}

TEST_F(FastcgiSessionStoreTest, ConcurrentInstallationCreatesOnlyOneAdministrator)
{
	std::atomic<int> installed{0};
	concurrently(2, [&](int worker) {
		std::string username = "admin-" + std::to_string(worker);
		int rc = store_install_user(store, username.c_str(), "test-password-123", nullptr);
		EXPECT_TRUE(rc == NB_OK || rc == NB_ERR_EXISTS);
		if (rc == NB_OK)
			installed++;
	});
	EXPECT_EQ(installed.load(), 1);
	EXPECT_EQ(query("SELECT count(*) FROM fcgi_users WHERE role='admin'"), 1);
}

TEST_F(FastcgiSessionStoreTest, BatchLookupKeepsOrderAndOnlyReturnsOwnedWebIds)
{
	ASSERT_EQ(store_session_attach(store, "user", "first", 12), NB_OK);
	ASSERT_EQ(store_session_attach(store, "other", "foreign", 12), NB_OK);
	ASSERT_EQ(store_session_attach(store, "other", "private", 13), NB_OK);
	ASSERT_EQ(store_session_attach(store, "user", "second", 14), NB_OK);
	struct fcgi_session_lookup entries[] = {
		{14, ""}, {13, "stale"}, {12, ""}, {15, "stale"},
	};
	ASSERT_EQ(store_session_web_ids(store, "user", entries, 4), NB_OK);
	EXPECT_STREQ(entries[0].web_id, "second");
	EXPECT_STREQ(entries[1].web_id, "");
	EXPECT_STREQ(entries[2].web_id, "first");
	EXPECT_STREQ(entries[3].web_id, "");
}

TEST_F(FastcgiSessionStoreTest, SessionTitleIsOwnedAndAssignedOnlyOnce)
{
	ASSERT_EQ(store_session_attach(store, "user", "titled-session", 100), NB_OK);
	char *title NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_session_title_copy(store, "titled-session", "user", &title), NB_OK);
	EXPECT_EQ(title, nullptr);
	EXPECT_EQ(store_session_title_set_once(store, "titled-session", "stranger", "Wrong"),
		  NB_ERR_NOT_FOUND);
	ASSERT_EQ(store_session_title_set_once(store, "titled-session", "user", "Original title"),
		  NB_OK);
	concurrently(8, [&](int) {
		EXPECT_EQ(store_session_title_set_once(store, "titled-session", "user",
						       "Later prompt"),
			  NB_OK);
	});
	ASSERT_EQ(store_session_title_copy(store, "titled-session", "user", &title), NB_OK);
	EXPECT_STREQ(title, "Original title");
	char *foreign_title NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(store_session_title_copy(store, "titled-session", "stranger", &foreign_title),
		  NB_ERR_NOT_FOUND);
	EXPECT_EQ(foreign_title, nullptr);
}

static void title_test_store_cleanup(struct session_store **store)
{
	session_store_close(*store);
	*store = nullptr;
}

TEST_F(FastcgiSessionStoreTest, UpgradesOldWebStoreAndKeepsTitlesAcrossReopen)
{
	char path[] = "/tmp/morph-web-title-XXXXXX";
	int descriptor = mkstemp(path);
	ASSERT_GE(descriptor, 0);
	ASSERT_EQ(close(descriptor), 0);
	struct session_store *file_store NB_CLEANUP(title_test_store_cleanup) =
		session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	ASSERT_EQ(store_session_attach(file_store, "user", "legacy", 1), NB_OK);
	ASSERT_EQ(orm_fixture_execute(&file_store->db,
				      "ALTER TABLE fcgi_web_sessions DROP COLUMN title;"
				      "ALTER TABLE fcgi_web_sessions DROP COLUMN uploads_before;"
				      "DROP TABLE fcgi_session_uploads"),
		  NB_OK);
	session_store_close(file_store);
	file_store = session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	int64_t cursor = 0;
	ASSERT_EQ(store_upload_cursor(file_store, "user", "legacy", &cursor), NB_OK);
	EXPECT_EQ(cursor, -1);
	const session_upload upload = {"workspace", "video.mp4", "file-id", 1};
	ASSERT_EQ(store_session_upload(file_store, "user", "legacy", &upload), NB_OK);
	ASSERT_EQ(store_upload_advance(file_store, "user", "legacy", cursor, 42), NB_OK);
	ASSERT_EQ(store_upload_advance(file_store, "user", "legacy", cursor, 43), NB_OK);
	ASSERT_EQ(store_session_title_set_once(file_store, "legacy", "user", "Persistent title"),
		  NB_OK);
	session_store_close(file_store);
	file_store = session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	char *title NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_session_title_copy(file_store, "legacy", "user", &title), NB_OK);
	EXPECT_STREQ(title, "Persistent title");
	ASSERT_EQ(store_upload_cursor(file_store, "user", "legacy", &cursor), NB_OK);
	EXPECT_EQ(cursor, 42);
	mention_page page = {0, 0, 20, 0};
	cJSON *items NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	ASSERT_NE(items, nullptr);
	ASSERT_EQ(store_mention_page(file_store, "user", "legacy", &page, items), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(items), 1);
	session_store_close(file_store);
	file_store = nullptr;
	EXPECT_EQ(unlink(path), 0);
}

TEST_F(FastcgiSessionStoreTest, BackfillsCanvasContentWithoutChangingTheBoardRevision)
{
	char path[] = "/tmp/morph-web-board-XXXXXX";
	int descriptor = mkstemp(path);
	ASSERT_GE(descriptor, 0);
	ASSERT_EQ(close(descriptor), 0);
	struct session_store *file_store NB_CLEANUP(title_test_store_cleanup) =
		session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	char user[64] = {};
	ASSERT_EQ(store_install_user(file_store, "owner", "canvas-test-password", user), NB_OK);
	ASSERT_EQ(store_session_attach(file_store, user, "board", 1), NB_OK);
	const char *doc = R"({"format":"morph.canvas","version":1,"items":[{"kind":"note",
"id":"a","text":"Brief","x":0,"y":0,"width":280,"height":220}]})";
	const char *empty = R"({"format":"morph.canvas","version":1,"items":[]})";
	struct fcgi_canvas_board saved NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(file_store, "board", user, "0", doc, &saved), NB_OK);
	char id[40] = {};
	ASSERT_EQ(canvas_add_node(file_store, "legacy", doc, id), NB_OK);
	ASSERT_EQ(canvas_add_node(file_store, "blank", empty, id), NB_OK);
	ASSERT_EQ(canvas_add_node(file_store, "blank", R"({"items":[{}]})", id), NB_OK);
	ASSERT_EQ(orm_fixture_execute(&file_store->db,
				      "ALTER TABLE fcgi_canvas_nodes DROP COLUMN has_content"),
		  NB_OK);
	session_store_close(file_store);
	file_store = session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	bool present = false;
	ASSERT_EQ(canvas_board_has_content(file_store, "board", &present), NB_OK);
	EXPECT_TRUE(present);
	ASSERT_EQ(canvas_board_has_content(file_store, "legacy", &present), NB_OK);
	EXPECT_TRUE(present);
	ASSERT_EQ(canvas_board_has_content(file_store, "blank", &present), NB_OK);
	EXPECT_FALSE(present);
	struct fcgi_canvas_board cleared NB_CLEANUP(fcgi_canvas_board_cleanup) = {};
	ASSERT_EQ(canvas_board_put(file_store, "board", user, saved.revision, empty, &cleared),
		  NB_OK);
	session_store_close(file_store);
	file_store = session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	ASSERT_EQ(canvas_board_has_content(file_store, "board", &present), NB_OK);
	EXPECT_FALSE(present);
	session_store_close(file_store);
	file_store = nullptr;
	EXPECT_EQ(unlink(path), 0);
}

TEST_F(FastcgiSessionStoreTest, UpgradesGenerationMetadataAndKeepsItAcrossReopen)
{
	char path[] = "/tmp/morph-web-generation-XXXXXX";
	int descriptor = mkstemp(path);
	ASSERT_GE(descriptor, 0);
	ASSERT_EQ(close(descriptor), 0);
	struct session_store *file_store NB_CLEANUP(title_test_store_cleanup) =
		session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	ASSERT_EQ(orm_fixture_execute(&file_store->db,
				      "ALTER TABLE fcgi_artifacts DROP COLUMN generation_json"),
		  NB_OK);
	session_store_close(file_store);
	file_store = session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	char id[64];
	ASSERT_EQ(store_artifact_register_generated(
			  file_store, "user", "session", "image", "image/png", "image.png",
			  "user/image.png", 5,
			  "{\"prompt\":\"Watercolor cat\",\"tool\":\"img_gen\"}", id),
		  NB_OK);
	session_store_close(file_store);
	file_store = session_store_open(nullptr, path);
	ASSERT_NE(file_store, nullptr);
	char *json NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_artifact_generation_copy(file_store, "user", "user/image.png", &json),
		  NB_OK);
	cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(saved, "prompt")), "Watercolor cat");
	session_store_close(file_store);
	file_store = nullptr;
	EXPECT_EQ(unlink(path), 0);
}
