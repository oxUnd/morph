#include <gtest/gtest.h>
extern "C" {
#include "cJSON.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_invitations.h"
#include "persistence/orm/test_fixture.h"
#include "sapi/fastcgi/session_store_internal.h"
#include <nb/cleanup.h>
}
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class FastcgiAdminTest : public testing::Test
{
      protected:
	struct session_store *store = nullptr;
	char admin[64]{};
	char member[64]{};
	void SetUp() override
	{
		store = session_store_open(nullptr, ":memory:");
		ASSERT_NE(store, nullptr);
		ASSERT_EQ(store_install_user(store, "operator", "fixture-password", admin), NB_OK);
		ASSERT_EQ(store_create_user(store, "member", "fixture-password", "user", member),
			  NB_OK);
	}
	void TearDown() override
	{
		session_store_close(store);
	}
	std::string invite(int64_t uses = 1)
	{
		char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
		EXPECT_EQ(store_admin_invites_create(store, admin, 1, uses, 0, "fixture", &text),
			  NB_OK);
		cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = text ? cJSON_Parse(text) : nullptr;
		cJSON *item = cJSON_GetArrayItem(cJSON_GetObjectItem(json, "items"), 0);
		const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(item, "code"));
		return code ? code : "";
	}
	template <typename Function> void together(int count, Function function)
	{
		std::mutex mutex;
		std::condition_variable condition;
		int ready = 0;
		bool start = false;
		std::vector<std::thread> workers;
		for (int index = 0; index < count; index++) {
			workers.emplace_back([&, index] {
				{
					std::unique_lock<std::mutex> lock(mutex);
					ready++;
					condition.notify_all();
					condition.wait(lock, [&] { return start; });
				}
				function(index);
			});
		}

		{
			std::unique_lock<std::mutex> lock(mutex);
			condition.wait(lock, [&] { return ready == count; });
			start = true;
		}
		condition.notify_all();
		for (auto &worker : workers)
			worker.join();
	}
};

TEST_F(FastcgiAdminTest, ConcurrentRegistrationCannotOveruseAnInvitation)
{
	std::string code = invite();
	ASSERT_FALSE(code.empty());
	std::atomic<int> accepted{0};
	together(8, [&](int index) {
		std::string username = "concurrent-" + std::to_string(index);
		char id[64];
		int rc = store_signup_user(store, username.c_str(), "fixture-password",
					   code.c_str(), id);
		if (rc == NB_OK)
			accepted++;
		else
			EXPECT_EQ(rc, NB_ERR_NOT_PERMITTED);
	});
	EXPECT_EQ(accepted, 1);
	char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_admin_invites_list(store, admin, 50, 0, &text), NB_OK);
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(text);
	cJSON *item = cJSON_GetArrayItem(cJSON_GetObjectItem(json, "items"), 0);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(item, "uses")), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(item, "status")), "used");
}

TEST_F(FastcgiAdminTest, FailedRegistrationRollsBackInvitationConsumption)
{
	std::string code = invite();
	char id[64] = "unchanged";
	EXPECT_EQ(store_signup_user(store, "member", "fixture-password", code.c_str(), id),
		  NB_ERR_EXISTS);
	EXPECT_STREQ(id, "unchanged");
	EXPECT_EQ(store_signup_user(store, "new-member", "fixture-password", code.c_str(), id),
		  NB_OK);
	struct fcgi_user user{};
	ASSERT_EQ(store_user_get_active(store, id, &user), NB_OK);
	EXPECT_STREQ(user.role, "user");
}

TEST_F(FastcgiAdminTest, ExpiredDisabledAndMissingInvitationsAreRejected)
{
	std::string code = invite();
	char id[64] = "unchanged";
	EXPECT_EQ(store_signup_user(store, "missing", "fixture-password", nullptr, id),
		  NB_ERR_NOT_PERMITTED);
	ASSERT_EQ(orm_fixture_execute(&store->db, "UPDATE fcgi_invitations SET enabled=0"), NB_OK);
	EXPECT_EQ(store_signup_user(store, "disabled", "fixture-password", code.c_str(), id),
		  NB_ERR_NOT_PERMITTED);
	ASSERT_EQ(orm_fixture_execute(&store->db,
				      "UPDATE fcgi_invitations SET enabled=1,expires_at=1"),
		  NB_OK);
	EXPECT_EQ(store_signup_user(store, "expired", "fixture-password", code.c_str(), id),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_STREQ(id, "unchanged");
}

TEST_F(FastcgiAdminTest, InvitationPlaintextIsNotStoredOrListed)
{
	std::string code = invite();
	char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(store_admin_invites_list(store, admin, 50, 0, &text), NB_OK);
	EXPECT_EQ(std::string(text).find(code), std::string::npos);
	EXPECT_EQ(std::string(text).find("code_hash"), std::string::npos);
	int64_t length = 0;
	ASSERT_EQ(orm_fixture_integer(&store->db, "SELECT length(code_hash) FROM fcgi_invitations",
				      &length),
		  NB_OK);
	EXPECT_EQ(length, 64);
}

TEST_F(FastcgiAdminTest, OnlyAdministratorsCanManageUsersAndInvitations)
{
	char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(store_admin_users_list(store, member, 50, 0, &text), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(store_admin_user_update(store, member, admin, "user", -1), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(store_admin_invites_list(store, member, 50, 0, &text), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(store_admin_invites_create(store, member, 1, 1, 0, "", &text),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(store_admin_invite_set_enabled(store, member, "missing", 0),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(store_admin_user_update(store, admin, member, "superuser", -1), NB_ERR_INVAL);
}

TEST_F(FastcgiAdminTest, LastEnabledAdministratorSurvivesConcurrentDemotions)
{
	EXPECT_EQ(store_admin_user_update(store, admin, admin, "user", -1), NB_ERR_BUSY);
	EXPECT_EQ(store_admin_user_update(store, admin, admin, nullptr, 1), NB_ERR_BUSY);
	ASSERT_EQ(store_admin_user_update(store, admin, member, "admin", -1), NB_OK);
	std::atomic<int> changed{0};
	together(2, [&](int index) {
		const char *actor = index ? member : admin;
		int rc = store_admin_user_update(store, actor, actor, "user", -1);
		if (rc == NB_OK)
			changed++;
		else
			EXPECT_EQ(rc, NB_ERR_BUSY);
	});
	EXPECT_EQ(changed, 1);
	EXPECT_EQ(store_user_is_admin(store, admin) + store_user_is_admin(store, member), 1);
}
