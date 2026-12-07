#include <gtest/gtest.h>
#include "persistence/orm/test_fixture.h"

extern "C" {
#include "persistence/orm/fcgi_feedback.h"
#include "persistence/orm/fcgi_sessions.h"
#include "sapi/fastcgi/presentation/response_feedback.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/err.h>
}

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

class FastcgiFeedbackTest : public testing::Test
{
      protected:
	struct session_store *store = nullptr;
	std::string directory;
	std::string path;
	const char *response = "7.0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

	void SetUp() override
	{
		char temporary[] = "/tmp/morph-feedback-XXXXXX";
		const char *created = mkdtemp(temporary);
		ASSERT_NE(created, nullptr);
		directory = created;
		path = directory + "/web.db";
		store = session_store_open(nullptr, path.c_str());
		ASSERT_NE(store, nullptr);
		ASSERT_EQ(store_session_attach(store, "alice", "session", 1), NB_OK);
		ASSERT_EQ(store_session_attach(store, "bob", "other", 1), NB_OK);
	}

	void TearDown() override
	{
		session_store_close(store);
		std::filesystem::remove_all(directory);
	}

	int64_t count()
	{
		int64_t value = -1;
		EXPECT_EQ(orm_fixture_integer(&store->db,
					      "SELECT count(*) FROM fcgi_response_feedback",
					      &value),
			  NB_OK);
		return value;
	}

	std::string rating(const char *user = "alice", const char *session = "session")
	{
		char *json NB_CLEANUP(nb_charp_cleanup) = nullptr;
		EXPECT_EQ(store_response_feedback_list(store, user, session, &response, 1, &json),
			  NB_OK);
		cJSON *object NB_CLEANUP(cJSON_DeleteOwner) = json ? cJSON_Parse(json) : nullptr;
		const char *value =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, response));
		return value ? value : "";
	}
};

TEST_F(FastcgiFeedbackTest, UpdatesOneRatingAndCancellationDeletesIt)
{
	ASSERT_EQ(store_response_feedback_set(store, "alice", "session", response, 7, "turn", "up"),
		  NB_OK);
	ASSERT_EQ(orm_fixture_execute(
			  &store->db,
			  "UPDATE fcgi_response_feedback SET created_at=123,updated_at=123"),
		  NB_OK);
	ASSERT_EQ(
		store_response_feedback_set(store, "alice", "session", response, 7, "turn", "down"),
		NB_OK);
	EXPECT_EQ(count(), 1);
	EXPECT_EQ(rating(), "down");
	int64_t created = 0;
	int64_t updated = 0;
	ASSERT_EQ(orm_fixture_integer(&store->db, "SELECT created_at FROM fcgi_response_feedback",
				      &created),
		  NB_OK);
	ASSERT_EQ(orm_fixture_integer(&store->db, "SELECT updated_at FROM fcgi_response_feedback",
				      &updated),
		  NB_OK);
	EXPECT_EQ(created, 123);
	EXPECT_GT(updated, created);
	ASSERT_EQ(store_response_feedback_set(store, "alice", "session", response, 7, "turn",
					      nullptr),
		  NB_OK);
	EXPECT_EQ(count(), 0);
	EXPECT_EQ(rating(), "");
	EXPECT_EQ(store_response_feedback_set(store, "alice", "session", response, 7, "turn",
					      nullptr),
		  NB_OK);
}

TEST_F(FastcgiFeedbackTest, PersistsAcrossReopenAndCreatesTableInExistingWebDatabase)
{
	ASSERT_EQ(orm_fixture_execute(&store->db, "DROP TABLE fcgi_response_feedback"), NB_OK);
	session_store_close(store);
	store = session_store_open(nullptr, path.c_str());
	ASSERT_NE(store, nullptr);
	ASSERT_EQ(store_response_feedback_set(store, "alice", "session", response, 7, "turn", "up"),
		  NB_OK);
	session_store_close(store);
	store = session_store_open(nullptr, path.c_str());
	ASSERT_NE(store, nullptr);
	EXPECT_EQ(count(), 1);
	EXPECT_EQ(rating(), "up");
}

TEST_F(FastcgiFeedbackTest, EnforcesOwnershipAndRejectsInvalidWrites)
{
	EXPECT_EQ(store_response_feedback_set(store, "bob", "session", response, 7, "turn", "up"),
		  NB_ERR_NOT_FOUND);
	EXPECT_EQ(store_response_feedback_set(store, "alice", "missing", response, 7, "turn", "up"),
		  NB_ERR_NOT_FOUND);
	EXPECT_EQ(
		store_response_feedback_set(store, "alice", "session", response, 7, "turn", "bad"),
		NB_ERR_INVAL);
	EXPECT_EQ(store_response_feedback_set(store, "alice", "session", response, 0, "turn", "up"),
		  NB_ERR_INVAL);
	char *json NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(store_response_feedback_list(store, "bob", "session", &response, 1, &json),
		  NB_ERR_NOT_FOUND);
	EXPECT_EQ(json, nullptr);
	EXPECT_EQ(count(), 0);
}

TEST_F(FastcgiFeedbackTest, IsolatesSessionsAndCleansFeedbackOnSessionDeletion)
{
	ASSERT_EQ(store_response_feedback_set(store, "alice", "session", response, 7, "turn", "up"),
		  NB_OK);
	ASSERT_EQ(store_response_feedback_set(store, "bob", "other", response, 7, "turn", "down"),
		  NB_OK);
	EXPECT_EQ(count(), 2);
	EXPECT_EQ(rating(), "up");
	EXPECT_EQ(rating("bob", "other"), "down");
	EXPECT_EQ(store_session_forget(store, "session", "bob"), NB_ERR_NOT_FOUND);
	EXPECT_EQ(count(), 2);
	ASSERT_EQ(store_session_forget(store, "session", "alice"), NB_OK);
	EXPECT_EQ(count(), 1);
	EXPECT_EQ(rating("bob", "other"), "down");
}

TEST_F(FastcgiFeedbackTest, IdentityBindsSequenceTurnAndContent)
{
	cJSON *message NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse("{\"sequence_no\":7,\"role\":\"assistant\",\"turn_id\":\"turn\","
			    "\"content\":\"Answer\"}");
	ASSERT_NE(message, nullptr);
	char original[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY];
	char changed[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY];
	ASSERT_EQ(fcgi_response_feedback_id(message, original), NB_OK);
	int64_t sequence = 0;
	EXPECT_EQ(fcgi_response_feedback_sequence(original, &sequence), NB_OK);
	EXPECT_EQ(sequence, 7);
	ASSERT_TRUE(cJSON_ReplaceItemInObjectCaseSensitive(message, "content",
							   cJSON_CreateString("Changed")));
	ASSERT_EQ(fcgi_response_feedback_id(message, changed), NB_OK);
	EXPECT_STRNE(original, changed);
	ASSERT_TRUE(cJSON_ReplaceItemInObjectCaseSensitive(message, "content",
							   cJSON_CreateString("Answer")));
	ASSERT_TRUE(cJSON_ReplaceItemInObjectCaseSensitive(message, "turn_id",
							   cJSON_CreateString("replacement")));
	ASSERT_EQ(fcgi_response_feedback_id(message, changed), NB_OK);
	EXPECT_STRNE(original, changed);
	EXPECT_EQ(fcgi_response_feedback_sequence(("0" + std::string(original)).c_str(), &sequence),
		  NB_ERR_INVAL);
	EXPECT_EQ(fcgi_response_feedback_sequence("7.invalid", &sequence), NB_ERR_INVAL);
	EXPECT_EQ(fcgi_response_feedback_sequence(
			  "9007199254740991."
			  "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
			  &sequence),
		  NB_ERR_INVAL);
	ASSERT_NE(cJSON_AddStringToObject(message, "kind", "assistant_tool_calls"), nullptr);
	EXPECT_EQ(fcgi_response_feedback_id(message, changed), NB_ERR_NO_DATA);
}

TEST_F(FastcgiFeedbackTest, HistoryEnrichmentRestoresOnlyMatchingPersistedAnswers)
{
	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse("{\"items\":[{\"sequence_no\":7,\"role\":\"assistant\",\"turn_id\":"
			    "\"turn\",\"content\":\"Answer\"},"
			    "{\"sequence_no\":6,\"role\":\"user\",\"content\":\"Question\"},"
			    "{\"sequence_no\":8,\"role\":\"assistant\",\"turn_id\":\"turn\","
			    "\"content\":\"Other\"}]}");
	ASSERT_NE(history, nullptr);
	cJSON *items = cJSON_GetObjectItemCaseSensitive(history, "items");
	cJSON *answer = cJSON_GetArrayItem(items, 0);
	char identity[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY];
	ASSERT_EQ(fcgi_response_feedback_id(answer, identity), NB_OK);
	ASSERT_EQ(store_response_feedback_set(store, "alice", "session", identity, 7, "turn", "up"),
		  NB_OK);
	ASSERT_EQ(fcgi_response_feedback_enrich(store, "alice", "session", history), NB_OK);
	EXPECT_STREQ(
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer, "feedback_rating")),
		"up");
	EXPECT_EQ(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(items, 1), "feedback_id"),
		  nullptr);
	EXPECT_TRUE(cJSON_IsNull(
		cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(items, 2), "feedback_rating")));
	EXPECT_EQ(fcgi_response_feedback_enrich(store, "bob", "session", history),
		  NB_ERR_NOT_FOUND);
}
