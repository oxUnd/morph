#include <gtest/gtest.h>
extern "C" {
#include "sapi/fastcgi/auth.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_tokens.h"
#include "sapi/fastcgi/session_store.h"
#include <nb/err.h>
}
#include <memory>
#include <string>

class FastcgiAuthTest : public testing::Test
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

	int authorize(const char *token, const char *expected_role = nullptr)
	{
		std::string bearer = std::string("Bearer ") + token;
		request_t request{};
		request.store = store;
		request.auth_hdr = bearer.c_str();
		int accepted = auth_check(&request);
		if (accepted && expected_role)
			EXPECT_STREQ(request.role, expected_role);

		return accepted;
	}
};

TEST_F(FastcgiAuthTest, CurrentRoleOverridesTheTokenSnapshotAndRevocationIsImmediate)
{
	char token[64];
	ASSERT_EQ(login_token_create(store, member, "member", "admin", 24, token), NB_OK);
	EXPECT_EQ(authorize(token, "user"), 1);
	ASSERT_EQ(store_admin_user_update(store, admin, member, "admin", -1), NB_OK);
	EXPECT_EQ(authorize(token, "admin"), 1);
	ASSERT_EQ(store_admin_user_update(store, admin, member, "user", -1), NB_OK);
	EXPECT_EQ(authorize(token, "user"), 1);
	ASSERT_EQ(login_token_revoke(store, token), NB_OK);
	EXPECT_EQ(authorize(token), 0);
}

TEST_F(FastcgiAuthTest, DisablementRevokesTokensAndReenablementDoesNotRestoreThem)
{
	char token[64];
	ASSERT_EQ(login_token_create(store, member, "member", "user", 24, token), NB_OK);
	ASSERT_EQ(authorize(token), 1);
	ASSERT_EQ(store_admin_user_update(store, admin, member, nullptr, 1), NB_OK);
	EXPECT_EQ(authorize(token), 0);
	ASSERT_EQ(store_admin_user_update(store, admin, member, nullptr, 0), NB_OK);
	EXPECT_EQ(authorize(token), 0);
}

TEST_F(FastcgiAuthTest, TrustedHeadersResolveEnabledAccountsAndTheirActualRoles)
{
	std::unique_ptr<struct fcgi_auth, decltype(&auth_destroy)> context(
		auth_create("X-Remote-User"), auth_destroy);
	request_t request{};
	request.store = store;
	request.auth = context.get();
	request.trust_user = "nonexistent";
	EXPECT_EQ(auth_check(&request), 0);
	request.trust_user = member;
	ASSERT_EQ(auth_check(&request), 1);
	EXPECT_STREQ(request.role, "user");
	ASSERT_EQ(store_admin_user_update(store, admin, member, nullptr, 1), NB_OK);
	EXPECT_EQ(auth_check(&request), 0);
	request.trust_user = admin;
	ASSERT_EQ(auth_check(&request), 1);
	EXPECT_STREQ(request.role, "admin");
}
