#include <gtest/gtest.h>
#include "models/image_gen.h"
#include "models/media_output.h"
#include "agent_http_test_support.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <set>
#include <thread>
#include <vector>
#include "models/image_provider.h"
#include "models/llm.h"
#include "agent/guardrail_recovery.h"
#include "agent/tools/img_gen.h"
#include "agent/tools/img_qa.h"
#include "agent/tools/img_info.h"
#include "agent/tools/img_resize.h"
#include "agent/tools/image_input.h"
#include "agent/tools/img_convert.h"
#include "agent/tool.h"
#include "agent/tool_context.h"
#include "agent/tool_runtime.h"
#include "event/event.h"
#include "render/image.h"
#include <nb/file.h>
#include "errors.h"
#include <nb/cleanup.h>
#include "cJSON.h"
#include "media/image.h"
#include "encoding_fixture.h"
#include "stb_image.h"
#include "stb_image_write.h"
#include "stb_image_resize2.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <limits.h>
#include <unistd.h>

struct FakeImageQaState {
	char prompt[256]{};
	char path[512]{};
	int max_tokens{};
	long timeout_seconds{};
	int max_dim{};
	char detail[16]{};
	const struct nb_cancel *cancel_token{};
};

static int fake_chat_with_image(struct model *self, const char *system_prompt, const char *prompt,
				const char *image_path, const struct model_image_chat_options *opts,
				sse_callback cb, void *user_data)
{
	auto &qa = *static_cast<FakeImageQaState *>(self->handle);
	qa.cancel_token = self->request.http.cancel_token;
	(void)system_prompt;
	snprintf(qa.prompt, sizeof(qa.prompt), "%s", prompt ? prompt : "");
	snprintf(qa.path, sizeof(qa.path), "%s", image_path ? image_path : "");
	qa.max_tokens = opts ? opts->max_tokens : 0;
	qa.timeout_seconds = opts ? opts->timeout_seconds : 0;
	qa.max_dim = opts ? opts->max_dim : 0;
	snprintf(qa.detail, sizeof(qa.detail), "%s", opts && opts->detail ? opts->detail : "");
	if (cb) {
		int rc = cb("fake ", user_data);
		if (rc != 0)
			return rc;
		return cb("image answer", user_data);
	}
	return 0;
}

static int fake_chat_with_image_fail(struct model *self, const char *system_prompt,
				     const char *prompt, const char *image_path,
				     const struct model_image_chat_options *opts, sse_callback cb,
				     void *user_data)
{
	(void)system_prompt;
	(void)prompt;
	(void)image_path;
	(void)opts;
	(void)cb;
	(void)user_data;
	snprintf(self->result.last_error, sizeof(self->result.last_error),
		 "HTTP 400: model does not support image input");
	return MORPH_ERR_API;
}

static int create_test_png(const char *path) {
	unsigned char buf[] = {
		0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
		0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
		0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08,
		0x08, 0x02, 0x00, 0x00, 0x00, 0x4B, 0x6D, 0x6B,
		0xC4, 0x00, 0x00, 0x00, 0x12, 0x49, 0x44, 0x41,
		0x54, 0x18, 0xD3, 0x63, 0xF8, 0xCF, 0xC0, 0x80,
		0x15, 0x71, 0xD1, 0x41, 0x2B, 0x00, 0x28, 0x3F,
		0x4F, 0xC1, 0x6E, 0xEC, 0xDF, 0x61, 0x00, 0x00,
		0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42,
		0x60, 0x82
	};
	FILE *f = fopen(path, "wb");
	if (!f) return -1;
	size_t written = fwrite(buf, 1, sizeof(buf), f);
	fclose(f);
	return (written == sizeof(buf)) ? 0 : -1;
}

static int create_solid_png(const char *path, int w, int h)
{
	unsigned char *pixels = (unsigned char *)calloc((size_t)w * (size_t)h * 4, 1);
	if (!pixels)
		return -1;
	for (int i = 0; i < w * h; i++) {
		pixels[i * 4 + 0] = 0x40;
		pixels[i * 4 + 1] = 0x80;
		pixels[i * 4 + 2] = 0xC0;
		pixels[i * 4 + 3] = 0xFF;
	}
	int rc = stbi_write_png(path, w, h, 4, pixels, w * 4) ? 0 : -1;
	free(pixels);
	return rc;
}

static int create_solid_jpeg(const char *path, int w, int h)
{
	unsigned char *pixels = (unsigned char *)calloc(
		(size_t)w * (size_t)h * 3, 1);
	if (!pixels)
		return -1;
	for (int i = 0; i < w * h; i++) {
		pixels[i * 3 + 0] = 0x40;
		pixels[i * 3 + 1] = 0x80;
		pixels[i * 3 + 2] = 0xC0;
	}
	int rc = stbi_write_jpg(path, w, h, 3, pixels, 90) ? 0 : -1;
	free(pixels);
	return rc;
}

TEST(ImageGen, InvalidPrompt) {
	struct image_result result;
	int rc = image_gen_create(NULL, NULL, NULL, NULL, NULL, 0, NULL,
				  &result);
	EXPECT_NE(rc, 0);
}

TEST(ImageGen, NullResult) {
	int rc = image_gen_create(NULL, "test", NULL, NULL, NULL, 0, NULL,
				  NULL);
	EXPECT_NE(rc, 0);
}

TEST(ImageGen, RejectsMultipleReferencesForUnsupportedModel) {
	struct model image_model = {};
	struct image_result result = {};
	const char *references[] = {"first.png", "second.png"};

	snprintf(image_model.provider, sizeof(image_model.provider), "openai");
	snprintf(image_model.model_id, sizeof(image_model.model_id), "dall-e-3");
	snprintf(image_model.api_key, sizeof(image_model.api_key), "test-key");
	int rc = image_gen_create(&image_model, "combine them", NULL,
				  "2k", references, 2, NULL, &result);
	EXPECT_EQ(rc, NB_ERR_UNSUPPORTED);
	EXPECT_NE(strstr(image_model.result.last_error, "multiple reference images"),
		  nullptr);
}

TEST(ImageGen, RejectsTooManyReferences) {
	struct image_result result = {};
	const char *references[IMAGE_GEN_MAX_REFERENCE_IMAGES + 1] = {};

	int rc = image_gen_create(NULL, "combine them", NULL, "2k",
				  references,
				  IMAGE_GEN_MAX_REFERENCE_IMAGES + 1,
				  NULL, &result);
	EXPECT_EQ(rc, NB_ERR_INVAL);
}

TEST(ImageGen, ValidateSizeAllowsAliasesAndBounds) {
	EXPECT_EQ(image_gen_validate_size(NULL), 0);
	EXPECT_EQ(image_gen_validate_size("2k"), 0);
	EXPECT_EQ(image_gen_validate_size("4k"), 0);
	EXPECT_EQ(image_gen_validate_size("2560x1440"), 0);
	EXPECT_EQ(image_gen_validate_size("2048x2048"), 0);
	EXPECT_EQ(image_gen_validate_size("4096x4096"), 0);
}

TEST(ImageGen, ValidateSizeRejectsOutsidePixelRange) {
	EXPECT_NE(image_gen_validate_size("1920x1080"), 0);
	EXPECT_NE(image_gen_validate_size("4097x4096"), 0);
	EXPECT_NE(image_gen_validate_size("4096x4097"), 0);
	EXPECT_NE(image_gen_validate_size("1024x1024"), 0);
}

TEST(ImageGen, ValidateSizeRejectsMalformedValues) {
	EXPECT_NE(image_gen_validate_size("2560X1440"), 0);
	EXPECT_NE(image_gen_validate_size("2560x1440px"), 0);
	EXPECT_NE(image_gen_validate_size("0x4096"), 0);
	EXPECT_NE(image_gen_validate_size("-1x4096"), 0);
	EXPECT_NE(image_gen_validate_size("5k"), 0);
	EXPECT_NE(image_gen_validate_size("3k"), 0);
}

TEST(ImageGen, InfersAndOverridesImageAdapters) {
	struct model image_model = {};

	snprintf(image_model.provider, sizeof(image_model.provider), "openai");
	EXPECT_STREQ(image_gen_adapter_name(&image_model), "openai-images");
	EXPECT_TRUE(image_gen_adapter_supported("openai", ""));
	EXPECT_TRUE(image_gen_adapter_supported("custom", "openai-images"));

	snprintf(image_model.adapter, sizeof(image_model.adapter),
		 "volcengine-images");
	EXPECT_STREQ(image_gen_adapter_name(&image_model),
		     "volcengine-images");
	EXPECT_FALSE(image_gen_adapter_supported("custom", ""));
	EXPECT_FALSE(image_gen_adapter_supported("openai", "unknown-images"));
}

TEST(ImageGen, MediaErrorsFollowTheSelectedAdapterAndPreserveHttpFallback)
{
	struct model model = {};
	const char *closed = R"({"error":{"code":"InvalidEndpoint.ClosedEndpoint"}})";
	auto openai = image_openai_provider_borrow()->classify_failure;
	auto ark = image_volcengine_provider_borrow()->classify_failure;
	const char *missing = R"({"error":{"code":"model_not_found"}})";
	media_failure_parse_body(&model, 404, missing, openai);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_ENDPOINT_CLOSED);
	media_failure_parse_body(&model, 503, missing, openai);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_PENDING);
	media_failure_parse_body(&model, 404, R"({"error":{"code":"ModelNotOpen"}})", ark);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_ENDPOINT_CLOSED);
	media_failure_parse_body(&model, 404, R"({"error":{"code":"NotFound"}})", ark);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_FATAL);
	media_failure_parse_body(&model, 400, closed, ark);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_ENDPOINT_CLOSED);
	media_failure_parse_body(&model, 400, closed, openai);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	EXPECT_STREQ(model.result.failure.provider_code, "InvalidEndpoint.ClosedEndpoint");
	media_failure_parse_body(&model, 429,
		R"({"error":{"code":"ModelAccountConcurrentRequestsLimitExceeded"}})", openai);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_RATE_LIMIT);
	media_failure_parse_body(&model, 429, R"({"error":{"type":"insufficient_quota"}})", openai);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_NEEDS_USER);
	media_failure_parse_body(&model, 400,
		R"({"error":{"code":"moderation_blocked","message":"copyright review"}})", openai);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_COPYRIGHT);
	media_failure_parse_body(&model, 400, R"({"error":{"code":"bad code with spaces"}})",
				 openai);
	EXPECT_STREQ(model.result.failure.provider_code, "");
	media_failure_parse_body(&model, 503, "not JSON", openai);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_PENDING);
	EXPECT_STREQ(model.result.failure.provider_code, "");
	media_failure_parse_body(&model, 400, closed, nullptr);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_CORRECTABLE);
}

TEST(ImageGen, EmbeddedErrorsRespectAdapterOverrideAndResetReviewEvidence)
{
	struct model model = {};
	struct image_payload payload NB_CLEANUP(image_payload_cleanup) = {};
	const char *error = R"({"data":[{"error":{"code":"InputImageSensitiveContentDetected",
"message":"contains a real person","param":"content[2]"}}]})";
	std::strcpy(model.provider, "openai");
	std::strcpy(model.adapter, "volcengine-images");
	ASSERT_EQ(image_provider_parse_response(&model, error, &payload), MORPH_ERR_API);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_PRIVACY);
	EXPECT_EQ(model.result.failure.input_index, 2);
	EXPECT_STREQ(model.result.failure.stage, "input");
	std::strcpy(model.provider, "volcengine");
	std::strcpy(model.adapter, "openai-images");
	const char *policy = R"({"error":{"code":"content_policy_violation"}})";
	ASSERT_EQ(image_provider_parse_response(&model, policy, &payload), MORPH_ERR_API);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_POLICY);
	EXPECT_EQ(model.result.failure.input_index, 0);
	EXPECT_STREQ(model.result.failure.stage, "review");
	ASSERT_EQ(image_provider_parse_response(&model,
		R"({"error":{"code":"InputImageSensitiveContentDetected"}})", &payload),
		MORPH_ERR_API);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_FATAL);
	EXPECT_STREQ(model.result.failure.stage, "");
}

TEST(ImageGen, VolcengineRequestsDisableProviderWatermarkByDefault) {
	struct model image_model = {};
	struct image_request request = {};
	char *body = nullptr;

	snprintf(image_model.model_id, sizeof(image_model.model_id),
		 "doubao-seedream-4-5-251128");
	request.prompt = "a cinematic landscape";
	request.size = "2k";
	ASSERT_EQ(image_volcengine_request_body_create(&image_model, &request, &body), 0);
	ASSERT_NE(body, nullptr);
	cJSON *json = cJSON_Parse(body);
	free(body);
	ASSERT_NE(json, nullptr);
	cJSON *watermark = cJSON_GetObjectItem(json, "watermark");
	EXPECT_TRUE(cJSON_IsFalse(watermark));
	cJSON_Delete(json);
}

struct image_reference_files {
	char directory[PATH_MAX];
};

static void image_reference_files_cleanup(struct image_reference_files *files)
{
	std::error_code error;
	std::filesystem::remove_all(files->directory, error);
}

TEST(ImageGen, VolcengineReferencesPreserveOriginalBytesAndMetadata)
{
	struct image_reference_files files NB_CLEANUP(image_reference_files_cleanup) = {
		"/tmp/morph_seedream_original_XXXXXX"};
	ASSERT_NE(mkdtemp(files.directory), nullptr);
	std::vector<std::string> paths;
	std::vector<std::string> originals;
	for (bool jpeg : {false, true}) {
		paths.push_back(std::string(files.directory) +
				(jpeg ? "/portrait.jpg" : "/wide.png"));
		ASSERT_EQ(jpeg ? create_solid_jpeg(paths.back().c_str(), 1536, 3072)
			       : create_solid_png(paths.back().c_str(), 3072, 1536), 0);
		nb_buf contents NB_CLEANUP(nb_buf_destroy) = {};
		ASSERT_EQ(nb_file_read_all(paths.back().c_str(), &contents,
					  MORPH_MEDIA_MAX_FILE_BYTES, nullptr), NB_OK);
		std::string original(nb_buf_cstr(&contents), nb_buf_len(&contents));
		if (jpeg) {
			const std::string comment = "Morph original metadata fixture";
			const char marker[] = {char(0xff), char(0xfe), 0,
					       static_cast<char>(comment.size() + 2)};
			original.insert(2, std::string(marker, sizeof(marker)) + comment);
		} else {
			const char text_chunk[] =
				"\x00\x00\x00\x27tEXtComment\x00"
				"Morph original metadata fixture\x9a\x66\x42\xb9";
			original.insert(original.size() - 12,
					std::string(text_chunk, sizeof(text_chunk) - 1));
		}

		ASSERT_EQ(nb_file_write_all(paths.back().c_str(), original.data(), original.size(),
					   nullptr), NB_OK);
		originals.push_back(original);
	}

	const char *references[] = {paths[0].c_str(), paths[1].c_str()};
	struct model image_model = {};
	snprintf(image_model.model_id, sizeof(image_model.model_id),
		 "doubao-seedream-5-0-flash-260915");
	struct image_request request = {};
	request.prompt = "Combine both references";
	request.size = "2k";
	request.reference_images = references;
	request.reference_image_count = 2;
	char *body NB_CLEANUP(cJSON_FreeTextOwner) = nullptr;
	ASSERT_EQ(image_volcengine_request_body_create(&image_model, &request, &body), NB_OK);
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(body);
	ASSERT_NE(json, nullptr);
	const cJSON *images = cJSON_GetObjectItemCaseSensitive(json, "image");
	ASSERT_EQ(cJSON_GetArraySize(images), 2);
	for (size_t index = 0; index < originals.size(); index++) {
		const char *uri = cJSON_GetStringValue(
			cJSON_GetArrayItem(images, static_cast<int>(index)));
		ASSERT_NE(uri, nullptr);
		const std::string prefix = index ? "data:image/jpeg;base64,"
						: "data:image/png;base64,";
		ASSERT_EQ(std::string(uri).rfind(prefix, 0), 0U);
		nb_buf decoded NB_CLEANUP(nb_buf_destroy) = {};
		ASSERT_EQ(nb_base64_decode(nb_str_from_cstr(uri + prefix.size()), NB_B64_STD,
					  &decoded, nullptr), NB_OK);
		ASSERT_EQ(nb_buf_len(&decoded), originals[index].size());
		EXPECT_EQ(memcmp(nb_buf_cstr(&decoded), originals[index].data(),
				 originals[index].size()), 0);
		nb_buf contents NB_CLEANUP(nb_buf_destroy) = {};
		ASSERT_EQ(nb_file_read_all(paths[index].c_str(), &contents,
					  MORPH_MEDIA_MAX_FILE_BYTES, nullptr), NB_OK);
		EXPECT_EQ(std::string(nb_buf_cstr(&contents), nb_buf_len(&contents)),
			  originals[index]);
	}
}

TEST(ImageGen, ValidatesGptImageSizes) {
	struct model image_model = {};

	snprintf(image_model.provider, sizeof(image_model.provider), "openai");
	snprintf(image_model.model_id, sizeof(image_model.model_id),
		 "gpt-image-2");
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model, NULL), 0);
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model, "auto"), 0);
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model, "2k"), 0);
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model, "4k"), 0);
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model,
						    "1024x1024"), 0);
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model,
						    "3840x2160"), 0);
	EXPECT_NE(image_gen_validate_size_for_model(&image_model,
						    "4096x4096"), 0);
	EXPECT_NE(image_gen_validate_size_for_model(&image_model,
						    "1025x1024"), 0);
	EXPECT_NE(image_gen_validate_size_for_model(&image_model,
						    "3840x1024"), 0);
}

TEST(ImageGen, KeepsDalleSizeProfile) {
	struct model image_model = {};

	snprintf(image_model.provider, sizeof(image_model.provider), "openai");
	snprintf(image_model.model_id, sizeof(image_model.model_id), "dall-e-3");
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model,
						    "1024x1024"), 0);
	EXPECT_EQ(image_gen_validate_size_for_model(&image_model,
						    "1792x1024"), 0);
	EXPECT_NE(image_gen_validate_size_for_model(&image_model,
						    "2048x2048"), 0);
}

TEST(ImageGen, ParsesUrlAndBase64Responses) {
	struct image_payload payload NB_CLEANUP(image_payload_cleanup) = {};
	const char *url_json =
		"{\"data\":[{\"url\":\"https://example.com/a.png\"}]}";
	const char *b64_json =
		"{\"data\":[{\"b64_json\":\"aGVsbG8=\"}],"
		"\"output_format\":\"webp\","
		"\"usage\":{\"input_tokens\":2,\"output_tokens\":3,"
		"\"total_tokens\":5}}";

	ASSERT_EQ(image_provider_parse_response(NULL, url_json, &payload), 0);
	EXPECT_EQ(payload.kind, IMAGE_PAYLOAD_URL);
	EXPECT_STREQ(payload.data, "https://example.com/a.png");
	image_payload_cleanup(&payload);

	ASSERT_EQ(image_provider_parse_response(NULL, b64_json, &payload), 0);
	EXPECT_EQ(payload.kind, IMAGE_PAYLOAD_BASE64);
	EXPECT_STREQ(payload.data, "aGVsbG8=");
	EXPECT_STREQ(payload.output_format, "webp");
	EXPECT_TRUE(payload.has_usage);
	EXPECT_EQ(payload.usage.total_tokens, 5);
	image_payload_cleanup(&payload);
}

TEST(ImageGen, RejectsMalformedImageResponses) {
	struct image_payload payload NB_CLEANUP(image_payload_cleanup) = {};

	EXPECT_NE(image_provider_parse_response(NULL, "{}", &payload), 0);
	EXPECT_NE(image_provider_parse_response(
			  NULL, "{\"data\":[{}]}", &payload), 0);
	EXPECT_NE(image_provider_parse_response(NULL, "not json", &payload), 0);
}

TEST(ImageGen, ResponseParsingRejectsOccupiedPayloadAndPreservesFailureOutput)
{
	struct image_payload payload NB_CLEANUP(image_payload_cleanup) = {};
	payload.data = strdup("original");
	ASSERT_NE(payload.data, nullptr);
	payload.kind = IMAGE_PAYLOAD_BASE64;
	strcpy(payload.output_format, "webp");
	char *original = payload.data;
	EXPECT_EQ(image_provider_parse_response(NULL, "{\"data\":[{\"url\":\"new\"}]}", &payload),
		  NB_ERR_EXISTS);
	EXPECT_EQ(payload.data, original);
	EXPECT_EQ(payload.kind, IMAGE_PAYLOAD_BASE64);
	EXPECT_STREQ(payload.output_format, "webp");
	struct model model = {};
	struct image_request request = {};
	request.prompt = "example";
	EXPECT_EQ(image_openai_provider_borrow()->execute(&model, &request, &payload),
		  NB_ERR_EXISTS);
	EXPECT_EQ(image_volcengine_provider_borrow()->execute(&model, &request, &payload),
		  NB_ERR_EXISTS);
	EXPECT_EQ(payload.data, original);
	image_payload_cleanup(&payload);
	payload.kind = IMAGE_PAYLOAD_BASE64;
	payload.usage.total_tokens = 73;
	strcpy(payload.output_format, "unchanged");
	EXPECT_EQ(image_provider_parse_response(NULL, "not json", &payload), NB_ERR_PARSE);
	EXPECT_EQ(image_provider_parse_response(NULL, "{\"data\":[{}]}", &payload),
		  NB_ERR_PROTOCOL);
	EXPECT_EQ(payload.data, nullptr);
	EXPECT_EQ(payload.kind, IMAGE_PAYLOAD_BASE64);
	EXPECT_EQ(payload.usage.total_tokens, 73);
	EXPECT_STREQ(payload.output_format, "unchanged");
}

TEST(ImageGen, ParsedPayloadOutlivesItsBorrowedResponse)
{
	struct image_payload payload NB_CLEANUP(image_payload_cleanup) = {};
	{
		char response[] = "{\"data\":[{\"url\":\"independent\"}]}";
		ASSERT_EQ(image_provider_parse_response(NULL, response, &payload), 0);
		memset(response, 'x', sizeof(response) - 1);
	}
	EXPECT_STREQ(payload.data, "independent");
}

TEST(ImageGen, RequestBuildersPreserveOccupiedOutputs)
{
	struct model model = {};
	struct image_request request = {};
	request.prompt = "example";
	cJSON *value NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateString("original");
	ASSERT_NE(value, nullptr);
	char *body NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(value);
	ASSERT_NE(body, nullptr);
	char *original = body;
	EXPECT_EQ(image_volcengine_request_body_create(&model, &request, &body), NB_ERR_EXISTS);
	EXPECT_EQ(body, original);
	nb_buf url NB_CLEANUP(nb_buf_cleanup) = {};
	nb_buf auth NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ((nb_buf_init(&auth), nb_buf_reserve(&auth, 32) ? 0 : NB_ERR_NOMEM), 0);
	ASSERT_EQ((nb_buf_append_cstr(&auth, "original") ? 0 : NB_ERR_NOMEM), 0);
	char *auth_storage = auth.ptr;
	EXPECT_EQ(image_provider_build_request_meta(&model, "/images", &url, &auth), NB_ERR_EXISTS);
	EXPECT_EQ(url.ptr, nullptr);
	EXPECT_EQ(auth.ptr, auth_storage);
	EXPECT_STREQ(nb_buf_cstr(&auth), "original");
}

TEST(ImageGen, DecodesBase64Payloads) {
	size_t decoded_len = 0;
	unsigned char *decoded = test_decode_bytes("aGVsbG8=", &decoded_len);

	ASSERT_NE(decoded, nullptr);
	ASSERT_EQ(decoded_len, 5);
	EXPECT_EQ(memcmp(decoded, "hello", decoded_len), 0);
	free(decoded);
	EXPECT_EQ(test_decode_bytes("bad", &decoded_len), nullptr);
	EXPECT_EQ(decoded_len, 0);
}

TEST(ImageEncode, PreservesSmallPngWithoutTranscoding) {
	const char *path = "/tmp/morph_encode_small.png";
	struct image_encoded encoded = {};
	size_t decoded_len = 0;

	ASSERT_EQ(create_solid_png(path, 64, 32), 0);
	ASSERT_EQ(image_encode_base64_copy(path, 360, &encoded), 0);
	ASSERT_NE(encoded.base64, nullptr);
	EXPECT_STREQ(encoded.mime_type, "image/png");
	char *original = test_media_file_payload(path);
	ASSERT_NE(original, nullptr);
	EXPECT_STREQ(encoded.base64, original);
	free(original);
	unsigned char *decoded = test_decode_bytes(encoded.base64, &decoded_len);
	ASSERT_NE(decoded, nullptr);
	ASSERT_GE(decoded_len, 8u);
	EXPECT_EQ(memcmp(decoded, "\x89PNG\r\n\x1a\n", 8), 0);
	free(decoded);
	image_encoded_cleanup(&encoded);
	remove(path);
}

TEST(ImageEncode, PreservesSmallJpegWithoutTranscoding) {
	const char *path = "/tmp/morph_encode_small.jpg";
	struct image_encoded encoded = {};
	size_t decoded_len = 0;

	ASSERT_EQ(create_solid_jpeg(path, 64, 32), 0);
	ASSERT_EQ(image_encode_base64_copy(path, 360, &encoded), 0);
	ASSERT_NE(encoded.base64, nullptr);
	EXPECT_STREQ(encoded.mime_type, "image/jpeg");
	char *original = test_media_file_payload(path);
	ASSERT_NE(original, nullptr);
	EXPECT_STREQ(encoded.base64, original);
	free(original);
	unsigned char *decoded = test_decode_bytes(encoded.base64, &decoded_len);
	ASSERT_NE(decoded, nullptr);
	ASSERT_GE(decoded_len, 3u);
	EXPECT_EQ(decoded[0], 0xff);
	EXPECT_EQ(decoded[1], 0xd8);
	EXPECT_EQ(decoded[2], 0xff);
	free(decoded);
	image_encoded_cleanup(&encoded);
	remove(path);
}

TEST(ImageEncode, ResizesJpegAndKeepsJpegMime) {
	const char *path = "/tmp/morph_encode_large.jpg";
	struct image_encoded encoded = {};
	size_t decoded_len = 0;
	int width = 0;
	int height = 0;
	int channels = 0;

	ASSERT_EQ(create_solid_jpeg(path, 800, 400), 0);
	ASSERT_EQ(image_encode_base64_copy(path, 360, &encoded), 0);
	EXPECT_STREQ(encoded.mime_type, "image/jpeg");
	unsigned char *decoded = test_decode_bytes(encoded.base64, &decoded_len);
	ASSERT_NE(decoded, nullptr);
	ASSERT_TRUE(stbi_info_from_memory(decoded, (int)decoded_len,
					  &width, &height, &channels));
	EXPECT_EQ(width, 360);
	EXPECT_EQ(height, 180);
	free(decoded);
	image_encoded_cleanup(&encoded);
	remove(path);
}

TEST(ImageEncode, ResizesPngAndKeepsPngMime) {
	const char *path = "/tmp/morph_encode_large.png";
	struct image_encoded encoded = {};
	size_t decoded_len = 0;
	int width = 0;
	int height = 0;
	int channels = 0;

	ASSERT_EQ(create_solid_png(path, 800, 400), 0);
	ASSERT_EQ(image_encode_base64_copy(path, 360, &encoded), 0);
	EXPECT_STREQ(encoded.mime_type, "image/png");
	unsigned char *decoded = test_decode_bytes(encoded.base64, &decoded_len);
	ASSERT_NE(decoded, nullptr);
	ASSERT_TRUE(stbi_info_from_memory(decoded, (int)decoded_len,
					  &width, &height, &channels));
	EXPECT_EQ(width, 360);
	EXPECT_EQ(height, 180);
	free(decoded);
	image_encoded_cleanup(&encoded);
	remove(path);
}

TEST(ImageGen, NormalizeReferenceSizeKeepsInRangeDimensions) {
	int w = 0;
	int h = 0;
	ASSERT_EQ(image_gen_normalize_reference_size(2048, 2048, &w, &h), 0);
	EXPECT_EQ(w, 2048);
	EXPECT_EQ(h, 2048);
}

TEST(ImageGen, NormalizeReferenceSizeUpscalesSmallImages) {
	int w = 0;
	int h = 0;
	ASSERT_EQ(image_gen_normalize_reference_size(1024, 1024, &w, &h), 0);
	EXPECT_EQ(w, 1920);
	EXPECT_EQ(h, 1920);
	EXPECT_EQ(image_gen_validate_size("1920x1920"), 0);
}

TEST(ImageGen, NormalizeReferenceSizeDownscalesLargeImages) {
	int w = 0;
	int h = 0;
	ASSERT_EQ(image_gen_normalize_reference_size(8000, 4000, &w, &h), 0);
	long long pixels = (long long)w * (long long)h;
	EXPECT_GE(pixels, 2560LL * 1440LL);
	EXPECT_LE(pixels, 4096LL * 4096LL);
	EXPECT_NEAR((double)w / (double)h, 2.0, 0.01);
}

TEST(ImageGen, ProbeAndResizeFileExact) {
	const char *path = "/tmp/morph_image_resize_exact.png";
	ASSERT_EQ(create_solid_png(path, 8, 8), 0);

	int w = 0;
	int h = 0;
	ASSERT_EQ(image_probe_size(path, &w, &h), 0);
	EXPECT_EQ(w, 8);
	EXPECT_EQ(h, 8);

	ASSERT_EQ(image_resize_file_exact(path, 37, 19), 0);
	ASSERT_EQ(image_probe_size(path, &w, &h), 0);
	EXPECT_EQ(w, 37);
	EXPECT_EQ(h, 19);
	remove(path);
}

TEST(ImageGen, ResizeFiltersPreserveConstantChannelsAcrossVerticalRatios)
{
	constexpr int input_width = 13;
	constexpr int input_height = 64;
	constexpr int output_width = 19;
	const stbir_pixel_layout layouts[] = {STBIR_1CHANNEL, STBIR_2CHANNEL, STBIR_RGB,
					      STBIR_4CHANNEL};
	for (int channels = 1; channels <= 4; channels++) {
		std::vector<float> input(
			static_cast<size_t>(input_width * input_height * channels));
		for (size_t i = 0; i < input.size(); i++)
			input[i] = static_cast<float>(i % static_cast<size_t>(channels) + 1) / 8.0f;
		for (int output_height : {1, 2, 3, 4, 7, 8, 9, 17, 31, 63, 65, 127}) {
			for (stbir_filter filter :
			     {STBIR_FILTER_BOX, STBIR_FILTER_TRIANGLE, STBIR_FILTER_CUBICBSPLINE,
			      STBIR_FILTER_CATMULLROM, STBIR_FILTER_MITCHELL}) {
				SCOPED_TRACE(::testing::Message() << "channels=" << channels
								  << " height=" << output_height
								  << " filter=" << filter);
				std::vector<float> output(
					static_cast<size_t>(output_width * output_height *
							    channels),
					-1.0f);
				STBIR_RESIZE resize{};
				stbir_resize_init(&resize, input.data(), input_width, input_height,
						  0, output.data(), output_width, output_height, 0,
						  layouts[channels - 1], STBIR_TYPE_FLOAT);
				ASSERT_TRUE(stbir_set_filters(&resize, filter, filter));
				int resized = stbir_resize_extended(&resize);
				stbir_free_samplers(&resize);
				ASSERT_TRUE(resized);
				for (size_t i = 0; i < output.size(); i++) {
					float expected =
						static_cast<float>(
							i % static_cast<size_t>(channels) + 1) /
						8.0f;
					ASSERT_NEAR(output[i], expected, 0.00001f)
						<< "sample=" << i;
				}
			}
		}
	}
}

TEST(ImageGen, ResizePreservesModesAndUnrelatedTemporaryNamesAcrossFormats)
{
	char directory[] = "/tmp/morph-resize-atomic-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	for (const char *extension : {"png", "jpg", "bmp", "tga"}) {
		std::string path = std::string(directory) + "/image." + extension;
		std::string sentinel = path + ".tmp";
		ASSERT_EQ(create_solid_png(path.c_str(), 8, 8), 0);
		ASSERT_EQ(chmod(path.c_str(), 0600), 0);
		ASSERT_EQ(nb_file_write_all(sentinel.c_str(), "keep", 4, nullptr), NB_OK);
		ASSERT_EQ(image_resize_file_exact(path.c_str(), 11, 7), 0);
		int width = 0, height = 0;
		ASSERT_EQ(image_probe_size(path.c_str(), &width, &height), 0);
		EXPECT_EQ(width, 11);
		EXPECT_EQ(height, 7);
		struct stat metadata{};
		ASSERT_EQ(stat(path.c_str(), &metadata), 0);
		EXPECT_EQ(metadata.st_mode & 0777, 0600u);
		nb_buf retained NB_CLEANUP(nb_buf_cleanup) = {};
		ASSERT_EQ(nb_file_read_all(sentinel.c_str(), &retained, 0, nullptr), NB_OK);
		EXPECT_TRUE(nb_str_eq_cstr(nb_buf_str(&retained), "keep"));
		EXPECT_EQ(unlink(path.c_str()), 0);
		EXPECT_EQ(unlink(sentinel.c_str()), 0);
	}
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	EXPECT_EQ(rmdir(directory), 0);
}

TEST(ImageGen, ResizeRejectsSymlinkWithoutChangingTarget)
{
	char directory[] = "/tmp/morph-resize-link-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string target = std::string(directory) + "/target.png";
	std::string link = std::string(directory) + "/link.png";
	ASSERT_EQ(create_solid_png(target.c_str(), 8, 8), 0);
	ASSERT_EQ(symlink(target.c_str(), link.c_str()), 0);
	EXPECT_EQ(image_resize_file_exact(link.c_str(), 11, 7), NB_ERR_IO);
	struct stat metadata{};
	ASSERT_EQ(lstat(link.c_str(), &metadata), 0);
	EXPECT_TRUE(S_ISLNK(metadata.st_mode));
	int width = 0, height = 0;
	ASSERT_EQ(image_probe_size(target.c_str(), &width, &height), 0);
	EXPECT_EQ(width, 8);
	EXPECT_EQ(height, 8);
	EXPECT_EQ(unlink(link.c_str()), 0);
	EXPECT_EQ(unlink(target.c_str()), 0);
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	EXPECT_EQ(rmdir(directory), 0);
}

TEST(ImageRender, NullPath) {
	int rc = image_render_terminal(NULL, NULL);
	EXPECT_NE(rc, 0);
}

TEST(ImageRender, EmptyPath) {
	int rc = image_render_terminal(NULL, "");
	EXPECT_NE(rc, 0);
}

TEST(ImageRender, ValidFileFallback) {
	const char *path = "/tmp/test_render.png";
	ASSERT_EQ(create_test_png(path), 0);
	int rc = image_render_terminal(NULL, path);
	EXPECT_EQ(rc, 0);
	remove(path);
}

TEST(ImageRender, KittyProtocol) {
	const char *path = "/tmp/test_render.png";
	ASSERT_EQ(create_test_png(path), 0);
	setenv("KITTY_WINDOW_ID", "12345", 1);
	int rc = image_render_terminal(NULL, path);
	EXPECT_EQ(rc, 0);
	unsetenv("KITTY_WINDOW_ID");
	remove(path);
}

TEST(ImageRender, Iterm2Protocol) {
	const char *path = "/tmp/test_render.png";
	ASSERT_EQ(create_test_png(path), 0);
	setenv("ITERM_PROFILE", "Default", 1);
	int rc = image_render_terminal(NULL, path);
	EXPECT_EQ(rc, 0);
	unsetenv("ITERM_PROFILE");
	remove(path);
}

TEST(ImageRender, NonexistentFile) {
	const char *path = "/tmp/nonexistent_test_img.png";
	remove(path);
	image_render_terminal(NULL, path);
	SUCCEED();  /* fallback to printing path is acceptable */
}

class ImgGenToolTest : public ::testing::Test {
protected:
  FakeImageQaState qa;
  struct tool_registry reg;
  void SetUp() override
  {
	  tool_registry_init(NULL, &reg);
  }
	void TearDown() override {
		tool_registry_cleanup(&reg);
	}
};

TEST_F(ImgGenToolTest, RegisterTool) {
	int rc = img_gen_init(&reg, NULL, NULL);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(reg.count, 1);
	struct tool_entry *e = tool_borrow(&reg, "img_gen");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "img_gen");
	EXPECT_NE(strstr(e->desc.description, "auto"), nullptr);
	EXPECT_NE(strstr(e->desc.input_schema, "auto"), nullptr);
	EXPECT_NE(strstr(e->desc.input_schema, "\"default\":\"2k\""),
		  nullptr);
	EXPECT_NE(strstr(e->desc.input_schema, "\"reference_images\""),
		  nullptr);
	EXPECT_NE(strstr(e->desc.input_schema, "\"maxItems\":16"), nullptr);
}

TEST_F(ImgGenToolTest, ExecMissingPrompt) {
	img_gen_init(&reg, NULL, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_gen", "{}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_TRUE(strstr(result.text.ptr, "error") != NULL ||
		    strstr(result.text.ptr, "missing") != NULL);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ToolNotFound)
{
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	int rc = tool_exec(&reg, "nonexistent", "{}", &result);
	EXPECT_NE(rc, 0);
}

TEST_F(ImgGenToolTest, ExecInvalidSize) {
	img_gen_init(&reg, NULL, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_gen",
		"{\"prompt\":\"a cat\",\"size\":\"1920x1080\"}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "invalid size"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ExecRejectsAutoSize) {
	img_gen_init(&reg, NULL, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_gen",
		"{\"prompt\":\"a cat\",\"size\":\"auto\"}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "invalid size"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "auto"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ExecAcceptsCustomSizeFromConfiguredModelProfile) {
	struct model image_model = {};
	snprintf(image_model.provider, sizeof(image_model.provider), "openai");
	snprintf(image_model.model_id, sizeof(image_model.model_id),
		 "gpt-image-2");
	img_gen_init(&reg, &image_model, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_gen",
		"{\"prompt\":\"a cat\",\"size\":\"1024x1024\"}",
		&result);
	EXPECT_EQ(rc, MORPH_ERR_NOT_CONFIGURED);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "invalid size"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, SizeErrorDoesNotEchoArbitraryStringsOrOtherAdapterLimits)
{
	struct model image = {};
	std::strcpy(image.provider, "openai");
	std::strcpy(image.model_id, "gpt-image-2");
	ASSERT_EQ(img_gen_init(&reg, &image, nullptr), NB_OK);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	const char *args = R"({"prompt":"test","size":"private-value"})";
	ASSERT_EQ(tool_exec(&reg, "img_gen", args, &result), NB_ERR_INVAL);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "img_gen: invalid size"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "private-value"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "Volcengine"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "3686400"), nullptr);
}

TEST_F(ImgGenToolTest, ExecAcceptsDallePortraitLandscapeAndAutomaticSizes)
{
	struct model image_model = {};
	snprintf(image_model.provider, sizeof(image_model.provider), "openai");
	snprintf(image_model.model_id, sizeof(image_model.model_id), "dall-e-3");
	ASSERT_EQ(img_gen_init(&reg, &image_model, nullptr), 0);
	for (const char *size : {"1024x1024", "1024x1792", "1792x1024", "auto"}) {
		SCOPED_TRACE(size);
		std::string args = std::string("{\"prompt\":\"a cat\",\"size\":\"") + size + "\"}";
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		EXPECT_EQ(tool_exec(&reg, "img_gen", args.c_str(), &result),
		MORPH_ERR_NOT_CONFIGURED);
		ASSERT_NE(result.text.ptr, nullptr);
		EXPECT_EQ(strstr(result.text.ptr, "invalid size"), nullptr);
	}
}

TEST_F(ImgGenToolTest, ExecRejectsSingularAndPluralReferencesTogether) {
	img_gen_init(&reg, NULL, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_gen",
		"{\"prompt\":\"combine them\","
		"\"reference_image\":\"one.png\","
		"\"reference_images\":[\"two.png\"]}", &result);
	EXPECT_EQ(rc, NB_ERR_INVAL);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "reference_images"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ExecRejectsReferencesBeyondHostCapacity) {
	img_gen_init(&reg, NULL, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_gen",
		"{\"prompt\":\"combine them\",\"reference_images\":["
		"\"1.png\",\"2.png\",\"3.png\",\"4.png\",\"5.png\","
		"\"6.png\",\"7.png\",\"8.png\",\"9.png\",\"10.png\","
		"\"11.png\",\"12.png\",\"13.png\",\"14.png\",\"15.png\","
		"\"16.png\",\"17.png\"]}", &result);
	EXPECT_EQ(rc, NB_ERR_INVAL);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "received 17, maximum 16"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ExecRejectsInvalidReferenceArrayItem) {
	img_gen_init(&reg, NULL, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_gen",
		"{\"prompt\":\"combine them\","
		"\"reference_images\":[\"one.png\",42]}", &result);
	EXPECT_EQ(rc, NB_ERR_INVAL);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "non-empty file path"), nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, InfoRegister) {
	int rc = img_info_init(&reg, NULL);
	EXPECT_EQ(rc, 0);
	struct tool_entry *e = tool_borrow(&reg, "img_info");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "img_info");
}

TEST_F(ImgGenToolTest, InfoMissingPath) {
	img_info_init(&reg, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_info", "{}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, InfoInvalidFile) {
	img_info_init(&reg, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_info", "{\"file_path\":\"/nonexistent.png\"}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, InfoDeniesSymlinkEscape) {
	const char *work = "/tmp/morph_img_work";
	const char *outside = "/tmp/morph_img_outside.png";
	const char *link_path = "/tmp/morph_img_work/link.png";
	nb_file_mkdir(work, true, NULL);
	ASSERT_EQ(create_test_png(outside), 0);
	std::remove(link_path);
	ASSERT_EQ(symlink(outside, link_path), 0);
	struct tool_context *tctx = tool_context_create(NULL, work, "/tmp/morph_img_out");
	ASSERT_NE(tctx, nullptr);
	img_info_init(&reg, tctx);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_info",
		"{\"file_path\":\"link.png\"}", &result);
	EXPECT_EQ(rc, NB_ERR_NOT_PERMITTED);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_TRUE(strstr(result.text.ptr, "permission denied") != NULL);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	std::remove(link_path);
	std::remove(outside);
	rmdir(work);
}

TEST_F(ImgGenToolTest, QaRegister) {
	struct model fake = {};
	fake.api_key[0] = 'x';
	fake.chat_with_image = fake_chat_with_image;
	fake.handle = &qa;
	int rc = img_qa_init(&reg, &fake, NULL);
	EXPECT_EQ(rc, 0);
	struct tool_entry *e = tool_borrow(&reg, "img_qa");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "img_qa");
}

TEST_F(ImgGenToolTest, QaMissingPath) {
	struct model fake = {};
	fake.api_key[0] = 'x';
	fake.chat_with_image = fake_chat_with_image;
	fake.handle = &qa;
	img_qa_init(&reg, &fake, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_qa", "{}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_TRUE(strstr(result.text.ptr, "file_path") != NULL);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, QaRequiresConfiguredLlm) {
	struct model fake = {};
	fake.chat_with_image = fake_chat_with_image;
	fake.handle = &qa;
	img_qa_init(&reg, &fake, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_qa",
			   "{\"file_path\":\"/tmp/nonexistent.png\"}",
			   &result);
	EXPECT_EQ(rc, MORPH_ERR_NOT_CONFIGURED);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_TRUE(strstr(result.text.ptr, "multimodal") != NULL);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, QaCallsMultimodalLlm) {
	const char *path = "/tmp/morph_img_qa.png";
	ASSERT_EQ(create_test_png(path), 0);
	struct model fake = {};
	fake.api_key[0] = 'x';
	fake.chat_with_image = fake_chat_with_image;
	fake.handle = &qa;
	qa.prompt[0] = '\0';
	qa.path[0] = '\0';
	qa.max_tokens = 0;
	qa.timeout_seconds = 0;
	qa.max_dim = 0;
	img_qa_init(&reg, &fake, NULL);
	struct morph_event_recorder rec;
	ASSERT_EQ(morph_event_recorder_init(&rec), 0);
	struct tool_runtime_context rt = {};
	rt.event_cb = morph_event_recorder_cb;
	rt.event_user_data = &rec;
	rt.turn_id = "turn_img_qa";
	struct tool_result result;
	tool_result_init(&result);
	result.runtime = &rt;
	int rc = tool_exec(&reg, "img_qa",
			   "{\"file_path\":\"/tmp/morph_img_qa.png\","
			   "\"prompt\":\"OCR this\"}",
			   &result);
	EXPECT_EQ(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	ASSERT_NE(result.data, nullptr);
	{
		cJSON *text = cJSON_GetObjectItem(result.data, "text");
		ASSERT_TRUE(cJSON_IsString(text));
		EXPECT_STREQ(text->valuestring, "fake image answer");
	}
	EXPECT_STREQ(qa.prompt, "OCR this");
	EXPECT_STREQ(qa.path, path);
	EXPECT_EQ(qa.max_tokens, 4096);
	EXPECT_EQ(qa.timeout_seconds, 120);
	EXPECT_EQ(qa.max_dim, MORPH_IMAGE_MAX_DIMENSION);
	EXPECT_STREQ(qa.detail, "auto");
	EXPECT_GE(morph_event_recorder_count(&rec), 3u);
	bool saw_stream = false;
	for (size_t i = 0; i < morph_event_recorder_count(&rec); i++) {
		const char *json = morph_event_recorder_borrow(&rec, i);
		if (json && strstr(json, "\"name\":\"tool.stream.delta\"") &&
		    strstr(json, "\"turn_id\":\"turn_img_qa\""))
			saw_stream = true;
	}
	EXPECT_TRUE(saw_stream);
	tool_result_cleanup(&result);
	morph_event_recorder_cleanup(&rec);
	std::remove(path);
}

TEST_F(ImgGenToolTest, QaPassesExplicitOptions) {
	const char *path = "/tmp/morph_img_qa_opts.png";
	ASSERT_EQ(create_test_png(path), 0);
	struct model fake = {};
	fake.api_key[0] = 'x';
	fake.chat_with_image = fake_chat_with_image;
	fake.handle = &qa;
	qa.max_tokens = 0;
	qa.timeout_seconds = 0;
	qa.max_dim = 0;
	img_qa_init(&reg, &fake, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_qa",
			   "{\"file_path\":\"/tmp/morph_img_qa_opts.png\","
			   "\"max_tokens\":77,\"timeout_seconds\":12,"
			   "\"max_dim\":512}",
			   &result);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(qa.max_tokens, 77);
	EXPECT_EQ(qa.timeout_seconds, 12);
	EXPECT_EQ(qa.max_dim, 512);
	tool_result_cleanup(&result);
	std::remove(path);
}

TEST_F(ImgGenToolTest, QaReturnsProviderFailureDetail) {
	const char *path = "/tmp/morph_img_qa_fail.png";
	ASSERT_EQ(create_test_png(path), 0);
	struct model fake = {};
	fake.api_key[0] = 'x';
	fake.chat_with_image = fake_chat_with_image_fail;
	img_qa_init(&reg, &fake, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_qa",
			   "{\"file_path\":\"/tmp/morph_img_qa_fail.png\","
			   "\"prompt\":\"What is this?\"}",
			   &result);
	EXPECT_EQ(rc, MORPH_ERR_API);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_TRUE(strstr(result.text.ptr, "image QA LLM call failed") != NULL);
	EXPECT_TRUE(strstr(result.text.ptr, "model does not support image input") != NULL);
	EXPECT_TRUE(strstr(result.text.ptr, "[model.vision]") != NULL);
	tool_result_cleanup(&result);
	std::remove(path);
}

TEST_F(ImgGenToolTest, QaUsesConfiguredOutputBudgetAndSupportsOriginalDetail)
{
	struct model fake = {};
	fake.api_key[0] = 'x';
	fake.max_tokens = 16384;
	fake.chat_with_image = fake_chat_with_image;
	fake.handle = &qa;
	ASSERT_EQ(img_qa_init(&reg, &fake, nullptr), 0);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	ASSERT_EQ(tool_exec(&reg, "img_qa",
		"{\"file_path\":\"/tmp/original.png\",\"detail\":\"original\"}", &result), 0);
	EXPECT_EQ(qa.max_tokens, 16384);
	EXPECT_EQ(qa.max_dim, MORPH_IMAGE_MAX_DIMENSION);
	EXPECT_STREQ(qa.detail, "original");
	tool_result_cleanup(&result);
	ASSERT_EQ(tool_exec(&reg, "img_qa",
		"{\"file_path\":\"/tmp/original.png\",\"max_dim\":6000,\"max_tokens\":8192}",
		&result), 0);
	EXPECT_EQ(qa.max_tokens, 8192);
	EXPECT_EQ(qa.max_dim, 6000);
	EXPECT_STREQ(qa.detail, "auto");
	tool_result_cleanup(&result);
	ASSERT_EQ(tool_exec(&reg, "img_qa",
		"{\"file_path\":\"/tmp/original.png\",\"detail\":\"high\"}", &result), 0);
	EXPECT_EQ(qa.max_dim, 2048);
	EXPECT_STREQ(qa.detail, "high");
	for (const char *invalid : {
		"{\"file_path\":\"a.png\",\"max_tokens\":16385}",
		"{\"file_path\":\"a.png\",\"max_tokens\":1.5}",
		"{\"file_path\":\"a.png\",\"max_dim\":32769}",
		"{\"file_path\":\"a.png\",\"detail\":\"low\"}",
		"{\"file_path\":\"a.png\",\"detail\":42}"}) {
		SCOPED_TRACE(invalid);
		tool_result_cleanup(&result);
		EXPECT_EQ(tool_exec(&reg, "img_qa", invalid, &result), NB_ERR_INVAL);
	}
}

TEST_F(ImgGenToolTest, QaUploadsOriginalBytesByDefaultAndResizesOnlyWhenRequested)
{
	char directory[] = "/tmp/morph-image-qa-request-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	AgentHttpServer server;
	server.start();
	const std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	std::unique_ptr<model, decltype(&model_destroy)> vision(
		model_llm_create(nullptr, "deepseek", "deepseek-flash", base.c_str(), "test"),
		model_destroy);
	ASSERT_NE(vision, nullptr);
	ASSERT_EQ(img_qa_init(&reg, vision.get(), nullptr), 0);
	const struct {
		const char *options;
		int width;
		int height;
		const char *detail;
		bool unchanged;
		bool model_defaults = false;
	} cases[] = {
		{"", 1200, 6000, "auto", true},
		{",\"detail\":\"auto\"", 1200, 6000, "auto", true},
		{",\"detail\":\"original\"", 1200, 6000, "original", true},
		{",\"detail\":\"high\"", 409, 2048, "high", false},
		{",\"max_dim\":1000", 200, 1000, "auto", false},
		{",\"detail\":\"original\",\"max_dim\":1000", 200, 1000, "original", false},
		{"", 1200, 6000, "auto", true, true},
	};

	for (const char *extension : {"png", "jpg"}) {
		const std::string path = std::string(directory) + "/tall." + extension;
		const bool jpeg = strcmp(extension, "jpg") == 0;
		ASSERT_EQ(jpeg ? create_solid_jpeg(path.c_str(), 1200, 6000)
			       : create_solid_png(path.c_str(), 1200, 6000),
			  0);
		char *original NB_CLEANUP(nb_charp_cleanup) = test_media_file_payload(path.c_str());
		ASSERT_NE(original, nullptr);

		for (const auto &expected : cases) {
			SCOPED_TRACE(std::string(extension) + expected.options);
			const std::string arguments = "{\"file_path\":\"" + path +
						      "\",\"prompt\":\"Read small text\"" +
						      expected.options + "}";
			struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
			if (expected.model_defaults) {
				ASSERT_EQ(vision->chat_with_image(vision.get(),
								  "Analyze this image",
								  "Read small text", path.c_str(),
								  nullptr, nullptr, nullptr),
					  200);
			} else {
				ASSERT_EQ(tool_exec(&reg, "img_qa", arguments.c_str(), &result), 0);
			}

			const auto requests = server.snapshot();
			ASSERT_FALSE(requests.empty());
			cJSON *request NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_Parse(requests.back().c_str());
			ASSERT_NE(request, nullptr);
			const cJSON *messages = cJSON_GetObjectItem(request, "messages");
			const cJSON *user = cJSON_GetArrayItem(messages, 1);
			const cJSON *content = cJSON_GetObjectItem(user, "content");
			const cJSON *image = cJSON_GetArrayItem(content, 1);
			const cJSON *url = cJSON_GetObjectItem(image, "image_url");
			const char *uri = cJSON_GetStringValue(cJSON_GetObjectItem(url, "url"));
			ASSERT_NE(uri, nullptr);
			const char *payload = strchr(uri, ',');
			ASSERT_NE(payload, nullptr);
			payload++;
			if (expected.unchanged)
				EXPECT_EQ(strcmp(payload, original), 0);

			size_t size = 0;
			unsigned char *bytes NB_CLEANUP(nb_ucharp_cleanup) =
				test_decode_bytes(payload, &size);
			ASSERT_NE(bytes, nullptr);
			int width = 0;
			int height = 0;
			int channels = 0;
			ASSERT_TRUE(stbi_info_from_memory(bytes, static_cast<int>(size), &width,
							  &height, &channels));
			EXPECT_EQ(width, expected.width);
			EXPECT_EQ(height, expected.height);
			EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(url, "detail")),
				     expected.detail);
		}
	}

	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, ResizeRegister) {
	int rc = img_resize_init(&reg, NULL);
	EXPECT_EQ(rc, 0);
	struct tool_entry *e = tool_borrow(&reg, "img_resize");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "img_resize");
}

TEST_F(ImgGenToolTest, ResizeMissingArgs) {
	img_resize_init(&reg, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_resize", "{}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ResizeInvalidFile) {
	img_resize_init(&reg, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_resize",
		"{\"file_path\":\"/nonexistent.png\",\"width\":10,\"height\":10}",
		&result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ResizeDeniesOutsideInput) {
	const char *work = "/tmp/morph_img_work";
	const char *outside = "/tmp/morph_img_outside.png";
	nb_file_mkdir(work, true, NULL);
	ASSERT_EQ(create_test_png(outside), 0);
	struct tool_context *tctx = tool_context_create(NULL, work, "/tmp/morph_img_out");
	ASSERT_NE(tctx, nullptr);
	img_resize_init(&reg, tctx);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_resize",
		"{\"file_path\":\"/tmp/morph_img_outside.png\","
		"\"width\":4,\"height\":4}",
		&result);
	EXPECT_EQ(rc, NB_ERR_NOT_PERMITTED);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_TRUE(strstr(result.text.ptr, "permission denied") != NULL);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	std::remove(outside);
	rmdir(work);
}

TEST_F(ImgGenToolTest, ConvertRegister) {
	int rc = img_convert_init(&reg, NULL);
	EXPECT_EQ(rc, 0);
	struct tool_entry *e = tool_borrow(&reg, "img_convert");
	ASSERT_NE(e, nullptr);
	EXPECT_STREQ(e->desc.name, "img_convert");
}

TEST_F(ImgGenToolTest, ConvertMissingArgs) {
	img_convert_init(&reg, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_convert", "{}", &result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ConvertUnsupportedFormat) {
	img_convert_init(&reg, NULL);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_convert",
		"{\"file_path\":\"/tmp/x.png\",\"format\":\"avif\"}",
		&result);
	EXPECT_NE(rc, 0);
	ASSERT_NE(result.text.ptr, nullptr);
	tool_result_cleanup(&result);
}

TEST_F(ImgGenToolTest, ConvertDeniesOutsideInputBeforeOutput) {
	const char *work = "/tmp/morph_img_work";
	const char *outside = "/tmp/morph_img_outside.png";
	nb_file_mkdir(work, true, NULL);
	ASSERT_EQ(create_test_png(outside), 0);
	struct tool_context *tctx = tool_context_create(NULL, work, "/tmp/morph_img_out");
	ASSERT_NE(tctx, nullptr);
	img_convert_init(&reg, tctx);
	struct tool_result result;
	tool_result_init(&result);
	int rc = tool_exec(&reg, "img_convert",
		"{\"file_path\":\"/tmp/morph_img_outside.png\","
		"\"format\":\"jpg\"}",
		&result);
	EXPECT_EQ(rc, NB_ERR_NOT_PERMITTED);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_TRUE(strstr(result.text.ptr, "permission denied") != NULL);
	tool_result_cleanup(&result);
	tool_context_destroy(tctx);
	std::remove(outside);
	rmdir(work);
}

TEST(ImageDetectFmt, Png) {
	unsigned char png[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00};
	EXPECT_EQ(image_detect_fmt(png, sizeof(png)), 100);
}

TEST(ImageDetectFmt, Jpeg) {
	unsigned char jpg[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00};
	EXPECT_EQ(image_detect_fmt(jpg, sizeof(jpg)), 101);
}

TEST(ImageDetectFmt, Unknown) {
	unsigned char raw[] = {0x00, 0x01, 0x02, 0x03};
	EXPECT_EQ(image_detect_fmt(raw, sizeof(raw)), 0);
}

TEST(ImageDetectFmt, ShortBuffer) {
	unsigned char buf[] = {0x89};
	EXPECT_EQ(image_detect_fmt(buf, 1), 0);
}

static int create_test_jpeg(const char *path)
{
	const unsigned char pixel[] = {240, 120, 40};
	return stbi_write_jpg(path, 1, 1, 3, pixel, 90) ? 0 : NB_ERR_IO;
}

TEST(ImageRender, KittyJpegProtocol) {
	const char *path = "/tmp/test_kitty_jpeg.jpg";
	ASSERT_EQ(create_test_jpeg(path), 0);
	setenv("KITTY_WINDOW_ID", "12345", 1);

	char captured[4096] = {0};
	fflush(stdout);
	int pipefd[2];
	ASSERT_EQ(pipe(pipefd), 0);
	int old_stdout = dup(STDOUT_FILENO);
	ASSERT_NE(old_stdout, -1);
	ASSERT_EQ(dup2(pipefd[1], STDOUT_FILENO), STDOUT_FILENO);
	close(pipefd[1]);

	int rc = image_render_terminal(NULL, path);

	fflush(stdout);
	dup2(old_stdout, STDOUT_FILENO);
	close(old_stdout);
	ssize_t n = read(pipefd[0], captured, sizeof(captured) - 1);
	close(pipefd[0]);
	if (n > 0) captured[n] = '\0';

	EXPECT_EQ(rc, 0);
	/*
	 * Kitty's graphics protocol only supports f=100 (PNG), f=24 (RGB),
	 * and f=32 (RGBA). JPEG input must be transcoded to PNG before
	 * transmission, so we expect f=100 in the output stream.
	 */
	EXPECT_NE(strstr(captured, "f=100"), nullptr)
		<< "JPEG input must be transcoded to PNG (f=100) for kitty, got: " << captured;
	EXPECT_EQ(strstr(captured, "f=101"), nullptr)
		<< "f=101 is not a valid kitty graphics format, got: " << captured;
	EXPECT_NE(strstr(captured, "U=1"), nullptr);
	EXPECT_NE(strstr(captured, "\xF4\x8E\xBB\xAE"), nullptr);
	unsetenv("KITTY_WINDOW_ID");
	remove(path);
}

TEST(ImageDetectFmt, WebpMagicBytes) {
	unsigned char webp[] = {0x52, 0x49, 0x46, 0x46, 0x00, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50};
	EXPECT_EQ(image_detect_fmt(webp, sizeof(webp)), 0)
		<< "WebP not natively detected by image_detect_fmt";
}

TEST(ImageDetectFmt, GifMagicBytes) {
	unsigned char gif[] = {0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x00};
	EXPECT_EQ(image_detect_fmt(gif, sizeof(gif)), 0)
		<< "GIF not natively detected by image_detect_fmt";
}

TEST(ImageDetectFmt, NullInput) {
	EXPECT_EQ(image_detect_fmt(NULL, 0), 0);
}

TEST(ImageRender, KittyPngProtocol) {
	const char *path = "/tmp/test_kitty_png.png";
	ASSERT_EQ(create_test_png(path), 0);
	setenv("KITTY_WINDOW_ID", "12345", 1);

	char captured[4096] = {0};
	fflush(stdout);
	int pipefd[2];
	ASSERT_EQ(pipe(pipefd), 0);
	int old_stdout = dup(STDOUT_FILENO);
	ASSERT_NE(old_stdout, -1);
	ASSERT_EQ(dup2(pipefd[1], STDOUT_FILENO), STDOUT_FILENO);
	close(pipefd[1]);

	int rc = image_render_terminal(NULL, path);

	fflush(stdout);
	dup2(old_stdout, STDOUT_FILENO);
	close(old_stdout);
	ssize_t n = read(pipefd[0], captured, sizeof(captured) - 1);
	close(pipefd[0]);
	if (n > 0) captured[n] = '\0';

	EXPECT_EQ(rc, 0);
	EXPECT_NE(strstr(captured, "f=100"), nullptr)
		<< "PNG data should use f=100 in kitty protocol, got: " << captured;
	EXPECT_NE(strstr(captured, "U=1"), nullptr);
	EXPECT_NE(strstr(captured, "\xF4\x8E\xBB\xAE"), nullptr);
	unsetenv("KITTY_WINDOW_ID");
	remove(path);
}

TEST(ImageGenExtContentType, Png) {
	nb_http_header header = {NB_STR_LIT("Content-Type"), NB_STR_LIT("image/png")};
	nb_http_headers headers = {&header, 1};
	EXPECT_STREQ(image_gen_ext_from_headers(headers), "png");
}

TEST(ImageGenExtContentType, Jpeg) {
	nb_http_header header = {NB_STR_LIT("Content-Type"), NB_STR_LIT("image/jpeg")};
	nb_http_headers headers = {&header, 1};
	EXPECT_STREQ(image_gen_ext_from_headers(headers), "jpg");
}

TEST(ImageGenExtContentType, Webp) {
	nb_http_header header = {NB_STR_LIT("Content-Type"), NB_STR_LIT("image/webp")};
	nb_http_headers headers = {&header, 1};
	EXPECT_STREQ(image_gen_ext_from_headers(headers), "webp");
}

TEST(ImageGenExtContentType, Gif) {
	nb_http_header header = {NB_STR_LIT("Content-Type"), NB_STR_LIT("image/gif")};
	nb_http_headers headers = {&header, 1};
	EXPECT_STREQ(image_gen_ext_from_headers(headers), "gif");
}

TEST(ImageGenExtContentType, Bmp) {
	nb_http_header header = {NB_STR_LIT("Content-Type"), NB_STR_LIT("image/bmp")};
	nb_http_headers headers = {&header, 1};
	EXPECT_STREQ(image_gen_ext_from_headers(headers), "bmp");
}

TEST(ImageGenExtContentType, CaseInsensitive) {
	nb_http_header header = {NB_STR_LIT("CONTENT-TYPE"), NB_STR_LIT("IMAGE/JPEG")};
	nb_http_headers headers = {&header, 1};
	EXPECT_STREQ(image_gen_ext_from_headers(headers), "jpg");
}

TEST(ImageGenExtContentType, WithCharset) {
	nb_http_header header = {NB_STR_LIT("Content-Type"),
				 NB_STR_LIT("image/png; charset=utf-8")};
	nb_http_headers headers = {&header, 1};
	EXPECT_STREQ(image_gen_ext_from_headers(headers), "png");
}

TEST(ImageGenExtContentType, UnknownType) {
	nb_http_header header = {NB_STR_LIT("Content-Type"),
				 NB_STR_LIT("application/octet-stream")};
	nb_http_headers headers = {&header, 1};
	EXPECT_EQ(image_gen_ext_from_headers(headers), nullptr);
}

TEST(ImageGenExtContentType, NullHeaders) {
	EXPECT_EQ(image_gen_ext_from_headers({nullptr, 0}), nullptr);
}

TEST(ImageGenExtContentType, EmptyHeaders) {
	EXPECT_EQ(image_gen_ext_from_headers({nullptr, 0}), nullptr);
}

TEST(ImageGenExtMagic, Png) {
	unsigned char png[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
	EXPECT_STREQ(image_gen_ext_from_magic(png, sizeof(png)), "png");
}

TEST(ImageGenExtMagic, Jpeg) {
	unsigned char jpg[] = {0xFF, 0xD8, 0xFF, 0xE0};
	EXPECT_STREQ(image_gen_ext_from_magic(jpg, sizeof(jpg)), "jpg");
}

TEST(ImageGenExtMagic, Webp) {
	unsigned char webp[] = {0x52, 0x49, 0x46, 0x46, 0x00, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50};
	EXPECT_STREQ(image_gen_ext_from_magic(webp, sizeof(webp)), "webp");
}

TEST(ImageGenExtMagic, Gif87a) {
	unsigned char gif[] = {0x47, 0x49, 0x46, 0x38, 0x37, 0x61};
	EXPECT_STREQ(image_gen_ext_from_magic(gif, sizeof(gif)), "gif");
}

TEST(ImageGenExtMagic, Gif89a) {
	unsigned char gif[] = {0x47, 0x49, 0x46, 0x38, 0x39, 0x61};
	EXPECT_STREQ(image_gen_ext_from_magic(gif, sizeof(gif)), "gif");
}

TEST(ImageGenExtMagic, Bmp) {
	unsigned char bmp[] = {0x42, 0x4D, 0x00, 0x00};
	EXPECT_STREQ(image_gen_ext_from_magic(bmp, sizeof(bmp)), "bmp");
}

TEST(ImageGenExtMagic, UnknownDefaultsToPng) {
	unsigned char unknown[] = {0x00, 0x01, 0x02, 0x03};
	EXPECT_STREQ(image_gen_ext_from_magic(unknown, sizeof(unknown)), "png");
}

TEST(ImageGenExtMagic, NullData) {
	EXPECT_STREQ(image_gen_ext_from_magic(NULL, 0), "png");
}

TEST(ImageGenExtMagic, ShortBuffer) {
	unsigned char buf[] = {0x89};
	EXPECT_STREQ(image_gen_ext_from_magic(buf, 1), "png");
}

TEST(ImageEncode, RejectsExcessivePixelsAndDimensionsBeforeAllocation)
{
	size_t bytes = 0;
	EXPECT_EQ(image_pixel_bytes(4096, 4096, 4, &bytes), 0);
	EXPECT_EQ(bytes, 64u * 1024u * 1024u);
	EXPECT_EQ(image_pixel_bytes(32768, 32768, 4, &bytes), NB_ERR_TOO_BIG);
	EXPECT_EQ(image_pixel_bytes(INT_MAX, INT_MAX, 4, &bytes), NB_ERR_TOO_BIG);
	EXPECT_EQ(image_pixel_bytes(0, 100, 4, &bytes), NB_ERR_INVAL);
	EXPECT_EQ(image_pixel_bytes(100, 100, 5, &bytes), NB_ERR_INVAL);
	const char *path = "/tmp/morph_resize_limit.png";
	ASSERT_EQ(create_solid_png(path, 16, 16), 0);
	EXPECT_EQ(image_resize_file_exact(path, 32768, 32768), NB_ERR_TOO_BIG);
	int w = 0, h = 0;
	ASSERT_EQ(image_probe_size(path, &w, &h), 0);
	EXPECT_EQ(w, 16);
	EXPECT_EQ(h, 16);
	remove(path);
}

TEST(MediaOutputTest, ConcurrentArtifactsKeepIndependentBytes)
{
	nb_buf image_contents_buffer NB_CLEANUP(nb_buf_destroy) = {};
	char *image_contents_copy NB_CLEANUP(nb_charp_cleanup) = NULL;

	char directory[] = "/tmp/morph-media-output-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	constexpr int count = 20;
	std::vector<std::string> paths(count);
	std::vector<int> results(count);
	std::vector<std::thread> workers;

	for (int i = 0; i < count; i++) {
		workers.emplace_back([&, i] {
			std::string content = "artifact " + std::to_string(i);
			char path[PATH_MAX];
			results[i] = media_output_write(directory, "img", "png", content.data(),
							content.size(), path, sizeof(path));
			paths[i] = path;
		});
	}
	for (auto &worker : workers)
		worker.join();
	for (int i = 0; i < count; i++) {
		ASSERT_EQ(results[i], 0);
		struct stat metadata{};
		ASSERT_EQ(stat(paths[i].c_str(), &metadata), 0);
		EXPECT_EQ(metadata.st_mode & 0777, 0600u);
		std::string expected = "artifact " + std::to_string(i);
		char *content =
			(nb_file_read_all(paths[i].c_str(), &image_contents_buffer, 0, NULL) ==
						 NB_OK &&
					 (image_contents_copy = (char *)malloc(
						  nb_buf_len(&image_contents_buffer) + 1)) != NULL
				 ? (memcpy(image_contents_copy, nb_buf_cstr(&image_contents_buffer),
					   nb_buf_len(&image_contents_buffer) + 1),
				    nb_charp_steal(&image_contents_copy))
				 : NULL);
		ASSERT_NE(content, nullptr);
		EXPECT_EQ(std::string(content), expected);
		free(content);
		for (int j = 0; j < i; j++)
			EXPECT_NE(paths[i], paths[j]);
		EXPECT_EQ(unlink(paths[i].c_str()), 0);
	}
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	EXPECT_EQ(rmdir(directory), 0);
}

TEST(MediaOutputTest, FailureLeavesNoPublishedOrTemporaryFile)
{
	char directory[] = "/tmp/morph-media-failure-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	char output[2] = {'x', '\0'};

	EXPECT_EQ(media_output_write(directory, "vid", "mp4", "data", 4, output, sizeof(output)),
		  NB_ERR_NAME_TOO_LONG);
	EXPECT_EQ(output[0], '\0');
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	EXPECT_EQ(rmdir(directory), 0);
}

TEST_F(ImgGenToolTest, QaRequestControlsDoNotMutateTheConfiguredModel)
{
	char directory[] = "/tmp/morph-image-control-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	const std::string path = std::string(directory) + "/input.png";
	ASSERT_EQ(create_test_png(path.c_str()), 0);
	struct nb_cancel original{};
	struct nb_cancel first{};
	struct nb_cancel second{};
	struct model fake{};
	fake.api_key[0] = 'x';
	fake.chat_with_image = fake_chat_with_image;
	fake.request.http.cancel_token = &original;
	fake.handle = &qa;
	ASSERT_EQ(img_qa_init(&reg, &fake, nullptr), 0);
	const std::string arguments = "{\"file_path\":\"" + path + "\"}";
	struct tool_runtime_context runtime{};
	struct tool_result result;
	tool_result_init(&result);
	result.runtime = &runtime;
	runtime.http.cancel_token = &first;
	ASSERT_EQ(tool_exec(&reg, "img_qa", arguments.c_str(), &result), 0);
	EXPECT_EQ(qa.cancel_token, &first);
	EXPECT_EQ(fake.request.http.cancel_token, &original);
	runtime.http.cancel_token = &second;
	ASSERT_EQ(tool_exec(&reg, "img_qa", arguments.c_str(), &result), 0);
	EXPECT_EQ(qa.cancel_token, &second);
	EXPECT_EQ(fake.request.http.cancel_token, &original);
	tool_result_cleanup(&result);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, ResizeAndConvertShareAuthorizedDecodeFailures)
{
	char directory[] = "/tmp/morph-image-input-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	const std::string broken = std::string(directory) + "/broken.png";
	const std::string missing = std::string(directory) + "/missing.png";
	const std::string output = std::string(directory) + "/output.png";
	ASSERT_EQ(nb_file_write_all(broken.c_str(), "not an image", 12, NULL), 0);
	struct tool_context *context = tool_context_create(nullptr, directory, directory);
	ASSERT_NE(context, nullptr);
	ASSERT_EQ(img_resize_init(&reg, context), 0);
	ASSERT_EQ(img_convert_init(&reg, context), 0);
	for (const auto &path : {missing, broken}) {
		const int expected = path == missing ? NB_ERR_NOT_FOUND : NB_ERR_FORMAT;
		for (const char *name : {"img_resize", "img_convert"}) {
			SCOPED_TRACE(name);
			const std::string arguments =
				"{\"file_path\":\"" + path +
				"\","
				"\"width\":4,\"format\":\"png\",\"output_path\":\"" +
				output + "\"}";
			struct tool_result result;
			tool_result_init(&result);
			EXPECT_EQ(tool_exec(&reg, name, arguments.c_str(), &result), expected);
			ASSERT_NE(result.text.ptr, nullptr);
			EXPECT_NE(strstr(result.text.ptr, "failed to load image"), nullptr);
			EXPECT_FALSE(nb_file_exists(output.c_str()));
			tool_result_cleanup(&result);
		}
	}
	tool_context_destroy(context);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, ResizeThenConvertPreservesAuthorizedImageContent)
{
	char directory[] = "/tmp/morph-image-transform-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	const std::string original = std::string(directory) + "/original.png";
	const std::string resized = std::string(directory) + "/resized.png";
	const std::string converted = std::string(directory) + "/converted.jpg";
	ASSERT_EQ(create_solid_png(original.c_str(), 8, 4), 0);
	struct tool_context *context = tool_context_create(nullptr, directory, directory);
	ASSERT_NE(context, nullptr);
	ASSERT_EQ(img_resize_init(&reg, context), 0);
	ASSERT_EQ(img_convert_init(&reg, context), 0);
	const std::string resize_args = "{\"file_path\":\"" + original +
					"\",\"width\":4,\"output_path\":\"" + resized + "\"}";
	const std::string convert_args = "{\"file_path\":\"" + resized +
					 "\",\"format\":\"jpg\",\"output_path\":\"" + converted +
					 "\"}";
	struct tool_result result;
	tool_result_init(&result);
	ASSERT_EQ(tool_exec(&reg, "img_resize", resize_args.c_str(), &result), 0);
	ASSERT_EQ(tool_exec(&reg, "img_convert", convert_args.c_str(), &result), 0);
	tool_result_cleanup(&result);
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels = stbi_load(converted.c_str(), &width, &height, &channels, 3);
	ASSERT_NE(pixels, nullptr);
	EXPECT_EQ(width, 4);
	EXPECT_EQ(height, 2);
	EXPECT_NEAR(pixels[0], 0x40, 4);
	EXPECT_NEAR(pixels[1], 0x80, 4);
	EXPECT_NEAR(pixels[2], 0xC0, 4);
	stbi_image_free(pixels);
	tool_context_destroy(context);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, DefaultTransformsPublishDistinctCompleteImages)
{
	char directory[] = "/tmp/morph-image-unique-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	const std::string input = std::string(directory) + "/input.png";
	ASSERT_EQ(create_solid_png(input.c_str(), 8, 4), 0);
	struct tool_context *context = tool_context_create(nullptr, directory, directory);
	ASSERT_NE(context, nullptr);
	ASSERT_EQ(img_resize_init(&reg, context), 0);
	ASSERT_EQ(img_convert_init(&reg, context), 0);
	std::set<std::string> paths;
	for (const char *name : {"img_resize", "img_convert"}) {
		for (int attempt = 0; attempt < 3; attempt++) {
			struct tool_result result;
			tool_result_init(&result);
			const std::string args =
				"{\"file_path\":\"" + input + "\",\"width\":4,\"format\":\"png\"}";
			ASSERT_EQ(tool_exec(&reg, name, args.c_str(), &result), 0);
			ASSERT_EQ(result.artifacts.count, 1);
			const auto &artifact = result.artifacts.items[0];
			EXPECT_TRUE(paths.insert(artifact.path).second);
			EXPECT_EQ(std::filesystem::path(artifact.path).parent_path(),
				  std::filesystem::canonical(directory));
			int width = 0, height = 0, channels = 0;
			unsigned char *pixels =
				stbi_load(artifact.path, &width, &height, &channels, 4);
			ASSERT_NE(pixels, nullptr);
			EXPECT_EQ(width, strcmp(name, "img_resize") == 0 ? 4 : 8);
			EXPECT_EQ(height, strcmp(name, "img_resize") == 0 ? 2 : 4);
			EXPECT_EQ(pixels[0], 0x40);
			EXPECT_EQ(pixels[1], 0x80);
			EXPECT_EQ(pixels[2], 0xC0);
			stbi_image_free(pixels);
			tool_result_cleanup(&result);
		}
	}
	EXPECT_EQ(paths.size(), 6u);
	for (const auto &entry : std::filesystem::directory_iterator(directory))
		EXPECT_EQ(entry.path().filename().string().find(".morph"), std::string::npos);
	tool_context_destroy(context);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, ExplicitTransformsKeepTheirOwnFormatSelection)
{
	nb_buf transformed_contents_buffer NB_CLEANUP(nb_buf_destroy) = {};
	char *transformed_contents_copy NB_CLEANUP(nb_charp_cleanup) = NULL;
	nb_buf canonical_contents_buffer NB_CLEANUP(nb_buf_destroy) = {};
	char *canonical_contents_copy NB_CLEANUP(nb_charp_cleanup) = NULL;

	char directory[] = "/tmp/morph-image-explicit-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	const std::string input = std::string(directory) + "/input.png";
	ASSERT_EQ(create_solid_png(input.c_str(), 8, 4), 0);
	struct tool_context *context = tool_context_create(nullptr, directory, directory);
	ASSERT_NE(context, nullptr);
	ASSERT_EQ(img_resize_init(&reg, context), 0);
	ASSERT_EQ(img_convert_init(&reg, context), 0);
	struct {
		const char *tool;
		const char *filename;
		const char *format;
		const char *magic;
		size_t magic_length;
	} cases[] = {
		{"img_resize", "resized.jpg", "png", "\xff\xd8", 2},
		{"img_resize", "resized.bmp", "png", "BM", 2},
		{"img_resize", "resized.tga", "png", "", 0},
		{"img_convert", "converted.png", "bmp", "BM", 2},
		{"img_convert", "converted.tga", "tga", "", 0},
	};
	for (const auto &item : cases) {
		SCOPED_TRACE(item.filename);
		const std::string output = std::string(directory) + "/" + item.filename;
		const std::string args = "{\"file_path\":\"" + input +
					 "\",\"width\":4,\"format\":\"" + item.format +
					 "\",\"output_path\":\"" + output + "\"}";
		struct tool_result result;
		tool_result_init(&result);
		ASSERT_EQ(tool_exec(&reg, item.tool, args.c_str(), &result), 0);
		ASSERT_EQ(result.artifacts.count, 1);
		EXPECT_TRUE(std::filesystem::equivalent(result.artifacts.items[0].path, output));
		size_t bytes = 0;
		char *encoded =
			(nb_file_read_all(output.c_str(), &transformed_contents_buffer, 0, NULL) ==
						 NB_OK &&
					 (transformed_contents_copy = (char *)malloc(
						  nb_buf_len(&transformed_contents_buffer) + 1)) !=
						 NULL
				 ? (memcpy(transformed_contents_copy,
					   nb_buf_cstr(&transformed_contents_buffer),
					   nb_buf_len(&transformed_contents_buffer) + 1),
				    *(&bytes) = nb_buf_len(&transformed_contents_buffer),
				    nb_charp_steal(&transformed_contents_copy))
				 : NULL);
		ASSERT_NE(encoded, nullptr);
		ASSERT_GE(bytes, item.magic_length);
		EXPECT_EQ(memcmp(encoded, item.magic, item.magic_length), 0);
		free(encoded);
		int width = 0, height = 0, channels = 0;
		EXPECT_NE(stbi_info(output.c_str(), &width, &height, &channels), 0);
		EXPECT_EQ(width, strcmp(item.tool, "img_resize") == 0 ? 4 : 8);
		EXPECT_EQ(height, strcmp(item.tool, "img_resize") == 0 ? 2 : 4);
		tool_result_cleanup(&result);
	}
	const std::string target = std::string(directory) + "/canonical.png";
	const std::string alias = std::string(directory) + "/alias.jpg";
	ASSERT_EQ(nb_file_write_all(target.c_str(), "old", 3, NULL), 0);
	ASSERT_EQ(symlink("canonical.png", alias.c_str()), 0);
	const std::string args =
		"{\"file_path\":\"" + input + "\",\"width\":4,\"output_path\":\"" + alias + "\"}";
	struct tool_result result;
	tool_result_init(&result);
	ASSERT_EQ(tool_exec(&reg, "img_resize", args.c_str(), &result), 0);
	EXPECT_TRUE(std::filesystem::is_symlink(alias));
	char *encoded =
		(nb_file_read_all(target.c_str(), &canonical_contents_buffer, 0, NULL) == NB_OK &&
				 (canonical_contents_copy = (char *)malloc(
					  nb_buf_len(&canonical_contents_buffer) + 1)) != NULL
			 ? (memcpy(canonical_contents_copy, nb_buf_cstr(&canonical_contents_buffer),
				   nb_buf_len(&canonical_contents_buffer) + 1),
			    nb_charp_steal(&canonical_contents_copy))
			 : NULL);
	ASSERT_NE(encoded, nullptr);
	EXPECT_EQ(memcmp(encoded, "\x89PNG", 4), 0);
	free(encoded);
	tool_result_cleanup(&result);
	tool_context_destroy(context);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, TransformOutputFailuresLeaveNoArtifactOrTemporaryFiles)
{
	nb_buf marker_contents_buffer NB_CLEANUP(nb_buf_destroy) = {};
	char *marker_contents_copy NB_CLEANUP(nb_charp_cleanup) = NULL;

	char directory[] = "/tmp/morph-image-output-failure-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	const std::string input = std::string(directory) + "/input.png";
	const std::string blocked = std::string(directory) + "/blocked";
	const std::string marker = blocked + "/marker.txt";
	ASSERT_EQ(create_solid_png(input.c_str(), 8, 4), 0);
	ASSERT_EQ(nb_file_mkdir(blocked.c_str(), true, NULL), 0);
	ASSERT_EQ(nb_file_write_all(marker.c_str(), "unchanged", 9, NULL), 0);
	struct tool_context *context = tool_context_create(nullptr, directory, directory);
	ASSERT_NE(context, nullptr);
	ASSERT_EQ(img_resize_init(&reg, context), 0);
	ASSERT_EQ(img_convert_init(&reg, context), 0);
	for (const char *name : {"img_resize", "img_convert"}) {
		const std::string args = "{\"file_path\":\"" + input +
					 "\",\"width\":4,\"format\":\"png\",\"output_path\":\"" +
					 blocked + "\"}";
		struct tool_result result;
		tool_result_init(&result);
		EXPECT_LT(tool_exec(&reg, name, args.c_str(), &result), 0);
		EXPECT_EQ(result.artifacts.count, 0);
		ASSERT_NE(result.text.ptr, nullptr);
		EXPECT_NE(strstr(result.text.ptr, "failed to write output"), nullptr);
		tool_result_cleanup(&result);
	}
	char *contents =
		(nb_file_read_all(marker.c_str(), &marker_contents_buffer, 0, NULL) == NB_OK &&
				 (marker_contents_copy = (char *)malloc(
					  nb_buf_len(&marker_contents_buffer) + 1)) != NULL
			 ? (memcpy(marker_contents_copy, nb_buf_cstr(&marker_contents_buffer),
				   nb_buf_len(&marker_contents_buffer) + 1),
			    nb_charp_steal(&marker_contents_copy))
			 : NULL);
	ASSERT_NE(contents, nullptr);
	EXPECT_STREQ(contents, "unchanged");
	free(contents);
	EXPECT_EQ(std::distance(std::filesystem::directory_iterator(directory),
				std::filesystem::directory_iterator()),
		  2);
	EXPECT_EQ(std::distance(std::filesystem::directory_iterator(blocked),
				std::filesystem::directory_iterator()),
		  1);
	tool_context_destroy(context);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, ConvertRejectsUnboundedQualityBeforeWriting)
{
	nb_buf output_contents_buffer NB_CLEANUP(nb_buf_destroy) = {};
	char *output_contents_copy NB_CLEANUP(nb_charp_cleanup) = NULL;

	char directory[] = "/tmp/morph-image-quality-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	const std::string input = std::string(directory) + "/input.png";
	const std::string output = std::string(directory) + "/existing.jpg";
	ASSERT_EQ(create_solid_png(input.c_str(), 8, 4), 0);
	ASSERT_EQ(nb_file_write_all(output.c_str(), "unchanged", 9, NULL), 0);
	ASSERT_EQ(img_convert_init(&reg, nullptr), 0);
	for (const char *quality : {"1e400", "1e100", "-1", "101"}) {
		SCOPED_TRACE(quality);
		const std::string args = "{\"file_path\":\"" + input +
					 "\",\"format\":\"jpg\",\"output_path\":\"" + output +
					 "\",\"quality\":" + quality + "}";
		struct tool_result result;
		tool_result_init(&result);
		EXPECT_EQ(tool_exec(&reg, "img_convert", args.c_str(), &result), NB_ERR_INVAL);
		EXPECT_EQ(result.artifacts.count, 0);
		tool_result_cleanup(&result);
	}
	char *contents =
		(nb_file_read_all(output.c_str(), &output_contents_buffer, 0, NULL) == NB_OK &&
				 (output_contents_copy = (char *)malloc(
					  nb_buf_len(&output_contents_buffer) + 1)) != NULL
			 ? (memcpy(output_contents_copy, nb_buf_cstr(&output_contents_buffer),
				   nb_buf_len(&output_contents_buffer) + 1),
			    nb_charp_steal(&output_contents_copy))
			 : NULL);
	ASSERT_NE(contents, nullptr);
	EXPECT_STREQ(contents, "unchanged");
	free(contents);
	std::filesystem::remove_all(directory);
}

TEST(ImageEncode, CopiesSurviveSourceRemovalAndPreserveOccupiedOwners)
{
	for (int max_dim : {64, 4}) {
		char path[] = "/tmp/morph-image-owner-XXXXXX";
		int fd = mkstemp(path);
		ASSERT_GE(fd, 0);
		ASSERT_EQ(close(fd), 0);
		ASSERT_EQ(create_solid_png(path, 8, 4), 0);
		struct image_encoded encoded NB_CLEANUP(image_encoded_cleanup) = {};
		char *uri NB_CLEANUP(nb_charp_cleanup) = nullptr;
		ASSERT_EQ(image_encode_base64_copy(path, max_dim, &encoded), 0);
		ASSERT_EQ(image_encode_data_uri_copy(path, max_dim, &uri), 0);
		char *base64_owner = encoded.base64;
		const char *mime_owner = encoded.mime_type;
		char *uri_owner = uri;
		ASSERT_EQ(unlink(path), 0);
		EXPECT_EQ(image_encode_base64_copy(path, max_dim, &encoded), NB_ERR_STATE);
		EXPECT_EQ(encoded.base64, base64_owner);
		EXPECT_EQ(encoded.mime_type, mime_owner);
		EXPECT_EQ(image_encode_data_uri_copy(path, max_dim, &uri), NB_ERR_STATE);
		EXPECT_EQ(uri, uri_owner);
		EXPECT_STREQ(encoded.mime_type, "image/png");
		EXPECT_EQ(std::string(uri), std::string("data:image/png;base64,") + encoded.base64);
		size_t length = 0;
		unsigned char *decoded = test_decode_bytes(encoded.base64, &length);
		ASSERT_NE(decoded, nullptr);
		int width = 0;
		int height = 0;
		int channels = 0;
		EXPECT_TRUE(stbi_info_from_memory(decoded, static_cast<int>(length), &width,
						  &height, &channels));
		EXPECT_EQ(width, max_dim == 64 ? 8 : 4);
		EXPECT_EQ(height, max_dim == 64 ? 4 : 2);
		free(decoded);
	}
}

TEST(ImageEncode, InvalidSourceLeavesBothOutputOwnersEmpty)
{
	char path[] = "/tmp/morph-image-invalid-XXXXXX";
	int fd = mkstemp(path);
	ASSERT_GE(fd, 0);
	ASSERT_EQ(write(fd, "invalid", 7), 7);
	ASSERT_EQ(close(fd), 0);
	struct image_encoded encoded NB_CLEANUP(image_encoded_cleanup) = {};
	char *uri NB_CLEANUP(nb_charp_cleanup) = nullptr;
	EXPECT_EQ(image_encode_base64_copy(path, 64, &encoded), NB_ERR_FORMAT);
	EXPECT_EQ(encoded.base64, nullptr);
	EXPECT_EQ(encoded.mime_type, nullptr);
	EXPECT_EQ(image_encode_data_uri_copy(path, 64, &uri), NB_ERR_FORMAT);
	EXPECT_EQ(uri, nullptr);
	ASSERT_EQ(unlink(path), 0);
}

TEST(ImageEncode, SharedInputOwnerRejectsReplacementAndClearsAfterRelease)
{
	char path[] = "/tmp/morph-image-input-owner-XXXXXX";
	int fd = mkstemp(path);
	ASSERT_GE(fd, 0);
	ASSERT_EQ(close(fd), 0);
	ASSERT_EQ(create_solid_png(path, 8, 4), 0);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	struct tool_image_input image NB_CLEANUP(tool_image_input_cleanup) = {};
	ASSERT_EQ(tool_image_load_input(nullptr, path, &result, &image), 0);
	ASSERT_NE(image.pixels, nullptr);
	auto *owner = image.pixels;
	ASSERT_EQ(unlink(path), 0);
	EXPECT_EQ(tool_image_load_input(nullptr, path, &result, &image), NB_ERR_STATE);
	EXPECT_EQ(image.pixels, owner);
	EXPECT_EQ(image.width, 8);
	EXPECT_EQ(image.height, 4);
	tool_image_input_cleanup(&image);
	EXPECT_EQ(image.pixels, nullptr);
	EXPECT_EQ(image.width, 0);
	EXPECT_LT(tool_image_load_input(nullptr, path, &result, &image), 0);
	EXPECT_EQ(image.pixels, nullptr);
	EXPECT_EQ(image.width, 0);
}

TEST(ImageGen, SeedsAndMasksRejectUnsupportedAdaptersBeforeNetworkRequests)
{
	struct model image_model = {};
	std::strcpy(image_model.provider, "openai");
	std::strcpy(image_model.model_id, "gpt-image-2");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::strcpy(image_model.extra_body_json, "{\"seed\":42}");
	struct image_result result = {};
	EXPECT_EQ(image_gen_create(&image_model, "Poster", "", "1024x1024", nullptr, 0, "/tmp",
				   &result),
		  NB_ERR_UNSUPPORTED);
	std::strcpy(image_model.provider, "volcengine");
	std::strcpy(image_model.adapter, "volcengine-images");
	std::strcpy(image_model.model_id, "doubao-seedream-5-0-flash-260915");
	const char *reference = "/tmp/fixture-source.png";
	EXPECT_EQ(image_gen_create_masked(&image_model, "Edit", "", "2k", &reference, 1,
					  "/tmp/fixture-mask.png", "/tmp", &result),
		  NB_ERR_UNSUPPORTED);
	struct image_request request = {};
	request.prompt = "Poster";
	request.size = "2k";
	request.has_seed = 1;
	request.seed = 42;
	char *body NB_CLEANUP(cJSON_FreeTextOwner) = nullptr;
	ASSERT_EQ(image_volcengine_request_body_create(&image_model, &request, &body), NB_OK);
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(body);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(json, "seed")), 42);
}

TEST(ImageGen, EmitsFreeformStyleAndTransparentPngOptionsInTheProviderRequest)
{
	AgentHttpServer server;
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "openai");
	std::strcpy(image_model.model_id, "gpt-image-2");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::strcpy(image_model.extra_body_json, "{\"background\":\"transparent\"}");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_LT(base.size(), sizeof(image_model.api_base));
	std::memcpy(image_model.api_base, base.c_str(), base.size() + 1);
	struct image_result result = {};
	EXPECT_NE(image_gen_create(&image_model, "A product", "Soft editorial lighting",
				   "1024x1024", nullptr, 0, "/tmp", &result),
		  NB_OK);
	const auto requests = server.snapshot();
	ASSERT_EQ(requests.size(), 1U);
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(requests[0].c_str());
	ASSERT_NE(body, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(body, "prompt")),
		     "Style: Soft editorial lighting\nA product");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(body, "background")), "transparent");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(body, "output_format")), "png");
}

TEST(ImageEdit, RectanglePreservesEveryOutsideRgbaPixelAndNormalizesTheFullFrame)
{
	char directory[] = "/tmp/morph-image-region-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::string candidate = std::string(directory) + "/candidate.png";
	std::string output = std::string(directory) + "/output.png";
	std::vector<unsigned char> original(5 * 4 * 4);
	for (size_t index = 0; index < original.size(); index++)
		original[index] = static_cast<unsigned char>(index * 3);

	unsigned char replacement[] = {240, 20, 50, 130, 240, 20, 50, 130,
				       240, 20, 50, 130, 240, 20, 50, 130};
	ASSERT_TRUE(stbi_write_png(source.c_str(), 5, 4, 4, original.data(), 5 * 4));
	ASSERT_TRUE(stbi_write_png(candidate.c_str(), 2, 2, 4, replacement, 2 * 4));
	struct image_edit_region region = {1, 1, 3, 2};
	ASSERT_EQ(image_composite_edit_file(source.c_str(), candidate.c_str(), &region, nullptr,
					  output.c_str()), NB_OK);
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels = stbi_load(output.c_str(), &width, &height, &channels, 4);
	ASSERT_NE(pixels, nullptr);
	EXPECT_EQ(width, 5);
	EXPECT_EQ(height, 4);
	EXPECT_EQ(channels, 4);
	for (int y = 0; y < 4; y++) {
		for (int x = 0; x < 5; x++) {
			size_t offset = static_cast<size_t>(y * 5 + x) * 4;
			bool inside = x >= 1 && x < 4 && y >= 1 && y < 3;
			for (size_t channel = 0; channel < 4; channel++)
				EXPECT_EQ(pixels[offset + channel],
					  inside ? replacement[channel] : original[offset + channel]);
		}
	}

	stbi_image_free(pixels);
	pixels = stbi_load(source.c_str(), &width, &height, &channels, 4);
	ASSERT_NE(pixels, nullptr);
	EXPECT_EQ(memcmp(pixels, original.data(), original.size()), 0);
	stbi_image_free(pixels);
	std::filesystem::remove_all(directory);
}

TEST(ImageEdit, RectangleUnionPreservesOutsidePixelsAndNormalizesOnlyOneCandidate)
{
	char directory[] = "/tmp/morph-image-union-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::string candidate = std::string(directory) + "/candidate.png";
	std::string output = std::string(directory) + "/output.png";
	std::vector<unsigned char> original(8 * 6 * 4);
	for (size_t index = 0; index < original.size(); index++)
		original[index] = static_cast<unsigned char>(index * 7 + 11);

	std::vector<unsigned char> replacement(4 * 4 * 4, 210);
	ASSERT_TRUE(stbi_write_png(source.c_str(), 8, 6, 4, original.data(), 8 * 4));
	ASSERT_TRUE(stbi_write_png(candidate.c_str(), 4, 4, 4, replacement.data(), 4 * 4));
	struct image_edit_region regions[] = {{1, 1, 3, 2}, {2, 2, 3, 2}, {6, 0, 2, 2}};
	ASSERT_EQ(image_composite_edit_regions_file(source.c_str(), candidate.c_str(), regions,
						    3, output.c_str()), NB_OK);
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels = stbi_load(output.c_str(), &width, &height, &channels, 4);
	ASSERT_NE(pixels, nullptr);
	EXPECT_EQ(width, 8);
	EXPECT_EQ(height, 6);
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			bool inside = (x >= 1 && x < 4 && y >= 1 && y < 3) ||
				      (x >= 2 && x < 5 && y >= 2 && y < 4) ||
				      (x >= 6 && y < 2);
			size_t offset = static_cast<size_t>(y * width + x) * 4;
			for (size_t channel = 0; channel < 4; channel++)
				EXPECT_EQ(pixels[offset + channel],
					  inside ? 210 : original[offset + channel]);
		}
	}

	stbi_image_free(pixels);
	std::filesystem::remove(output);
	regions[2].width = 3;
	EXPECT_EQ(image_composite_edit_regions_file(source.c_str(), candidate.c_str(), regions,
						    3, output.c_str()), NB_ERR_INVAL);
	EXPECT_FALSE(std::filesystem::exists(output));
	EXPECT_EQ(image_composite_edit_regions_file(source.c_str(), candidate.c_str(), regions,
						    0, output.c_str()), NB_ERR_INVAL);
	EXPECT_EQ(image_composite_edit_regions_file(source.c_str(), candidate.c_str(), regions,
						    9, output.c_str()), NB_ERR_INVAL);
	std::filesystem::remove_all(directory);
}

TEST(ImageEdit, AlphaMaskPreservesProtectedPixelsAndBlendsOnlyItsSelectedBoundary)
{
	char directory[] = "/tmp/morph-image-mask-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::string candidate = std::string(directory) + "/candidate.png";
	std::string mask_path = std::string(directory) + "/mask.png";
	std::string output = std::string(directory) + "/output.png";
	std::vector<unsigned char> original(3 * 2 * 4, 80);
	std::vector<unsigned char> replacement(3 * 2 * 4, 200);
	std::vector<unsigned char> mask(3 * 2 * 4, 255);
	mask[3] = 0;
	mask[7] = 128;
	original[11] = 0;
	ASSERT_TRUE(stbi_write_png(source.c_str(), 3, 2, 4, original.data(), 3 * 4));
	ASSERT_TRUE(stbi_write_png(candidate.c_str(), 3, 2, 4, replacement.data(), 3 * 4));
	ASSERT_TRUE(stbi_write_png(mask_path.c_str(), 3, 2, 4, mask.data(), 3 * 4));
	ASSERT_EQ(image_composite_edit_file(source.c_str(), candidate.c_str(), nullptr,
					  mask_path.c_str(), output.c_str()), NB_OK);
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels = stbi_load(output.c_str(), &width, &height, &channels, 4);
	ASSERT_NE(pixels, nullptr);
	for (size_t index = 0; index < original.size(); index++) {
		unsigned int amount = 255u - mask[index / 4 * 4 + 3];
		unsigned char expected = static_cast<unsigned char>(
			(static_cast<unsigned int>(original[index]) * (255u - amount) +
			 static_cast<unsigned int>(replacement[index]) * amount + 127u) / 255u);
		EXPECT_EQ(pixels[index], expected);
	}

	stbi_image_free(pixels);
	EXPECT_EQ(image_composite_edit_file(source.c_str(), candidate.c_str(), nullptr,
					  mask_path.c_str(), source.c_str()), NB_ERR_INVAL);
	std::filesystem::remove_all(directory);
}

TEST(ImageEdit, RejectsInvalidMasksAndRegionsBeforePublishingAnOutput)
{
	char directory[] = "/tmp/morph-image-edit-invalid-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::string mask = std::string(directory) + "/mask.png";
	std::string output = std::string(directory) + "/output.png";
	ASSERT_EQ(create_solid_png(source.c_str(), 8, 6), NB_OK);
	std::vector<unsigned char> opaque_rgb(8 * 6 * 3, 255);
	ASSERT_TRUE(stbi_write_png(mask.c_str(), 8, 6, 3, opaque_rgb.data(), 8 * 3));
	EXPECT_EQ(image_composite_edit_file(source.c_str(), source.c_str(), nullptr,
					  mask.c_str(), output.c_str()), NB_ERR_FORMAT);
	struct image_edit_region region = {7, 5, 2, 2};
	EXPECT_EQ(image_composite_edit_file(source.c_str(), source.c_str(), &region, nullptr,
					  output.c_str()), NB_ERR_INVAL);
	EXPECT_FALSE(std::filesystem::exists(output));
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, SingleRegionCompositesTheMockProviderResultAtExactSourceCoordinates)
{
	char directory[] = "/tmp/morph-inpaint-strict-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::string candidate = std::string(directory) + "/candidate.png";
	std::vector<unsigned char> original(8 * 6 * 4, 70);
	std::vector<unsigned char> replacement(4 * 4 * 4, 210);
	ASSERT_TRUE(stbi_write_png(source.c_str(), 8, 6, 4, original.data(), 8 * 4));
	ASSERT_TRUE(stbi_write_png(candidate.c_str(), 4, 4, 4, replacement.data(), 4 * 4));
	char *encoded NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(image_file_payload_copy(candidate.c_str(), "", 65536, &encoded), NB_OK);
	std::string body = std::string("{\"data\":[{\"b64_json\":\"") + encoded + "\"}]}";
	AgentHttpServer server;
	server.respond_http = [body](const std::string &) {
		return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n"
		       "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
	};
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "openai");
	std::strcpy(image_model.model_id, "gpt-image-2");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_EQ(nb_str_copy_to(nb_str_from_cstr(base.c_str()), image_model.api_base,
				  sizeof(image_model.api_base)), NB_OK);
	ASSERT_EQ(img_gen_init(&reg, &image_model, nullptr), NB_OK);
	struct image_input_snapshot captured NB_CLEANUP(image_input_snapshot_cleanup) = {};
	ASSERT_EQ(image_input_snapshot_create(source.c_str(), directory, &captured), NB_OK);
	std::string arguments = R"({"size":"1024x1024","prompt":"Edit the scarf",)"
		R"("reference_images":[")" + source + R"("],)"
		R"("regions":[{"bbox":[0,0,1,1],"prompt":"Red scarf"}]})";
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	ASSERT_EQ(tool_exec(&reg, "img_gen", arguments.c_str(), &result), NB_OK);
	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(result.text.ptr);
	const cJSON *entry = cJSON_GetObjectItem(response, "meta");
	ASSERT_NE(entry, nullptr) << result.text.ptr;
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(entry, "protected_pixels_preserved")));
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(entry, "normalized_full_frame")));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(entry, "source_sha256")),
		     captured.sha256);
	ASSERT_EQ(result.artifacts.count, 1);
	const char *output = result.artifacts.items[0].path;
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels = stbi_load(output, &width, &height, &channels, 4);
	ASSERT_NE(pixels, nullptr);
	EXPECT_EQ(width, 8);
	EXPECT_EQ(height, 6);
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			bool inside = x == 0 && y == 0;
			for (int channel = 0; channel < 4; channel++)
				EXPECT_EQ(pixels[(y * width + x) * 4 + channel], inside ? 210 : 70);
		}
	}

	stbi_image_free(pixels);
	const auto requests = server.snapshot();
	ASSERT_EQ(requests.size(), 1U);
	EXPECT_NE(requests[0].find("Return the entire source frame"), std::string::npos);
	std::filesystem::remove(output);
	EXPECT_FALSE(std::filesystem::exists(std::string(output).substr(0, strlen(output) - 9)));
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, RegionBatchUsesOneEditOnlyProviderRequestAndPreservesTheFrozenUnion)
{
	char directory[] = "/tmp/morph-batch-inpaint-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::string candidate = std::string(directory) + "/candidate.png";
	std::vector<unsigned char> original(8 * 6 * 4);
	for (size_t index = 0; index < original.size(); index++)
		original[index] = static_cast<unsigned char>(index * 7 + 11);

	std::vector<unsigned char> replacement(4 * 4 * 4, 210);
	ASSERT_TRUE(stbi_write_png(source.c_str(), 8, 6, 4, original.data(), 8 * 4));
	ASSERT_TRUE(stbi_write_png(candidate.c_str(), 4, 4, 4, replacement.data(), 4 * 4));
	struct image_input_snapshot captured NB_CLEANUP(image_input_snapshot_cleanup) = {};
	ASSERT_EQ(image_input_snapshot_create(source.c_str(), directory, &captured), NB_OK);
	char *encoded NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(image_file_payload_copy(candidate.c_str(), "", 65536, &encoded), NB_OK);
	std::string body = std::string("{\"data\":[{\"b64_json\":\"") + encoded + "\"}]}";
	AgentHttpServer server;
	server.respond_http = [body, source](const std::string &) {
		std::vector<unsigned char> overwritten(8 * 6 * 4, 150);
		stbi_write_png(source.c_str(), 8, 6, 4, overwritten.data(), 8 * 4);
		return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n"
		       "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
	};
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "volcengine");
	std::strcpy(image_model.model_id, "doubao-seedream-4-0-250828");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_EQ(nb_str_copy_to(nb_str_from_cstr(base.c_str()), image_model.api_base,
				  sizeof(image_model.api_base)), NB_OK);
	struct image_capabilities capabilities = {};
	ASSERT_EQ(image_gen_capabilities(&image_model, &capabilities), NB_OK);
	ASSERT_TRUE(capabilities.supports_edit);
	ASSERT_FALSE(capabilities.supports_mask);
	ASSERT_EQ(img_gen_init(&reg, &image_model, nullptr), NB_OK);
	std::string arguments = R"({"size":"2k","prompt":"Match the watercolor style",)"
		R"("reference_images":[")" + source + R"(",")" + candidate + R"("],)"
		R"("regions":[{"bbox":[1,1,3,2],"prompt":"1. Red scarf"},)"
		R"({"bbox":[2,2,3,2],"prompt":"2. Blue coat"},)"
		R"({"bbox":[6,0,2,2],"prompt":"3. Yellow sun"}]})";
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	ASSERT_EQ(tool_exec(&reg, "img_gen", arguments.c_str(), &result), NB_OK)
		<< result.text.ptr;
	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(result.text.ptr);
	const cJSON *entry = cJSON_GetObjectItem(response, "meta");
	ASSERT_NE(entry, nullptr) << result.text.ptr;
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(entry, "edits_applied")), 3);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(entry, "provider_requests")), 1);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(entry, "protected_pixels_preserved")));
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(entry, "normalized_full_frame")));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(entry, "source_sha256")),
		     captured.sha256);
	ASSERT_EQ(result.artifacts.count, 1);
	const char *output = result.artifacts.items[0].path;
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels = stbi_load(output, &width, &height, &channels, 4);
	ASSERT_NE(pixels, nullptr);
	EXPECT_EQ(width, 8);
	EXPECT_EQ(height, 6);
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			bool inside = (x >= 1 && x < 4 && y >= 1 && y < 3) ||
				      (x >= 2 && x < 5 && y >= 2 && y < 4) || (x >= 6 && y < 2);
			size_t offset = static_cast<size_t>(y * width + x) * 4;
			for (size_t channel = 0; channel < 4; channel++)
				EXPECT_EQ(pixels[offset + channel],
					  inside ? 210 : original[offset + channel]);
		}
	}

	stbi_image_free(pixels);
	const auto requests = server.snapshot();
	ASSERT_EQ(requests.size(), 1U);
	EXPECT_NE(requests[0].find("image#1"), std::string::npos);
	EXPECT_NE(requests[0].find("\"image\":["), std::string::npos);
	EXPECT_NE(requests[0].find("Region 1: x=1, y=1, width=3, height=2"), std::string::npos);
	EXPECT_NE(requests[0].find("2. Blue coat"), std::string::npos);
	EXPECT_NE(requests[0].find("3. Yellow sun"), std::string::npos);
	EXPECT_NE(requests[0].find("Common direction for all regions: Match the watercolor style"),
		  std::string::npos);
	EXPECT_NE(requests[0].find("entire source frame"), std::string::npos);
	EXPECT_EQ(requests[0].find("\"mask\""), std::string::npos);
	std::filesystem::remove(output);
	std::filesystem::remove(std::string(output).substr(0, std::string(output).size() - 9));
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, InvalidBatchRegionsAndChangedSourcesNeverReachTheProvider)
{
	char directory[] = "/tmp/morph-invalid-batch-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	ASSERT_EQ(create_solid_png(source.c_str(), 8, 6), NB_OK);
	struct image_input_snapshot captured NB_CLEANUP(image_input_snapshot_cleanup) = {};
	ASSERT_EQ(image_input_snapshot_create(source.c_str(), directory, &captured), NB_OK);
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		return "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n\r\n";
	};
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "volcengine");
	std::strcpy(image_model.model_id, "doubao-seedream-4-0-250828");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_EQ(nb_str_copy_to(nb_str_from_cstr(base.c_str()), image_model.api_base,
				  sizeof(image_model.api_base)), NB_OK);
	ASSERT_EQ(img_gen_init(&reg, &image_model, nullptr), NB_OK);
	std::string valid = R"({"size":"2k","prompt":"Edit",)"
		R"("reference_images":[")" + source + R"("],)"
		R"("regions":[{"bbox":[1,1,2,2],"prompt":"1. Scarf"},)"
		R"({"bbox":[5,3,2,2],"prompt":"2. Coat"}]})";
	for (int invalid_case = 0; invalid_case < 12; invalid_case++) {
		cJSON *arguments NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(valid.c_str());
		ASSERT_NE(arguments, nullptr);
		cJSON *boxes = cJSON_GetObjectItem(arguments, "regions");
		cJSON *second = cJSON_GetArrayItem(boxes, 1);
		cJSON *bbox = cJSON_GetObjectItem(second, "bbox");
		if (invalid_case == 0) {
			cJSON_AddStringToObject(arguments, "mask", "mask.png");
		} else if (invalid_case == 1) {
			cJSON_AddStringToObject(arguments, "background", "transparent");
		} else if (invalid_case == 2) {
			cJSON_AddNumberToObject(arguments, "source_height", 6);
		} else if (invalid_case == 3) {
			cJSON_ReplaceItemInObjectCaseSensitive(second, "prompt",
				cJSON_CreateString("  \t"));
		} else if (invalid_case == 4) {
			cJSON_SetNumberValue(cJSON_GetArrayItem(bbox, 0), 7);
		} else if (invalid_case == 5) {
			cJSON_AddNumberToObject(arguments, "source_width", 9);
		} else if (invalid_case == 6) {
			cJSON_SetNumberValue(cJSON_GetArrayItem(bbox, 2), 0);
		} else if (invalid_case == 7) {
			for (int extra = 0; extra < 7; extra++)
				ASSERT_TRUE(cJSON_AddItemToArray(boxes,
					cJSON_Duplicate(second, true)));
		} else if (invalid_case == 8) {
			cJSON *images = cJSON_GetObjectItem(arguments, "reference_images");
			cJSON_DeleteItemFromArray(images, 0);
		} else if (invalid_case == 9) {
			cJSON_DeleteItemFromArray(bbox, 1);
		} else if (invalid_case == 10) {
			cJSON_AddObjectToObject(arguments, "annotation");
		} else {
			cJSON_AddStringToObject(arguments, "source_sha256", captured.sha256);
		}

		char *text NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(arguments);
		ASSERT_NE(text, nullptr);
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		EXPECT_NE(tool_exec(&reg, "img_gen", text, &result), NB_OK) << invalid_case;
		EXPECT_EQ(server.snapshot().size(), 0U) << invalid_case;
	}

	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, RejectsSourceOverwriteAfterPreviewBeforeAnyProviderCall)
{
	char directory[] = "/tmp/morph-pinned-source-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::vector<unsigned char> original(4 * 3 * 4, 40);
	ASSERT_TRUE(stbi_write_png(source.c_str(), 4, 3, 4, original.data(), 4 * 4));
	struct image_input_snapshot captured NB_CLEANUP(image_input_snapshot_cleanup) = {};
	ASSERT_EQ(image_input_snapshot_create(source.c_str(), directory, &captured), NB_OK);
	std::fill(original.begin(), original.end(), 190);
	ASSERT_TRUE(stbi_write_png(source.c_str(), 4, 3, 4, original.data(), 4 * 4));
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		return "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n\r\n";
	};
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "openai");
	std::strcpy(image_model.model_id, "gpt-image-2");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_EQ(nb_str_copy_to(nb_str_from_cstr(base.c_str()), image_model.api_base,
				  sizeof(image_model.api_base)), NB_OK);
	ASSERT_EQ(img_gen_init(&reg, &image_model, nullptr), NB_OK);
	struct tool_spec guard = {};
	guard.name = "source_guard";
	guard.input_schema = "{\"type\":\"object\"}";
	guard.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	guard.user_data = &captured;
	guard.exec = [](const char *, struct tool_result *, void *) -> int { return NB_OK; };
	guard.validate_call = [](void *data, const char *, const char *,
				 const struct tool_runtime_context *runtime, bool authorized) -> int {
		if (authorized) {
			auto snapshot = static_cast<struct image_input_snapshot *>(data);
			std::memcpy(runtime->image_source->sha256, snapshot->sha256,
				sizeof(snapshot->sha256));
		}

		return NB_OK;
	};
	ASSERT_EQ(tool_register_borrow(&reg, &guard), NB_OK);
	struct tool_runtime_context runtime = {};
	std::string common = R"({"size":"1024x1024",)";
	std::string generation = common + "\"prompt\":\"Change scarf\",\"reference_images\":[\"" +
		source + "\"]}";
	std::string inpaint = common + R"("prompt":"Edit","reference_images":[")" +
		source + R"("],"regions":[{"bbox":[0,0,1,1],"prompt":"Change scarf"}]})";
	struct tool_result generation_result NB_CLEANUP(tool_result_cleanup) = {};
	generation_result.runtime = &runtime;
	EXPECT_NE(tool_exec(&reg, "img_gen", generation.c_str(), &generation_result), NB_OK);
	ASSERT_NE(generation_result.text.ptr, nullptr);
	EXPECT_NE(strstr(generation_result.text.ptr, "Source image changed"), nullptr);
	struct tool_result inpaint_result NB_CLEANUP(tool_result_cleanup) = {};
	inpaint_result.runtime = &runtime;
	EXPECT_NE(tool_exec(&reg, "img_gen", inpaint.c_str(), &inpaint_result), NB_OK);
	ASSERT_NE(inpaint_result.text.ptr, nullptr);
	EXPECT_NE(strstr(inpaint_result.text.ptr, "Source image changed"), nullptr);
	EXPECT_EQ(server.snapshot().size(), 0U);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, RejectsAutoOrientedSourceBeforeStrictEditsReachTheProvider)
{
	char directory[] = "/tmp/morph-oriented-source-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.jpg";
	std::string mask = std::string(directory) + "/mask.png";
	std::vector<unsigned char> original(4 * 3 * 3, 40);
	std::vector<unsigned char> mask_pixels(4 * 3 * 4, 255);
	ASSERT_TRUE(stbi_write_jpg(source.c_str(), 4, 3, 3, original.data(), 95));
	ASSERT_TRUE(stbi_write_png(mask.c_str(), 4, 3, 4, mask_pixels.data(), 4 * 4));
	nb_buf jpeg NB_CLEANUP(nb_buf_cleanup) = {};
	nb_buf oriented NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ(nb_file_read_all(source.c_str(), &jpeg, 65536, nullptr), NB_OK);
	const unsigned char exif[] = {
		0xff, 0xe1, 0, 34, 'E', 'x', 'i', 'f', 0, 0,
		'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0,
		0x12, 1, 3, 0, 1, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0,
	};
	ASSERT_TRUE(nb_buf_append(&oriented, jpeg.ptr, 2));
	ASSERT_TRUE(nb_buf_append(&oriented, exif, sizeof(exif)));
	ASSERT_TRUE(nb_buf_append(&oriented, jpeg.ptr + 2, jpeg.len - 2));
	ASSERT_EQ(nb_file_write_all_atomic(source.c_str(), oriented.ptr, oriented.len,
					   nullptr, nullptr),
		  NB_OK);
	struct image_input_snapshot captured NB_CLEANUP(image_input_snapshot_cleanup) = {};
	ASSERT_EQ(image_input_snapshot_create(source.c_str(), directory, &captured), NB_OK);
	EXPECT_EQ(captured.orientation, 3);
	EXPECT_EQ(captured.width, 4);
	EXPECT_EQ(captured.height, 3);
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		return "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n\r\n";
	};
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "openai");
	std::strcpy(image_model.model_id, "gpt-image-2");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_EQ(nb_str_copy_to(nb_str_from_cstr(base.c_str()), image_model.api_base,
				  sizeof(image_model.api_base)), NB_OK);
	ASSERT_EQ(img_gen_init(&reg, &image_model, nullptr), NB_OK);
	std::string common = R"({"size":"1024x1024",)";
	std::string generation = common + "\"prompt\":\"Change scarf\",\"mask\":\"" + mask +
		"\",\"reference_images\":[\"" + source + "\"]}";
	std::string inpaint = common + R"("prompt":"Edit","reference_images":[")" +
		source + R"("],"regions":[{"bbox":[0,0,1,1],"prompt":"Change scarf"}]})";
	struct tool_result generation_result NB_CLEANUP(tool_result_cleanup) = {};
	EXPECT_NE(tool_exec(&reg, "img_gen", generation.c_str(), &generation_result), NB_OK);
	ASSERT_NE(generation_result.text.ptr, nullptr);
	EXPECT_NE(strstr(generation_result.text.ptr, "normalized image orientation"), nullptr);
	struct tool_result inpaint_result NB_CLEANUP(tool_result_cleanup) = {};
	EXPECT_NE(tool_exec(&reg, "img_gen", inpaint.c_str(), &inpaint_result), NB_OK);
	ASSERT_NE(inpaint_result.text.ptr, nullptr);
	EXPECT_NE(strstr(inpaint_result.text.ptr, "normalized image orientation"), nullptr);
	EXPECT_EQ(server.snapshot().size(), 0U);
	std::filesystem::remove_all(directory);
}

TEST(ImageGen, RejectsAnOpaqueProviderResultWhenTransparencyWasRequested)
{
	char directory[] = "/tmp/morph-provider-transparency-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/opaque.png";
	ASSERT_EQ(create_solid_png(source.c_str(), 4, 3), NB_OK);
	char *encoded NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(image_file_payload_copy(source.c_str(), "", 65536, &encoded), NB_OK);
	std::string body = std::string("{\"data\":[{\"b64_json\":\"") + encoded + "\"}]}";
	AgentHttpServer server;
	server.respond_http = [body](const std::string &) {
		return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n"
		       "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
	};
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "openai");
	std::strcpy(image_model.model_id, "gpt-image-2");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::strcpy(image_model.extra_body_json, "{\"background\":\"transparent\"}");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_EQ(nb_str_copy_to(nb_str_from_cstr(base.c_str()), image_model.api_base,
				  sizeof(image_model.api_base)), NB_OK);
	struct image_result result = {};
	EXPECT_EQ(image_gen_create(&image_model, "Remove background", nullptr, "1024x1024",
				   nullptr, 0, directory, &result), NB_ERR_FORMAT);
	EXPECT_NE(strstr(image_model.result.last_error, "no transparent pixels"), nullptr);
	EXPECT_EQ(server.snapshot().size(), 1U);
	std::filesystem::remove_all(directory);
}

TEST(ImageGen, MaskedProviderResultRestoresProtectedPixelsAndRejectsMismatchedMasksBeforeHttp)
{
	char directory[] = "/tmp/morph-provider-mask-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string source = std::string(directory) + "/source.png";
	std::string candidate = std::string(directory) + "/candidate.png";
	std::string mask_path = std::string(directory) + "/mask.png";
	ASSERT_EQ(create_solid_png(source.c_str(), 4, 3), NB_OK);
	std::vector<unsigned char> replacement(4 * 3 * 4, 180);
	std::vector<unsigned char> mask(4 * 3 * 4, 255);
	mask[3] = 0;
	ASSERT_TRUE(stbi_write_png(candidate.c_str(), 4, 3, 4, replacement.data(), 4 * 4));
	ASSERT_TRUE(stbi_write_png(mask_path.c_str(), 4, 3, 4, mask.data(), 4 * 4));
	char *encoded NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(image_file_payload_copy(candidate.c_str(), "", 65536, &encoded), NB_OK);
	std::string body = std::string("{\"data\":[{\"b64_json\":\"") + encoded + "\"}]}";
	AgentHttpServer server;
	server.respond_http = [body, source](const std::string &) {
		std::vector<unsigned char> changed(4 * 3 * 4, 15);
		stbi_write_png(source.c_str(), 4, 3, 4, changed.data(), 4 * 4);
		return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n"
		       "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
	};
	server.start();
	struct model image_model = {};
	std::strcpy(image_model.provider, "openai");
	std::strcpy(image_model.model_id, "gpt-image-2");
	std::strcpy(image_model.api_key, "fixture-not-a-real-key");
	std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	ASSERT_EQ(nb_str_copy_to(nb_str_from_cstr(base.c_str()), image_model.api_base,
				  sizeof(image_model.api_base)), NB_OK);
	const char *references[] = {source.c_str()};
	struct image_result result = {};
	ASSERT_EQ(image_gen_create_masked(&image_model, "Edit the masked area", nullptr,
		"1024x1024", references, 1, mask_path.c_str(), directory, &result), NB_OK);
	EXPECT_TRUE(result.protected_pixels_preserved);
	EXPECT_EQ(result.width, 4);
	EXPECT_EQ(result.height, 3);
	EXPECT_EQ(result.source_width, 4);
	EXPECT_EQ(result.candidate_height, 3);
	EXPECT_EQ(strlen(result.source_sha256), 64U);
	struct image_input_snapshot changed_source NB_CLEANUP(image_input_snapshot_cleanup) = {};
	ASSERT_EQ(image_input_snapshot_create(source.c_str(), directory, &changed_source), NB_OK);
	EXPECT_STRNE(result.source_sha256, changed_source.sha256);
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels = stbi_load(result.path, &width, &height, &channels, 4);
	ASSERT_NE(pixels, nullptr);
	for (int channel = 0; channel < 4; channel++)
		EXPECT_EQ(pixels[channel], 180);

	EXPECT_EQ(pixels[4], 0x40);
	EXPECT_EQ(pixels[5], 0x80);
	EXPECT_EQ(pixels[6], 0xc0);
	EXPECT_EQ(pixels[7], 255);
	stbi_image_free(pixels);
	ASSERT_EQ(server.snapshot().size(), 1U);
	EXPECT_NE(server.snapshot()[0].find("Return the entire source frame"), std::string::npos);
	ASSERT_EQ(create_solid_png(mask_path.c_str(), 3, 3), NB_OK);
	EXPECT_EQ(image_gen_create_masked(&image_model, "Edit", nullptr, "1024x1024",
		references, 1, mask_path.c_str(), directory, &result), NB_ERR_INVAL);
	EXPECT_EQ(server.snapshot().size(), 1U);
	std::filesystem::remove_all(directory);
}

TEST_F(ImgGenToolTest, NetworkTimeoutPolicyOwnsGenerationAndEdits)
{
	ASSERT_EQ(img_gen_init(&reg, nullptr, nullptr), NB_OK);
	EXPECT_TRUE(tool_has_flag(&reg, "img_gen", TOOL_FLAG_OWNS_TIMEOUT));
	auto entry = tool_borrow(&reg, "img_gen");
	ASSERT_NE(entry, nullptr);
	cJSON *schema NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(entry->desc.input_schema);
	cJSON *fields = cJSON_GetObjectItem(schema, "properties");
	ASSERT_EQ(cJSON_GetArraySize(fields), 8);
	for (const char *key : {"prompt", "reference_images", "regions", "size", "model_key",
				"background", "mask", "seed"})
		EXPECT_TRUE(cJSON_HasObjectItem(fields, key)) << key;

	for (const char *key : {"style", "model", "reference_image", "source_sha256",
				"source_width", "source_height"}) {
		std::string args = std::string(R"({"prompt":"test",")") + key + R"(":"bad"})";
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		EXPECT_EQ(tool_exec(&reg, "img_gen", args.c_str(), &result), NB_ERR_INVAL);
	}


	model image{};
	auto defaults = image_provider_timeouts(&image);
	EXPECT_EQ(defaults.connect_ms, 30000);
	EXPECT_EQ(defaults.idle_ms, 300000);
	EXPECT_EQ(defaults.total_ms, 0);
	EXPECT_EQ(defaults.response_ms, 0);
}

static void image_network_model(model *image, const AgentHttpServer &server)
{
	std::strcpy(image->provider, "volcengine");
	std::strcpy(image->model_id, "doubao-seedream-5-0-flash-260915");
	std::strcpy(image->api_key, "fixture");
	std::snprintf(image->api_base, sizeof(image->api_base), "http://127.0.0.1:%d",
		server.port);
	image->idle_timeout_seconds = 1;
}

static std::string image_http_result(const std::string &body)
{
	return "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
		std::to_string(body.size()) + "\r\n\r\n" + body;
}

TEST_F(ImgGenToolTest, SizeCorrectionsRespectBothPixelBoundsWithoutDuplicateRequests)
{
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		return image_http_result(R"({"data":[{"b64_json":")"
			"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk"
			"+A8AAQUBAScY42YAAAAASUVORK5CYII=" R"("}]})");
	};
	server.start();
	model image{};
	image_network_model(&image, server);
	ASSERT_EQ(img_gen_init(&reg, &image, nullptr), NB_OK);
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	ASSERT_NE(state, nullptr);
	struct tool_runtime_context runtime{};
	runtime.recovery = state.get();
	runtime.models.image = &image;
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	result.runtime = &runtime;
	auto submit = [&](const char *size) {
		std::string args = std::string(R"({"prompt":"page","size":")") + size + R"("})";
		return tool_exec(&reg, "img_gen", args.c_str(), &result);
	};

	ASSERT_EQ(submit(""), NB_ERR_INVAL);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "invalid_arguments"), nullptr);
	for (const char *size : {"1920x1200", "2560x1439", "4096x4097"}) {
		ASSERT_EQ(submit(size), NB_ERR_INVAL) << size;
		EXPECT_EQ(result.failure.phase, MEDIA_PHASE_PREPARE);
		EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CORRECTABLE);
		EXPECT_STREQ(result.failure.field, "size");
		EXPECT_EQ(result.artifacts.count, 0);
		const auto *error = cJSON_GetObjectItem(result.envelope, "error");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")),
			"invalid_arguments");
		const char *message = cJSON_GetStringValue(cJSON_GetObjectItem(error, "message"));
		ASSERT_NE(message, nullptr);
		for (const char *hint : {"img_gen", "size", size, "3686400", "16777216", "2k"})
			EXPECT_NE(strstr(message, hint), nullptr) << message;
	}

	EXPECT_EQ(submit("1920x1200"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	EXPECT_TRUE(server.snapshot().empty());
	for (const char *size : {"2560x1440", "4096x4096"}) {
		ASSERT_EQ(submit(size), NB_OK) << result.text.ptr;
		ASSERT_EQ(result.artifacts.count, 1);
		EXPECT_EQ(unlink(result.artifacts.items[0].path), 0);
	}

	EXPECT_EQ(submit("4096x4097"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.snapshot().size(), 2u);
}

TEST_F(ImgGenToolTest, LocalErrorsPreserveProviderCorrectionAndPendingGuards)
{
	AgentHttpServer server;
	server.respond_http = [](const std::string &request) {
		const std::string body = R"({"error":{"code":"InvalidParameter","param":"size"}})";
		std::string status = request.find("uncertain") == std::string::npos
			? "400 Bad Request" : "503 Service Unavailable";
		return "HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Length: " +
			std::to_string(body.size()) + "\r\n\r\n" + body;
	};
	server.start();
	model image{};
	image_network_model(&image, server);
	ASSERT_EQ(img_gen_init(&reg, &image, nullptr), NB_OK);
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	ASSERT_NE(state, nullptr);
	struct tool_runtime_context runtime{};
	runtime.recovery = state.get();
	runtime.models.image = &image;
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	result.runtime = &runtime;
	auto run = [&](const char *args) { return tool_exec(&reg, "img_gen", args, &result); };
	ASSERT_EQ(guardrail_reserve_media(state.get(), "img_gen", "page"), NB_OK);
	ASSERT_EQ(guardrail_reserve_media(state.get(), "img_gen", "edit"), NB_OK);
	const char *original = R"({"prompt":"page","size":"2k"})";
	const char *invalid = R"({"prompt":"page","size":"1920x1200"})";
	const char *no_source = R"({"prompt":"edit","regions":[{"bbox":[0,0,1,1],"prompt":"a"}]})";
	ASSERT_EQ(run(original), MORPH_ERR_API);
	ASSERT_EQ(result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	EXPECT_EQ(result.failure.phase, MEDIA_PHASE_SUBMIT);
	ASSERT_EQ(run(invalid), NB_ERR_INVAL);
	ASSERT_EQ(run(no_source), NB_ERR_INVAL);
	EXPECT_EQ(result.failure.phase, MEDIA_PHASE_PREPARE);
	EXPECT_NE(strstr(result.text.ptr, "invalid_regions"), nullptr);
	EXPECT_EQ(run(original), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.phase, MEDIA_PHASE_SUBMIT);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	EXPECT_EQ(server.snapshot().size(), 1u);
	EXPECT_EQ(run(R"({"size":"2k","prompt":"page"})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(run(R"({"prompt":"page","size":"4k","seed":8})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(run(R"({"prompt":"rewrite","size":"4k"})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.snapshot().size(), 1u);
	EXPECT_EQ(run(R"({"size":"4k","prompt":"page"})"), MORPH_ERR_API);
	EXPECT_EQ(run(R"({"prompt":"page","size":"2816x1584"})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_FATAL);
	EXPECT_EQ(server.snapshot().size(), 2u);

	guardrail_recovery_reset(state.get());
	ASSERT_EQ(run(no_source), NB_ERR_INVAL);
	ASSERT_EQ(run(invalid), NB_ERR_INVAL);
	ASSERT_NE(run(R"({"prompt":"uncertain"})"), NB_OK);
	ASSERT_EQ(result.failure.kind, TOOL_FAILURE_PENDING);
	EXPECT_EQ(run(original), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_PENDING);
	EXPECT_EQ(server.snapshot().size(), 3u);
}

TEST(ImageGen, ClosedEndpointOnlySwitchesModelsForVolcengineImageRequests)
{
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		const std::string body = R"({"error":{"code":"InvalidEndpoint.ClosedEndpoint"}})";
		return "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: " +
			std::to_string(body.size()) + "\r\n\r\n" + body;
	};
	server.start();
	struct image_reference_files files NB_CLEANUP(image_reference_files_cleanup) = {
		"/tmp/morph_image_failure_XXXXXX"};
	ASSERT_NE(mkdtemp(files.directory), nullptr);
	std::string source = std::string(files.directory) + "/source.png";
	ASSERT_EQ(create_solid_png(source.c_str(), 16, 16), NB_OK);
	const char *references[] = {source.c_str()};
	struct model image = {};
	image_network_model(&image, server);
	struct image_result result = {};
	ASSERT_EQ(image_gen_create(&image, "test", nullptr, "2k", nullptr, 0, files.directory,
				   &result), MORPH_ERR_API);
	EXPECT_EQ(image.result.failure.kind, TOOL_FAILURE_ENDPOINT_CLOSED);

	/* Explicit wire adapter overrides the provider for both JSON and multipart. */
	std::strcpy(image.adapter, "openai-images");
	std::strcpy(image.model_id, "gpt-image-2");
	for (bool edit : {false, true}) {
		ASSERT_EQ(image_gen_create(&image, "test", nullptr, "1024x1024",
					   edit ? references : nullptr, edit ? 1 : 0,
					   files.directory, &result), MORPH_ERR_API);
		EXPECT_EQ(image.result.failure.kind, TOOL_FAILURE_CORRECTABLE);
		EXPECT_STREQ(image.result.failure.provider_code, "InvalidEndpoint.ClosedEndpoint");
	}

	const auto requests = server.raw_snapshot();
	ASSERT_EQ(requests.size(), 3u);
	EXPECT_NE(requests.back().find("POST /images/edits"), std::string::npos);
}

TEST(ImageGen, ProgressExtendsGenerationAndDownloadBeyondIdleWindow)
{
	AgentHttpServer server;
	server.chunk_delay = std::chrono::milliseconds(350);
	server.respond_http = [&server](const std::string &request) {
		if (request.find("GET /image.png ") == 0) {
			size_t size = 0;
			unsigned char *data = test_decode_bytes(
				"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk"
				"+A8AAQUBAScY42YAAAAASUVORK5CYII=", &size);
			std::string bytes(reinterpret_cast<const char *>(data), size);
			free(data);
			return image_http_result(bytes);
		}

		return image_http_result("{\"data\":[{\"url\":\"http://127.0.0.1:" +
			std::to_string(server.port) + "/image.png\"}]}");
	};
	server.start();
	model image{};
	image_network_model(&image, server);
	image_result result{};
	ASSERT_EQ(image_gen_create(&image, "test", "", "2k", nullptr, 0, "/tmp", &result),
		NB_OK) << image.result.last_error;
	EXPECT_EQ(server.snapshot().size(), 2u);
	EXPECT_EQ(unlink(result.path), 0);
}

TEST(ImageGen, IdleOrExplicitTotalStopsWithoutResubmitting)
{
	for (bool cap : {false, true}) {
		AgentHttpServer server;
		if (cap)
			server.chunk_delay = std::chrono::milliseconds(350);

		server.respond_http = [cap](const std::string &) {
			if (!cap)
				std::this_thread::sleep_for(std::chrono::milliseconds(1600));

			return image_http_result(R"({"data":[{"b64_json":"YWJj"}]})");
		};
		server.start();
		model image{};
		image_network_model(&image, server);
		if (cap) {
			image.idle_timeout_seconds = 4;
			image.timeout_seconds = 1;
		}

		image_result result{};
		EXPECT_EQ(image_gen_create(&image, "test", "", "2k", nullptr, 0, "/tmp",
			&result), NB_ERR_TIMEOUT);
		EXPECT_NE(strstr(image.result.last_error, "Do not resubmit"), nullptr);
		EXPECT_EQ(server.snapshot().size(), 1u);
		EXPECT_FALSE(result.path[0]);
	}
}

TEST(ImageGen, DownloadStallRetainsGenerationOutcome)
{
	AgentHttpServer server;
	server.respond_http = [&server](const std::string &request) {
		if (request.find("GET /image.png ") == 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1600));
			return image_http_result("late");
		}

		return image_http_result("{\"data\":[{\"url\":\"http://127.0.0.1:" +
			std::to_string(server.port) + "/image.png\"}]}");
	};
	server.start();
	model image{};
	image_network_model(&image, server);
	image_result result{};
	EXPECT_EQ(image_gen_create(&image, "test", "", "2k", nullptr, 0, "/tmp", &result),
		NB_ERR_TIMEOUT);
	EXPECT_NE(strstr(image.result.last_error, "download failed"), nullptr);
	EXPECT_EQ(server.snapshot().size(), 2u);
	EXPECT_FALSE(result.path[0]);
}

TEST(ImageGen, CancellationInterruptsSilentGeneration)
{
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1500));
		return image_http_result(R"({"data":[{"b64_json":"YWJj"}]})");
	};
	server.start();
	model image{};
	image_network_model(&image, server);
	image.idle_timeout_seconds = 300;
	nb_cancel token{};
	image.request.http.cancel_token = &token;
	std::thread cancel([&] {
		if (server.await_requests(1))
			nb_cancel_request(&token);
	});
	image_result result{};
	auto start = std::chrono::steady_clock::now();
	int rc = image_gen_create(&image, "test", "", "2k", nullptr, 0, "/tmp", &result);
	cancel.join();
	EXPECT_EQ(rc, NB_ERR_CANCELLED);
	EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(1));
	EXPECT_EQ(server.snapshot().size(), 1u);
}

TEST(ImageGen, VisionUsesConfiguredResponsesWireFormat)
{
	AgentHttpServer server;
	server.respond_http = [](const std::string &) {
		return image_http_result(
			"data: {\"type\":\"response.output_text.delta\",\"delta\":\"ok\"}\n\n"
			"data: {\"type\":\"response.completed\",\"response\":{"
			"\"status\":\"completed\"}}\n\n");
	};
	server.start();
	const std::string base = "http://127.0.0.1:" + std::to_string(server.port);
	std::unique_ptr<model, decltype(&model_destroy)> vision(
		model_llm_create(nullptr, "gateway", "vision", base.c_str(), "test"),
		model_destroy);
	ASSERT_NE(vision, nullptr);
	strcpy(vision->adapter, "openai-responses");
	vision->retry_count = 0;
	struct image_reference_files files NB_CLEANUP(image_reference_files_cleanup) = {
		"/tmp/morph_vision_XXXXXX"};
	ASSERT_NE(mkdtemp(files.directory), nullptr);
	std::string source = std::string(files.directory) + "/source.png";
	ASSERT_EQ(create_solid_png(source.c_str(), 16, 16), NB_OK);
	model_image_chat_options options{};
	options.max_tokens = 77;
	options.detail = "original";
	std::string text;
	auto append = [](const char *token, void *data) {
		*static_cast<std::string *>(data) += token;
		return 0;
	};
	EXPECT_EQ(vision->chat_with_image(vision.get(), "read", "check", source.c_str(),
					  &options, append, &text), 200);
	EXPECT_EQ(text, "ok");
	auto requests = server.raw_snapshot();
	ASSERT_EQ(requests.size(), 1u);
	EXPECT_EQ(requests.front().find("POST /responses "), 0u);
	for (auto value : {"\"input_image\"", "\"detail\":\"original\"",
			   "\"max_output_tokens\":77", "\"instructions\":\"read\""})
		EXPECT_NE(requests.front().find(value), std::string::npos);

	EXPECT_EQ(requests.front().find("\"messages\""), std::string::npos);
}

TEST(ImageGen, InvalidProviderOutputsAreNeverPublishedOrResubmitted)
{
	for (const std::string &bytes : std::vector<std::string>{
		     "", "<html>temporary error</html>", "\x89PNG\r\n\x1a\n", "base64"}) {
		AgentHttpServer server;
		server.respond_http = [&](const std::string &request) {
			if (request.find("GET /result ") == 0)
				return image_http_result(bytes);

			if (bytes == "base64")
				return image_http_result(R"({"data":[{"b64_json":"YWJj"}]})");

			return image_http_result("{\"data\":[{\"url\":\"http://127.0.0.1:" +
				std::to_string(server.port) + "/result\"}]}");
		};
		server.start();
		struct image_reference_files files NB_CLEANUP(image_reference_files_cleanup) = {
			"/tmp/morph_invalid_image_XXXXXX"};
		ASSERT_NE(mkdtemp(files.directory), nullptr);
		model image{};
		image_network_model(&image, server);
		image_result result{};
		EXPECT_LT(image_gen_create(&image, "test", "", "2k", nullptr, 0,
					   files.directory, &result), NB_OK);
		EXPECT_FALSE(result.path[0]);
		EXPECT_TRUE(std::filesystem::is_empty(files.directory));
		EXPECT_EQ(image.result.failure.kind, TOOL_FAILURE_PENDING);
		EXPECT_EQ(server.snapshot().size(), bytes == "base64" ? 1u : 2u);
	}
}
