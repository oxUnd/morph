#include "runtime_test_support.hpp"
#include <nb/err.h>

extern "C" {
#include "runtime/runtime_internal.h"
#include "runtime/model.h"
#include "sapi/cli/application.h"
#include "sapi/cli/commands/registry.h"
#include "sapi/cli/services/sessions.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/services/command_job.h"
#include "sapi/cli/adapters/runtime/dispatch.h"
#include "sapi/cli/adapters/runtime/video_tasks.h"
#include "sapi/cli/services/model_selection.h"
#include "cJSON.h"
#include "sapi/cli/models/composer.h"
#include <nb/cleanup.h>
#include <nb/file.h>
#include <nb/time.h>
}

#include <cstring>

TEST_F(RuntimeFacadeTest, ModelModeChangesPersistWithoutChangingProviderParameters)
{
	WriteConfig("[memory]\nenabled=false\n[model.text]\n"
		    "extra_body_json='''{\"temperature\":0.25,\"reasoning_effort\":\"high\"}'''\n");
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	options.enable_multi_agent = 1;
	Open(&options);
	int ultra = -1;
	ASSERT_EQ(runtime_model_get_ultra(instance, &ultra), 0);
	EXPECT_EQ(ultra, 0);
	const std::string before = instance->context.llm->extra_body_json;
	ASSERT_EQ(runtime_model_set_ultra(instance, 1), 0);
	ASSERT_EQ(runtime_model_get_ultra(instance, &ultra), 0);
	EXPECT_EQ(ultra, 1);
	EXPECT_EQ(before, instance->context.llm->extra_body_json);
	EXPECT_STREQ(instance->context.config.agents.multi_agent_mode, "proactive");
	nb_buf prompt{};
	ASSERT_EQ((nb_buf_init(&prompt), nb_buf_reserve(&prompt, 1024) ? 0 : NB_ERR_NOMEM), 0);
	ASSERT_EQ(agent_control_prompt(instance->context.agents, "/root", &prompt), 0);
	EXPECT_NE(strstr(nb_buf_cstr(&prompt), "Proactive multi-agent"), nullptr);
	nb_buf_cleanup(&prompt);
	struct config saved{};
	ASSERT_EQ(config_load(nullptr, &saved, config_path.c_str()), 0);
	EXPECT_STREQ(saved.agents.multi_agent_mode, "proactive");
	EXPECT_EQ(before, saved.models.text.extra_body_json);
	ASSERT_EQ(runtime_model_set_ultra(instance, 0), 0);
	ASSERT_EQ(runtime_model_get_ultra(instance, &ultra), 0);
	EXPECT_EQ(ultra, 0);
	ASSERT_EQ(config_load(nullptr, &saved, config_path.c_str()), 0);
	EXPECT_STREQ(saved.agents.multi_agent_mode, "explicit");
	EXPECT_EQ(before, instance->context.llm->extra_body_json);
}

TEST_F(RuntimeFacadeTest, ModelModeFailureAndBusyRuntimePreserveSelection)
{
	WriteConfig("[memory]\nenabled=false\n");
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	options.enable_multi_agent = 1;
	Open(&options);
	nb_mutex_lock(instance->context.execution_lock);
	int rc = runtime_model_set_ultra(instance, 1);
	nb_mutex_unlock(instance->context.execution_lock);
	EXPECT_EQ(rc, NB_ERR_BUSY);
	std::filesystem::remove(config_path);
	std::filesystem::create_directory(config_path);
	EXPECT_LT(runtime_model_set_ultra(instance, 1), 0);
	int ultra = -1;
	ASSERT_EQ(runtime_model_get_ultra(instance, &ultra), 0);
	EXPECT_EQ(ultra, 0);
	EXPECT_STREQ(instance->context.config.agents.multi_agent_mode, "auto");
}

TEST_F(RuntimeFacadeTest, ModelModeLoadsConfiguredUltraWithoutChangingReasoning)
{
	WriteConfig("[memory]\nenabled=false\n[model.text]\n"
		    "extra_body_json='''{\"reasoning\":{\"effort\":\"ultra\"}}'''\n");
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	options.enable_multi_agent = 1;
	Open(&options);
	int ultra = 0;
	ASSERT_EQ(runtime_model_get_ultra(instance, &ultra), 0);
	EXPECT_EQ(ultra, 1);
	ASSERT_EQ(runtime_model_set_ultra(instance, 0), 0);
	ASSERT_EQ(runtime_model_get_ultra(instance, &ultra), 0);
	EXPECT_EQ(ultra, 0);
}

TEST(CliModelTest, ComposerModeAnimationStartsOnFirstVisibleFrameAndEnds)
{
	struct cli_composer_model composer{};
	cli_composer_model_set_ultra(&composer, 0, 0);
	EXPECT_EQ(cli_composer_model_prompt_width(&composer), 2);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 100), -1);
	cli_composer_model_set_ultra(&composer, 1, 1);
	EXPECT_EQ(cli_composer_model_prompt_width(&composer), 2);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 1000), 0);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 1330), 10);
	cli_composer_model_set_ultra(&composer, 1, 1);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 1660), 20);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 1990), 30);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 2023), -1);
	cli_composer_model_set_ultra(&composer, 0, 1);
	EXPECT_EQ(cli_composer_model_prompt_width(&composer), 2);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 2056), -1);
}

TEST(CliModelTest, InitialUltraAndNoColorSelectionDoNotAnimate)
{
	struct cli_composer_model composer{};
	cli_composer_model_set_ultra(&composer, 1, 1);
	EXPECT_EQ(cli_composer_model_prompt_width(&composer), 2);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 1000), -1);
	cli_composer_model_set_ultra(&composer, 0, 0);
	cli_composer_model_set_ultra(&composer, 1, 0);
	EXPECT_EQ(cli_composer_model_animation_frame(&composer, 2000), -1);
}

class CliModelSelectionTest : public RuntimeFacadeTest
{
protected:
	cli_application app{};
	cli_command_job job{};
	std::string last_output;

	void SetUp() override
	{
		RuntimeFacadeTest::SetUp();
		WriteConfig("[memory]\nenabled=false\n[model.text]\nmodel='base-text'\n"
			"api_key='private-parent-key'\nmodels=['fast','normal','default']\n"
			"[model.text.fast]\nprovider='deepseek'\nadapter='deepseek'\n"
			"model='org/chat.v2:preview'\napi_key='private-alternate-key'\n"
			"api_base='http://127.0.0.1:9'\ncontext_limit=64000\n"
			"[model.text.normal]\nmodel='normal-upstream'\n"
			"[model.text.default]\nmodel='default-alias-upstream'\n"
			"[model.image]\nmodels=['fast']\n[model.image.fast]\nmodel='image-selected'\n"
			"[model.video]\nmodels=['fast']\n[model.video.fast]\nmodel='video-selected'\n"
			"[model.audio]\nprovider='volcengine'\nmodels=['fast']\n"
			"[model.audio.fast]\nmodel='audio-selected'\n");
		runtime_options options{};
		options.config_path = config_path.c_str();
		options.create_new_session = 1;
		Open(&options);
		app.runtime = instance;
		app.presentation_mode = CLI_PRESENT_ONCE_PLAIN;
		app.running = 1;
		ASSERT_EQ(cli_command_job_init(&job), NB_OK);
		app.input_job = &job;
		ASSERT_EQ(cli_event_queue_init(&app, cli_dispatch_event), NB_OK);
		ASSERT_EQ(cli_sessions_init(&app), NB_OK);
	}

	void TearDown() override
	{
		cli_sessions_cleanup(&app);
		cli_command_job_cleanup(&job);
		cli_event_queue_cleanup(&app);
		RuntimeFacadeTest::TearDown();
	}

	int Command(const char *input, std::string *captured = nullptr)
	{
		testing::internal::CaptureStdout();
		int result = cli_command_job_start_fn(&job, &app, input,
			[](cli_application *application, const char *command, void *) -> int {
				return cli_command_dispatch(application, command);
			}, nullptr);
		if (!result) {
			int64_t deadline = nb_time_monotonic_ms() + 5000;
			while (!cli_command_job_done(&job) && nb_time_monotonic_ms() < deadline) {
				cli_event_queue_drain(&app);
				cli_sessions_drain(&app);
				nb_time_sleep_ms(1);
			}

			if (!cli_command_job_done(&job)) {
				ADD_FAILURE() << "Model command did not complete on its worker";
				cli_command_job_cancel(&job);
			}

			result = cli_command_job_wait(&job);
		}
		std::string output = testing::internal::GetCapturedStdout();
		last_output = output;
		if (captured)
			*captured = output;

		return result;
	}
};

TEST_F(CliModelSelectionTest, TypedKeysUseCompleteRuntimeConnectionsAndRemainTypeScoped)
{
	ASSERT_EQ(Command("/model text fast"), NB_OK) << last_output;
	ASSERT_EQ(Command("/model image fast"), NB_OK);
	ASSERT_EQ(Command("/model video fast"), NB_OK);
	ASSERT_EQ(Command("/model audio fast"), NB_OK);
	struct cli_model_snapshot snapshot NB_CLEANUP(cli_model_snapshot_cleanup) = {};
	ASSERT_EQ(cli_model_selection_read(&app, &snapshot), NB_OK);
	const cJSON *keys = cJSON_GetObjectItemCaseSensitive(snapshot.data, "model_keys");
	for (const char *type : {"text", "image", "video", "audio"})
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(keys, type)), "fast");

	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(snapshot.data, "model")),
		"org/chat.v2:preview");
	const cJSON *text = cli_model_selection_entry(snapshot.data, "text", "fast");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(text, "provider")), "deepseek");
	const cJSON *cached = cli_sessions_model_snapshot_borrow(&app);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(cached, "context_limit")), 64000);
	std::string output;
	ASSERT_EQ(Command("/model list text", &output), NB_OK);
	EXPECT_NE(output.find("org/chat.v2:preview"), std::string::npos);
	EXPECT_EQ(output.find("private-alternate-key"), std::string::npos);
	EXPECT_EQ(output.find("private-parent-key"), std::string::npos);
	EXPECT_EQ(output.find("127.0.0.1"), std::string::npos);
}

TEST_F(CliModelSelectionTest, InvalidKeysDoNotBecomeRawModelsAndDefaultIsUnambiguous)
{
	ASSERT_EQ(Command("/m text normal"), NB_OK) << last_output;
	EXPECT_EQ(Command("/model text missing"), NB_ERR_NOT_FOUND);
	struct cli_model_snapshot before NB_CLEANUP(cli_model_snapshot_cleanup) = {};
	ASSERT_EQ(cli_model_selection_read(&app, &before), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(before.data, "model")),
		"normal-upstream");
	ASSERT_EQ(Command("/model text default"), NB_OK);
	ASSERT_EQ(Command("/model text --default"), NB_OK);
	struct cli_model_snapshot reset NB_CLEANUP(cli_model_snapshot_cleanup) = {};
	ASSERT_EQ(cli_model_selection_read(&app, &reset), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(reset.data, "model")),
		"base-text");
	EXPECT_EQ(Command("/model vision fast"), NB_ERR_INVAL);
	EXPECT_EQ(Command("/model list vision"), NB_ERR_INVAL);
}

TEST_F(CliModelSelectionTest, RawCompatibilityAndStatusUseTheActualBinding)
{
	ASSERT_EQ(Command("/model text fast"), NB_OK) << last_output;
	ASSERT_EQ(Command("/model raw legacy-upstream"), NB_OK);
	std::string output;
	ASSERT_EQ(Command("/model status", &output), NB_OK);
	EXPECT_NE(output.find("Raw model override | legacy-upstream | deepseek"),
		  std::string::npos);
	EXPECT_EQ(output.find("private-alternate-key"), std::string::npos);
	ASSERT_EQ(Command("/model older-upstream"), NB_OK);
	struct cli_model_snapshot snapshot NB_CLEANUP(cli_model_snapshot_cleanup) = {};
	ASSERT_EQ(cli_model_selection_read(&app, &snapshot), NB_OK);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(snapshot.data, "model")),
		"older-upstream");
}

TEST_F(CliModelSelectionTest, InvalidFirstSelectionDoesNotCreateAConversation)
{
	ASSERT_EQ(cli_sessions_current_id(&app), 0);
	EXPECT_EQ(Command("/model image absent"), NB_ERR_NOT_FOUND);
	EXPECT_EQ(cli_sessions_current_id(&app), 0);
	EXPECT_EQ(Command("/model status"), NB_OK);
	EXPECT_EQ(cli_sessions_current_id(&app), 0);
}

TEST_F(CliModelSelectionTest, LateMetadataForAnotherSessionCannotReplaceTheCurrentFooterBinding)
{
	ASSERT_EQ(Command("/model text fast"), NB_OK) << last_output;
	struct cli_model_snapshot previous NB_CLEANUP(cli_model_snapshot_cleanup) = {};
	ASSERT_EQ(cli_model_selection_read(&app, &previous), NB_OK);
	ASSERT_EQ(cli_sessions_create(&app, "Another conversation", 0, nullptr), NB_OK);
	struct cli_model_snapshot current NB_CLEANUP(cli_model_snapshot_cleanup) = {};
	ASSERT_EQ(cli_model_selection_read(&app, &current), NB_OK);
	ASSERT_NE(previous.session_id, current.session_id);
	ASSERT_EQ(cli_sessions_model_publish(&app, previous.session_id, previous.data), NB_OK);
	const cJSON *cached = cli_sessions_model_snapshot_borrow(&app);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cached, "model")), "base-text");
	ASSERT_EQ(cli_sessions_select(&app, previous.session_id), NB_OK);
	cached = cli_sessions_model_snapshot_borrow(&app);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cached, "model")),
		"org/chat.v2:preview");
}

TEST(CliModelPolicyTest, ReadOnlyQueriesAreAvailableDuringTurnsWithoutMovingWorkToTheOwner)
{
	for (const char *input : {"/model status", "/m status", "/model list", "/m list image"}) {
		const cli_command *command = cli_command_find_input_borrow(input);
		ASSERT_NE(command, nullptr);
		EXPECT_EQ(cli_command_allows_during_turn(command, input), 1);
		EXPECT_EQ(cli_command_runs_on_owner(command, input), 0);
	}

	for (const char *input : {"/model", "/m image", "/model text fast", "/model ultra"}) {
		const cli_command *command = cli_command_find_input_borrow(input);
		ASSERT_NE(command, nullptr);
		EXPECT_EQ(cli_command_allows_during_turn(command, input), 0);
		EXPECT_EQ(cli_command_runs_on_owner(command, input), 0);
	}
}

TEST_F(CliModelSelectionTest, ReturningToDefaultAfterNavigationDoesNotLeakAliasIntoStatus)
{
	ASSERT_EQ(Command("/model text fast"), NB_OK);
	const int64_t first = cli_sessions_current_id(&app);
	ASSERT_EQ(cli_sessions_create(&app, "second", 0, nullptr), NB_OK);
	ASSERT_EQ(cli_sessions_select(&app, first), NB_OK);
	ASSERT_EQ(Command("/model text --default"), NB_OK);
	ASSERT_EQ(Command("/model status"), NB_OK);
	EXPECT_NE(last_output.find("Configured default | base-text"), std::string::npos);
	EXPECT_EQ(last_output.find("Raw model override"), std::string::npos);
}

TEST_F(CliModelSelectionTest, CatalogIncludesReferenceBudgetsAndEditControls)
{
	ASSERT_EQ(Command("/model list video"), NB_OK);
	EXPECT_NE(last_output.find("Reference limits"), std::string::npos);
	EXPECT_NE(last_output.find("Video references"), std::string::npos);
	EXPECT_NE(last_output.find("Ratios"), std::string::npos);
	ASSERT_EQ(Command("/model list image"), NB_OK);
	for (const char *field : {"edit: ", "mask: ", "background: "})
		EXPECT_NE(last_output.find(field), std::string::npos);
}

TEST(CliVideoTasksTest, ListEnforcesScopeAndCannotSubmitOrResume)
{
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	std::string forwarded;
	struct tool_spec video{};
	video.name = "vid_gen";
	video.description = "Record video task queries";
	video.input_schema = R"({"type":"object"})";
	video.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	video.user_data = &forwarded;
	video.exec = [](const char *args, struct tool_result *out, void *data) {
		*static_cast<std::string *>(data) = args;
		return tool_result_success_text_copy(out, "No pending video tasks");
	};
	ASSERT_EQ(tool_register_borrow(&registry, &video), NB_OK);
	ASSERT_EQ(cli_video_tasks_register(&registry, nullptr, nullptr), NB_OK);

	struct tool_runtime_context runtime{};
	runtime.agent_id = "/root";
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	auto query = [&](const char *args) {
		result.runtime = &runtime;
		return tool_exec(&registry, "list_video_tasks", args, &result);
	};
	for (const char *invalid :
	     {R"({"action":"generate"})", R"({"action":"resume"})", R"({"task_id":"unknown"})",
	      R"({"model_key":"bad key"})", R"({"model_key":1})"}) {
		ASSERT_EQ(query(invalid), NB_ERR_INVAL);
		ASSERT_NE(result.text.ptr, nullptr);
		EXPECT_NE(strstr(result.text.ptr, "invalid_arguments"), nullptr);
		EXPECT_NE(strstr(result.text.ptr, "list_video_tasks"), nullptr);
		EXPECT_TRUE(forwarded.empty());
	}

	runtime.agent_id = "/root/child";
	EXPECT_EQ(query("{}"), NB_ERR_NOT_PERMITTED);
	EXPECT_TRUE(forwarded.empty());
	runtime.agent_id = "/root";
	ASSERT_EQ(query(R"({"model_key":"fast"})"), NB_OK);
	EXPECT_EQ(forwarded, R"({"model_key":"fast","action":"list"})");
	ASSERT_EQ(query("{}"), NB_OK);
	EXPECT_EQ(forwarded, R"({"action":"list"})");
	forwarded.clear();
	ASSERT_EQ(tool_disable(&registry, "vid_gen"), NB_OK);
	EXPECT_EQ(query("{}"), NB_ERR_NOT_PERMITTED);
	EXPECT_TRUE(forwarded.empty());
}
