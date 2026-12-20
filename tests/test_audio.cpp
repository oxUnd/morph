#include <gtest/gtest.h>
#include "runtime_test_support.hpp"

extern "C" {
#include "agent/tools/audio_gen.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_runtime.h"
#include "models/audio_gen.h"
#include "models/llm.h"
#include "config/config.h"
#include "config/edit.h"
#include "runtime/bootstrap.h"
#include "runtime/usage.h"
#include "runtime/runtime_internal.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/file.h>
}

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <memory>
#include <poll.h>
#include <string>
#include <thread>
#include <vector>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static std::string audio_payload(const std::string &format)
{
	if (format == "mp3")
		return std::string("\xff\xfb\x90\x64", 4) + std::string(413, '\0');

	if (format == "ogg_opus")
		return "OggS" + std::string(22, '\0') + "\x01\x13OpusHead" +
		       std::string(11, '\0');

	return std::string("RIFF\x26\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0"
			   "\x40\x1f\0\0\x80\x3e\0\0\x02\0\x10\0data\x02\0\0\0\0\0", 46);
}

class AudioServer
{
      public:
	std::string base;
	std::string payload = audio_payload("wav");
	std::string format = "wav";
	std::string error;
	std::atomic<bool> submitted{false};
	bool block = false;
	bool block_download = false;
	bool malformed = false;
	bool omit_format = false;
	int download_status = 200;
	int error_status = 400;

	void start()
	{
		listener = socket(AF_INET, SOCK_STREAM, 0);
		ASSERT_GE(listener, 0);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		ASSERT_EQ(bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)),
			  0);
		socklen_t size = sizeof(address);
		ASSERT_EQ(getsockname(listener, reinterpret_cast<sockaddr *>(&address), &size), 0);
		ASSERT_EQ(listen(listener, 4), 0);
		base = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port));
		worker = std::thread([this] { serve(); });
	}

	std::vector<std::string> snapshot()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return requests;
	}

	~AudioServer()
	{
		stop = true;
		if (worker.joinable())
			worker.join();

		if (listener >= 0)
			close(listener);
	}

      private:
	int listener = -1;
	std::atomic<bool> stop{false};
	std::thread worker;
	std::mutex mutex;
	std::vector<std::string> requests;

	void serve()
	{
		while (!stop) {
			pollfd pending{listener, POLLIN, 0};
			if (poll(&pending, 1, 50) <= 0)
				continue;

			int peer = accept(listener, nullptr, nullptr);
			if (peer < 0)
				continue;

			timeval receive_timeout{0, 100000};
			setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &receive_timeout,
				   sizeof(receive_timeout));
#ifdef SO_NOSIGPIPE
			int no_sigpipe = 1;
			setsockopt(peer, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
			std::string request;
			char buffer[BUFSIZ];
			while (!stop) {
				ssize_t size = recv(peer, buffer, sizeof(buffer), 0);
				if (size <= 0)
					break;

				request.append(buffer, static_cast<size_t>(size));
				auto end = request.find("\r\n\r\n");
				if (end == std::string::npos)
					continue;

				auto header = request.find("Content-Length:");
				size_t length = header == std::string::npos
							? 0
							: std::stoul(request.substr(header + 15));
				if (request.size() >= end + 4 + length)
					break;
			}

			{
				std::lock_guard<std::mutex> lock(mutex);
				requests.push_back(request);
			}

			bool post = request.rfind("POST ", 0) == 0;
			if (post)
				submitted = true;

			if ((post && block) || (!post && block_download)) {
				while (!stop)
					std::this_thread::sleep_for(std::chrono::milliseconds(5));

				close(peer);
				continue;
			}

			std::string body = payload;
			int status = download_status;
			if (post) {
				status = error.empty() ? 200 : error_status;
				if (malformed)
					body = "{invalid";
				else if (!error.empty())
					body = error;
				else {
					body = "{\"id\":\"cg-test\",\"model\":\"actual-audio\","
					       "\"content\":{\"audios\":[{\"url\":\"" +
					       base + "/result\"}]},";
					if (!omit_format)
						body += "\"output_format\":\"" + format + "\",";

					body += "\"usage\":{\"duration_ms\":4200,\"final_duration_"
						"ms\":4100}}";
				}
			}

			std::string response = "HTTP/1.1 " + std::to_string(status) +
					       " Result\r\nConnection: close\r\nContent-Length: " +
					       std::to_string(body.size()) + "\r\n\r\n" + body;
			size_t sent = 0;
			while (sent < response.size()) {
				ssize_t size = send(peer, response.data() + sent,
						    response.size() - sent, 0);
				if (size <= 0)
					break;

				sent += static_cast<size_t>(size);
			}

			close(peer);
		}
	}
};

class AudioTest : public ::testing::Test
{
      protected:
	std::string directory;
	struct model model{};

	void SetUp() override
	{
		char pattern[] = "/tmp/morph-audio-XXXXXX";
		ASSERT_NE(mkdtemp(pattern), nullptr);
		directory = pattern;
		std::strcpy(model.provider, "volcengine");
		std::strcpy(model.model_id, "doubao-seed-audio-1-5-261128");
		std::strcpy(model.api_key, "audio-fixture-key");
		std::strcpy(model.api_base, "http://127.0.0.1:1");
	}

	void TearDown() override
	{
		std::filesystem::remove_all(directory);
	}

	void connect(const AudioServer &server)
	{
		std::snprintf(model.api_base, sizeof(model.api_base), "%s/", server.base.c_str());
	}
};

TEST_F(AudioTest, ResolvesAdaptersAndNeverFallsBackToChat)
{
	EXPECT_STREQ(audio_gen_adapter_name(&model), "volcengine-audio");
	EXPECT_TRUE(audio_gen_adapter_supported("proxy", "volcengine-audio"));
	EXPECT_FALSE(audio_gen_adapter_supported("openai", ""));
	EXPECT_FALSE(audio_gen_adapter_supported("volcengine", "openai-chat-compatible"));
	struct audio_request request{};
	request.prompt = "Say hello.";
	struct audio_result result{};
	EXPECT_EQ(audio_gen_create(nullptr, &request, directory.c_str(), &result),
		  MORPH_ERR_NOT_CONFIGURED);
	model.model_id[0] = '\0';
	EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result),
		  MORPH_ERR_NOT_CONFIGURED);
	EXPECT_NE(std::strstr(result.error_msg, "model.audio"), nullptr);
}

TEST_F(AudioTest, SendsOfficialProtocolAndSavesAudioWithoutLeakingCredentials)
{
	AudioServer server;
	server.format = "mp3";
	server.payload = audio_payload(server.format);
	server.start();
	connect(server);
	std::strcpy(model.extra_body_json,
		    R"({"watermark":true,"audio_config":{"speech_rate":10}})");
	struct model_usage usage{};
	struct model_usage_sink sink{[](const struct model_usage *received, void *data) {
					     *static_cast<struct model_usage *>(data) = *received;
				     },
				     &usage};
	model.request.usage_sink = &sink;
	struct audio_request request{};
	request.prompt = "A calm narrator says: \"Welcome.\"";
	request.output_format = "mp3";
	request.sample_rate = 24000;
	request.reference_audios[0] = "speaker://voice-fixture";
	request.reference_audios[1] = "file://file-v-fixture";
	request.reference_audios[2] = "https://example.com/reference.wav";
	request.reference_audio_count = 3;
	request.reference_video = "tos://bucket/reference.mp4";
	struct audio_result result{};
	ASSERT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), 0)
		<< result.error_msg;
	EXPECT_EQ(std::filesystem::path(result.path).extension(), ".mp3");
	nb_buf bytes NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(nb_file_read_all(result.path, &bytes, 0, nullptr), 0);
	EXPECT_EQ(std::string(nb_buf_cstr(&bytes), bytes.len), server.payload);
	EXPECT_EQ(result.duration_ms, 4100);
	EXPECT_STREQ(usage.kind, "model_audio");
	EXPECT_STREQ(usage.model, "actual-audio");
	EXPECT_EQ(usage.audio_duration_ms, 4200);
	EXPECT_EQ(usage.input_tokens, 0);
	EXPECT_EQ(usage.video_seconds, 0);
	EXPECT_TRUE(runtime_model_usage_is_billable(&usage));
	char *metadata NB_CLEANUP(nb_charp_cleanup) = runtime_model_usage_metadata_copy(&usage);
	ASSERT_NE(metadata, nullptr);
	EXPECT_NE(std::strstr(metadata, "audio_duration_ms"), nullptr);
	auto requests = server.snapshot();
	ASSERT_EQ(requests.size(), 2U);
	EXPECT_EQ(requests[0].rfind("POST /contents/generations ", 0), 0U);
	EXPECT_NE(requests[0].find("Authorization: Bearer audio-fixture-key"), std::string::npos);
	EXPECT_EQ(requests[1].find("audio-fixture-key"), std::string::npos);
	EXPECT_EQ(requests[1].find("Authorization:"), std::string::npos);
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(requests[0].substr(requests[0].find("\r\n\r\n") + 4).c_str());
	ASSERT_NE(body, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(body, "model")), model.model_id);
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(body, "content")), 5);
	cJSON *audio = cJSON_GetObjectItem(body, "audio_config");
	EXPECT_EQ(cJSON_GetObjectItem(audio, "sample_rate")->valueint, 24000);
	EXPECT_EQ(cJSON_GetObjectItem(audio, "speech_rate")->valueint, 10);
}

TEST_F(AudioTest, OptionalResponseFormatUsesTheEffectiveRequestFormat)
{
	const struct {
		const char *config;
		const char *format;
		const char *expected;
		const char *extension;
	} cases[] = {
		{"", nullptr, "wav", ".wav"},
		{R"({"output_format":"mp3"})", nullptr, "mp3", ".mp3"},
		{R"({"output_format":"mp3"})", "wav", "wav", ".wav"},
		{R"({"output_format":"wav"})", "ogg_opus", "ogg_opus", ".ogg"},
	};
	for (const auto &scenario : cases) {
		SCOPED_TRACE(scenario.expected);
		AudioServer server;
		server.omit_format = true;
		server.payload = audio_payload(scenario.expected);
		server.start();
		connect(server);
		std::strcpy(model.extra_body_json, scenario.config);
		struct audio_request request{};
		request.prompt = "Say hello.";
		request.output_format = scenario.format;
		struct audio_result result{};
		ASSERT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), 0)
			<< result.error_msg;
		EXPECT_STREQ(result.output_format, scenario.expected);
		EXPECT_EQ(std::filesystem::path(result.path).extension(), scenario.extension);
		EXPECT_EQ(result.duration_ms, 4100);
		EXPECT_EQ(server.snapshot().size(), 2U);
		EXPECT_EQ(std::filesystem::file_size(result.path), server.payload.size());
	}
}

TEST_F(AudioTest, InvalidResponseFormatHasAnExplicitProtocolDiagnostic)
{
	AudioServer server;
	server.format = "aac";
	server.start();
	connect(server);
	struct audio_request request{};
	request.prompt = "Say hello.";
	struct audio_result result{};
	EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), NB_ERR_PROTOCOL);
	EXPECT_NE(std::strstr(result.error_msg, "unsupported output_format"), nullptr);
	EXPECT_EQ(server.snapshot().size(), 1U);
	EXPECT_TRUE(std::filesystem::is_empty(directory));
}

TEST_F(AudioTest, EncodesLocalReferencesWithCorrectRoles)
{
	for (bool image : {false, true}) {
		SCOPED_TRACE(image);
		AudioServer server;
		server.start();
		connect(server);
		std::string path = directory + (image ? "/reference.png" : "/reference.wav");
		ASSERT_EQ(nb_file_write_all(path.c_str(), "test", 4, nullptr), 0);
		struct audio_request request{};
		request.prompt = "Say hello.";
		if (image)
			request.reference_image = path.c_str();
		else {
			request.reference_audios[0] = path.c_str();
			request.reference_audio_count = 1;
		}

		struct audio_result result{};
		ASSERT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), 0);
		auto requests = server.snapshot();
		ASSERT_EQ(requests.size(), 2U);
		EXPECT_NE(requests[0].find(image ? "data:image/png;base64,dGVzdA=="
						 : "data:audio/wav;base64,dGVzdA=="),
			  std::string::npos);
		EXPECT_NE(requests[0].find(image ? "reference_image" : "reference_audio"),
			  std::string::npos);
	}
}

TEST_F(AudioTest, RejectsInvalidCombinationsAndOversizedFilesBeforeNetwork)
{
	struct audio_request request{};
	request.prompt = "Say hello.";
	request.reference_image = "image.png";
	request.reference_audios[0] = "audio.wav";
	request.reference_audio_count = 1;
	EXPECT_EQ(audio_gen_validate(&request), NB_ERR_INVAL);
	request.reference_image = nullptr;
	request.reference_audio_count = 7;
	EXPECT_EQ(audio_gen_validate(&request), NB_ERR_INVAL);
	request.reference_audio_count = 0;
	request.reference_video = "local.mp4";
	EXPECT_EQ(audio_gen_validate(&request), NB_ERR_INVAL);
	request.reference_video = nullptr;
	request.output_format = "ogg_opus";
	request.sample_rate = 44100;
	EXPECT_EQ(audio_gen_validate(&request), NB_ERR_INVAL);
	request.sample_rate = 48000;
	EXPECT_EQ(audio_gen_validate(&request), 0);
	std::string prompt(10001, 'x');
	request.prompt = prompt.c_str();
	EXPECT_EQ(audio_gen_validate(&request), NB_ERR_INVAL);
	request.prompt = "Say hello.";
	std::string path = directory + "/oversized.wav";
	FILE *file = fopen(path.c_str(), "wb");
	ASSERT_NE(file, nullptr);
	ASSERT_EQ(ftruncate(fileno(file), 15 * 1024 * 1024 + 1), 0);
	fclose(file);
	request.reference_audios[0] = path.c_str();
	request.reference_audio_count = 1;
	struct audio_result result{};
	EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), NB_ERR_TOO_BIG);
	EXPECT_STREQ(result.path, "");
}

TEST_F(AudioTest, PreservesProviderErrorsAndRejectsMalformedResponses)
{
	for (bool malformed : {false, true}) {
		SCOPED_TRACE(malformed);
		AudioServer server;
		server.malformed = malformed;
		if (!malformed)
			server.error = R"({"error":{"code":"BadAudio","message":"Invalid voice"}})";

		server.start();
		connect(server);
		struct audio_request request{};
		request.prompt = "Say hello.";
		struct audio_result result{};
		EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result),
			  malformed ? NB_ERR_PROTOCOL : MORPH_ERR_API);
		if (!malformed) {
			EXPECT_NE(std::strstr(result.error_msg, "BadAudio"), nullptr);
			EXPECT_EQ(std::strstr(result.error_msg, "Invalid voice"), nullptr);
		} else {
			EXPECT_NE(std::strstr(result.error_msg, "not a JSON object"), nullptr);
		}

		EXPECT_STREQ(result.path, "");
		EXPECT_TRUE(std::filesystem::is_empty(directory));
		EXPECT_EQ(server.snapshot().size(), 1U);
	}
}

TEST_F(AudioTest, ProviderReviewStopsWithoutDownloadingAudio)
{
	AudioServer server;
	server.error = R"({"error":{"code":"OutputAudioSensitiveContentDetected.Copyright"}})";
	server.start();
	connect(server);
	struct audio_request request{};
	request.prompt = "Mock review";
	struct audio_result result{};
	EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), MORPH_ERR_API);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_COPYRIGHT);
	EXPECT_STREQ(model.result.failure.stage, "output");
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	EXPECT_EQ(server.snapshot().size(), 1U);
}

TEST_F(AudioTest, CancelsGenerationAndDownloadAndBoundsTotalWait)
{
	for (int mode : {0, 1, 2}) {
		SCOPED_TRACE(mode);
		AudioServer server;
		server.block = mode != 1;
		server.block_download = mode == 1;
		server.start();
		connect(server);
		nb_cancel token{};
		model.request.http.cancel_token = &token;
		model.timeout_seconds = mode == 2 ? 1 : 600;
		std::thread cancel;
		if (mode != 2) {
			cancel = std::thread([&] {
				auto deadline =
					std::chrono::steady_clock::now() + std::chrono::seconds(3);
				while (server.snapshot().size() < (mode == 1 ? 2U : 1U) &&
				       std::chrono::steady_clock::now() < deadline)
					std::this_thread::sleep_for(std::chrono::milliseconds(5));

				nb_cancel_request(&token);
			});
		}

		struct audio_request request{};
		request.prompt = "Say hello.";
		struct audio_result result{};
		auto start = std::chrono::steady_clock::now();
		int rc = audio_gen_create(&model, &request, directory.c_str(), &result);
		if (cancel.joinable())
			cancel.join();

		EXPECT_EQ(rc, mode == 2 ? NB_ERR_TIMEOUT : NB_ERR_CANCELLED);
		EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
		EXPECT_STREQ(result.path, "");
		EXPECT_TRUE(std::filesystem::is_empty(directory));
	}
}

TEST_F(AudioTest, RejectsHtmlDisguisedAsSuccessfulAudioDownload)
{
	AudioServer server;
	server.payload = "<html>expired</html>";
	server.start();
	connect(server);
	audio_request request{};
	request.prompt = "Hello";
	audio_result result{};
	EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), NB_ERR_FORMAT);
	EXPECT_EQ(model.result.failure.kind, TOOL_FAILURE_PENDING);
	EXPECT_EQ(model.result.failure.phase, MEDIA_PHASE_DOWNLOAD);
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	EXPECT_FALSE(result.path[0]);
	EXPECT_EQ(server.snapshot().size(), 2U);
}

TEST_F(AudioTest, DownloadFailureReportsErrorWithoutPublishingAnArtifact)
{
	AudioServer server;
	server.download_status = 404;
	server.start();
	connect(server);
	struct audio_request request{};
	request.prompt = "Say hello.";
	struct audio_result result{};
	EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &result), MORPH_ERR_API);
	EXPECT_NE(std::strstr(result.error_msg, "audio download failed"), nullptr);
	EXPECT_STREQ(result.path, "");
	EXPECT_EQ(result.duration_ms, 4100);
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	EXPECT_EQ(server.snapshot().size(), 2U);
}

static void audio_permission_cleanup(struct tool_context **context)
{
	tool_context_destroy(*context);
}

TEST_F(AudioTest, ConcurrentLimitReturnsGuidanceAndBoundsOnlyRefusedRequests)
{
	AudioServer server;
	server.error_status = 429;
	server.error = R"({"error":{"code":"ModelAccountConcurrentRequestsLimitExceeded",)"
		       R"("message":"secret provider details"}})";
	server.start();
	connect(server);
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	ASSERT_NE(state, nullptr);
	struct tool_runtime_context runtime{};
	runtime.recovery = state.get();
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	ASSERT_EQ(audio_gen_init(&registry, &model, nullptr), NB_OK);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	result.runtime = &runtime;
	const char *args = R"({"prompt":"Sample"})";
	auto submit = [&] { return tool_exec(&registry, "audio_gen", args, &result); };
	ASSERT_EQ(submit(), MORPH_ERR_API);
	ASSERT_EQ(server.snapshot().size(), 1U);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CONCURRENCY_LIMIT);
	const auto *error = cJSON_GetObjectItem(result.envelope, "error");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")), "concurrency_limit");
	EXPECT_NE(strstr(result.text.ptr, "audio_gen"), nullptr);
	EXPECT_NE(strstr(result.text.ptr, "Reduce concurrency"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "secret"), nullptr);
	const auto *info = cJSON_GetObjectItem(result.meta, "recovery");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(info, "retry")),
		     "reduce_concurrency");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(info, "retries")), 0);
	struct tool_target reserved{};
	struct tool_result retry NB_CLEANUP(tool_result_cleanup) = {};
	retry.runtime = &runtime;
	ASSERT_EQ(guardrail_before_tool("audio_gen", args, &retry, &reserved), NB_OK);
	EXPECT_EQ(submit(), NB_ERR_BUSY);
	EXPECT_NE(strstr(result.text.ptr, "already in progress"), nullptr);
	EXPECT_EQ(server.snapshot().size(), 1U);
	retry.failure.kind = TOOL_FAILURE_CONCURRENCY_LIMIT;
	ASSERT_EQ(guardrail_after_tool("audio_gen", args, &retry, &reserved, MORPH_ERR_API, 0),
		  MORPH_ERR_API);
	ASSERT_EQ(submit(), MORPH_ERR_API);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_LIMIT_EXHAUSTED);
	EXPECT_EQ(submit(), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.snapshot().size(), 2U);
	EXPECT_EQ(tool_exec(&registry, "audio_gen", R"({"prompt":"Other"})", &result),
		  MORPH_ERR_API);
	EXPECT_EQ(server.snapshot().size(), 3U);
	EXPECT_EQ(tool_exec(&registry, "audio_gen",
			    R"({"prompt":"Sample","model":"alternate-audio"})", &result),
		  MORPH_ERR_API);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CONCURRENCY_LIMIT);
	ASSERT_EQ(server.snapshot().size(), 4U);
	EXPECT_NE(server.snapshot().back().find("alternate-audio"), std::string::npos);
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(submit(), MORPH_ERR_API);
	EXPECT_EQ(server.snapshot().size(), 5U);
	EXPECT_TRUE(std::filesystem::is_empty(directory));
}

TEST_F(AudioTest, PromptAloneUsesTheBoundAudioModelForInstrumentalMusic)
{
	AudioServer server;
	server.start();
	connect(server);
	struct model fallback{};
	std::strcpy(fallback.model_id, "other-audio-model");
	struct tool_runtime_context runtime{};
	runtime.models.audio = &model;
	struct tool_context *permissions NB_CLEANUP(audio_permission_cleanup) =
		tool_context_create(nullptr, directory.c_str(), directory.c_str());
	ASSERT_NE(permissions, nullptr);
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	registry.permission_context = permissions;
	ASSERT_EQ(audio_gen_init(&registry, &fallback, permissions), NB_OK);
	struct permission_policy policy{};
	ASSERT_EQ(permission_policy_parse("full", "never", "user", &policy), NB_OK);
	ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), NB_OK);

	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	result.runtime = &runtime;
	const char *arguments = R"({"prompt":"Instrumental piano, 120 BPM, no vocals."})";
	ASSERT_EQ(tool_exec(&registry, "audio_gen", arguments, &result), NB_OK);
	const auto requests = server.snapshot();
	ASSERT_EQ(requests.size(), 2U);
	const auto body_start = requests.front().find("\r\n\r\n");
	ASSERT_NE(body_start, std::string::npos);
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_Parse(requests.front().c_str() + body_start + 4);
	ASSERT_NE(body, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(body, "model")), model.model_id);
	const auto *content = cJSON_GetObjectItem(body, "content");
	ASSERT_EQ(cJSON_GetArraySize(content), 1);
	auto *text = cJSON_GetArrayItem(content, 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(text, "text")),
		     "Instrumental piano, 120 BPM, no vocals.");
	ASSERT_EQ(result.artifacts.count, 1);
	EXPECT_EQ(result.artifacts.items[0].kind, TOOL_ARTIFACT_AUDIO);
	EXPECT_STREQ(fallback.model_id, "other-audio-model");
}

TEST_F(AudioTest, ToolUsesSharedPolicyAndReturnsTypedAudio)
{
	AudioServer server;
	server.start();
	connect(server);
	struct tool_registry registry{};
	tool_registry_init(nullptr, &registry);
	struct tool_context *permissions =
		tool_context_create(nullptr, directory.c_str(), directory.c_str());
	ASSERT_NE(permissions, nullptr);
	registry.permission_context = permissions;
	ASSERT_EQ(audio_gen_init(&registry, &model, permissions), 0);
	struct permission_policy policy{};
	ASSERT_EQ(permission_policy_parse("full", "never", "user", &policy), 0);
	ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), 0);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	ASSERT_EQ(tool_exec(&registry, "audio_gen", R"({"prompt":"Say hello."})", &result), 0);
	ASSERT_EQ(result.artifacts.count, 1);
	EXPECT_EQ(result.artifacts.items[0].kind, TOOL_ARTIFACT_AUDIO);
	EXPECT_STREQ(result.artifacts.items[0].mime, "audio/wav");
	EXPECT_EQ(result.artifacts.items[0].duration_seconds, 5);
	EXPECT_EQ(tool_artifact_kind_from_string("audio"), TOOL_ARTIFACT_AUDIO);
	EXPECT_STREQ(tool_artifact_kind_name(TOOL_ARTIFACT_AUDIO), "audio");
	std::filesystem::remove(result.artifacts.items[0].path);
	for (const char *access : {"workspace", "read_only"}) {
		SCOPED_TRACE(access);
		ASSERT_EQ(permission_policy_parse(access, "never", "user", &policy), 0);
		ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), 0);
		EXPECT_EQ(tool_exec(&registry, "audio_gen", R"({"prompt":"Say hello."})", &result),
			  NB_ERR_PERMISSION);
		EXPECT_TRUE(std::filesystem::is_empty(directory));
	}

	EXPECT_EQ(server.snapshot().size(), 2U);
	tool_registry_cleanup(&registry);
	tool_context_destroy(permissions);
}

TEST_F(AudioTest, AskAndAutoReviewAllowDenyAndFailClosedWithoutAdapters)
{
	AudioServer server;
	server.start();
	connect(server);
	struct tool_registry registry{};
	tool_registry_init(nullptr, &registry);
	struct tool_context *permissions =
		tool_context_create(nullptr, directory.c_str(), directory.c_str());
	ASSERT_NE(permissions, nullptr);
	registry.permission_context = permissions;
	ASSERT_EQ(audio_gen_init(&registry, &model, permissions), 0);
	struct review_state {
		bool allow = false;
		int calls = 0;
	} state;
	auto review = [](const struct tool_operation *, struct permission_review *result,
			 void *opaque) {
		auto *current = static_cast<struct review_state *>(opaque);
		current->calls++;
		result->verdict = current->allow ? TOOL_OP_ALLOW : TOOL_OP_DENY;
		return 0;
	};
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	for (const char *reviewer : {"user", "model"}) {
		SCOPED_TRACE(reviewer);
		struct permission_policy policy{};
		ASSERT_EQ(permission_policy_parse("workspace", "on_request", reviewer, &policy), 0);
		ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), 0);
		tool_context_set_review_adapters(permissions, review, &state, review, &state);
		state.allow = false;
		int before = state.calls;
		EXPECT_EQ(tool_exec(&registry, "audio_gen", R"({"prompt":"Say hello."})", &result),
			  NB_ERR_PERMISSION);
		EXPECT_GT(state.calls, before);
		EXPECT_TRUE(std::filesystem::is_empty(directory));
		state.allow = true;
		ASSERT_EQ(tool_exec(&registry, "audio_gen", R"({"prompt":"Say hello."})", &result),
			  0);
		ASSERT_EQ(result.artifacts.count, 1);
		std::filesystem::remove(result.artifacts.items[0].path);
		tool_context_set_review_adapters(permissions, nullptr, nullptr, nullptr, nullptr);
		int rc = tool_exec(&registry, "audio_gen", R"({"prompt":"Say hello."})", &result);
		EXPECT_TRUE(rc == NB_ERR_PERMISSION || rc == NB_ERR_NOT_PERMITTED);
		EXPECT_TRUE(std::filesystem::is_empty(directory));
	}

	EXPECT_EQ(server.snapshot().size(), 4U);
	tool_registry_cleanup(&registry);
	tool_context_destroy(permissions);
}

TEST_F(AudioTest, MalformedArgumentsAndUnsafeExtraBodyFailBeforeNetwork)
{
	struct tool_registry registry{};
	tool_registry_init(nullptr, &registry);
	ASSERT_EQ(audio_gen_init(&registry, &model, nullptr), 0);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	for (const char *arguments :
	     {"{}", "[]", R"({"prompt":42})", R"({"prompt":"hello","reference_audios":[42]})",
	      R"({"prompt":"hello","reference_audios":"voice.wav"})",
	      R"({"prompt":"hello","reference_image":""})",
	      R"({"prompt":"hello","output_format":"aac"})",
	      R"({"prompt":"hello","sample_rate":24000.5})"}) {
		SCOPED_TRACE(arguments);
		EXPECT_EQ(tool_exec(&registry, "audio_gen", arguments, &result), NB_ERR_INVAL);
		EXPECT_EQ(result.artifacts.count, 0);
	}

	struct audio_request request{};
	request.prompt = "Say hello.";
	struct audio_result output{};
	for (const char *extra :
	     {R"({"content":[]})", R"({"output_format":"aac"})",
	      R"({"output_format":"ogg_opus","audio_config":{"sample_rate":44100}})"}) {
		SCOPED_TRACE(extra);
		std::strcpy(model.extra_body_json, extra);
		EXPECT_EQ(audio_gen_create(&model, &request, directory.c_str(), &output),
			  MORPH_ERR_CONFIG);
		EXPECT_STREQ(output.path, "");
	}

	tool_registry_cleanup(&registry);
}

TEST_F(AudioTest, LocalReadDenialPreventsUploadsAndPreservesSource)
{
	AudioServer server;
	server.start();
	connect(server);
	char current[PATH_MAX];
	ASSERT_NE(getcwd(current, sizeof(current)), nullptr);
	nb_buf source_directory NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(nb_file_temp_dir(&source_directory, current, ".morph-audio-test-", nullptr), 0);
	std::string source = std::string(nb_buf_cstr(&source_directory)) + "/reference.wav";
	ASSERT_EQ(nb_file_write_all(source.c_str(), "original", 8, nullptr), 0);
	struct tool_context *permissions =
		tool_context_create(nullptr, directory.c_str(), directory.c_str());
	ASSERT_NE(permissions, nullptr);
	struct permission_policy policy{};
	ASSERT_EQ(permission_policy_parse("workspace", "on_request", "user", &policy), 0);
	ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), 0);
	tool_context_set_review_adapters(
		permissions,
		[](const struct tool_operation *operation, struct permission_review *review,
		   void *) {
			review->verdict =
				operation->kind == TOOL_OP_TOOL_CALL ? TOOL_OP_ALLOW : TOOL_OP_DENY;
			return 0;
		},
		nullptr, nullptr, nullptr);
	struct tool_registry registry{};
	tool_registry_init(nullptr, &registry);
	registry.permission_context = permissions;
	ASSERT_EQ(audio_gen_init(&registry, &model, permissions), 0);
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	std::string arguments =
		"{\"prompt\":\"Say hello.\",\"reference_audios\":[\"" + source + "\"]}";
	EXPECT_EQ(tool_exec(&registry, "audio_gen", arguments.c_str(), &result), NB_ERR_PERMISSION);
	EXPECT_TRUE(server.snapshot().empty());
	EXPECT_TRUE(std::filesystem::is_empty(directory));
	nb_buf bytes NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(nb_file_read_all(source.c_str(), &bytes, 0, nullptr), 0);
	EXPECT_EQ(std::string(nb_buf_cstr(&bytes), nb_buf_len(&bytes)), std::string("original", 8));
	ASSERT_EQ(permission_policy_parse("full", "never", "user", &policy), 0);
	ASSERT_EQ(tool_context_set_permission_policy(permissions, &policy), 0);
	tool_context_set_review_adapters(permissions, nullptr, nullptr, nullptr, nullptr);
	EXPECT_EQ(tool_exec(&registry, "audio_gen", arguments.c_str(), &result), 0);
	EXPECT_EQ(server.snapshot().size(), 2U);
	std::filesystem::remove(source);
	EXPECT_EQ(tool_exec(&registry, "audio_gen", arguments.c_str(), &result), NB_ERR_NOT_FOUND);
	EXPECT_EQ(server.snapshot().size(), 2U);
	EXPECT_EQ(nb_file_remove_all(nb_buf_cstr(&source_directory), 0, nullptr), 0);
	tool_registry_cleanup(&registry);
	tool_context_destroy(permissions);
}

TEST_F(AudioTest, LoadsIndependentConfigAndValidatesReservedFields)
{
	std::string text = "[model.audio]\nprovider='volcengine'\n"
			   "model='doubao-seed-audio-1-5-261128'\n"
			   "api_base='https://ark.cn-beijing.volces.com/api/v3'\n"
			   "api_key_env='MORPH_AUDIO_TEST_KEY'\ntimeout_seconds=700\n"
			   "extra_body_json='{\"watermark\":true}'\n";
	std::string path = directory + "/config.toml";
	ASSERT_EQ(nb_file_write_all(path.c_str(), text.data(), text.size(), nullptr), 0);
	auto config = std::make_unique<struct config>();
	ASSERT_EQ(config_load(nullptr, config.get(), path.c_str()), 0);
	EXPECT_STREQ(config->models.audio.model, "doubao-seed-audio-1-5-261128");
	EXPECT_STREQ(config->models.audio.api_key_env, "MORPH_AUDIO_TEST_KEY");
	EXPECT_EQ(config->models.audio.timeout_seconds, 700);
	EXPECT_STREQ(config->models.text.model, "gpt-4o");
	struct config_validation_error error{};
	for (const char *key : {"content", "model", "include", "dubbing_config"}) {
		std::string invalid =
			"[model.audio]\nextra_body_json='{\"" + std::string(key) + "\":[]}'\n";
		EXPECT_NE(config_validate_text(invalid.c_str(), &error), 0);
		EXPECT_EQ(error.code, CONFIG_VALIDATION_CONFLICT);
		EXPECT_STREQ(error.path, "model.audio.extra_body_json");
	}

	struct tool_registry registry{};
	struct runtime_models models{};
	struct runtime_bootstrap_profile profile{};
	profile.config = config.get();
	profile.tools = &registry;
	profile.models = &models;
	ASSERT_EQ(runtime_bootstrap_models(&profile), 0);
	ASSERT_NE(models.audio, nullptr);
	EXPECT_STREQ(audio_gen_adapter_name(models.audio), "volcengine-audio");
	EXPECT_EQ(models.react->tool_models.audio, models.audio);
	runtime_bootstrap_cleanup_models(&models);
	tool_registry_cleanup(&registry);
}

using RuntimeAudioTest = RuntimeFacadeTest;

TEST_F(RuntimeAudioTest, OwnsIndependentAudioModelAndRegistersToolOnlyWhenConfigured)
{
	WriteConfig("[model.audio]\nprovider='volcengine'\nmodel='ep-audio-fixture'\n"
		    "api_base='http://127.0.0.1:1'\napi_key='audio-fixture-key'\n"
		    "[memory]\nenabled=false\n");
	struct runtime_options options{};
	options.config_path = config_path.c_str();
	Open(&options);
	ASSERT_NE(instance, nullptr);
	ASSERT_NE(instance->context.audio_llm, nullptr);
	EXPECT_NE(instance->context.audio_llm, instance->context.llm);
	EXPECT_EQ(instance->context.react->tool_models.audio, instance->context.audio_llm);
	EXPECT_STREQ(audio_gen_adapter_name(instance->context.audio_llm), "volcengine-audio");
	EXPECT_STREQ(instance->context.audio_llm->model_id, "ep-audio-fixture");
	EXPECT_NE(tool_borrow(&instance->context.tools, "audio_gen"), nullptr);
	runtime_close(instance);
	instance = nullptr;
	WriteConfig("[memory]\nenabled=false\n");
	Open(&options);
	ASSERT_NE(instance, nullptr);
	EXPECT_EQ(instance->context.audio_llm, nullptr);
	EXPECT_EQ(tool_borrow(&instance->context.tools, "audio_gen"), nullptr);
}
