#include <gtest/gtest.h>
#include <stdlib.h>
#include <nb/cleanup.h>
#include "config/config.h"
#include "config/settings.h"
#include <nb/toml.h>
#include <nb/file.h>
#include "errors.h"
#include <cstdio>
#include <clocale>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>

class ConfigTest : public ::testing::Test {
protected:
	char config_path[256];
	void SetUp() override {
		snprintf(config_path, sizeof(config_path), "/tmp/ma_test_config_%d.toml", getpid());
	}
	void TearDown() override {
		std::remove(config_path);
	}
};

TEST_F(ConfigTest, ExtensionPluginSettingsPreserveTypesAndIndependentConfigCopies)
{
	const char *text = "[ext.plugins.'example.name']\nenabled=false\n"
		"[ext.plugins.'example.name'.config]\nlabel='中文'\n"
		"large=9223372036854775807\nratio=1.0\nactive=true\n"
		"date=2026-12-09T12:13:14.123456789+08:00\n"
		"array=[{name='first'}, {name='second'}]\n"
		"[ext.plugins.'example.name'.config.nested]\n'quoted.key'='value'\n";
	ASSERT_EQ(nb_file_write_all(config_path, text, strlen(text), nullptr), NB_OK);
	auto loaded = std::make_unique<struct config>();
	ASSERT_EQ(config_load(nullptr, loaded.get(), config_path), NB_OK);
	auto copied = std::make_unique<struct config>(*loaded);
	loaded.reset();
	std::remove(config_path);
	nb_toml *source NB_CLEANUP(nb_toml_cleanup) = nb_toml_parse(nb_str_from_cstr(text), nullptr);
	nb_toml *saved NB_CLEANUP(nb_toml_cleanup) =
		nb_toml_parse(nb_str_from_cstr(copied->ext.plugins_toml), nullptr);
	ASSERT_NE(source, nullptr);
	ASSERT_NE(saved, nullptr);
	const auto *expected = nb_toml_table_get_cstr(
		nb_toml_table_get_cstr(nb_toml_root(source), "ext"), "plugins");
	EXPECT_TRUE(nb_toml_value_equal(expected,
		nb_toml_table_get_cstr(nb_toml_root(saved), "plugins")));
}

TEST_F(ConfigTest, ExtensionPluginValidationChecksStructureAndLeavesBusinessKeysToPlugins)
{
	struct config_validation_error error{};
	int warnings = 0;
	EXPECT_EQ(config_validate_text_with_warnings(
		"[ext.plugins.translate.config]\nenabled='business-value'\n"
		"anything={nested=[1, true, 'value']}\n", &error,
		[](const struct config_validation_error *, void *opaque) {
			++*static_cast<int *>(opaque);
		}, &warnings), NB_OK);
	EXPECT_EQ(warnings, 0);
	for (const char *text : {
		"[ext]\nplugins=[]\n", "[ext.plugins]\ntranslate=1\n",
		"[ext.plugins.translate]\nenabled='yes'\n",
		"[ext.plugins.translate]\nconfig=[]\n", "[ext.plugins.'']\nenabled=true\n"}) {
		SCOPED_TRACE(text);
		EXPECT_EQ(config_validate_text(text, &error), MORPH_ERR_CONFIG);
		EXPECT_NE(std::string(error.path).find("ext.plugins"), std::string::npos);
	}

	std::string oversized = "[ext.plugins.translate.config]\nvalue='" +
		std::string(CONFIG_EXT_PLUGINS_TOML_MAX, 'x') + "'\n";
	EXPECT_EQ(config_validate_text(oversized.c_str(), &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_LIMIT);
}

TEST(ConfigSettingsTest, JsonPreservesIntegerTokensEscapesStringsAndConvertsDates)
{
	nb_toml *document NB_CLEANUP(nb_toml_cleanup) = nb_toml_parse(nb_str_from_cstr(
		"large=9223372036854775807\nsmall=-9223372036854775808\n"
		"text=\"line\\n\\\"quote\\\"\\u007f\"\n"
		"date=2026-12-09\narray=[true,{ratio=1.25}]\n"), nullptr);
	ASSERT_NE(document, nullptr);
	nb_buf serialized NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(config_settings_json_append(&serialized, nb_toml_root(document)), NB_OK);
	std::string json = nb_buf_cstr(&serialized);
	EXPECT_NE(json.find("9223372036854775807"), std::string::npos);
	EXPECT_NE(json.find("-9223372036854775808"), std::string::npos);
	EXPECT_NE(json.find("\"date\":\"2026-12-09\""), std::string::npos);
	EXPECT_NE(json.find("line\\u000a\\\"quote\\\"\\u007f"), std::string::npos);
}

TEST(ConfigSettingsTest, FloatsRoundTripWithTheUsersNumericLocale)
{
	nb_toml *source NB_CLEANUP(nb_toml_cleanup) = nb_toml_parse(
		nb_str_from_cstr("ratio=1.25\n"), nullptr);
	ASSERT_NE(source, nullptr);
	struct LocaleRestore {
		std::string name;
		~LocaleRestore() { std::setlocale(LC_NUMERIC, name.c_str()); }
	} restore{std::setlocale(LC_NUMERIC, nullptr)};
	for (const char *name : {"fr_FR.UTF-8", "de_DE.UTF-8", "C"}) {
		if (std::setlocale(LC_NUMERIC, name))
			break;
	}

	nb_buf serialized NB_CLEANUP(nb_buf_destroy) = {};
	const auto *value = nb_toml_table_get_cstr(nb_toml_root(source), "ratio");
	ASSERT_EQ(config_settings_json_append(&serialized, value), NB_OK);
	EXPECT_EQ(std::string(nb_buf_cstr(&serialized)).find(','), std::string::npos);
	nb_buf toml NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_TRUE(nb_buf_append_cstr(&toml, "ratio="));
	ASSERT_EQ(config_settings_append(&toml, value, nullptr), NB_OK);
	nb_toml *round_trip NB_CLEANUP(nb_toml_cleanup) = nb_toml_parse(nb_buf_str(&toml), nullptr);
	ASSERT_NE(round_trip, nullptr);
	EXPECT_DOUBLE_EQ(nb_toml_float(nb_toml_table_get_cstr(nb_toml_root(round_trip), "ratio")), 1.25);
}

TEST_F(ConfigTest, DefaultValues) {
	struct config cfg;
	config_set_defaults(NULL, &cfg);
	EXPECT_STREQ(cfg.general.default_session, "default");
	EXPECT_STREQ(cfg.general.log_level, "info");
	EXPECT_STREQ(cfg.models.text.provider, "openai");
	EXPECT_STREQ(cfg.models.text.model, "gpt-4o");
	EXPECT_EQ(cfg.models.text.context_limit, 128000);
	EXPECT_STREQ(cfg.models.vision.model, "");
	EXPECT_EQ(cfg.models.vision.timeout_seconds, 300);
	EXPECT_EQ(cfg.models.text.timeout_seconds, 300);
	EXPECT_EQ(cfg.models.image.timeout_seconds, 0);
	EXPECT_EQ(cfg.models.image.connect_timeout_seconds, 30);
	EXPECT_EQ(cfg.models.image.idle_timeout_seconds, 300);
	EXPECT_STREQ(cfg.models.video.provider, "volcengine");
	EXPECT_STREQ(cfg.models.video.adapter, "");
	EXPECT_STREQ(cfg.models.video.model, "doubao-seedance-2-0-260128");
	EXPECT_EQ(cfg.models.video.poll_interval_seconds, 5);
	EXPECT_EQ(cfg.models.video.poll_timeout_seconds, 0);
	EXPECT_EQ(cfg.models.video.poll_idle_timeout_seconds, 180);
	EXPECT_EQ(cfg.models.text.retry_count, 3);
	EXPECT_EQ(cfg.models.vision.retry_count, 3);
	EXPECT_EQ(cfg.react.max_iterations, 2048);
	EXPECT_EQ(cfg.agents.task_timeout_seconds, 600);
	EXPECT_EQ(cfg.agents.finalize_wait_seconds, 60);
	EXPECT_EQ(cfg.agents.finalize_grace_seconds, 30);
	EXPECT_EQ(cfg.react.tool_timeout_seconds, 300);
	EXPECT_EQ(cfg.react.tool_max_retries, 3);
	EXPECT_EQ(cfg.react.guardrail_max_retries, 2);
	EXPECT_EQ(cfg.react.guardrail_max_empty_rounds, 3);
	EXPECT_EQ(cfg.react.disabled_tools_count, 0);
	EXPECT_STREQ(cfg.exec.shell, "/bin/bash");
	EXPECT_EQ(cfg.exec.default_timeout_ms, 120000);
	EXPECT_EQ(cfg.exec.yield_time_ms, 10000);
	EXPECT_EQ(cfg.exec.max_wait_ms, 600000);
	EXPECT_EQ(cfg.exec.max_inline_output, 32768);
	EXPECT_EQ(cfg.exec.max_session_output, 1048576);
	EXPECT_EQ(cfg.exec.kill_grace_ms, 500);
	EXPECT_EQ(cfg.exec.network, 0);
	EXPECT_EQ(cfg.exec.allow_host_execution, 0);
	EXPECT_EQ(cfg.react.request_permissions_enabled, 1);
	EXPECT_STREQ(cfg.react.permission_active_profile, "");
	EXPECT_EQ(cfg.react.permission_profile_count, 0);
	EXPECT_DOUBLE_EQ(cfg.context.summarize_threshold_ratio, 0.8);
	EXPECT_DOUBLE_EQ(cfg.context.compress_target_ratio, 0.5);
	EXPECT_EQ(cfg.context.in_turn_compaction, 1);
	EXPECT_EQ(cfg.context.protocol_reserve_tokens, 4096);
	EXPECT_EQ(cfg.context.project_doc_max_bytes, 32768);
	EXPECT_EQ(cfg.context.keep_recent_rounds, 6);
	EXPECT_EQ(cfg.context.tool_result_max_tokens, 8000);
	EXPECT_EQ(cfg.context.compaction_user_message_tokens, 20000);
	EXPECT_EQ(cfg.context.compaction_summary_max_tokens, 6000);
	EXPECT_STREQ(cfg.context.compaction_prompt_file, "");
	EXPECT_EQ(cfg.context.compaction_warning_count, 3);
	EXPECT_EQ(cfg.credits.daily_limit, -1);
	EXPECT_STREQ(cfg.credits.currency, "USD");
	EXPECT_DOUBLE_EQ(cfg.credits.cost_to_credit_coef, 1000.0);
	EXPECT_EQ(cfg.credits.price_count, 0);
	EXPECT_EQ(cfg.sync.enabled, 0);
	EXPECT_EQ(cfg.sync.interval_seconds, 300);
	EXPECT_EQ(cfg.sync.retention_days, 30);
	ASSERT_EQ(cfg.sync.include_count, 8);
	EXPECT_STREQ(cfg.sync.include[0], "config.toml");
	EXPECT_STREQ(cfg.sync.include[1], "data.db");
	EXPECT_STREQ(cfg.sync.include[6], "ui-history.db");
	EXPECT_STREQ(cfg.prompt.mode, "append");
	EXPECT_FALSE(cfg.agents.rollout_budget.enabled);
	EXPECT_EQ(cfg.agents.rollout_budget.limit_tokens, 0);
	EXPECT_EQ(cfg.agents.rollout_budget.reminder_count, 0);
	EXPECT_DOUBLE_EQ(cfg.agents.rollout_budget.prefill_token_weight, 1.0);
	EXPECT_DOUBLE_EQ(cfg.agents.rollout_budget.sampling_token_weight, 1.0);
}

TEST_F(ConfigTest, RolloutBudgetRequiresExplicitOptInAndAcceptsFractionalAndZeroWeights)
{
	const char *text = "[features.rollout_budget]\nenabled=true\nlimit_tokens=1000\n"
		"reminder_at_remaining_tokens=[500,100]\nprefill_token_weight=0.25\n"
		"sampling_token_weight=0\n";
	ASSERT_EQ(nb_file_write_all(config_path, text, strlen(text), NULL), 0);
	struct config cfg;
	ASSERT_EQ(config_load(nullptr, &cfg, config_path), 0);
	EXPECT_TRUE(cfg.agents.rollout_budget.enabled);
	EXPECT_EQ(cfg.agents.rollout_budget.limit_tokens, 1000);
	EXPECT_EQ(cfg.agents.rollout_budget.reminder_count, 2);
	EXPECT_EQ(cfg.agents.rollout_budget.reminder_at_remaining_tokens[0], 500);
	EXPECT_EQ(cfg.agents.rollout_budget.reminder_at_remaining_tokens[1], 100);
	EXPECT_DOUBLE_EQ(cfg.agents.rollout_budget.prefill_token_weight, 0.25);
	EXPECT_DOUBLE_EQ(cfg.agents.rollout_budget.sampling_token_weight, 0.0);
}

TEST_F(ConfigTest, LegacyAgentBudgetKeysDoNotEnableLimits)
{
	const char *text = "[agents]\nmax_total_tokens=500000\nbudget_input_weight=2\n"
		"budget_output_weight=4\nbudget_warning_percent=70\n"
		"budget_primary_reserve_percent=20\nbudget_enforcement=\"hard\"\n";
	ASSERT_EQ(nb_file_write_all(config_path, text, strlen(text), NULL), 0);
	struct config cfg;
	ASSERT_EQ(config_load(nullptr, &cfg, config_path), 0);
	EXPECT_FALSE(cfg.agents.rollout_budget.enabled);
	EXPECT_EQ(cfg.agents.rollout_budget.limit_tokens, 0);
	EXPECT_DOUBLE_EQ(cfg.agents.rollout_budget.prefill_token_weight, 1.0);
	EXPECT_DOUBLE_EQ(cfg.agents.rollout_budget.sampling_token_weight, 1.0);
}

TEST_F(ConfigTest, RolloutBudgetValidatesRequiredFieldsAndThresholds)
{
	for (const char *fields : {
		"enabled=true\n",
		"enabled=true\nlimit_tokens=100\n",
		"enabled=true\nreminder_at_remaining_tokens=[]\n",
		"enabled=true\nlimit_tokens=0\nreminder_at_remaining_tokens=[]\n",
		"limit_tokens=100\nreminder_at_remaining_tokens=[0]\n",
		"limit_tokens=100\nreminder_at_remaining_tokens=[-1]\n",
		"limit_tokens=100\nreminder_at_remaining_tokens=[100]\n",
		"limit_tokens=100\nreminder_at_remaining_tokens=[50.0]\n",
		"prefill_token_weight=-1\n",
		"sampling_token_weight=nan\n",
		"prefill_token_weight=inf\n"}) {
		SCOPED_TRACE(fields);
		std::string text = std::string("[features.rollout_budget]\n") + fields;
		struct config_validation_error error{};
		EXPECT_EQ(config_validate_text(text.c_str(), &error), MORPH_ERR_CONFIG);
	}
	for (const char *fields : {
		"enabled=false\n",
		"limit_tokens=100\nreminder_at_remaining_tokens=[50]\n",
		"enabled=true\nlimit_tokens=100\nreminder_at_remaining_tokens=[]\n"}) {
		std::string text = std::string("[features.rollout_budget]\n") + fields;
		ASSERT_EQ(nb_file_write_all(config_path, text.c_str(), text.size(), NULL), 0);
		struct config cfg;
		ASSERT_EQ(config_load(nullptr, &cfg, config_path), 0);
		EXPECT_EQ(cfg.agents.rollout_budget.enabled, strstr(fields, "enabled=true") != nullptr);
	}
}

TEST_F(ConfigTest, MultiAgentConfiguration)
{
	const char *toml = "[agents]\nenabled=true\nmax_threads=4\nmax_depth=3\n"
		"task_timeout_seconds=120\nfinalize_wait_seconds=10\nfinalize_grace_seconds=0\n"
		"multi_agent_mode=\"proactive\"\n";
	ASSERT_EQ(nb_file_write_all(config_path, toml, strlen(toml), NULL), 0);
	struct config cfg;
	ASSERT_EQ(config_load(NULL, &cfg, config_path), 0);
	EXPECT_EQ(cfg.agents.enabled, 1);
	EXPECT_EQ(cfg.agents.max_threads, 4);
	EXPECT_EQ(cfg.agents.max_depth, 3);
	EXPECT_EQ(cfg.agents.task_timeout_seconds, 120);
	EXPECT_EQ(cfg.agents.finalize_wait_seconds, 10);
	EXPECT_EQ(cfg.agents.finalize_grace_seconds, 0);
	EXPECT_STREQ(cfg.agents.multi_agent_mode, "proactive");
}

TEST_F(ConfigTest, AgentConvergenceLimitsRejectInvalidValues)
{
	for (const char *field : {"task_timeout_seconds=-1", "task_timeout_seconds=86401",
				  "finalize_wait_seconds=-1", "finalize_wait_seconds=3601",
				  "finalize_grace_seconds=-1", "finalize_grace_seconds=3601"}) {
		std::string text = std::string("[agents]\n") + field + "\n";
		ASSERT_EQ(nb_file_write_all(config_path, text.c_str(), text.size(), NULL), 0);
		auto cfg = std::make_unique<struct config>();
		EXPECT_NE(config_load(nullptr, cfg.get(), config_path), 0) << field;
	}
	const char *disabled = "[agents]\ntask_timeout_seconds=0\nfinalize_wait_seconds=0\n"
		"finalize_grace_seconds=0\n";
	ASSERT_EQ(nb_file_write_all(config_path, disabled, strlen(disabled), NULL), 0);
	auto cfg = std::make_unique<struct config>();
	ASSERT_EQ(config_load(nullptr, cfg.get(), config_path), 0);
	EXPECT_EQ(cfg->agents.task_timeout_seconds, 0);
	EXPECT_EQ(cfg->agents.finalize_wait_seconds, 0);
	EXPECT_EQ(cfg->agents.finalize_grace_seconds, 0);
}

TEST_F(ConfigTest, PromptRejectsUnknownModes)
{
	for (const char *toml : {
	     "[prompt]\nmode = \"replcae\"\n",
	     "[[agent.sub_agents]]\nname = \"child\"\nsystem_prompt_mode = \"off\"\n"}) {
		ASSERT_EQ(nb_file_write_all(config_path, toml, strlen(toml), NULL), 0);
		struct config cfg;
		EXPECT_NE(config_load(NULL, &cfg, config_path), 0);
	}
}

TEST_F(ConfigTest, MigratesLegacyDefaultSyncIncludes) {
	const char *toml = R"(
[sync]
include = ["config.toml", "data.db", "skills", "tools", "exts", "output"]
)";
	nb_file_write_all(config_path, toml, strlen(toml), NULL);

	struct config cfg;
	ASSERT_EQ(config_load(NULL, &cfg, config_path), 0);
	ASSERT_EQ(cfg.sync.include_count, 8);
	EXPECT_STREQ(cfg.sync.include[6], "ui-history.db");
}

TEST_F(ConfigTest, EmptyDisabledToolsLeavesAllToolsEnabled) {
	const char *toml = R"(
[react]
disabled_tools = []
)";
	nb_file_write_all(config_path, toml, strlen(toml), NULL);

	struct config cfg;
	ASSERT_EQ(config_load(NULL, &cfg, config_path), 0);
	EXPECT_EQ(cfg.react.disabled_tools_count, 0);
	EXPECT_STREQ(cfg.react.disabled_tools[0], "");
}

TEST_F(ConfigTest, LoadFromFile) {
	const char *toml = R"(
[general]
default_session = "my_session"
log_level = "debug"

[model.text]
provider = "deepseek"
model = "deepseek-chat"
context_limit = 200000
retry_count = 7
extra_body_json = '''{"reasoning_effort":"high","chat_template_kwargs":{"enable_thinking":true}}'''

[model.vision]
provider = "openai"
model = "gpt-4o"
api_base = "https://api.openai.com/v1"
api_key_env = "OPENAI_API_KEY"
max_tokens = 2048
retry_count = 10

[model.image]
provider = "openai"
adapter = "openai-images"
model = "gpt-image-2"
connect_timeout_seconds = 13
idle_timeout_seconds = 49
timeout_seconds = 87

[model.video]
provider = "volcengine"
adapter = "volcengine-videos"
model = "doubao-seedance-2-0-fast-260128"

[exec]
shell = "/bin/zsh"
default_timeout_ms = 0
yield_time_ms = 2500
max_wait_ms = 1200000
max_inline_output = 16384
max_session_output = 524288
kill_grace_ms = 750
network = true
allow_host_execution = true

[react]
max_iterations = 5
tool_timeout_seconds = 45

[react.permissions]
active_profile = "developer"
request_tool_enabled = false

[[react.permission_profiles]]
name = "developer"
workspace_roots = ["/tmp"]
write_paths = ["/tmp"]
delete_paths = ["/tmp"]

[context]
keep_recent_rounds = 10
tool_result_max_tokens = 4096
compaction_user_message_tokens = 12000
compaction_summary_max_tokens = 3000
compaction_prompt_file = "/tmp/compact-prompt.md"
compaction_warning_count = 5

[sync]
enabled = true
dir = "/tmp/morph-sync"
interval_seconds = 60
retention_days = 14
include = ["config.toml", "output"]
)";
	nb_file_write_all(config_path, toml, strlen(toml), nullptr);

	struct config cfg;
	int rc = config_load(NULL, &cfg, config_path);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(cfg.general.default_session, "my_session");
	EXPECT_STREQ(cfg.general.log_level, "debug");
	EXPECT_STREQ(cfg.models.text.provider, "deepseek");
	EXPECT_STREQ(cfg.models.text.model, "deepseek-chat");
	EXPECT_EQ(cfg.models.text.context_limit, 200000);
	EXPECT_EQ(cfg.models.text.retry_count, 7);
	EXPECT_STREQ(cfg.models.text.extra_body_json,
		     "{\"reasoning_effort\":\"high\",\"chat_template_kwargs\":"
		     "{\"enable_thinking\":true}}");
	EXPECT_STREQ(cfg.models.vision.provider, "openai");
	EXPECT_STREQ(cfg.models.vision.model, "gpt-4o");
	EXPECT_EQ(cfg.models.vision.max_tokens, 2048);
	EXPECT_EQ(cfg.models.vision.retry_count, 10);
	EXPECT_STREQ(cfg.models.image.provider, "openai");
	EXPECT_STREQ(cfg.models.image.adapter, "openai-images");
	EXPECT_STREQ(cfg.models.image.model, "gpt-image-2");
	EXPECT_EQ(cfg.models.image.connect_timeout_seconds, 13);
	EXPECT_EQ(cfg.models.image.idle_timeout_seconds, 49);
	EXPECT_EQ(cfg.models.image.timeout_seconds, 87);
	EXPECT_STREQ(cfg.models.video.adapter, "volcengine-videos");
	EXPECT_STREQ(cfg.models.video.model,
		     "doubao-seedance-2-0-fast-260128");
	EXPECT_EQ(cfg.react.max_iterations, 5);
	EXPECT_EQ(cfg.react.tool_timeout_seconds, 45);
	EXPECT_STREQ(cfg.exec.shell, "/bin/zsh");
	EXPECT_EQ(cfg.exec.default_timeout_ms, 0);
	EXPECT_EQ(cfg.exec.yield_time_ms, 2500);
	EXPECT_EQ(cfg.exec.max_wait_ms, 1200000);
	EXPECT_EQ(cfg.exec.max_inline_output, 16384);
	EXPECT_EQ(cfg.exec.max_session_output, 524288);
	EXPECT_EQ(cfg.exec.kill_grace_ms, 750);
	EXPECT_EQ(cfg.exec.network, 1);
	EXPECT_EQ(cfg.exec.allow_host_execution, 1);
	EXPECT_EQ(cfg.react.request_permissions_enabled, 0);
	EXPECT_STREQ(cfg.react.permission_active_profile, "developer");
	ASSERT_EQ(cfg.react.permission_profile_count, 1);
	EXPECT_STREQ(cfg.react.permission_profiles[0].name, "developer");
	ASSERT_EQ(cfg.react.permission_profiles[0].workspace_roots_count, 1);
	EXPECT_STREQ(cfg.react.permission_profiles[0].workspace_roots[0],
		     "/tmp");
	ASSERT_EQ(cfg.react.permission_profiles[0].write_paths_count, 1);
	EXPECT_STREQ(cfg.react.permission_profiles[0].write_paths[0],
		     "/tmp");
	ASSERT_EQ(cfg.react.permission_profiles[0].delete_paths_count, 1);
	EXPECT_EQ(cfg.context.keep_recent_rounds, 10);
	EXPECT_EQ(cfg.context.tool_result_max_tokens, 4096);
	EXPECT_EQ(cfg.context.compaction_user_message_tokens, 12000);
	EXPECT_EQ(cfg.context.compaction_summary_max_tokens, 3000);
	EXPECT_STREQ(cfg.context.compaction_prompt_file,
		     "/tmp/compact-prompt.md");
	EXPECT_EQ(cfg.context.compaction_warning_count, 5);
	EXPECT_EQ(cfg.sync.enabled, 1);
	EXPECT_STREQ(cfg.sync.dir, "/tmp/morph-sync");
	EXPECT_EQ(cfg.sync.interval_seconds, 60);
	EXPECT_EQ(cfg.sync.retention_days, 14);
	ASSERT_EQ(cfg.sync.include_count, 2);
	EXPECT_STREQ(cfg.sync.include[1], "output");
}

TEST_F(ConfigTest, LoadNonexistent) {
	struct config cfg;
	int rc = config_load(NULL, &cfg, "/tmp/nonexistent_config_xyz.toml");
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(cfg.general.default_session, "default");
}

TEST_F(ConfigTest, LoadCreditsConfig) {
	const char *toml = R"(
[credits]
daily_limit = 100
currency = "CNY"
cost_to_credit_coef = 7.5
input_token_credit_coef = 0.01
output_token_credit_coef = 0.02
image_unit_credit_coef = 3.0
video_second_credit_coef = 4.0

[[credits.prices]]
provider = "openai"
model = "gpt-test"
kind = "model_text"
input_per_million = 2.0
cached_input_per_million = 0.0
output_per_million = 10.0
)";
	nb_file_write_all(config_path, toml, strlen(toml), NULL);

	struct config cfg;
	int rc = config_load(NULL, &cfg, config_path);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(cfg.credits.daily_limit, 100);
	EXPECT_STREQ(cfg.credits.currency, "CNY");
	EXPECT_DOUBLE_EQ(cfg.credits.cost_to_credit_coef, 7.5);
	EXPECT_DOUBLE_EQ(cfg.credits.input_token_credit_coef, 0.01);
	EXPECT_DOUBLE_EQ(cfg.credits.output_token_credit_coef, 0.02);
	EXPECT_DOUBLE_EQ(cfg.credits.image_unit_credit_coef, 3.0);
	EXPECT_DOUBLE_EQ(cfg.credits.video_second_credit_coef, 4.0);
	ASSERT_EQ(cfg.credits.price_count, 1);
	EXPECT_STREQ(cfg.credits.prices[0].provider, "openai");
	EXPECT_STREQ(cfg.credits.prices[0].model, "gpt-test");
	EXPECT_STREQ(cfg.credits.prices[0].kind, "model_text");
	EXPECT_DOUBLE_EQ(cfg.credits.prices[0].input_per_million, 2.0);
	EXPECT_DOUBLE_EQ(cfg.credits.prices[0].cached_input_per_million, 0.0);
	EXPECT_EQ(cfg.credits.prices[0].cached_input_price_configured, 1);
	EXPECT_DOUBLE_EQ(cfg.credits.prices[0].output_per_million, 10.0);
}

TEST_F(ConfigTest, LoadNull) {
	struct config cfg;
	int rc = config_load(NULL, &cfg, nullptr);
	EXPECT_NE(rc, 0);
}

TEST_F(ConfigTest, PrintConfig) {
	struct config cfg;
	config_set_defaults(NULL, &cfg);
	EXPECT_NO_FATAL_FAILURE(config_print(&cfg));
}

TEST_F(ConfigTest, PrintNull) {
	EXPECT_NO_FATAL_FAILURE(config_print(nullptr));
}

TEST_F(ConfigTest, PartialConfig) {
	const char *toml = R"(
[general]
default_session = "partial_test"

[react]
max_iterations = 20
)";
	nb_file_write_all(config_path, toml, strlen(toml), NULL);

	struct config cfg;
	int rc = config_load(NULL, &cfg, config_path);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(cfg.general.default_session, "partial_test");
	EXPECT_EQ(cfg.react.max_iterations, 20);
	EXPECT_STREQ(cfg.models.text.model, "gpt-4o");
}

TEST_F(ConfigTest, CommentLines) {
	const char *toml = R"(
# this is a comment
[general]
# another comment
default_session = "comment_test"
)";
	nb_file_write_all(config_path, toml, strlen(toml), NULL);

	struct config cfg;
	int rc = config_load(NULL, &cfg, config_path);
	EXPECT_EQ(rc, 0);
	EXPECT_STREQ(cfg.general.default_session, "comment_test");
}

TEST_F(ConfigTest, McpServerAutoConnect) {
	const char *toml = R"(
[[mcp.servers]]
name = "auto-srv"
transport = "stdio"
command = "npx"
args = ["-y", "some-server"]
auto_connect = true
connect_timeout = 30

[[mcp.servers]]
name = "lazy-srv"
transport = "stdio"
command = "npx"
args = ["-y", "other-server"]
)";
	nb_file_write_all(config_path, toml, strlen(toml), NULL);

	struct config cfg;
	int rc = config_load(NULL, &cfg, config_path);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(cfg.mcp.server_count, 2);
	EXPECT_EQ(cfg.mcp.servers[0].auto_connect, 1);
	EXPECT_EQ(cfg.mcp.servers[0].connect_timeout, 30);
	EXPECT_EQ(cfg.mcp.servers[1].auto_connect, 0);
	EXPECT_EQ(cfg.mcp.servers[1].connect_timeout, 0);
}

TEST_F(ConfigTest, EnvironmentPolicyProtectsCustomCredentialNamesAndModelOptions)
{
	const char *text =
		"[permissions.environment]\ninherit='core'\nfilter_secrets=false\n"
		"exclude=['LC_PRIVATE*']\ninclude_only=['path','lc_*']\n"
		"[database]\nurl_env='DB_LOCATION'\n"
		"[model.text]\napi_key_env='FIRST'\nmodels=['other']\n"
		"[model.text.other]\nmodel='other'\napi_key_env='SECOND'\n"
		"[[mcp.servers]]\nname='remote'\ntransport='http'\n"
		"url='https://example.invalid'\nauth_token_env='REMOTE'\n"
		"[[mcp.servers]]\nname='local'\ntransport='stdio'\n"
		"command='test'\nenv_vars=['LOCAL_TOKEN']\n";
	ASSERT_EQ(nb_file_write_all(config_path, text, strlen(text), nullptr), NB_OK);
	auto cfg = std::make_unique<struct config>();
	ASSERT_EQ(config_load(nullptr, cfg.get(), config_path), NB_OK);
	auto &env = cfg->environment;
	EXPECT_EQ(env.inherit, ENVIRONMENT_CORE);
	EXPECT_FALSE(env.filter_secrets);
	EXPECT_EQ(cfg->mcp.servers[1].env_vars_count, 1);
	EXPECT_STREQ(cfg->mcp.servers[1].env_vars[0], "LOCAL_TOKEN");
	struct environment_request request = {};
	request.policy = &env;
	EXPECT_TRUE(permission_environment_allows(&request, "PATH", "bin"));
	EXPECT_TRUE(permission_environment_allows(&request, "LC_MESSAGES", "C"));
	EXPECT_FALSE(permission_environment_allows(&request, "HOME", "/home"));
	EXPECT_FALSE(permission_environment_allows(&request, "LC_PRIVATE", "no"));
	env.include_only_count = 0;
	EXPECT_FALSE(permission_environment_allows(&request, "CUSTOM", "test"));
	env.inherit = ENVIRONMENT_NONE;
	EXPECT_FALSE(permission_environment_allows(&request, "PATH", "bin"));
	env.inherit = ENVIRONMENT_ALL;
	EXPECT_TRUE(permission_environment_allows(&request, "CUSTOM_TOKEN", "test"));
	for (const char *name : {"DB_LOCATION", "FIRST", "SECOND", "REMOTE", "MORPH_API_KEY"})
		EXPECT_FALSE(permission_environment_allows(&request, name, "test")) << name;
}

TEST(ConfigValidationTest, RejectsMalformedEnvironmentPolicies)
{
	for (const char *field : {"inherit='invalid'", "filter_secrets=5", "exclude=['']",
				"include_only=['K=V']", "exclude=[true]"}) {
		struct config_validation_error error = {};
		std::string text = std::string("[permissions.environment]\n") + field;
		EXPECT_EQ(config_validate_text(text.c_str(), &error), MORPH_ERR_CONFIG) << field;
	}

	for (const char *field : {"env_vars=['*']", "env_vars=['K=V']", "env_vars=['']"}) {
		struct config_validation_error error = {};
		std::string text = "[[mcp.servers]]\nname='t'\ntransport='stdio'\ncommand='t'\n";
		text += field;
		EXPECT_EQ(config_validate_text(text.c_str(), &error), MORPH_ERR_CONFIG) << field;
	}
}

TEST(ConfigValidationTest, ValidatesTextWithoutLoadingRuntime)
{
	struct config_validation_error error = {};

	EXPECT_EQ(config_validate_text("[general]\nlog_level = \"info\"\n", &error), 0);
	EXPECT_EQ(error.line, 0);
	EXPECT_STREQ(error.message, "");
}

TEST(ConfigValidationTest, DynamicToolsRejectRemovedPermissionProfiles)
{
	for (const char *text : {"[dynamic_tools]\nmode='local'\n",
				 "[dynamic_tools]\nmode='server'\n",
				 "[dynamic_tools.local]\nallowed_read_paths=['*']\n",
				 "[dynamic_tools.server]\ndefault_capabilities=[]\n"}) {
		struct config_validation_error error = {};
		EXPECT_EQ(config_validate_text(text, &error), MORPH_ERR_CONFIG);
		EXPECT_EQ(error.code, CONFIG_VALIDATION_VALUE);
		EXPECT_NE(std::string(error.message).find("was removed"), std::string::npos);
		EXPECT_NE(std::string(error.message).find("[permissions]"), std::string::npos);
	}
}

TEST(ConfigValidationTest, ReportsTomlLine)
{
	struct config_validation_error error = {};

	EXPECT_LT(config_validate_text("[general]\nlog_level = \"unterminated\n", &error), 0);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_SYNTAX);
	EXPECT_EQ(error.line, 2);
	EXPECT_NE(std::string(error.message).find("line 2"), std::string::npos);
}

TEST(ConfigValidationTest, RejectsEscapedNulInStringsAndKeys)
{
	for (const char *text :
	     {"[general]\nlog_level = \"info\\u0000hidden\"\n", "\"key\\u0000hidden\" = 1\n",
	      "[future]\nvalues = [\"a\\u0000b\"]\n"}) {
		SCOPED_TRACE(text);
		struct config_validation_error error = {};
		EXPECT_EQ(config_validate_text(text, &error), MORPH_ERR_CONFIG);
		EXPECT_EQ(error.code, CONFIG_VALIDATION_VALUE);
		EXPECT_GT(error.line, 0);
		EXPECT_NE(std::string(error.message).find("NUL"), std::string::npos);
	}
}

struct config_warning_state {
	int count;
	struct config_validation_error last;
};

static void collect_config_warning(
	const struct config_validation_error *warning, void *user_data)
{
	struct config_warning_state *state =
		static_cast<struct config_warning_state *>(user_data);

	state->count++;
	state->last = *warning;
}

TEST(ConfigValidationTest, WarnsAndContinuesForUnknownKeys)
{
	struct config_validation_error error = {};
	struct config_warning_state warnings = {};
	const char *text =
		"[general]\nlog_levle = \"info\"\n"
		"[react]\nmax_iterations = \"ten\"\n";

	EXPECT_EQ(config_validate_text_with_warnings(text, &error,
		collect_config_warning, &warnings), MORPH_ERR_CONFIG);
	EXPECT_EQ(warnings.count, 1);
	EXPECT_EQ(warnings.last.code, CONFIG_VALIDATION_UNKNOWN_KEY);
	EXPECT_STREQ(warnings.last.path, "general.log_levle");
	EXPECT_EQ(error.code, CONFIG_VALIDATION_TYPE);
	EXPECT_STREQ(error.path, "react.max_iterations");
	memset(&error, 0, sizeof(error));
	EXPECT_EQ(config_validate_text(
		"[general]\nlog_levle = \"info\"\n", &error), 0);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_NONE);
}

TEST(ConfigValidationTest, RejectsOutputBudgetsBeyondExplicitContextWindows)
{
	for (const char *name : {"text", "vision"}) {
		struct config_validation_error error = {};
		std::string path = std::string("model.") + name + ".max_tokens";
		std::string text = std::string("[model.") + name + "]\n"
			"context_limit = 128000\nmax_tokens = 131072\n";

		EXPECT_EQ(config_validate_text(text.c_str(), &error), MORPH_ERR_CONFIG);
		EXPECT_EQ(error.code, CONFIG_VALIDATION_CONFLICT);
		EXPECT_EQ(error.path, path);
		EXPECT_NE(std::string(error.message).find("context_limit"), std::string::npos);
	}
}

TEST(ConfigValidationTest, WarnsWithoutRejectingSmallThinkingBudgets)
{
	for (const char *extra : {
	     "{\"thinking\":{\"type\":\"enabled\"}}",
	     "{\"reasoning_effort\":\"high\"}",
	     "{\"reasoning\":{\"effort\":\"high\"}}",
	     "{\"chat_template_kwargs\":{\"enable_thinking\":true}}"}) {
		struct config_validation_error error = {};
		struct config_warning_state warnings = {};
		std::string text = "[model.text]\ncontext_limit = 128000\n"
			"max_tokens = 16384\nextra_body_json = '''" + std::string(extra) + "'''\n";

		EXPECT_EQ(config_validate_text_with_warnings(text.c_str(), &error,
			collect_config_warning, &warnings), 0);
		EXPECT_EQ(error.code, CONFIG_VALIDATION_NONE);
		ASSERT_EQ(warnings.count, 1);
		EXPECT_EQ(warnings.last.code, CONFIG_VALIDATION_BUDGET);
		EXPECT_STREQ(warnings.last.path, "model.text.max_tokens");
		EXPECT_NE(std::string(warnings.last.message).find("reasoning and the answer"),
			std::string::npos);
	}
}

TEST(ConfigValidationTest, TokenBudgetWarningsRespectDisabledThinkingAndHealthyBudgets)
{
	for (const char *text : {
	     "[model.text]\nmax_tokens = 16384\nextra_body_json = "
	     "'''{\"thinking\":{\"type\":\"disabled\"},\"reasoning_effort\":\"high\"}'''\n",
	     "[model.text]\nmax_tokens = 16384\n"
	     "extra_body_json = '''{\"reasoning_effort\":\"none\"}'''\n",
	     "[model.text]\ncontext_limit = 1048576\nmax_tokens = 65536\n"
	     "extra_body_json = '''{\"thinking\":{\"type\":\"enabled\"}}'''\n",
	     "[model.text]\ncontext_limit = 0\nmax_tokens = 131072\n"}) {
		struct config_validation_error error = {};
		struct config_warning_state warnings = {};

		EXPECT_EQ(config_validate_text_with_warnings(text, &error,
			collect_config_warning, &warnings), 0);
		EXPECT_EQ(warnings.count, 0);
	}
}

TEST(ConfigValidationTest, WarnsWhenOutputReservesMostOfTheContext)
{
	struct config_validation_error error = {};
	struct config_warning_state warnings = {};

	EXPECT_EQ(config_validate_text_with_warnings("[model.text]\n"
		"context_limit = 128000\nmax_tokens = 65536\n", &error,
		collect_config_warning, &warnings), 0);
	ASSERT_EQ(warnings.count, 1);
	EXPECT_STREQ(warnings.last.path, "model.text.max_tokens");
	EXPECT_NE(std::string(warnings.last.message).find("earlier compaction"), std::string::npos);
}

TEST(ConfigValidationTest, RejectsWrongTypesAndRanges)
{
	struct config_validation_error error = {};

	EXPECT_EQ(config_validate_text("[react]\nmax_iterations = \"ten\"\n",
		&error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_TYPE);
	EXPECT_EQ(config_validate_text("[model.text]\nretry_count = 11\n",
		&error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_RANGE);
	EXPECT_EQ(config_validate_text(
		"[exec]\nmax_inline_output = 100\n", &error),
		MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_RANGE);
}

TEST(ConfigValidationTest, ValidatesExecOutputLimits)
{
	struct config_validation_error error = {};

	EXPECT_EQ(config_validate_text(
		"[exec]\nmax_inline_output = 65536\n"
		"max_session_output = 32768\n", &error),
		MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_CONFLICT);
	EXPECT_STREQ(error.path, "exec.max_inline_output");
	EXPECT_EQ(config_validate_text(
		"[exec]\nshell = \"\"\n", &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_VALUE);
	EXPECT_STREQ(error.path, "exec.shell");
}

TEST(ConfigValidationTest, ValidatesModelExtraBodyJson)
{
	struct config_validation_error error = {};

	EXPECT_EQ(config_validate_text(
		"[model.text]\n"
		"extra_body_json = '{\"reasoning_effort\":\"high\","
		"\"chat_template_kwargs\":{\"enable_thinking\":true}}'\n",
		&error), 0);
	EXPECT_EQ(config_validate_text(
		"[model.text]\nextra_body_json = '{invalid}'\n", &error),
		MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_VALUE);
	EXPECT_STREQ(error.path, "model.text.extra_body_json");
	EXPECT_EQ(config_validate_text(
		"[model.text]\nextra_body_json = '[1, 2]'\n", &error),
		MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_TYPE);
	for (const char *key : {"model", "messages", "tools", "tool_choice", "stream",
	     "stream_options", "max_tokens", "input", "instructions", "parallel_tool_calls",
	     "max_output_tokens"}) {
		std::string source = "[model.text]\nextra_body_json = '{\"" +
			std::string(key) + "\":false}'\n";
		EXPECT_EQ(config_validate_text(source.c_str(), &error), MORPH_ERR_CONFIG) << key;
		EXPECT_EQ(error.code, CONFIG_VALIDATION_CONFLICT) << key;
		EXPECT_NE(std::string(error.message).find("reserved field '" +
			std::string(key) + "'"), std::string::npos);
	}
}

TEST(ConfigValidationTest, ValidatesRelationsAgainstDefaults)
{
	struct config_validation_error error = {};

	EXPECT_EQ(config_validate_text(
		"[context]\ncompress_target_ratio = 0.9\n", &error),
		MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_CONFLICT);
	EXPECT_STREQ(error.path, "context.compress_target_ratio");
	EXPECT_EQ(config_validate_text(
		"[context]\nsummarize_threshold_ratio = 0.4\n", &error),
		MORPH_ERR_CONFIG);
}

TEST(ConfigValidationTest, ValidatesPermissionProfiles)
{
	struct config_validation_error error = {};
	const char *missing = R"(
[react.permissions]
active_profile = "missing"
)";
	const char *relative = R"(
[react.permissions]
active_profile = "developer"
[[react.permission_profiles]]
name = "developer"
write_paths = ["relative/cache"]
)";
	const char *valid = R"(
[react.permissions]
active_profile = "developer"
[[react.permission_profiles]]
name = "developer"
workspace_roots = ["~/Work"]
write_paths = ["/tmp/cache"]
)";

	EXPECT_EQ(config_validate_text(missing, &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_CONFLICT);
	EXPECT_STREQ(error.path, "react.permissions.active_profile");
	EXPECT_EQ(config_validate_text(relative, &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_VALUE);
	EXPECT_STREQ(error.path,
		     "react.permission_profiles[].write_paths");
	EXPECT_EQ(config_validate_text(valid, &error), 0);
}

TEST_F(ConfigTest, FileValidationReportsMissingActivePermissionDirectory)
{
	struct config_validation_error error = {};
	const char *missing =
		"/tmp/morph_directory_that_must_not_exist_for_config_test";
	std::ofstream file(config_path);

	file << "[react.permissions]\n"
	     << "active_profile = \"developer\"\n"
	     << "[[react.permission_profiles]]\n"
	     << "name = \"developer\"\n"
	     << "write_paths = [\"" << missing << "\"]\n";
	file.close();
	std::remove(missing);

	EXPECT_EQ(config_validate_file(config_path, &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_VALUE);
	EXPECT_STREQ(error.path,
		     "react.permission_profiles[].write_paths");
	EXPECT_NE(std::string(error.message).find(missing), std::string::npos);
	EXPECT_NE(std::string(error.message).find("No such file or directory"),
		  std::string::npos);
}

TEST(ConfigValidationTest, ValidatesMcpRequirements)
{
	struct config_validation_error error = {};
	const char *invalid =
		"[[mcp.servers]]\nname = \"remote\"\ntransport = \"http\"\n";
	const char *valid =
		"[[mcp.servers]]\nname = \"remote\"\ntransport = \"http\"\n"
		"url = \"https://example.test/mcp\"\n"
		"env = { TOKEN = \"secret\" }\n";

	EXPECT_EQ(config_validate_text(invalid, &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_REQUIRED);
	EXPECT_STREQ(error.path, "mcp.servers[].url");
	EXPECT_EQ(config_validate_text(valid, &error), 0);
}

TEST_F(ConfigTest, IgnoresUnknownKeysInExistingFile)
{
	const char *toml = "[general]\nlog_levle = \"info\"\n";
	struct config_validation_error error = {};
	struct config cfg;

	ASSERT_EQ(nb_file_write_all(config_path, toml, strlen(toml), NULL), 0);
	EXPECT_EQ(config_validate_file(config_path, &error), 0);
	EXPECT_EQ(config_load(NULL, &cfg, config_path), 0);
	EXPECT_STREQ(cfg.general.log_level, "info");
}

TEST(ConfigValidationTest, DescribesStableSemanticPaths)
{
	const char *text = R"(
[model.text]
model = "gpt-test"
max_tokens = 42
features = ["vision", "tools"]

[[mcp.servers]]
name = "github"
transport = "http"
url = "https://example.test/mcp"

[[credits.prices]]
provider = "openai"
model = "gpt-test"
kind = "model_text"
input_per_million = 1.25
cached_input_per_million = 0.25
)";
	struct config_validation_error error = {};
	char *json = config_describe_text_copy(text, &error);

	ASSERT_NE(json, nullptr);
	std::string result(json);
	free(json);
	EXPECT_NE(result.find("model.text.model"), std::string::npos);
	EXPECT_NE(result.find("\"path\":\"model.text.max_tokens\",\"kind\":\"int\",\"stable\":true,\"value\":42"), std::string::npos)
		<< result;
	EXPECT_NE(result.find("model.text.features"), std::string::npos);
	EXPECT_NE(result.find("mcp.servers[name=github].url"), std::string::npos);
	EXPECT_NE(result.find("credits.prices[provider=openai,model=gpt-test,kind=model_text].input_per_million"), std::string::npos);
	EXPECT_NE(result.find("credits.prices[provider=openai,model=gpt-test,kind=model_text].cached_input_per_million"), std::string::npos);
	EXPECT_NE(result.find("\"stable\":true"), std::string::npos);
}

TEST(ConfigValidationTest, DescriptionsKeepLongKeysAndArrayIdentitiesComplete)
{
	std::string key(2048, 'k');
	std::string name(2048, 's');
	std::string text = "[custom]\n\"" + key +
			   "\" = 1\n"
			   "[[mcp.servers]]\nname = \"" +
			   name + "\"\nurl = \"https://example.test\"\n";
	struct config_validation_error error = {};
	char *json NB_CLEANUP(nb_charp_cleanup) = config_describe_text_copy(text.c_str(), &error);
	ASSERT_NE(json, nullptr) << error.message;
	std::string result(json);
	EXPECT_NE(result.find("custom." + key), std::string::npos);
	EXPECT_NE(result.find("mcp.servers[name=" + name + "].url"), std::string::npos);
}

TEST(ConfigValidationTest, ReportsUnstableUnknownArrayTables)
{
	const char *text = "[[custom.items]]\nvalue = 1\n";
	struct config_validation_error error = {};
	char *json = config_describe_text_copy(text, &error);

	ASSERT_NE(json, nullptr);
	std::string result(json);
	free(json);
	EXPECT_NE(result.find("custom.items[index=0].value"), std::string::npos);
	EXPECT_NE(result.find("\"stable\":false"), std::string::npos);
}

TEST_F(ConfigTest, McpProtocolVersionIsLoadedAndValidated)
{
	const char *toml = "[[mcp.servers]]\nname = \"pinned\"\ntransport = \"stdio\"\n"
		"command = \"server\"\nprotocol_version = \"2026-07-28\"\n";
	ASSERT_EQ(nb_file_write_all(config_path, toml, strlen(toml), NULL), 0);
	struct config cfg;
	ASSERT_EQ(config_load(NULL, &cfg, config_path), 0);
	EXPECT_STREQ(cfg.mcp.servers[0].protocol_version, "2026-07-28");
	struct config_validation_error error = {};
	EXPECT_LT(config_validate_text("[[mcp.servers]]\nname = \"bad\"\ntransport = \"stdio\"\n"
		"command = \"server\"\nprotocol_version = \"2099-01-01\"\n", &error), 0);
}

TEST(ConfigValidationTest, ProcessMaximumWaitRequiresPositiveInteger)
{
	struct config_validation_error error = {};
	for (const char *value : {"0", "-1", "1.5", "\"600000\"", "2147483648"}) {
		std::string text = "[exec]\nmax_wait_ms = " + std::string(value) + "\n";
		EXPECT_EQ(config_validate_text(text.c_str(), &error), MORPH_ERR_CONFIG);
		EXPECT_STREQ(error.path, "exec.max_wait_ms");
	}
	EXPECT_EQ(config_validate_text("[exec]\nmax_wait_ms = 600000\n", &error), 0);
	EXPECT_EQ(config_validate_text("[exec]\nmax_wait_ms = 1200000\n", &error), 0);
}

TEST_F(ConfigTest, PlainMemoryKeysOverrideCompatibleOlderKeys)
{
	const char *older = "[memory]\nhot_path_enabled=false\ncold_path_enabled=false\n"
			    "llm_extract_enabled=false\nmax_episodes=2\nmax_procedures=3\n"
			    "max_context_chars=700\n";
	ASSERT_EQ(nb_file_write_all(config_path, older, strlen(older), NULL), 0);
	struct config cfg;
	ASSERT_EQ(config_load(NULL, &cfg, config_path), 0);
	EXPECT_EQ(cfg.memory.capture_input_enabled, 0);
	EXPECT_EQ(cfg.memory.save_tasks_enabled, 0);
	EXPECT_EQ(cfg.memory.learn_from_chats_enabled, 0);
	EXPECT_EQ(cfg.memory.max_past_tasks, 2);
	EXPECT_EQ(cfg.memory.max_tips, 3);
	EXPECT_EQ(cfg.memory.max_reply_chars, 700);
	std::string updated = std::string(older) +
			      "capture_input_enabled=true\nsave_tasks_enabled=true\n"
			      "learn_from_chats_enabled=true\nmax_past_tasks=5\nmax_tips=6\n"
			      "max_reply_chars=900\n";
	ASSERT_EQ(nb_file_write_all(config_path, updated.c_str(), updated.size(), NULL), 0);
	ASSERT_EQ(config_load(NULL, &cfg, config_path), 0);
	EXPECT_EQ(cfg.memory.capture_input_enabled, 1);
	EXPECT_EQ(cfg.memory.save_tasks_enabled, 1);
	EXPECT_EQ(cfg.memory.learn_from_chats_enabled, 1);
	EXPECT_EQ(cfg.memory.max_past_tasks, 5);
	EXPECT_EQ(cfg.memory.max_tips, 6);
	EXPECT_EQ(cfg.memory.max_reply_chars, 900);
}

TEST_F(ConfigTest, ConcurrencyLimitsAndScopeSurviveLoading)
{
	const char *text =
		"[concurrency.groups.gpu]\n"
		"[concurrency.groups.media-api]\n"
		"max_concurrency = 3\nmax_queue_size = 0\nqueue_timeout_seconds = 12\n"
		"[concurrency.groups.device]\nscope = 'host'\n"
		"[concurrency.tools.'mcp.example']\ngroup = 'media-api'\nmax_concurrency = 2\n"
		"[concurrency.tools.vid_depth]\nmax_concurrency = 1\n";
	struct config_validation_error error{};
	int warnings = 0;
	ASSERT_EQ(config_validate_text_with_warnings(text, &error,
		[](const struct config_validation_error *, void *opaque) {
			++*static_cast<int *>(opaque);
		}, &warnings), NB_OK) << error.message;
	EXPECT_EQ(warnings, 0);
	ASSERT_EQ(nb_file_write_all(config_path, text, strlen(text), nullptr), NB_OK);
	auto loaded = std::make_unique<struct config>();
	ASSERT_EQ(config_load(nullptr, loaded.get(), config_path), NB_OK);
	auto settings = loaded->concurrency;
	loaded.reset();
	ASSERT_EQ(settings.group_count, 3);
	EXPECT_STREQ(settings.groups[0].name, "gpu");
	EXPECT_EQ(settings.groups[0].host, 1);
	EXPECT_EQ(settings.groups[0].max_concurrency, 1);
	EXPECT_EQ(settings.groups[0].max_queue_size, 32);
	EXPECT_EQ(settings.groups[0].queue_timeout_seconds, 300);
	EXPECT_STREQ(settings.groups[1].name, "media-api");
	EXPECT_EQ(settings.groups[1].host, 0);
	EXPECT_EQ(settings.groups[1].max_concurrency, 3);
	EXPECT_EQ(settings.groups[1].max_queue_size, 0);
	EXPECT_EQ(settings.groups[1].queue_timeout_seconds, 12);
	EXPECT_EQ(settings.groups[2].host, 1);
	ASSERT_EQ(settings.tool_count, 2);
	EXPECT_STREQ(settings.tools[0].name, "mcp.example");
	EXPECT_STREQ(settings.tools[0].group, "media-api");
	EXPECT_EQ(settings.tools[0].max_concurrency, 2);
	EXPECT_STREQ(settings.tools[1].group, "");
	EXPECT_EQ(settings.tools[1].max_concurrency, 1);
}

TEST_F(ConfigTest, ConcurrencyRejectsInvalidNamesLimitsAndAmbiguousScopes)
{
	struct config_validation_error error{};
	for (const char *text : {
		"concurrency = 1", "[concurrency]\nunknown = {}",
		"[concurrency]\ngroups = []", "[concurrency.tools]\nx = 3",
		"[concurrency.groups.'../escape']", "[concurrency.groups.'']",
		"[concurrency.groups.gpu]\nmax_concurrency = 0",
		"[concurrency.groups.gpu]\nmax_concurrency = 1025",
		"[concurrency.groups.gpu]\nmax_concurrency = 1.5",
		"[concurrency.groups.gpu]\nmax_queue_size = -1",
		"[concurrency.groups.gpu]\nqueue_timeout_seconds = 0",
		"[concurrency.groups.gpu]\nscope = 'session'",
		"[concurrency.groups.gpu]\ngroup = 'other'",
		"[concurrency.tools.vid_gen]\nscope = 'host'",
		"[concurrency.tools.vid_gen]\ngroup = '../unsafe'",
		"[concurrency.tools.vid_gen]\nmax_concurrency = true",
		"[concurrency.tools.vid_gen]\nmax_concurency = 2"}) {
		SCOPED_TRACE(text);
		EXPECT_EQ(config_validate_text(text, &error), MORPH_ERR_CONFIG);
		EXPECT_EQ(std::string(error.path).find("concurrency"), 0U);
	}

	std::string groups;
	for (int i = 0; i <= CONFIG_CONCURRENCY_GROUPS_MAX; i++)
		groups += "[concurrency.groups.group" + std::to_string(i) + "]\n";

	EXPECT_EQ(config_validate_text(groups.c_str(), &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_LIMIT);
}
