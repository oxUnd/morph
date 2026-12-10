#include <gtest/gtest.h>
#include "persistence/orm/test_fixture.h"

extern "C" {
#include "persistence/orm/fcgi_shares.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_users.h"
#include "sapi/fastcgi/session_store_internal.h"
#include <nb/cleanup.h>
#include <nb/err.h>
}

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

class FastcgiSharesTest : public testing::Test
{
      protected:
	struct session_store *store = nullptr;
	std::string directory;
	char alice[64] = {};
	char bob[64] = {};
	const char *document = "{\"content\":\"Answer\",\"files\":[]}";

	void SetUp() override
	{
		char path[] = "/tmp/morph-shares-XXXXXX";
		ASSERT_NE(mkdtemp(path), nullptr);
		directory = path;
		store = session_store_open(nullptr, (directory + "/web.db").c_str());
		ASSERT_NE(store, nullptr);
		ASSERT_EQ(store_install_user(store, "alice", "fixture-password", alice), NB_OK);
		ASSERT_EQ(store_create_user(store, "bob", "fixture-password", "user", bob), NB_OK);
		ASSERT_EQ(store_session_attach(store, alice, "session", 1), NB_OK);
		ASSERT_EQ(store_session_attach(store, bob, "other", 1), NB_OK);
	}

	void TearDown() override
	{
		session_store_close(store);
		std::filesystem::remove_all(directory);
	}

	int64_t used()
	{
		int64_t bytes = -1;
		EXPECT_EQ(orm_fixture_integer(
				  &store->db,
				  "SELECT coalesce(sum(used_bytes),0) FROM fcgi_usage_storage",
				  &bytes),
			  NB_OK);
		return bytes;
	}
};

TEST_F(FastcgiSharesTest, PublicReadIsAnImmutableSnapshotWithOwnedCreationAndRevocation)
{
	struct fcgi_share share NB_CLEANUP(fcgi_share_cleanup) = {};
	ASSERT_EQ(store_share_create(store, alice, "session", "response", document, &share), NB_OK);
	ASSERT_EQ(std::string(share.id).size(), 68u);
	EXPECT_EQ(used(), static_cast<int64_t>(std::strlen(document)));
	struct fcgi_share public_copy NB_CLEANUP(fcgi_share_cleanup) = {};
	ASSERT_EQ(store_share_get_public(store, share.id, &public_copy), NB_OK);
	EXPECT_STREQ(public_copy.document, document);
	struct fcgi_share repeated NB_CLEANUP(fcgi_share_cleanup) = {};
	ASSERT_EQ(store_share_create(store, alice, "session", "response", "changed", &repeated),
		  NB_OK);
	EXPECT_STREQ(repeated.id, share.id);
	EXPECT_EQ(repeated.document, nullptr);
	fcgi_share_cleanup(&public_copy);
	ASSERT_EQ(store_share_get_public(store, share.id, &public_copy), NB_OK);
	EXPECT_STREQ(public_copy.document, document);
	EXPECT_EQ(used(), static_cast<int64_t>(std::strlen(document)));
	EXPECT_EQ(store_share_revoke(store, bob, "session", "response"), NB_ERR_NOT_FOUND);
	struct fcgi_share denied NB_CLEANUP(fcgi_share_cleanup) = {};
	EXPECT_EQ(store_share_get_owned(store, bob, "session", "response", &denied),
		  NB_ERR_NOT_FOUND);
	EXPECT_EQ(store_share_create(store, bob, "session", "other", document, &denied),
		  NB_ERR_NOT_FOUND);
	EXPECT_EQ(denied.document, nullptr);
	ASSERT_EQ(store_share_revoke(store, alice, "session", "response"), NB_OK);
	EXPECT_EQ(store_share_get_public(store, share.id, &denied), NB_ERR_NOT_FOUND);
	EXPECT_EQ(used(), 0);
	ASSERT_EQ(store_share_create(store, alice, "session", "response", document, &denied),
		  NB_OK);
	EXPECT_STRNE(share.id, denied.id);
}

TEST_F(FastcgiSharesTest, PersistsAndSessionDeletionRevokesLinksAndRefundsStorage)
{
	struct fcgi_share share NB_CLEANUP(fcgi_share_cleanup) = {};
	ASSERT_EQ(store_share_create(store, alice, "session", "response", document, &share), NB_OK);
	session_store_close(store);
	store = session_store_open(nullptr, (directory + "/web.db").c_str());
	ASSERT_NE(store, nullptr);
	struct fcgi_share restored NB_CLEANUP(fcgi_share_cleanup) = {};
	EXPECT_EQ(store_share_get_public(store, share.id, &restored), NB_OK);
	ASSERT_EQ(store_session_forget(store, "session", alice), NB_OK);
	struct fcgi_share gone NB_CLEANUP(fcgi_share_cleanup) = {};
	EXPECT_EQ(store_share_get_public(store, share.id, &gone), NB_ERR_NOT_FOUND);
	EXPECT_EQ(used(), 0);
}

TEST_F(FastcgiSharesTest, DisabledOwnersAndInvalidCapabilitiesCannotRead)
{
	struct fcgi_share share NB_CLEANUP(fcgi_share_cleanup) = {};
	ASSERT_EQ(store_share_create(store, bob, "other", "response", document, &share), NB_OK);
	ASSERT_EQ(store_admin_user_update(store, alice, bob, "user", 1), NB_OK);
	struct fcgi_share denied NB_CLEANUP(fcgi_share_cleanup) = {};
	EXPECT_NE(store_share_get_public(store, share.id, &denied), NB_OK);
	EXPECT_EQ(denied.document, nullptr);
	for (const char *id : {"", "../session", "shr_1234", "tok_private"}) {
		EXPECT_EQ(store_share_get_public(store, id, &denied), NB_ERR_NOT_FOUND);
	}
}

TEST_F(FastcgiSharesTest, FailedInsertionAndQuotaRejectionLeaveStorageUnchanged)
{
	ASSERT_EQ(orm_fixture_execute(&store->db,
				      "CREATE TRIGGER reject_share BEFORE INSERT ON fcgi_shares "
				      "BEGIN SELECT RAISE(ABORT,'fixture'); END"),
		  NB_OK);
	struct fcgi_share share NB_CLEANUP(fcgi_share_cleanup) = {};
	EXPECT_NE(store_share_create(store, alice, "session", "response", document, &share), NB_OK);
	EXPECT_EQ(used(), 0);
	ASSERT_EQ(orm_fixture_execute(&store->db, "DROP TRIGGER reject_share"), NB_OK);
	ASSERT_EQ(orm_fixture_execute(
			  &store->db,
			  "UPDATE fcgi_quota_profiles SET storage_bytes=1 WHERE name='admin'"),
		  NB_OK);
	EXPECT_EQ(store_share_create(store, alice, "session", "response", document, &share),
		  NB_ERR_NO_SPACE);
	EXPECT_EQ(used(), 0);
}

TEST_F(FastcgiSharesTest, ConcurrentCreationKeepsOneLinkAndOneStorageCharge)
{
	std::vector<std::string> ids(6);
	std::vector<int> results(6);
	std::vector<std::thread> workers;
	for (size_t index = 0; index < ids.size(); index++) {
		workers.emplace_back([&, index] {
			struct fcgi_share share NB_CLEANUP(fcgi_share_cleanup) = {};
			results[index] = store_share_create(store, alice, "session", "response",
							    document, &share);
			ids[index] = share.id;
		});
	}

	for (auto &worker : workers)
		worker.join();

	for (size_t index = 0; index < ids.size(); index++) {
		EXPECT_EQ(results[index], NB_OK);
		EXPECT_EQ(ids[index], ids.front());
	}

	EXPECT_EQ(used(), static_cast<int64_t>(std::strlen(document)));
}
