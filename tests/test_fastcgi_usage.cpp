#include <gtest/gtest.h>
extern "C" {
#include "cJSON.h"
#include "persistence/orm/credit_store.h"
#include "persistence/orm/fcgi_usage.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/test_fixture.h"
#include "sapi/fastcgi/session_store.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/time.h>
}
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <unistd.h>

class FastcgiUsageTest : public testing::Test
{
      protected:
	std::string root;
	struct session_store *store = nullptr;
	char admin[64]{};
	char member[64]{};
	void SetUp() override
	{
		char directory[] = "/tmp/morph-usage-XXXXXX";
		ASSERT_NE(mkdtemp(directory), nullptr);
		root = std::string(directory) + "/runtime #ledger%";
		std::filesystem::create_directory(root);
		store = session_store_open(nullptr, ":memory:");
		ASSERT_NE(store, nullptr);
		ASSERT_EQ(store_install_user(store, "operator", "fixture-password", admin), NB_OK);
		ASSERT_EQ(store_create_user(store, "member", "fixture-password", "user", member),
			  NB_OK);
	}
	void TearDown() override
	{
		session_store_close(store);
		std::filesystem::remove_all(std::filesystem::path(root).parent_path());
	}
	std::string ledger(const char *user)
	{
		return root + "/" + user + "/core.db";
	}
	void record(const char *user, int64_t input, int64_t output,
		    const char *session = "deleted-session", const char *kind = "model_text",
		    int64_t created = -1)
	{
		std::filesystem::create_directory(root + "/" + user);
		struct db database NB_CLEANUP(db_close) = {};
		ASSERT_EQ(db_open(nullptr, &database, ledger(user).c_str()), NB_OK);
		ASSERT_EQ(db_init_credit_schema(&database), NB_OK);
		struct credit_store_event event{};
		event.user_id = "local";
		event.session_id = session;
		event.kind = kind;
		event.input_tokens = input;
		event.output_tokens = output;
		event.currency = "USD";
		ASSERT_EQ(credit_store_record_event(&database, &event), NB_OK);
		if (created >= 0) {
			std::string sql =
				"UPDATE credit_events SET created_at=" + std::to_string(created) +
				" WHERE id=(SELECT MAX(id) FROM credit_events)";
			ASSERT_EQ(orm_fixture_execute(&database, sql.c_str()), NB_OK);
		}
	}
	int usage(cJSON **out, int limit = 50, int offset = 0,
		  const struct fcgi_usage_filter *filter = nullptr)
	{
		char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
		int rc = store_admin_token_usage_filtered(store, admin, root.c_str(), limit, offset,
							  filter, &text);
		if (rc == NB_OK)
			*out = cJSON_Parse(text);

		return rc;
	}
	static std::string bytes(const std::string &path)
	{
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}
	static int64_t epoch(const char *date)
	{
		int64_t ns = 0;
		std::string timestamp = std::string(date) + "T00:00:00Z";
		EXPECT_TRUE(nb_time_parse_rfc3339(timestamp.c_str(), &ns));
		return ns / INT64_C(1000000000);
	}
};

TEST_F(FastcgiUsageTest, FiltersUtcBoundariesAndAggregatesLeapDayAcrossUsers)
{
	record(admin, 10, 2, "before", "model_text", epoch("2024-02-29") - 1);
	record(member, 20, 3, "start", "model_text", epoch("2024-02-29"));
	record(member, 30, 4, "end", "model_text", epoch("2024-03-02") - 1);
	record(admin, 40, 5, "after", "model_text", epoch("2024-03-02"));
	struct fcgi_usage_filter filter{};
	filter.from = epoch("2024-02-29");
	filter.until = epoch("2024-03-02");
	filter.year = 2024;
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(usage(&json, 1, 0, &filter), NB_OK);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(json, "complete")));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(json, "totals"),
							      "total_tokens")),
		     "57");
	cJSON *daily = cJSON_GetObjectItem(json, "daily");
	ASSERT_EQ(cJSON_GetArraySize(daily), 2);
	cJSON *first = cJSON_GetArrayItem(daily, 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(first, "date")), "2024-02-29");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(first, "usage"),
							      "total_tokens")),
		     "23");
	cJSON *last = cJSON_GetArrayItem(daily, 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(last, "date")), "2024-03-01");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(last, "usage"),
							      "total_tokens")),
		     "34");
	cJSON *activity = cJSON_GetObjectItem(json, "activity");
	ASSERT_EQ(cJSON_GetArraySize(activity), 366);
	EXPECT_STREQ(
		cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(activity, 59), "date")),
		"2024-02-29");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
			     cJSON_GetObjectItem(cJSON_GetArrayItem(activity, 61), "usage"),
			     "total_tokens")),
		     "45");
}

TEST_F(FastcgiUsageTest, AllTimeTotalsRemainIndependentOfCalendarYearAndEmptyDaysAreFilled)
{
	record(admin, 10, 2, "historic", "model_text", epoch("2019-01-01"));
	struct fcgi_usage_filter filter{};
	filter.year = 2023;
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(usage(&json, 50, 0, &filter), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(json, "totals"),
							      "total_tokens")),
		     "12");
	cJSON *daily = cJSON_GetObjectItem(json, "daily");
	ASSERT_EQ(cJSON_GetArraySize(daily), 365);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
			     cJSON_GetObjectItem(cJSON_GetArrayItem(daily, 0), "usage"),
			     "total_tokens")),
		     "0");
}

TEST_F(FastcgiUsageTest, RejectsInvalidOrUnboundedCustomPeriods)
{
	for (const auto &filter :
	     std::vector<fcgi_usage_filter>{{epoch("2024-03-02"), epoch("2024-03-01"), 2024},
					    {epoch("2024-03-01") + 1, epoch("2024-03-02"), 2024},
					    {epoch("2023-01-01"), epoch("2025-01-01"), 2024},
					    {epoch("2024-01-01"), 0, 2024},
					    {0, 0, 2200}}) {
		cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		EXPECT_EQ(usage(&json, 50, 0, &filter), NB_ERR_INVAL);
		EXPECT_EQ(json, nullptr);
	}
}

TEST_F(FastcgiUsageTest, ReadsAllLedgerKindsAndIdentitiesWithoutSessionsOrRuntimeEvents)
{
	record(admin, 100, 20);
	record(member, 300, 40, "child-session");
	record(member, 50, 5, "compression", "model_compress");
	record(member, 10, 2, "vision", "model_vision");
	ASSERT_EQ(store_admin_user_update(store, admin, member, nullptr, 1), NB_OK);
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(usage(&json), NB_OK);
	ASSERT_NE(json, nullptr);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(json, "complete")));
	cJSON *totals = cJSON_GetObjectItem(json, "totals");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(totals, "input_tokens")), "460");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(totals, "output_tokens")), "67");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(totals, "total_tokens")), "527");
	cJSON *items = cJSON_GetObjectItem(json, "items");
	ASSERT_EQ(cJSON_GetArraySize(items), 2);
	cJSON *first = cJSON_GetArrayItem(items, 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(first, "username")), "member");
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(first, "disabled")));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(first, "usage"),
							      "total_tokens")),
		     "407");
}

TEST_F(FastcgiUsageTest, TotalsCoverEveryAccountRegardlessOfPagination)
{
	record(admin, 100, 20);
	record(member, 200, 30);
	for (int offset = 0; offset <= 2; offset++) {
		cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		ASSERT_EQ(usage(&json, 1, offset), NB_OK);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(
				     cJSON_GetObjectItem(json, "totals"), "total_tokens")),
			     "350");
		EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(json, "items")),
			  offset < 2 ? 1 : 0);
		EXPECT_EQ(cJSON_IsTrue(cJSON_GetObjectItem(json, "has_more")), offset == 0);
	}
}

TEST_F(FastcgiUsageTest, NeverCreatesOrInitializesDormantUserDatabases)
{
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(usage(&json), NB_OK);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(json, "complete")));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(json, "totals"),
							      "total_tokens")),
		     "0");
	EXPECT_TRUE(std::filesystem::is_empty(root));
}

TEST_F(FastcgiUsageTest, PreservesExactCountsAboveJavascriptIntegerPrecisionAndLedgerBytes)
{
	record(member, INT64_C(9007199254740993), 17);
	std::string before = bytes(ledger(member));
	std::filesystem::permissions(ledger(member), std::filesystem::perms::owner_read);
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(usage(&json), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(json, "totals"),
							      "total_tokens")),
		     "9007199254741010");
	EXPECT_EQ(bytes(ledger(member)), before);
}

TEST_F(FastcgiUsageTest, UnreadableLedgersAreUnavailableRatherThanZeroOrCompleteTotals)
{
	record(admin, 100, 20);
	std::filesystem::create_directory(root + "/" + member);
	std::ofstream(ledger(member)) << "not a database";
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(usage(&json), NB_OK);
	EXPECT_FALSE(cJSON_IsTrue(cJSON_GetObjectItem(json, "complete")));
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(json, "unavailable_users")), 1);
	EXPECT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(
		cJSON_GetArrayItem(cJSON_GetObjectItem(json, "items"), 0), "usage")));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(json, "totals"),
							      "total_tokens")),
		     "120");
}

TEST_F(FastcgiUsageTest, RejectsUnauthorizedRequestsAndSymlinkedUserLedgers)
{
	char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(store_admin_token_usage(store, member, root.c_str(), 50, 0, &text),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(store_admin_token_usage(store, "missing", root.c_str(), 50, 0, &text),
		  NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(store_admin_token_usage(store, admin, root.c_str(), 0, 0, &text), NB_ERR_INVAL);
	EXPECT_EQ(store_admin_token_usage(store, admin, root.c_str(), 50, -1, &text), NB_ERR_INVAL);
	record(admin, 100, 20);
	std::filesystem::create_directory_symlink(root + "/" + admin, root + "/" + member);
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(usage(&json), NB_OK);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(json, "unavailable_users")), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(json, "totals"),
							      "total_tokens")),
		     "120");
}
