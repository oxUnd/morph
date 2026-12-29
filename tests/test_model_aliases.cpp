#include <gtest/gtest.h>
#include "agent_http_test_support.hpp"

extern "C" {
#include "config/models.h"
#include "agent/tool_model.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_runtime.h"
#include "agent/tools/img_gen.h"
#include "agent/tools/vid_gen.h"
#include "agent/tools/audio_gen.h"
#include "permission/context.h"
#include "models/configured.h"
#include "models/generation_controls.h"
#include "models/image_gen.h"
#include "models/video_gen.h"
#include "models/llm.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/file.h>
}

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

class ModelAliasTest : public ::testing::Test {
protected:
	std::string directory;
	std::string path;

	void SetUp() override
	{
		char pattern[] = "/tmp/morph-model-alias-XXXXXX";
		char *created = mkdtemp(pattern);
		ASSERT_NE(created, nullptr);
		directory = created;
		path = directory + "/config.toml";
	}

	void TearDown() override
	{
		std::error_code ignored;
		std::filesystem::remove_all(directory, ignored);
	}

	std::unique_ptr<struct config> Load(const std::string &text)
	{
		auto config = std::make_unique<struct config>();
		EXPECT_EQ(nb_file_write_all(path.c_str(), text.data(), text.size(), nullptr),
			NB_OK);
		EXPECT_EQ(config_load(nullptr, config.get(), path.c_str()), NB_OK);
		return config;
	}
};

TEST_F(ModelAliasTest, ClosedEndpointBlocksEquivalentAliasesButAllowsAnotherModel)
{
	auto config = Load(R"(
[model.image]
provider="volcengine"
adapter="volcengine-images"
model="doubao-seedream-5-0-flash-260915"
api_base="https://example.test/v3"
models=["closed","same"]
[model.image.closed]
model="doubao-seedream-5-0-260128"
[model.image.same]
model="doubao-seedream-5-0-260128"
)");
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	ASSERT_NE(state, nullptr);
	struct tool_runtime_context runtime = {};
	runtime.config = config.get();
	runtime.recovery = state.get();
	struct tool_registry tools NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &tools);
	int calls = 0;
	struct tool_spec spec = {};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "img_gen";
	spec.description = "Generate a fixture";
	spec.input_schema = R"({"type":"object","properties":{"prompt":{"type":"string"},
"model_key":{"type":"string"}}})";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.user_data = &calls;
	spec.exec = [](const char *, tool_result *output, void *data) -> int {
		if (++*static_cast<int *>(data) == 1) {
			output->failure.kind = TOOL_FAILURE_ENDPOINT_CLOSED;
			return NB_ERR_INVAL;
		}

		return tool_result_success_json_text_copy(output, "{}");
	};
	ASSERT_EQ(tool_register_borrow(&tools, &spec), NB_OK);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	result.runtime = &runtime;
	auto send = [&](const char *args) { return tool_exec(&tools, "img_gen", args, &result); };
	EXPECT_EQ(send(R"({"prompt":"poster","model_key":"closed"})"), NB_ERR_INVAL);
	EXPECT_EQ(send(R"({"prompt":"changed","model_key":"same"})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(calls, 1);
	EXPECT_EQ(send(R"({"prompt":"poster","model_key":""})"), NB_OK);
	EXPECT_EQ(calls, 2);
}

TEST_F(ModelAliasTest, CredentialRefusalOnlyBlocksTheAffectedAccount)
{
	auto config = Load(R"(
[model.image]
provider="volcengine"
adapter="volcengine-images"
model="doubao-seedream-5-0-flash-260915"
api_base="https://example.test/v3"
api_key="first-account-fixture"
models=["same","other"]
[model.image.same]
model="doubao-seedream-5-0-260128"
api_base="https://example.test/v3/"
[model.image.other]
model="doubao-seedream-5-0-flash-260915"
api_key="second-account-fixture"
)");
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	ASSERT_NE(state, nullptr);
	struct tool_runtime_context runtime{};
	runtime.config = config.get();
	runtime.recovery = state.get();
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	result.runtime = &runtime;
	const char *args = R"({"prompt":"one","model_key":""})";
	tool_target original{};
	ASSERT_EQ(guardrail_before_tool("img_gen", args, &result, &original), NB_OK);
	result.failure.kind = TOOL_FAILURE_NEEDS_USER;
	result.failure.phase = MEDIA_PHASE_SUBMIT;
	ASSERT_EQ(guardrail_after_tool("img_gen", args, &result, &original, MORPH_ERR_API, 0),
		  MORPH_ERR_API);
	tool_result_clear(&result);
	tool_target same{};
	EXPECT_EQ(guardrail_before_tool("img_gen", R"({"prompt":"two","model_key":"same"})",
					&result, &same), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_NEEDS_USER);
	tool_result_clear(&result);
	tool_target other{};
	EXPECT_EQ(guardrail_before_tool("img_gen", R"({"prompt":"one","model_key":"other"})",
					&result, &other), NB_OK);
}

TEST_F(ModelAliasTest, ReferenceLimitsFollowAliasesAndNeverPublishPrivateGuidance)
{
	auto config = Load(R"(
[model.video]
model="doubao-seedance-2-0-mini-260615"
models=["gateway","flash"]
[model.video.capabilities]
max_reference_images=6
instructions="Base guidance"
[model.video.gateway]
model="ep-test"
[model.video.gateway.capabilities]
max_reference_images=4
max_reference_videos=2
max_total_references=5
reference_video_total_seconds=9
instructions="Gateway guidance"
[model.video.flash]
model="doubao-seedance-2-5-flash-260901"
[model.video.flash.capabilities]
max_reference_audios=0
)");
	struct config_model_entry entry{};
	EXPECT_EQ(config->models.video.references.limits.images, 6);
	ASSERT_EQ(config_model_resolve(config.get(), "video", "gateway", &entry), NB_OK);
	struct model *model NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "video", &entry, &model), NB_OK);
	auto limits = model_reference_limits(model, 1);
	EXPECT_EQ(limits.images, 4);
	EXPECT_EQ(limits.videos, 2);
	EXPECT_EQ(limits.video_total, 9);
	EXPECT_STREQ(model->references.instructions, "Gateway guidance");
	EXPECT_EQ(reference_counts_check(limits, 4, 2, 0, nullptr, 0), NB_ERR_INVAL);
	cJSON *controls NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(model_generation_controls_with_options("video", entry.provider, entry.adapter,
		entry.model, &entry.references, &controls), NB_OK);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(controls, "max_total_references")), 5);
	EXPECT_FALSE(cJSON_HasObjectItem(controls, "instructions"));
	ASSERT_EQ(config_model_resolve(config.get(), "video", "flash", &entry), NB_OK);
	EXPECT_STREQ(entry.references.instructions, "");
	struct model *flash NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "video", &entry, &flash), NB_OK);
	limits = model_reference_limits(flash, 1);
	EXPECT_EQ(limits.images, 10);
	EXPECT_EQ(limits.audios, 0);
}

TEST_F(ModelAliasTest, ImageReferenceCountsUseAdapterAndFamily)
{
	for (const auto &item : std::vector<std::pair<const char *, int>>{
		{"doubao-seedream-4-0-260415", 14}, {"doubao-seedream-5-0-flash-260915", 10},
		{"gpt-image-2", 16}, {"dall-e-3", 0}}) {
		cJSON *controls NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		const char *provider = item.first[0] == 'd' && item.first[1] == 'o'
			? "volcengine" : "openai";
		ASSERT_EQ(model_generation_controls_copy("image", provider, "", item.first,
			&controls), NB_OK);
		EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(controls,
			"max_reference_images")), item.second);
	}
}

TEST_F(ModelAliasTest, LegacyDefaultsRemainUsableWithoutOptions)
{
	auto config = Load("[model.text]\nmodel='legacy-model'\nmax_tokens=1000\n");
	struct config_model_entry entry{};
	ASSERT_EQ(config_model_resolve(config.get(), "text", nullptr, &entry), NB_OK);
	EXPECT_STREQ(entry.model, "legacy-model");
	EXPECT_EQ(entry.max_tokens, 1000);
	EXPECT_EQ(config_model_resolve(config.get(), "text", "missing", &entry), NB_ERR_NOT_FOUND);
	cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(config_model_keys_copy(config.get(), "text", &keys), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(keys), 0);
}

TEST_F(ModelAliasTest, GenerationControlsOfferValidImageFormatsAndConservativeUnknownDefaults)
{
	for (const auto &choice : std::vector<std::pair<const char *, const char *>>{
		{"volcengine", "doubao-seedream-5-0-flash-260915"},
		{"openai", "gpt-image-2"}, {"openai", "dall-e-3"}, {"openai", "dall-e-2"}}) {
		cJSON *controls NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		ASSERT_EQ(model_generation_controls_copy("image", choice.first, "",
			choice.second, &controls), NB_OK);
		const cJSON *sizes = cJSON_GetObjectItem(controls, "sizes");
		ASSERT_GT(cJSON_GetArraySize(sizes), 0);
		struct model *model NB_CLEANUP(model_owner_cleanup) =
			model_llm_create(nullptr, choice.first, choice.second, nullptr, "test-key");
		ASSERT_NE(model, nullptr);
		model->adapter[0] = '\0';
		const cJSON *size;
		cJSON_ArrayForEach(size, sizes) {
			const char *value =
				cJSON_GetStringValue(cJSON_GetObjectItem(size, "value"));
			EXPECT_EQ(image_gen_validate_size_for_model(model, value), NB_OK) << value;
		}
	}

	cJSON *unknown NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(model_generation_controls_copy("image", "volcengine", "", "custom-id",
		&unknown), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(unknown, "sizes")), 0);
}

TEST_F(ModelAliasTest, VideoAndAudioControlsRespectDifferentModelsAndTimingModes)
{
	cJSON *mini NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	cJSON *standard NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	cJSON *audio NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(model_generation_controls_copy("video", "volcengine", "",
		"doubao-seedance-2-0-mini-260615", &mini), NB_OK);
	ASSERT_EQ(model_generation_controls_copy("video", "volcengine", "",
		"doubao-seedance-2-0-260128", &standard), NB_OK);
	ASSERT_EQ(model_generation_controls_copy("audio", "volcengine", "",
		"doubao-seed-audio-1-5-261128", &audio), NB_OK);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(mini, "sizes")), 2);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(standard, "sizes")), 4);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(mini, "max_duration")), 15);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(audio, "max_duration")), 360);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(audio, "duration_mode")), "target");
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(audio, "sizes")), 0);
}

TEST_F(ModelAliasTest, BundledExampleOffersVerifiedVolcengineModelOptions)
{
	const auto example = std::filesystem::path(__FILE__).parent_path().parent_path() /
		"config.toml.example";
	std::ifstream input(example);
	ASSERT_TRUE(input.good());
	const std::string text((std::istreambuf_iterator<char>(input)),
		std::istreambuf_iterator<char>());
	auto config = Load(text);
	for (const auto &choice : std::vector<std::pair<const char *, const char *>>{
		{"text", "seed_lite"}, {"text", "seed_mini"},
		{"image", "seedream_flash"}, {"image", "seedream_pro"},
		{"video", "seedance_mini"}, {"video", "seedance_fast"},
		{"video", "seedance_standard"}}) {
		struct config_model_entry entry{};
		ASSERT_EQ(config_model_resolve(config.get(), choice.first, choice.second, &entry),
			NB_OK);
		EXPECT_STREQ(entry.provider, "volcengine");
		EXPECT_STREQ(entry.api_key_env, "VOLCENGINE_API_KEY");
		struct model *model NB_CLEANUP(model_owner_cleanup) = nullptr;
		EXPECT_EQ(model_configured_create(nullptr, choice.first, &entry, &model), NB_OK);
	}
}

TEST_F(ModelAliasTest, AllFourTypesHaveIndependentAliasesAndCopiedSnapshots)
{
	std::string source;
	for (const char *type : {"text", "image", "video", "audio"}) {
		source += "[model." + std::string(type) + "]\nmodels=['fast']\n"
			"timeout_seconds=29\n[model." + type + ".fast]\n"
			"model='org/" + type + ".model:version@preview'\nretry_count=0\n";
	}

	auto original = Load(source);
	auto copied = std::make_unique<struct config>(*original);
	original.reset();
	std::filesystem::remove(path);
	strcpy(copied->models.text.provider, "active-provider");
	for (const char *type : {"text", "image", "video", "audio"}) {
		SCOPED_TRACE(type);
		struct config_model_entry entry{};
		ASSERT_EQ(config_model_resolve(copied.get(), type, "fast", &entry), NB_OK);
		EXPECT_EQ(std::string(entry.model),
			"org/" + std::string(type) + ".model:version@preview");
		EXPECT_EQ(entry.timeout_seconds, 29);
		EXPECT_EQ(entry.retry_count, 0);
		if (!strcmp(type, "text"))
			EXPECT_STREQ(entry.provider, "openai");

		cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
		ASSERT_EQ(config_model_keys_copy(copied.get(), type, &keys), NB_OK);
		ASSERT_EQ(cJSON_GetArraySize(keys), 1);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetArrayItem(keys, 0)), "fast");
	}
}

TEST_F(ModelAliasTest, ProviderOverrideClearsInheritedCredentialsAdapterAndBody)
{
	auto config = Load(
		"[model.image]\nprovider='volcengine'\nadapter='volcengine-images'\n"
		"api_key='old-private-key'\nextra_body_json='{\"watermark\":true}'\n"
		"models=['edit']\n[model.image.edit]\nmodel='org/edit:model.2'\n"
		"provider='openai'\napi_base='http://127.0.0.1:1234/v1'\n"
		"api_key_env='MORPH_ALIAS_OPTIONAL_KEY'\n");
	struct config_model_entry entry{};
	ASSERT_EQ(config_model_resolve(config.get(), "image", "edit", &entry), NB_OK);
	EXPECT_STREQ(entry.provider, "openai");
	EXPECT_STREQ(entry.api_key, "");
	EXPECT_STREQ(entry.api_key_env, "MORPH_ALIAS_OPTIONAL_KEY");
	EXPECT_STREQ(entry.adapter, "");
	EXPECT_STREQ(entry.extra_body_json, "");
	EXPECT_STREQ(config->models.image.api_key, "old-private-key");
	ASSERT_EQ(config_model_resolve(config.get(), "image", "", &entry), NB_OK);
	EXPECT_STREQ(entry.provider, "volcengine");
	EXPECT_STREQ(entry.api_key, "old-private-key");
}

TEST_F(ModelAliasTest, RejectsAmbiguousMissingAndMalformedOptions)
{
	for (const char *source : {
		"[model.text]\nmodels=['fast','fast']\n[model.text.fast]\nmodel='a'\n",
		"[model.image]\nmodels=['fast']\n",
		"[model.video]\nmodels=['fast']\n[model.video.fast]\ntimeout_seconds=5\n",
		"[model.audio]\nmodels=[1]\n",
		"[model.text]\nmodels=['bad.key']\n[model.text.'bad.key']\nmodel='a'\n",
		"[model.text]\nmodels=['model']\n",
		"[model.image.capabilities]\nmax_reference_images=17\n",
		"[model.video.capabilities]\nmax_reference_videos=-1\n",
		"[model.video.capabilities]\nreference_video_min_seconds=7\n"
		"reference_video_max_seconds=3\n",
		"[model.image.capabilities]\nmax_reference_videos=2\n",
		"[model.text.capabilities]\ninstructions='wrong'\n",
		"[model.image.hidden]\nmodel='a'\n",
		"[model.text]\nmodels=['fast']\n[model.text.fast]\nmodel='a'\nmax_token=10\n",
		"[model.text]\nmodels=['fast']\n[model.text.fast]\nmodel=''\n",
		"[model.text]\nmodels=['fast']\n[model.text.fast]\nmodel='a'\ncontext_limit=100\n",
		"[model.image]\nmodels=['fast']\n[model.image.fast]\nmodel='a'\nprovider='other'\n",
		"[model.audio]\nmodels=['fast']\n[model.audio.fast]\nmodel='a'\n"
		"extra_body_json='{\"content\":[]}'\n",
	}) {
		SCOPED_TRACE(source);
		struct config_validation_error error{};
		EXPECT_EQ(config_validate_text(source, &error), MORPH_ERR_CONFIG);
		EXPECT_NE(error.code, CONFIG_VALIDATION_NONE);
	}
}

TEST_F(ModelAliasTest, AliasInstancesAreIndependentAndCannotBeCombinedWithRawModelOverride)
{
	auto config = Load(
		"[model.image]\nmodels=['edit']\napi_key='parent-key'\n"
		"connect_timeout_seconds=19\nidle_timeout_seconds=48\n"
		"[model.image.edit]\nmodel='image-v2'\nadapter='openai-images'\n"
		"idle_timeout_seconds=51\n"
		"api_key='selected-key'\nextra_body_json='{\"quality\":\"high\"}'\n");
	struct model *fallback NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "image", &config->models.image,
		&fallback), NB_OK);
	struct tool_runtime_context runtime{};
	runtime.config = config.get();
	runtime.models.image = fallback;
	cJSON *parameters NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{\"model_key\":\"edit\"}");
	std::vector<std::thread> workers;
	for (int i = 0; i < 8; i++) {
		workers.emplace_back([&] {
			struct tool_model_request request
				NB_CLEANUP(tool_model_request_cleanup) = {};
			ASSERT_EQ(tool_model_request_init(&request, "image", parameters, &runtime,
				fallback), NB_OK);
			ASSERT_NE(request.owned, nullptr);
			EXPECT_STREQ(model_api_key_borrow(request.model), "selected-key");
			EXPECT_STREQ(request.model->model_id, "image-v2");
			EXPECT_EQ(request.model->connect_timeout_seconds, 19);
			EXPECT_EQ(request.model->idle_timeout_seconds, 51);
			EXPECT_EQ(request.model->timeout_seconds, 0);
			strcpy(request.model->model_id, "request-local-change");
			EXPECT_STREQ(request.owned->model_id, "image-v2");
		});
	}

	for (auto &worker : workers)
		worker.join();

	EXPECT_STREQ(model_api_key_borrow(fallback), "parent-key");
	EXPECT_STREQ(fallback->model_id, "dall-e-3");
	cJSON_AddStringToObject(parameters, "model", "raw-model");
	struct tool_model_request request NB_CLEANUP(tool_model_request_cleanup) = {};
	EXPECT_EQ(tool_model_request_init(&request, "image", parameters, &runtime, fallback),
		NB_ERR_INVAL);
	EXPECT_EQ(request.owned, nullptr);
}

TEST_F(ModelAliasTest, ExplicitEmptyKeyUsesOriginalDefaultInsteadOfTheBoundSelection)
{
	auto config = Load("[model.image]\nmodels=['edit']\napi_key='parent-key'\n"
		"[model.image.edit]\nmodel='image-v2'\nadapter='openai-images'\n"
		"api_key='selected-key'\n");
	struct config_model_entry selected = {};
	ASSERT_EQ(config_model_resolve(config.get(), "image", "edit", &selected), NB_OK);
	struct model *fallback NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "image", &selected, &fallback), NB_OK);
	struct tool_runtime_context runtime = {};
	runtime.config = config.get();
	runtime.models.image = fallback;
	cJSON *omitted NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{}");
	cJSON *explicit_default NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse("{\"model_key\":\"\"}");
	struct tool_model_request inherited NB_CLEANUP(tool_model_request_cleanup) = {};
	ASSERT_EQ(tool_model_request_init(&inherited, "image", omitted, &runtime, fallback), NB_OK);
	EXPECT_EQ(inherited.owned, nullptr);
	EXPECT_STREQ(inherited.model->model_id, "image-v2");
	struct tool_model_request configured NB_CLEANUP(tool_model_request_cleanup) = {};
	ASSERT_EQ(tool_model_request_init(&configured, "image", explicit_default, &runtime,
		fallback), NB_OK);
	ASSERT_NE(configured.owned, nullptr);
	EXPECT_STREQ(configured.model->model_id, "dall-e-3");
	EXPECT_STREQ(model_api_key_borrow(configured.model), "parent-key");
	EXPECT_STREQ(fallback->model_id, "image-v2");
	EXPECT_STREQ(model_api_key_borrow(fallback), "selected-key");
}

TEST_F(ModelAliasTest, OptionCountAndSnapshotLimitsFailWithoutTruncation)
{
	std::string source = "[model.image]\nmodels=[";
	for (int i = 0; i <= CONFIG_MODEL_ALIASES_MAX; i++)
		source += (i ? "," : "") + std::string("'choice") + std::to_string(i) + "'";

	source += "]\n";
	struct config_validation_error error{};
	EXPECT_EQ(config_validate_text(source.c_str(), &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_LIMIT);
	source = "[model.image]\nmodels=[";
	for (int i = 0; i < 10; i++)
		source += (i ? "," : "") + std::string("'choice") + std::to_string(i) + "'";

	source += "]\n";
	for (int i = 0; i < 10; i++) {
		source += "[model.image.choice" + std::to_string(i) + "]\nmodel='upstream'\n"
			"extra_body_json='{\"custom_hint\":\"" + std::string(7000, 'x') + "\"}'\n";
	}

	EXPECT_EQ(config_validate_text(source.c_str(), &error), MORPH_ERR_CONFIG);
	EXPECT_EQ(error.code, CONFIG_VALIDATION_LIMIT);
	EXPECT_STREQ(error.path, "model");
}

static void alias_permission_owner_cleanup(struct tool_context **context)
{
	tool_context_destroy(*context);
	*context = nullptr;
}

TEST_F(ModelAliasTest, MediaToolsUseSelectedConnectionAndKeepSharedPermissions)
{
	AgentHttpServer selected_server;
	selected_server.respond_http = [](const std::string &) {
		const std::string body = R"({"error":{"message":"fixture rejection"}})";
		return "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\n"
			"Connection: close\r\nContent-Length: " + std::to_string(body.size()) +
			"\r\n\r\n" + body;
	};
	selected_server.start();
	const std::string selected_base =
		"http://127.0.0.1:" + std::to_string(selected_server.port);
	std::string source;
	for (const char *type : {"image", "video", "audio"}) {
		source += "[model." + std::string(type) + "]\nmodels=['chosen']\n"
			"provider='volcengine'\nmodel='default-" + type + "'\n"
			"api_base='http://127.0.0.1:1'\napi_key='default-key'\n"
			"[model." + type + ".chosen]\nmodel='selected-" + type + "'\n"
			"api_base='" + selected_base + "'\napi_key='selected-" + type + "-key'\n";
	}

	auto config = Load(source);
	struct tool_context *permissions NB_CLEANUP(alias_permission_owner_cleanup) =
		tool_context_create(nullptr, directory.c_str(), directory.c_str());
	ASSERT_NE(permissions, nullptr);
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	registry.permission_context = permissions;
	struct model *image NB_CLEANUP(model_owner_cleanup) = nullptr;
	struct model *video NB_CLEANUP(model_owner_cleanup) = nullptr;
	struct model *audio NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "image", &config->models.image, &image), NB_OK);
	ASSERT_EQ(model_configured_create(nullptr, "video", &config->models.video, &video), NB_OK);
	ASSERT_EQ(model_configured_create(nullptr, "audio", &config->models.audio, &audio), NB_OK);
	ASSERT_EQ(img_gen_init(&registry, image, permissions), NB_OK);
	ASSERT_EQ(vid_gen_init(&registry, video, permissions), NB_OK);
	ASSERT_EQ(audio_gen_init(&registry, audio, permissions), NB_OK);
	struct tool_runtime_context runtime{};
	runtime.config = config.get();
	runtime.models.image = image;
	runtime.models.video = video;
	runtime.models.audio = audio;
	struct permission_policy policy{};
	ASSERT_EQ(permission_policy_parse("full", "never", "user", &policy), NB_OK);
	ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), NB_OK);
	for (const char *tool : {"img_gen", "vid_gen", "audio_gen"}) {
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		result.runtime = &runtime;
		EXPECT_NE(tool_exec(&registry, tool,
			R"({"model_key":"chosen","prompt":"Describe a calm scene."})", &result),
			NB_OK);
	}

	ASSERT_EQ(selected_server.snapshot().size(), 3u);
	const std::vector<std::string> paths = {
		"POST /images/generations", "POST /contents/generations/tasks",
		"POST /contents/generations"};
	const auto requests = selected_server.raw_snapshot();
	const std::vector<std::string> types = {"image", "video", "audio"};
	for (size_t i = 0; i < types.size(); i++) {
		EXPECT_NE(requests[i].find(paths[i]), std::string::npos);
		EXPECT_NE(requests[i].find("Authorization: Bearer selected-" + types[i] + "-key"),
			std::string::npos);
		EXPECT_NE(requests[i].find("\"model\":\"selected-" + types[i] + "\""),
			std::string::npos);
		EXPECT_EQ(requests[i].find("default-key"), std::string::npos);
	}

	ASSERT_EQ(permission_policy_parse("read_only", "never", "user", &policy), NB_OK);
	ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), NB_OK);
	for (const char *tool : {"img_gen", "vid_gen", "audio_gen"}) {
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		result.runtime = &runtime;
		EXPECT_EQ(tool_exec(&registry, tool,
			R"({"model_key":"chosen","prompt":"Must remain blocked."})", &result),
			NB_ERR_PERMISSION);
	}

	EXPECT_EQ(selected_server.snapshot().size(), 3u);
	EXPECT_EQ(std::distance(std::filesystem::directory_iterator(directory),
		std::filesystem::directory_iterator()), 1);
	EXPECT_STREQ(image->model_id, "default-image");
	EXPECT_STREQ(video->model_id, "default-video");
	EXPECT_STREQ(audio->model_id, "default-audio");
}

TEST_F(ModelAliasTest, VideoControlsReachTheProviderAndRejectUnsupportedValuesBeforeRequests)
{
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		return std::string("HTTP/1.1 400 Bad Request\r\n") +
			"Content-Type: application/json\r\n" +
			"Connection: close\r\nContent-Length: 2\r\n\r\n{}";
	};
	server.start();
	auto config = Load("[model.video]\nmodel='doubao-seedance-2-0-mini-260615'\n"
		"api_base='http://127.0.0.1:" + std::to_string(server.port) +
		"'\napi_key='test-key'\n");
	struct model *model NB_CLEANUP(model_owner_cleanup) = nullptr;
	ASSERT_EQ(model_configured_create(nullptr, "video", &config->models.video, &model), NB_OK);
	struct tool_context *context NB_CLEANUP(alias_permission_owner_cleanup) =
		tool_context_create(nullptr, directory.c_str(), directory.c_str());
	ASSERT_NE(context, nullptr);
	const permission_policy full = {PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &full), NB_OK);
	struct tool_registry tools NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &tools);
	tools.permission_context = context;
	ASSERT_EQ(vid_gen_init(&tools, model, context), NB_OK);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	EXPECT_NE(tool_exec(&tools, "vid_gen",
		R"({"prompt":"A calm scene","resolution":"720p","ratio":"9:16","duration":12})", &result), NB_OK);
	ASSERT_EQ(server.snapshot().size(), 1u);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(server.snapshot()[0].c_str());
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(request, "resolution")), "720p");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(request, "ratio")), "9:16");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(request, "duration")), 12);
	for (const char *arguments : {
		R"({"prompt":"Must fail","ratio":"7:8","duration":5})",
		R"({"prompt":"Must fail","resolution":"1080p","duration":5})",
		R"({"prompt":"Must fail","resolution":"720p","duration":30})",
		R"({"prompt":"Must fail","resolution":"720p","duration":5.5})"})
		EXPECT_EQ(tool_exec(&tools, "vid_gen", arguments, &result), NB_ERR_INVAL);

	EXPECT_EQ(server.snapshot().size(), 1u);
	EXPECT_EQ(model->extra_body_json[0], '\0');
}

TEST_F(ModelAliasTest, ExplicitUnknownChatAndVisionAdaptersNeverFallBack)
{
	config_model_entry entry{};
	std::string provider(sizeof(entry.provider) - 1, 'p');
	std::strcpy(entry.provider, provider.c_str());
	std::strcpy(entry.model, "example");
	std::strcpy(entry.adapter, "misspelled");
	for (const char *type : {"text", "vision"}) {
		struct model *client NB_CLEANUP(model_owner_cleanup) = nullptr;
		EXPECT_EQ(model_configured_create(nullptr, type, &entry, &client),
			  NB_ERR_UNSUPPORTED);
		EXPECT_EQ(client, nullptr);
		std::strcpy(entry.adapter, "openai-chat-compatible");
		ASSERT_EQ(model_configured_create(nullptr, type, &entry, &client), NB_OK);
		EXPECT_STREQ(client->provider, provider.c_str());
		std::strcpy(entry.adapter, "misspelled");
	}
}
