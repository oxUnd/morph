#include <gtest/gtest.h>
#include <nb/err.h>
#include "agent/tools/ask_user.h"
#include "agent/tool.h"
#include <nb/cleanup.h>
#include "cJSON.h"
#include <stdlib.h>
#include <string.h>
#include <string>

static void *ask_user_fail_choices_key(size_t size)
{
	if (size == sizeof("choices")) {
		cJSON_InitHooks(nullptr);
		return nullptr;
	}
	return malloc(size);
}

static void *ask_user_fail_recommended_key(size_t size)
{
	if (size == sizeof("recommended_indices")) {
		cJSON_InitHooks(nullptr);
		return nullptr;
	}
	return malloc(size);
}

struct AskUserJsonHooksReset {
	~AskUserJsonHooksReset()
	{
		cJSON_InitHooks(nullptr);
	}
};

struct AskUserState {
	std::string question;
	std::string answer_override;
	int choices_count{};
	char selection_mode[16]{};
	int min_choices{};
	int max_choices{};
	ask_user_options options{};
	int callback_rc{};
	int calls{};
	bool fail_choices_key{};
};

static int set_mock_answers(char ***answers,
			    int *answers_count,
			    const char *const *values,
			    int values_count)
{
	if (!answers || !answers_count)
		return NB_ERR_INVAL;
	*answers = nullptr;
	*answers_count = 0;
	if (values_count <= 0)
		return 0;
	char **out = static_cast<char **>(calloc(values_count, sizeof(char *)));
	if (!out)
		return NB_ERR_NOMEM;
	for (int i = 0; i < values_count; i++) {
		out[i] = strdup(values[i] ? values[i] : "");
		if (!out[i]) {
			for (int j = 0; j < i; j++)
				free(out[j]);
			free(out);
			return NB_ERR_NOMEM;
		}
	}
	*answers = out;
	*answers_count = values_count;
	return 0;
}

static int mock_ask_user_cb(const char *question,
			    const char *const *choices,
			    int choices_count,
			    const char *selection_mode,
			    int min_choices,
			    int max_choices,
			  const struct ask_user_options *options,
			    char ***answers,
			    int *answers_count,
			    void *user_data)
{
	(void)options;
	(void)question;
	auto &state = *static_cast<AskUserState *>(user_data);
	state.calls++;
	state.question = question ? question : "";
	if (state.fail_choices_key) {
		cJSON_Hooks hooks = {ask_user_fail_choices_key, free};
		cJSON_InitHooks(&hooks);
	}
	if (options)
		state.options = *options;
	if (state.callback_rc)
		return state.callback_rc;
	state.choices_count = choices_count;
	strncpy(state.selection_mode, selection_mode ? selection_mode : "",
		sizeof(state.selection_mode) - 1);
	state.min_choices = min_choices;
	state.max_choices = max_choices;
	if (!state.answer_override.empty()) {
		const char *values[] = {state.answer_override.c_str()};
		return set_mock_answers(answers, answers_count, values, 1);
	}
	if (choices && choices_count > 0) {
		int count = strcmp(state.selection_mode, "multi") == 0
				    ? (min_choices > 0 ? min_choices : 1)
				    : 1;
		if (count > choices_count)
			count = choices_count;
		return set_mock_answers(answers, answers_count, choices, count);

	} else {
		const char *values[] = { "mock answer" };
		return set_mock_answers(answers, answers_count, values, 1);
	}
}

static int mock_ask_user_error_cb(const char *question,
				  const char *const *choices,
				  int choices_count,
				  const char *selection_mode,
				  int min_choices,
				  int max_choices,
			  const struct ask_user_options *options,
				  char ***answers,
				  int *answers_count,
				  void *user_data)
{
	(void)options;
	(void)question;
	(void)choices;
	(void)choices_count;
	(void)selection_mode;
	(void)min_choices;
	(void)max_choices;
	(void)answers;
	(void)answers_count;
	(void)user_data;
	return NB_ERR_NOT_TERMINAL;
}

static int mock_ask_user_empty_cb(const char *question,
				  const char *const *choices,
				  int choices_count,
				  const char *selection_mode,
				  int min_choices,
				  int max_choices,
			  const struct ask_user_options *options,
				  char ***answers,
				  int *answers_count,
				  void *user_data)
{
	(void)options;
	(void)question;
	(void)choices;
	(void)choices_count;
	(void)selection_mode;
	(void)min_choices;
	(void)max_choices;
	(void)user_data;
	return set_mock_answers(answers, answers_count, nullptr, 0);
}

static int mock_ask_user_invalid_empty_string_cb(const char *question,
						const char *const *choices,
						int choices_count,
						const char *selection_mode,
						int min_choices,
						int max_choices,
			  const struct ask_user_options *options,
						char ***answers,
						int *answers_count,
						void *user_data)
{
	(void)options;
	(void)question;
	(void)choices;
	(void)choices_count;
	(void)selection_mode;
	(void)min_choices;
	(void)max_choices;
	(void)user_data;
	const char *values[] = { "" };
	return set_mock_answers(answers, answers_count, values, 1);
}

static int mock_ask_user_multi_cb(const char *question,
				  const char *const *choices,
				  int choices_count,
				  const char *selection_mode,
				  int min_choices,
				  int max_choices,
			  const struct ask_user_options *options,
				  char ***answers,
				  int *answers_count,
				  void *user_data)
{
	(void)options;
	(void)question;
	auto &state = *static_cast<AskUserState *>(user_data);
	state.choices_count = choices_count;
	strncpy(state.selection_mode, selection_mode ? selection_mode : "",
		sizeof(state.selection_mode) - 1);
	state.min_choices = min_choices;
	state.max_choices = max_choices;
	int count = min_choices > 0 ? min_choices : 1;
	if (max_choices > 0 && count > max_choices)
		count = max_choices;
	if (count > choices_count)
		count = choices_count;
	return set_mock_answers(answers, answers_count, choices, count);
}

static int mock_ask_user_data_cb(const char *question,
				 const char *const *choices,
				 int choices_count,
				 const char *selection_mode,
				 int min_choices,
				 int max_choices,
			  const struct ask_user_options *options,
				 char ***answers,
				 int *answers_count,
				 void *user_data)
{
	(void)options;
	(void)question;
	(void)choices;
	(void)choices_count;
	(void)selection_mode;
	(void)min_choices;
	(void)max_choices;
	if (!user_data)
		return NB_ERR_INVAL;
	const char *values[] = { (const char *)user_data };
	return set_mock_answers(answers, answers_count, values, 1);
}

class AskUserToolTest : public ::testing::Test {
protected:
	struct tool_registry tools;
	AskUserState state;
	void SetUp() override {
		tool_registry_init(NULL, &tools);
		state.choices_count = 0;
		state.selection_mode[0] = '\0';
		state.min_choices = 0;
		state.max_choices = 0;
	}
	void TearDown() override {
		tool_registry_cleanup(&tools);
	}
};

TEST_F(AskUserToolTest, RegisterTool) {
	int rc = ask_user_init(&tools, mock_ask_user_cb, &state);
	EXPECT_EQ(rc, 0);
	struct tool_entry *e = tool_borrow(&tools, "ask_user");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "ask_user");
}

TEST_F(AskUserToolTest, NullRegistry) {
	EXPECT_NE(ask_user_init(nullptr, mock_ask_user_cb, &state), 0);
}

TEST_F(AskUserToolTest, NullCallback) {
	EXPECT_NE(ask_user_init(&tools, nullptr, nullptr), 0);
}

TEST_F(AskUserToolTest, QuestionOnly) {
	ask_user_init(&tools, mock_ask_user_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"What is your name?\"}", &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	ASSERT_NE(result.data, nullptr);
	ASSERT_NE(result.ui, nullptr);
	cJSON *kind = cJSON_GetObjectItem(result.data, "kind");
	ASSERT_TRUE(cJSON_IsString(kind));
	EXPECT_STREQ(kind->valuestring, "ask_user_response");
	cJSON *mode = cJSON_GetObjectItem(result.data, "selection_mode");
	ASSERT_TRUE(cJSON_IsString(mode));
	EXPECT_STREQ(mode->valuestring, "single");
	cJSON *answers = cJSON_GetObjectItem(result.data, "answers");
	ASSERT_TRUE(cJSON_IsArray(answers));
	ASSERT_EQ(cJSON_GetArraySize(answers), 1);
	cJSON *answer = cJSON_GetArrayItem(answers, 0);
	ASSERT_TRUE(cJSON_IsString(answer));
	EXPECT_STREQ(answer->valuestring, "mock answer");
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, QuestionWithChoices) {
	ask_user_init(&tools, mock_ask_user_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"Pick one\","
			   "\"choices\":[\"red\",\"green\",\"blue\"]}", &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_EQ(state.choices_count, 3);
	ASSERT_NE(result.data, nullptr);
	cJSON *choices = cJSON_GetObjectItem(result.data, "choices");
	ASSERT_TRUE(cJSON_IsArray(choices));
	EXPECT_EQ(cJSON_GetArraySize(choices), 3);
	cJSON *first = cJSON_GetArrayItem(choices, 0);
	ASSERT_TRUE(cJSON_IsString(first));
	EXPECT_STREQ(first->valuestring, "red");
	cJSON *answers = cJSON_GetObjectItem(result.data, "answers");
	ASSERT_TRUE(cJSON_IsArray(answers));
	ASSERT_EQ(cJSON_GetArraySize(answers), 1);
	cJSON *answer = cJSON_GetArrayItem(answers, 0);
	ASSERT_TRUE(cJSON_IsString(answer));
	EXPECT_STREQ(answer->valuestring, "red");
	EXPECT_STREQ(state.selection_mode, "single");
	EXPECT_EQ(state.min_choices, 1);
	EXPECT_EQ(state.max_choices, 1);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, MultiSelectReturnsAnswersArray) {
	ask_user_init(&tools, mock_ask_user_multi_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"Pick checks\","
			   "\"selection_mode\":\"multi\","
			   "\"min_choices\":2,"
			   "\"max_choices\":3,"
			   "\"choices\":[\"build\",\"install\",\"launch\"]}",
			   &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.data, nullptr);
	EXPECT_STREQ(state.selection_mode, "multi");
	EXPECT_EQ(state.min_choices, 2);
	EXPECT_EQ(state.max_choices, 3);
	cJSON *mode = cJSON_GetObjectItem(result.data, "selection_mode");
	ASSERT_TRUE(cJSON_IsString(mode));
	EXPECT_STREQ(mode->valuestring, "multi");
	cJSON *answers = cJSON_GetObjectItem(result.data, "answers");
	ASSERT_TRUE(cJSON_IsArray(answers));
	ASSERT_EQ(cJSON_GetArraySize(answers), 2);
	EXPECT_STREQ(cJSON_GetArrayItem(answers, 0)->valuestring, "build");
	EXPECT_STREQ(cJSON_GetArrayItem(answers, 1)->valuestring, "install");
	cJSON *legacy_answer = cJSON_GetObjectItem(result.data, "answer");
	EXPECT_EQ(legacy_answer, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, MultiSelectRejectsImpossibleLimitsWithoutOpeningPrompt) {
	ask_user_init(&tools, mock_ask_user_multi_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"Pick checks\","
			   "\"selection_mode\":\"multi\","
			   "\"min_choices\":5,"
			   "\"max_choices\":7,"
			   "\"choices\":[\"build\",\"install\"]}",
			   &result);
	EXPECT_EQ(rc, NB_ERR_INVAL);
	EXPECT_EQ(state.calls, 0);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, LongUnicodeQuestionReachesCallbackAndResultIntact)
{
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	std::string question;
	for (int i = 0; i < 1200; i++)
		question += "界";
	question += "QUESTION_END";
	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(args, nullptr);
	ASSERT_NE(cJSON_AddStringToObject(args, "question", question.c_str()), nullptr);
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(args);
	ASSERT_NE(json, nullptr);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	ASSERT_EQ(tool_exec(&tools, "ask_user", json, &result), 0);
	EXPECT_EQ(state.question, question);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result.data,
	"question")),
		     question.c_str());
}

TEST_F(AskUserToolTest, ChoiceCountOverflowReturnsErrorInsteadOfDroppingChoices)
{
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(args, nullptr);
	ASSERT_NE(cJSON_AddStringToObject(args, "question", "Choose"), nullptr);
	cJSON *choices = cJSON_AddArrayToObject(args, "choices");
	ASSERT_NE(choices, nullptr);
	for (int i = 0; i < ASK_USER_CHOICES_MAX + 1; i++)
		ASSERT_TRUE(cJSON_AddItemToArray(choices, cJSON_CreateString("Complete choice")));
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(args);
	ASSERT_NE(json, nullptr);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&tools, "ask_user", json, &result), NB_ERR_INVAL);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "ask_user: choices"), nullptr);
	EXPECT_NE(strstr(result.text.ptr, "maximum 64"), nullptr);
	EXPECT_EQ(state.calls, 0);
}

TEST_F(AskUserToolTest, AnswerBudgetRejectsOverflowWithoutReturningAPrefix)
{
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	state.answer_override = std::string(ASK_USER_ANSWER_MAX_BYTES + 1, 'x');
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&tools, "ask_user", "{\"question\":\"Explain\"}", &result),
		  NB_ERR_TOO_BIG);
	ASSERT_NE(result.envelope, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "error"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "ask_user_response"), nullptr);
}

TEST_F(AskUserToolTest, MissingQuestion) {
	ask_user_init(&tools, mock_ask_user_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user", "{}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "question"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, EmptyQuestion) {
	ask_user_init(&tools, mock_ask_user_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"\"}", &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, CallbackError) {
	ask_user_init(&tools, mock_ask_user_error_cb, nullptr);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"hello?\"}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "error"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, EmptyAnswer) {
	ask_user_init(&tools, mock_ask_user_empty_cb, nullptr);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"hello?\"}", &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	ASSERT_NE(result.data, nullptr);
	cJSON *no_input = cJSON_GetObjectItem(result.data, "no_input");
	ASSERT_TRUE(cJSON_IsBool(no_input));
	EXPECT_TRUE(cJSON_IsTrue(no_input));
	cJSON *answers = cJSON_GetObjectItem(result.data, "answers");
	ASSERT_TRUE(cJSON_IsArray(answers));
	EXPECT_EQ(cJSON_GetArraySize(answers), 0);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, EmptyStringAnswerIsNoInput) {
	ask_user_init(&tools, mock_ask_user_invalid_empty_string_cb, nullptr);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"hello?\"}", &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.data, nullptr);
	cJSON *no_input = cJSON_GetObjectItem(result.data, "no_input");
	ASSERT_TRUE(cJSON_IsBool(no_input));
	EXPECT_TRUE(cJSON_IsTrue(no_input));
	cJSON *answers = cJSON_GetObjectItem(result.data, "answers");
	ASSERT_TRUE(cJSON_IsArray(answers));
	EXPECT_EQ(cJSON_GetArraySize(answers), 0);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, RegistryScopedCallbackData) {
	struct tool_registry other;
	tool_registry_init(NULL, &other);
	ask_user_init(&tools, mock_ask_user_data_cb, (void *)"first");
	ask_user_init(&other, mock_ask_user_data_cb, (void *)"second");

	struct tool_result result1;
	struct tool_result result2;
	tool_result_init(&result1);
	tool_result_init(&result2);

	int rc1 = tool_exec(&tools, "ask_user",
			    "{\"question\":\"hello?\"}", &result1);
	int rc2 = tool_exec(&other, "ask_user",
			    "{\"question\":\"hello?\"}", &result2);
	EXPECT_EQ(rc1, 0);
	EXPECT_EQ(rc2, 0);
	ASSERT_NE(result1.text.ptr, nullptr);
	ASSERT_NE(result2.text.ptr, nullptr);
	ASSERT_NE(result1.data, nullptr);
	ASSERT_NE(result2.data, nullptr);
	cJSON *answers1 = cJSON_GetObjectItem(result1.data, "answers");
	cJSON *answers2 = cJSON_GetObjectItem(result2.data, "answers");
	ASSERT_TRUE(cJSON_IsArray(answers1));
	ASSERT_TRUE(cJSON_IsArray(answers2));
	ASSERT_EQ(cJSON_GetArraySize(answers1), 1);
	ASSERT_EQ(cJSON_GetArraySize(answers2), 1);
	EXPECT_STREQ(cJSON_GetArrayItem(answers1, 0)->valuestring, "first");
	EXPECT_STREQ(cJSON_GetArrayItem(answers2, 0)->valuestring, "second");

	tool_result_cleanup(&result1);
	tool_result_cleanup(&result2);
	tool_registry_cleanup(&other);
}

TEST_F(AskUserToolTest, NullArgsJson) {
	ask_user_init(&tools, mock_ask_user_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user", nullptr, &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, MalformedJson) {
	ask_user_init(&tools, mock_ask_user_cb, &state);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user", "not json", &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, NoCallback) {
	struct tool_registry reg2;
	tool_registry_init(NULL, &reg2);
	ask_user_init(&reg2, nullptr, nullptr);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg2, "ask_user",
			   "{\"question\":\"test\"}", &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
	tool_registry_cleanup(&reg2);
}

TEST_F(AskUserToolTest, ToolNotFound) {
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&tools, "ask_user",
			   "{\"question\":\"test\"}", &result);
	EXPECT_NE(rc, 0);
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, OptionalTimeoutAdoptsRecommendationAndIdentifiesSource)
{
	state.callback_rc = NB_ERR_TIMEOUT;
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	tool_result result{};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&tools, "ask_user", R"({"question":"Pick storage",
		"choices":["JSON","SQLite"],"recommended_indices":[1],
		"response_policy":"optional"})", &result), 0);
	EXPECT_EQ(state.options.optional, 1);
	EXPECT_EQ(state.options.timeout_seconds, 60);
	ASSERT_NE(result.data, nullptr);
	EXPECT_STREQ(cJSON_GetObjectItem(result.data, "resolution")->valuestring,
		"timeout_recommended");
	cJSON *answers = cJSON_GetObjectItem(result.data, "answers");
	ASSERT_EQ(cJSON_GetArraySize(answers), 1);
	EXPECT_STREQ(cJSON_GetArrayItem(answers, 0)->valuestring, "SQLite");
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, OptionalTimeoutRecommendationMustFitTheAnswerBudget)
{
	state.callback_rc = NB_ERR_TIMEOUT;
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	std::string choice(ASK_USER_ANSWER_MAX_BYTES + 1, 'x');
	cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(args, nullptr);
	ASSERT_NE(cJSON_AddStringToObject(args, "question", "Preference?"), nullptr);
	ASSERT_NE(cJSON_AddStringToObject(args, "response_policy", "optional"), nullptr);
	cJSON *choices = cJSON_AddArrayToObject(args, "choices");
	cJSON *recommended = cJSON_AddArrayToObject(args, "recommended_indices");
	ASSERT_NE(choices, nullptr);
	ASSERT_NE(recommended, nullptr);
	ASSERT_TRUE(cJSON_AddItemToArray(choices, cJSON_CreateString(choice.c_str())));
	ASSERT_TRUE(cJSON_AddItemToArray(recommended, cJSON_CreateNumber(0)));
	char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(args);
	ASSERT_NE(json, nullptr);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&tools, "ask_user", json, &result), NB_ERR_TOO_BIG);
	EXPECT_NE(strstr(result.text.ptr, "ask_user_failed"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "ask_user_response"), nullptr);
}

TEST_F(AskUserToolTest, OptionalTimeoutWithoutRecommendationReturnsNoInput)
{
	state.callback_rc = NB_ERR_TIMEOUT;
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	tool_result result{};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&tools, "ask_user", R"({"question":"Preference?",
		"response_policy":"optional","timeout_seconds":2})", &result), 0);
	EXPECT_EQ(state.options.timeout_seconds, 2);
	ASSERT_NE(result.data, nullptr);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(result.data, "no_input")));
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(result.data, "answers")), 0);
	EXPECT_STREQ(cJSON_GetObjectItem(result.data, "resolution")->valuestring,
		"timeout_no_input");
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, OptionalMultiTimeoutAdoptsWholeRecommendedCombination)
{
	state.callback_rc = NB_ERR_TIMEOUT;
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	tool_result result{};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&tools, "ask_user", R"({"question":"Checks?",
		"choices":["build","test","install"],"selection_mode":"multi",
		"min_choices":2,"max_choices":2,"recommended_indices":[0,1],
		"response_policy":"optional"})", &result), 0);
	ASSERT_NE(result.data, nullptr);
	cJSON *answers = cJSON_GetObjectItem(result.data, "answers");
	ASSERT_EQ(cJSON_GetArraySize(answers), 2);
	EXPECT_STREQ(cJSON_GetArrayItem(answers, 0)->valuestring, "build");
	EXPECT_STREQ(cJSON_GetArrayItem(answers, 1)->valuestring, "test");
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, CancellationAndRequiredTimeoutNeverAdoptRecommendation)
{
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	for (int rc : {NB_ERR_CANCELLED, NB_ERR_INTERRUPTED, NB_ERR_TIMEOUT}) {
		state.callback_rc = rc;
		tool_result result{};
		tool_result_init(&result);
		const char *args = rc == NB_ERR_TIMEOUT
					   ?
					   R"({"question":"Critical input?","choices":["A","B"],
			"recommended_indices":[1],"response_policy":"required",
			"timeout_seconds":1})"
					   :
					   R"({"question":"Preference?","choices":["A","B"],
			"recommended_indices":[1],"response_policy":"optional"})";
		EXPECT_EQ(tool_exec(&tools, "ask_user", args, &result), rc);
		EXPECT_EQ(cJSON_GetObjectItem(result.data, "answers"), nullptr);
		if (rc == NB_ERR_TIMEOUT)
			EXPECT_EQ(state.options.timeout_seconds, 0);
		tool_result_cleanup(&result);
	}
}

TEST_F(AskUserToolTest, ExplicitAnswerOverridesRecommendation)
{
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	tool_result result{};
	tool_result_init(&result);
	EXPECT_EQ(tool_exec(&tools, "ask_user", R"({"question":"Pick",
		"choices":["A","B"],"recommended_indices":[1],
		"response_policy":"optional"})", &result), 0);
	ASSERT_NE(result.data, nullptr);
	EXPECT_STREQ(cJSON_GetObjectItem(result.data, "resolution")->valuestring, "user");
	EXPECT_STREQ(cJSON_GetArrayItem(cJSON_GetObjectItem(result.data, "answers"), 0)
		->valuestring, "A");
	tool_result_cleanup(&result);
}

TEST_F(AskUserToolTest, InvalidFallbackParametersNeverOpenPrompt)
{
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	const char *invalid[] = {
		R"("recommended_indices":[-1])",
		R"("recommended_indices":[2])",
		R"("recommended_indices":[0.5])",
		R"("recommended_indices":[0,0])",
		R"("recommended_indices":[0,1])",
		R"("recommended_indices":"first")",
		R"("response_policy":"auto")",
		R"("timeout_seconds":0)",
		R"("timeout_seconds":-1)",
		R"("timeout_seconds":1.5)",
		R"("timeout_seconds":86401)",
		R"("selection_mode":"multi","min_choices":2,"recommended_indices":[0])"
	};
	for (const char *parameters : invalid) {
		std::string args = R"({"question":"Pick","choices":["A","B"],)";
		args += parameters;
		args += "}";
		tool_result result{};
		tool_result_init(&result);
		EXPECT_EQ(tool_exec(&tools, "ask_user", args.c_str(), &result), NB_ERR_INVAL)
			<< parameters;
		tool_result_cleanup(&result);
	}
	EXPECT_EQ(state.calls, 0);
}

TEST_F(AskUserToolTest, ResponseCollectionInsertionFailureReturnsAllocationError)
{
	ASSERT_EQ(ask_user_init(&tools, mock_ask_user_cb, &state), 0);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	AskUserJsonHooksReset restore_hooks;

	tool_result_init(&result);
	state.fail_choices_key = true;
	EXPECT_EQ(tool_exec(&tools, "ask_user", "{\"question\":\"q\",\"choices\":[\"A\",\"B\"]}",
			    &result),
		  NB_ERR_NOMEM);
	EXPECT_EQ(state.calls, 1);
}

TEST_F(AskUserToolTest, RecommendationInsertionFailureReturnsAllocationError)
{
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(data, nullptr);
	struct ask_user_options options = {};
	options.recommended_count = 1;
	options.recommended_indices[0] = 0;
	AskUserJsonHooksReset restore_hooks;
	cJSON_Hooks hooks = {ask_user_fail_recommended_key, free};

	cJSON_InitHooks(&hooks);
	EXPECT_EQ(ask_user_options_to_json(data, &options), NB_ERR_NOMEM);
	EXPECT_EQ(cJSON_GetObjectItem(data, "recommended_indices"), nullptr);
}
