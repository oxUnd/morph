#include <gtest/gtest.h>

extern "C" {
#include "agent/tool.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_runtime.h"
#include "persistence/orm/runtime_store.h"
#include "persistence/orm/session.h"
#include "persistence/orm/database.h"
#include "agent/tools/vid_gen.h"
#include "cJSON.h"
#include "models/llm.h"
#include "models/adapters/volcengine/adapter_volcengine_failure.h"
#include "models/video_gen.h"
#include "models/video_provider.h"
#include "stb_image_write.h"
#include "errors.h"
#include "encoding_fixture.h"
#include <nb/file.h>
#include <unistd.h>
}

#include <atomic>
#include <chrono>
#include <thread>
#include <string>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>
#include <memory>

static struct model make_video_model(const char *provider,
				     const char *adapter,
				     const char *model_id)
{
	struct model model{};

	std::snprintf(model.provider, sizeof(model.provider), "%s", provider);
	std::snprintf(model.adapter, sizeof(model.adapter), "%s", adapter);
	std::snprintf(model.model_id, sizeof(model.model_id), "%s", model_id);
	return model;
}

TEST(VideoAdapterTest, ResolvesExplicitAndInferredAdapter)
{
	struct model inferred = make_video_model(
		"volcengine", "", "doubao-seedance-2-0-260128");
	struct model explicit_adapter = make_video_model(
		"gateway", "volcengine-videos", "doubao-seedance-2-0-260128");
	struct model unsupported = make_video_model(
		"gateway", "unknown-videos", "doubao-seedance-2-0-260128");

	EXPECT_STREQ(video_gen_adapter_name(&inferred), "volcengine-videos");
	EXPECT_STREQ(video_gen_adapter_name(&explicit_adapter),
		     "volcengine-videos");
	EXPECT_EQ(video_gen_adapter_name(&unsupported), nullptr);
	EXPECT_TRUE(video_gen_adapter_supported("volcengine", ""));
	EXPECT_TRUE(video_gen_adapter_supported("gateway", "volcengine-videos"));
	EXPECT_FALSE(video_gen_adapter_supported("gateway", ""));
}

TEST(VideoAdapterTest, CapabilitiesFollowSeedanceVersion)
{
	struct model one = make_video_model(
		"volcengine", "", "doubao-seedance-1-0-pro-fast-251015");
	struct model one_five = make_video_model(
		"volcengine", "", "doubao-seedance-1-5-pro-251215");
	struct model two = make_video_model(
		"volcengine", "", "doubao-seedance-2-0-260128");
	struct model fast = make_video_model(
		"volcengine", "", "doubao-seedance-2-0-fast-260128");
	struct model mini = make_video_model(
		"volcengine", "", "doubao-seedance-2-0-mini-260615");
	struct model endpoint = make_video_model("volcengine", "", "ep-test");
	struct video_capabilities caps{};

	ASSERT_EQ(video_gen_capabilities(&one, &caps), 0);
	EXPECT_TRUE(caps.supports_reference_images);
	EXPECT_FALSE(caps.supports_multi_reference_images);
	EXPECT_FALSE(caps.supports_generate_audio);
	EXPECT_FALSE(caps.supports_reference_videos);
	EXPECT_FALSE(caps.supports_reference_audios);

	ASSERT_EQ(video_gen_capabilities(&one_five, &caps), 0);
	EXPECT_TRUE(caps.supports_generate_audio);
	EXPECT_FALSE(caps.supports_reference_videos);

	ASSERT_EQ(video_gen_capabilities(&two, &caps), 0);
	EXPECT_TRUE(caps.supports_multi_reference_images);
	EXPECT_TRUE(caps.supports_generate_audio);
	EXPECT_TRUE(caps.supports_reference_videos);
	EXPECT_TRUE(caps.supports_reference_audios);

	ASSERT_EQ(video_gen_capabilities(&fast, &caps), 0);
	EXPECT_TRUE(caps.supports_reference_videos);
	EXPECT_TRUE(caps.supports_reference_audios);

	ASSERT_EQ(video_gen_capabilities(&mini, &caps), 0);
	EXPECT_TRUE(caps.supports_multi_reference_images);
	EXPECT_TRUE(caps.supports_generate_audio);
	EXPECT_TRUE(caps.supports_reference_videos);
	EXPECT_TRUE(caps.supports_reference_audios);

	ASSERT_EQ(video_gen_capabilities(&endpoint, &caps), 0);
	EXPECT_TRUE(caps.supports_reference_images);
	EXPECT_FALSE(caps.supports_multi_reference_images);
	EXPECT_FALSE(caps.supports_reference_videos);
	EXPECT_FALSE(caps.supports_reference_audios);
}

TEST(VideoAdapterTest, ProfilesGuardCountsBeforeUploadingAnyFiles)
{
	auto standard = make_video_model("volcengine", "", "doubao-seedance-2-5-260901");
	auto flash = make_video_model("volcengine", "", "doubao-seedance-2-5-flash-260901");
	auto mini = make_video_model("volcengine", "", "doubao-seedance-2-0-mini-260615");
	auto limits = model_reference_limits(&standard, 1);
	EXPECT_EQ(limits.images, 30);
	EXPECT_EQ(limits.videos, 10);
	EXPECT_EQ(limits.audios, 10);
	EXPECT_EQ(limits.total, 50);
	EXPECT_EQ(limits.video_total, 30);
	EXPECT_EQ(limits.edit_min, 4);
	limits = model_reference_limits(&flash, 1);
	EXPECT_EQ(limits.images, 10);
	EXPECT_EQ(limits.videos, 5);
	EXPECT_EQ(limits.total, 20);
	limits = model_reference_limits(&mini, 1);
	EXPECT_EQ(limits.images, 9);
	EXPECT_EQ(limits.total, 15);
	EXPECT_EQ(limits.video_total, 15);
	EXPECT_EQ(reference_counts_check(limits, 9, 3, 3, nullptr, 0), NB_OK);
	const char *clips[] = {"a.mp4", "b.mp4", "c.mp4", "d.mp4"};
	struct video_result result{};
	EXPECT_EQ(video_gen_create(&mini, "test", nullptr, 0, clips, 4, nullptr, 0, -1, 5,
				   nullptr, &result), NB_ERR_INVAL);
	EXPECT_NE(std::strstr(result.error_msg, "received 4, maximum 3"), nullptr);
}

TEST(VideoAdapterTest, EmptyModelDoesNotUseHiddenFallback)
{
	struct model model = make_video_model("volcengine", "", "");
	struct video_capabilities caps{};
	struct video_result result{};

	EXPECT_EQ(video_gen_capabilities(&model, &caps),
		  MORPH_ERR_NOT_CONFIGURED);
	EXPECT_EQ(video_gen_create(&model, "test", nullptr, 0, nullptr, 0,
				   nullptr, 0, -1, 5, nullptr, &result),
		  MORPH_ERR_NOT_CONFIGURED);
	EXPECT_NE(std::strstr(result.error_msg, "no model configured"), nullptr);
}

TEST(VideoAdapterTest, RejectsUnsupportedReferencesBeforeNetworkRequest)
{
	struct model model = make_video_model(
		"volcengine", "", "doubao-seedance-1-5-pro-251215");
	struct video_result result{};
	const char *videos[] = {"reference.mp4"};

	EXPECT_EQ(video_gen_create(&model, "test", nullptr, 0, videos, 1, nullptr, 0, -1, 5,
				   nullptr, &result),
		  NB_ERR_UNSUPPORTED);
	EXPECT_NE(std::strstr(result.error_msg, "reference videos"), nullptr);
}

TEST(VideoAdapterTest, ValidatesReferenceAudioCombination)
{
	struct model model = make_video_model(
		"volcengine", "", "doubao-seedance-2-0-260128");
	struct video_result result{};
	const char *images[] = {"reference.png"};
	const char *audios[] = {"reference.mp3"};

	EXPECT_EQ(video_gen_create(&model, "test", nullptr, 0, nullptr, 0, audios, 1, -1, 5,
				   nullptr, &result),
		  NB_ERR_INVAL);
	EXPECT_NE(std::strstr(result.error_msg, "requires a reference image"),
		  nullptr);

	memset(&result, 0, sizeof(result));
	EXPECT_EQ(video_gen_create(&model, "test", images, 1, nullptr, 0, audios, 1, 0, 5, nullptr,
				   &result),
		  NB_ERR_INVAL);
	EXPECT_NE(std::strstr(result.error_msg, "generate_audio=true"), nullptr);
}

TEST(VideoToolTest, SchemaExposesAudioInputsAndReferenceClipGuidance)
{
	struct tool_registry registry;

	tool_registry_init(NULL, &registry);
	ASSERT_EQ(vid_gen_init(&registry, nullptr, nullptr), 0);
	struct tool_entry *entry = tool_borrow(&registry, "vid_gen");
	ASSERT_NE(entry, nullptr);
	EXPECT_NE(std::strstr(entry->desc.description, "selected model reference limits"), nullptr);
	EXPECT_NE(std::strstr(entry->desc.description, "FFmpeg"), nullptr);
	EXPECT_NE(std::strstr(entry->desc.description, "retry once"), nullptr);
	EXPECT_NE(std::strstr(entry->desc.input_schema, "reference_audios"),
		  nullptr);
	EXPECT_NE(std::strstr(entry->desc.input_schema, "generate_audio"),
		  nullptr);
	EXPECT_NE(std::strstr(entry->desc.input_schema, "\"maxItems\":10"),
		  nullptr);
	cJSON *schema = cJSON_Parse(entry->desc.input_schema);
	EXPECT_NE(schema, nullptr);
	cJSON_Delete(schema);
	tool_registry_cleanup(&registry);
}

TEST(VideoAdapterTest, RejectsOversizedLocalVideoBeforeNetworkRequest)
{
	char path[] = "/tmp/morph_video_limit_XXXXXX";
	int fd = mkstemp(path);
	ASSERT_GE(fd, 0);
	ASSERT_EQ(ftruncate(fd, (off_t)MORPH_MEDIA_MAX_FILE_BYTES + 1), 0);
	close(fd);
	struct model model = make_video_model(
		"volcengine", "", "doubao-seedance-2-0-260128");
	strcpy(model.api_key, "mock");
	strcpy(model.api_base, "http://127.0.0.1:1");
	struct video_result result{};
	const char *videos[] = {path};
	EXPECT_EQ(video_gen_create(&model, "test", nullptr, 0, videos, 1, nullptr, 0, -1, 5,
				   nullptr, &result),
		  NB_ERR_TOO_BIG);
	EXPECT_NE(strstr(result.error_msg, "media reference"), nullptr);
	unlink(path);
}

class VideoTaskServer
{
      public:
	enum Mode { CLOSED, BAD_PARAM, DENIED, UPLOAD_BUSY, PRIVACY, COPYRIGHT, OTHER_POLICY, BUSY, BUSY_ONCE, UNCERTAIN,
		    RECOVER, STALE, WAITING, BLOCK_QUERY,
		    FAILED, SUCCESS, UPLOAD_FAILED, MISSING_URL,
		DEFERRED_URL, BLOCK_UPLOAD, PROCESSING_UPLOAD };
	std::atomic<int> posts{0}, polls{0};
	std::atomic<bool> submitted{false};
	std::atomic<bool> queried{false};
	std::atomic<int> uploads{0}, metadata_reads{0}, deletes{0};
	std::string base;
	std::string submitted_body;
	bool invalid_download = false;
	std::string upload_body, upload_headers;

	explicit VideoTaskServer(Mode mode) : mode(mode)
	{
	}

	bool start()
	{
		listener = socket(AF_INET, SOCK_STREAM, 0);
		if (listener < 0)
			return false;
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0)
			return false;
		socklen_t length = sizeof(address);
		if (getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length) != 0 ||
		    listen(listener, 4) != 0)
			return false;
		base = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port));
		worker = std::thread([this] { serve(); });
		return true;
	}

	~VideoTaskServer()
	{
		stop = true;
		if (worker.joinable())
			worker.join();
		if (listener >= 0)
			close(listener);
	}

      private:
	Mode mode;
	int listener{-1};
	std::atomic<bool> stop{false};
	std::thread worker;

	void serve()
	{
		while (!stop) {
			fd_set readable;
			FD_ZERO(&readable);
			FD_SET(listener, &readable);
			timeval timeout{0, 50000};
			if (select(listener + 1, &readable, nullptr, nullptr, &timeout) <= 0)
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
			char bytes[4096];
			while (!stop) {
				ssize_t length = recv(peer, bytes, sizeof(bytes), 0);
				if (length <= 0)
					break;
				request.append(bytes, static_cast<size_t>(length));
				auto header_end = request.find("\r\n\r\n");
				if (header_end == std::string::npos)
					continue;
				auto content_header = request.find("Content-Length:");
				size_t body_size =
					content_header == std::string::npos
						? 0
						: static_cast<size_t>(std::strtoul(
							  request.c_str() + content_header + 15,
							  nullptr, 10));
				if (request.size() >= header_end + 4 + body_size)
					break;
			}
			bool post = request.rfind("POST ", 0) == 0;
			bool upload = request.rfind("POST /files ", 0) == 0;
			bool metadata = request.rfind("GET /files/", 0) == 0;
			bool remove = request.rfind("DELETE /files/", 0) == 0;
			bool output = request.rfind("GET /output.mp4 ", 0) == 0;
			if (post && !upload) {
				++posts;
				submitted_body = request.substr(request.find("\r\n\r\n") + 4);
			}

			std::string body = "{\"id\":\"task\",\"status\":\"running\"}";
			int status = 200;
			if (post && mode == CLOSED && posts == 1) {
				status = 400;
				body = R"({"error":{"code":"InvalidEndpoint.ClosedEndpoint"}})";
			} else if (post && mode == BAD_PARAM && posts == 1) {
				status = 400;
				body = R"({"error":{"code":"InvalidParameter","param":"resolution",)"
				       R"("message":"private details"}})";
			} else if (post && mode == PRIVACY) {
				status = 400;
				body = R"({"error":{"code":"InputImageSensitiveContentDetected.)"
				       R"(PrivacyInformation","param":"content[1]",)"
				       R"("message":"may contain real person. secret"}})";
			} else if (post && mode == OTHER_POLICY) {
				status = 400;
				body = R"({"error":{"code":"content_policy_violation"}})";
			} else if (post && mode == UNCERTAIN) {
				status = 503;
				body = "hidden provider details";
			} else if (post && (mode == BUSY || (mode == BUSY_ONCE && posts == 1))) {
				status = 429;
				body = R"({"error":{"code":"RateLimit"}})";
			} else if (upload || metadata) {
				if (upload) {
					upload_body = request.substr(request.find("\r\n\r\n") + 4);
					upload_headers = request.substr(0, request.find("\r\n\r\n"));
					++uploads;
				} else {
					++metadata_reads;
				}

				if (mode == BLOCK_UPLOAD) {
					while (!stop)
						std::this_thread::sleep_for(std::chrono::milliseconds(10));

					close(peer);
					continue;
				}

				body = "{\"id\":\"file-test\",\"status\":\"active\"";
				if (mode == PROCESSING_UPLOAD)
					body = "{\"id\":\"file-test\",\"status\":\"processing\"";
				else if (mode != MISSING_URL && !(mode == DEFERRED_URL && upload))
					body += ",\"download_url\":\"" + base +
						"/reference.mp4?signature=keep-exact\"";

				body += "}";
				if (mode == UPLOAD_BUSY && uploads == 1) {
					status = 503;
					body = R"({"error":{"code":"ServerBusy"}})";
				}

				if (mode == UPLOAD_FAILED) {
					status = 400;
					body = "{\"error\":{\"message\":\"private provider error\"}}";
				}
			} else if (remove) {
				++deletes;
				body = "{}";
			} else if (output) {
				body = std::string("\0\0\0\020ftypisom\0\0\0\0"
						   "\0\0\0\x09moovX\0\0\0\x09mdatX", 34);
				if (invalid_download)
					body.pop_back();

			} else if (post && (mode == SUCCESS || mode == DEFERRED_URL ||
					    mode == BUSY_ONCE || mode == CLOSED || mode == BAD_PARAM ||
					    mode == UPLOAD_BUSY)) {
				body = "{\"id\":\"task\",\"status\":\"succeeded\",\"content\":{"
					"\"video_url\":\"" + base + "/output.mp4\"}}";
			} else if (!post) {
				queried = true;
				++polls;
				if (mode == DENIED) {
					status = 403;
					body = R"({"error":{"code":"AuthenticationFailed"}})";
				}

				if (mode == STALE)
					body = R"({"id":"other","status":"running"})";
				if (mode == RECOVER && polls == 1)
					status = 503;
				if (mode == RECOVER && polls == 2)
					body = R"({"id":"task","status":"queued"})";
				if (mode == RECOVER && polls >= 4)
					body = R"({"status":"succeeded","content":{"video_url":")" +
						base + R"(/output.mp4"}})";

				if (mode == BLOCK_QUERY) {
					while (!stop)
						std::this_thread::sleep_for(
							std::chrono::milliseconds(10));
					close(peer);
					continue;
				}
				if (mode == COPYRIGHT)
					body = R"({"status":"failed","error":{)"
					       R"("code":"OutputVideoSensitiveContentDetected.PolicyViolation",)"
					       R"("message":"related to copyright restrictions"}})";

				if (mode == FAILED)
					body = "{\"status\":\"failed\",\"error\":{\"code\":\"bad_"
					       "task\","
					       "\"message\":\"private provider detail\"}}";
			}
			std::string response =
				"HTTP/1.1 " + std::to_string(status) + " Result\r\nContent-Type: application/json\r\n"
				"Connection: close\r\nContent-Length: " +
				std::to_string(body.size()) + "\r\n\r\n" + body;
			(void)send(peer, response.data(), response.size(), 0);
			if (post && !upload)
				submitted = true;
			close(peer);
		}
	}
};

static model video_poll_model(const VideoTaskServer &server)
{
	model result = make_video_model("volcengine", "", "doubao-seedance-2-0-test");
	strcpy(result.api_key, "test");
	std::snprintf(result.api_base, sizeof(result.api_base), "%s", server.base.c_str());
	result.poll_interval_seconds = 1;
	result.poll_timeout_seconds = 5;
	return result;
}

struct video_reference_file {
	char path[PATH_MAX];
};

static void video_reference_file_cleanup(struct video_reference_file *file)
{
	if (file->path[0])
		unlink(file->path);
}

static void video_generated_cleanup(struct video_result *result)
{
	if (result->path[0])
		unlink(result->path);
}

static int video_reference_fixture(struct video_reference_file *file)
{
	std::snprintf(file->path, sizeof(file->path), "/tmp/morph_reference_XXXXXX.mp4");
	int descriptor = mkstemps(file->path, 4);
	if (descriptor < 0)
		return NB_ERR_IO;

	const unsigned char bytes[] = {0, 1, 2, 3, 'o', 'r', 'i', 'g', 'i', 'n', 'a', 'l'};
	ssize_t length = write(descriptor, bytes, sizeof(bytes));
	int closed = close(descriptor);
	return length == sizeof(bytes) && !closed ? NB_OK : NB_ERR_IO;
}

TEST(VideoReferenceUploadTest, UploadsOriginalBytesWithSelectedCredentialAndRetainsOnlyTheUrlOnWire)
{
	for (bool deferred : {false, true}) {
		VideoTaskServer server(deferred ? VideoTaskServer::DEFERRED_URL : VideoTaskServer::SUCCESS);
		ASSERT_TRUE(server.start());
		model model = video_poll_model(server);
		std::strcpy(model.api_key, "selected-video-key");
		video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {};
		ASSERT_EQ(video_reference_fixture(&file), NB_OK);
		const char *references[] = {file.path};
		video_result result NB_CLEANUP(video_generated_cleanup) = {};
		ASSERT_EQ(video_gen_create(&model, "test", nullptr, 0, references, 1, nullptr, 0,
			0, 4, nullptr, &result), NB_OK) << result.error_msg;
		EXPECT_EQ(server.uploads.load(), 1);
		EXPECT_EQ(server.metadata_reads.load(), deferred ? 1 : 0);
		EXPECT_EQ(server.deletes.load(), 1);
		EXPECT_NE(server.upload_headers.find("Authorization: Bearer selected-video-key"), std::string::npos);
		EXPECT_NE(server.upload_body.find("name=\"purpose\"\r\n\r\nagent"), std::string::npos);
		EXPECT_NE(server.upload_body.find("name=\"expire_at\""), std::string::npos);
		nb_buf original NB_CLEANUP(nb_buf_destroy) = {};
		ASSERT_EQ(nb_file_read_all(file.path, &original, 1024, nullptr), NB_OK);
		EXPECT_NE(server.upload_body.find(std::string(original.ptr, original.len)), std::string::npos);
		EXPECT_NE(server.submitted_body.find(server.base + "/reference.mp4?signature=keep-exact"), std::string::npos);
		EXPECT_NE(server.submitted_body.find("reference_video"), std::string::npos);
		EXPECT_EQ(server.submitted_body.find("base64"), std::string::npos);
		EXPECT_EQ(server.submitted_body.find(file.path), std::string::npos);
	}
}

TEST(VideoReferenceUploadTest, HttpUrlsArePassedThroughWithoutFileUploads)
{
	VideoTaskServer server(VideoTaskServer::SUCCESS);
	ASSERT_TRUE(server.start());
	model model = video_poll_model(server);
	const char *references[] = {"https://media.example.test/ref.mp4?signature=unchanged"};
	video_result result NB_CLEANUP(video_generated_cleanup) = {};
	ASSERT_EQ(video_gen_create(&model, "test", nullptr, 0, references, 1, nullptr, 0,
		0, 4, nullptr, &result), NB_OK) << result.error_msg;
	EXPECT_EQ(server.uploads.load(), 0);
	EXPECT_EQ(server.deletes.load(), 0);
	EXPECT_NE(server.submitted_body.find(references[0]), std::string::npos);
}

TEST(VideoReferenceUploadTest, FailedUploadOrMissingUrlNeverSubmitsGeneration)
{
	for (auto mode : {VideoTaskServer::UPLOAD_FAILED, VideoTaskServer::MISSING_URL}) {
		VideoTaskServer server(mode);
		ASSERT_TRUE(server.start());
		model model = video_poll_model(server);
		video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {};
		ASSERT_EQ(video_reference_fixture(&file), NB_OK);
		const char *references[] = {file.path};
		video_result result{};
		EXPECT_LT(video_gen_create(&model, "test", nullptr, 0, references, 1, nullptr, 0,
			0, 4, nullptr, &result), NB_OK);
		EXPECT_FALSE(server.submitted.load());
		EXPECT_EQ(server.deletes.load(), mode == VideoTaskServer::MISSING_URL ? 1 : 0);
		EXPECT_EQ(std::strstr(result.error_msg, "private provider error"), nullptr);
	}
}

TEST(VideoReferenceUploadTest, CancelledUploadsStopBeforeSubmittingGeneration)
{
	VideoTaskServer server(VideoTaskServer::BLOCK_UPLOAD);
	ASSERT_TRUE(server.start());
	model model = video_poll_model(server);
	nb_cancel token{};
	model.request.http.cancel_token = &token;
	video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {};
	ASSERT_EQ(video_reference_fixture(&file), NB_OK);
	const char *references[] = {file.path};
	std::thread cancel([&] {
		auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		while (!server.uploads.load() && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));

		nb_cancel_request(&token);
	});
	video_result result{};
	auto start = std::chrono::steady_clock::now();
	int rc = video_gen_create(&model, "test", nullptr, 0, references, 1, nullptr, 0,
		0, 4, nullptr, &result);
	cancel.join();
	EXPECT_EQ(rc, NB_ERR_CANCELLED);
	EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
	EXPECT_FALSE(server.submitted.load());
}

TEST(VideoReferenceUploadTest, PreparationUsesATotalDeadlineAndKeepsReferencesForUnfinishedTasks)
{
	for (bool preparing : {false, true}) {
		VideoTaskServer server(preparing ? VideoTaskServer::PROCESSING_UPLOAD : VideoTaskServer::WAITING);
		ASSERT_TRUE(server.start());
		model model = video_poll_model(server);
		model.timeout_seconds = 1;
		model.poll_timeout_seconds = 1;
		video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {};
		ASSERT_EQ(video_reference_fixture(&file), NB_OK);
		const char *references[] = {file.path};
		video_result result{};
		auto start = std::chrono::steady_clock::now();
		EXPECT_EQ(video_gen_create(&model, "test", nullptr, 0, references, 1, nullptr, 0,
			0, 4, nullptr, &result), NB_ERR_TIMEOUT);
		EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(2500));
		EXPECT_EQ(server.submitted.load(), !preparing);
		EXPECT_EQ(server.deletes.load(), preparing ? 1 : 0);
	}
}

TEST(VideoAdapterTest, PreservesOriginalImageBytesAndMetadataOnWire)
{
	for (bool jpeg : {false, true}) {
		struct video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {
			"/tmp/morph_video_original_XXXXXX"};
		int fd = mkstemp(file.path);
		ASSERT_GE(fd, 0);
		ASSERT_EQ(close(fd), 0);
		std::vector<unsigned char> pixels(2048 * 1024 * 3, 0x80);
		ASSERT_NE(jpeg ? stbi_write_jpg(file.path, 2048, 1024, 3, pixels.data(), 90)
			       : stbi_write_png(file.path, 2048, 1024, 3, pixels.data(), 2048 * 3),
			  0);
		nb_buf contents NB_CLEANUP(nb_buf_destroy) = {};
		ASSERT_EQ(nb_file_read_all(file.path, &contents, MORPH_MEDIA_MAX_FILE_BYTES,
					  nullptr), NB_OK);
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

		ASSERT_EQ(nb_file_write_all(file.path, original.data(), original.size(), nullptr),
			  NB_OK);
		VideoTaskServer server(VideoTaskServer::FAILED);
		ASSERT_TRUE(server.start());
		struct model model = video_poll_model(server);
		struct video_result result = {};
		const char *images[] = {file.path};
		EXPECT_LT(video_gen_create(&model, "animate", images, 1, nullptr, 0,
					   nullptr, 0, -1, 5, nullptr, &result), 0);
		ASSERT_TRUE(server.submitted.load());
		cJSON *request NB_CLEANUP(cJSON_DeleteOwner) =
			cJSON_Parse(server.submitted_body.c_str());
		ASSERT_NE(request, nullptr);
		const cJSON *content = cJSON_GetObjectItemCaseSensitive(request, "content");
		ASSERT_EQ(cJSON_GetArraySize(content), 2);
		const cJSON *image = cJSON_GetArrayItem(content, 1);
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(image, "role")),
			     "reference_image");
		const cJSON *address = cJSON_GetObjectItemCaseSensitive(image, "image_url");
		const char *uri = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(address, "url"));
		ASSERT_NE(uri, nullptr);
		const std::string prefix = jpeg ? "data:image/jpeg;base64,"
					       : "data:image/png;base64,";
		ASSERT_EQ(std::string(uri).rfind(prefix, 0), 0U);
		nb_buf decoded NB_CLEANUP(nb_buf_destroy) = {};
		ASSERT_EQ(nb_base64_decode(nb_str_from_cstr(uri + prefix.size()), NB_B64_STD,
					  &decoded, nullptr), NB_OK);
		ASSERT_EQ(nb_buf_len(&decoded), original.size());
		EXPECT_EQ(memcmp(nb_buf_cstr(&decoded), original.data(), original.size()), 0);
		ASSERT_EQ(nb_file_read_all(file.path, &contents, MORPH_MEDIA_MAX_FILE_BYTES,
					  nullptr), NB_OK);
		EXPECT_EQ(std::string(nb_buf_cstr(&contents), nb_buf_len(&contents)), original);
	}
}

TEST(VideoPollingTest, CancellationStopsWaitingAndBlockedQueries)
{
	for (bool block_query : {false, true}) {
		SCOPED_TRACE(block_query);
		VideoTaskServer server(block_query ? VideoTaskServer::BLOCK_QUERY
						   : VideoTaskServer::WAITING);
		ASSERT_TRUE(server.start());
		model model = video_poll_model(server);
		nb_cancel token{};
		model.request.http.cancel_token = &token;
		if (!block_query)
			model.poll_interval_seconds = 5;
		video_result result{};
		std::thread cancel([&] {
			auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			while (!(block_query ? server.queried.load() : server.submitted.load()) &&
			       std::chrono::steady_clock::now() < deadline)
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			nb_cancel_request(&token);
		});
		auto start = std::chrono::steady_clock::now();
		int rc = video_gen_create(&model, "test", nullptr, 0, nullptr, 0, nullptr, 0, -1, 5,
					  nullptr, &result);
		cancel.join();
		EXPECT_EQ(rc, NB_ERR_CANCELLED);
		EXPECT_TRUE(server.submitted);
		EXPECT_EQ(server.queried.load(), block_query);
		EXPECT_LT(std::chrono::steady_clock::now() - start,
			  std::chrono::milliseconds(block_query ? 2000 : 1000));
		EXPECT_EQ(strstr(result.error_msg, "timed out"), nullptr);
	}
}

TEST(VideoPollingTest, TruncatedDownloadKeepsAcceptedTaskForCollection)
{
	VideoTaskServer server(VideoTaskServer::SUCCESS);
	server.invalid_download = true;
	ASSERT_TRUE(server.start());
	model client = video_poll_model(server);
	video_result result NB_CLEANUP(video_generated_cleanup) = {};
	EXPECT_EQ(video_gen_create(&client, "test", nullptr, 0, nullptr, 0, nullptr, 0,
				   -1, 5, nullptr, &result), NB_ERR_FORMAT);
	EXPECT_EQ(client.result.failure.phase, MEDIA_PHASE_DOWNLOAD);
	EXPECT_FALSE(result.path[0]);
	EXPECT_STREQ(result.task_id, "task");
	EXPECT_FALSE(result.terminal_failure);
	EXPECT_EQ(server.posts.load(), 1);
}

TEST(VideoPollingTest, OverallDeadlineBoundsAnIntervalLongerThanTheBudget)
{
	VideoTaskServer server(VideoTaskServer::WAITING);
	ASSERT_TRUE(server.start());
	model model = video_poll_model(server);
	model.poll_interval_seconds = 5;
	model.poll_timeout_seconds = 1;
	video_result result{};
	auto start = std::chrono::steady_clock::now();
	EXPECT_EQ(video_gen_create(&model, "test", nullptr, 0, nullptr, 0, nullptr, 0, -1, 5,
				   nullptr, &result),
		  NB_ERR_TIMEOUT);
	EXPECT_TRUE(server.submitted);
	EXPECT_FALSE(server.queried);
	EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(1800));
	EXPECT_NE(strstr(result.error_msg, "timed out"), nullptr);
}

TEST(VideoPollingTest, ProviderFailureRetainsItsDetails)
{
	VideoTaskServer server(VideoTaskServer::FAILED);
	ASSERT_TRUE(server.start());
	model model = video_poll_model(server);
	video_result result{};

	EXPECT_EQ(video_gen_create(&model, "test", nullptr, 0, nullptr, 0, nullptr, 0, -1, 5,
				   nullptr, &result),
		  MORPH_ERR_API);
	EXPECT_NE(strstr(result.error_msg, "bad_task"), nullptr);
	EXPECT_EQ(strstr(result.error_msg, "private provider detail"), nullptr);
}

TEST(VideoPollingTest, WrongTaskCannotRenewIdleDeadline)
{
	VideoTaskServer server(VideoTaskServer::STALE);
	ASSERT_TRUE(server.start());
	model model = video_poll_model(server);
	model.poll_idle_timeout_seconds = 1;
	model.poll_timeout_seconds = 0;
	video_result result{};
	EXPECT_EQ(video_gen_resume(&model, "task", 5, nullptr, &result), NB_ERR_TIMEOUT);
	EXPECT_NE(strstr(result.error_msg, "no valid status"), nullptr);
	EXPECT_GE(server.polls.load(), 1);
	EXPECT_EQ(server.posts.load(), 0);
	EXPECT_EQ(video_gen_resume(&model, "../task", 5, nullptr, &result), NB_ERR_INVAL);
}

TEST(VideoPollingTest, ReopenResumeAndRenewWithoutAnotherSubmission)
{
	VideoTaskServer server(VideoTaskServer::RECOVER);
	ASSERT_TRUE(server.start());
	model model = video_poll_model(server);
	model.poll_interval_seconds = 2;
	model.poll_timeout_seconds = 1;
	char file[] = "/tmp/morph_video_XXXXXX";
	int fd = mkstemp(file);
	ASSERT_GE(fd, 0);
	close(fd);
	struct db db NB_CLEANUP(db_close) = {};
	struct session current{};
	ASSERT_EQ(db_open(nullptr, &db, file), NB_OK);
	ASSERT_EQ(db_init_schema(&db), NB_OK);
	ASSERT_EQ(runtime_store_init(&db), NB_OK);
	ASSERT_EQ(session_create(&db, "video", "mock", &current), NB_OK);
	struct tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	ASSERT_EQ(vid_gen_init(&registry, &model, nullptr), NB_OK);
	auto entry = tool_borrow(&registry, "vid_gen");
	ASSERT_NE(entry, nullptr);
	EXPECT_TRUE(entry->flags & TOOL_FLAG_OWNS_TIMEOUT);
	struct tool_runtime_context runtime{};
	runtime.db = &db;
	runtime.user_id = "owner";
	runtime.memory_session_id = current.id;
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	ASSERT_NE(state, nullptr);
	runtime.recovery = state.get();
	struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&result);
	auto invoke = [&](const char *args) {
		tool_result_clear(&result);
		result.runtime = &runtime;
		return tool_exec(&registry, "vid_gen", args, &result);
	};
	ASSERT_EQ(invoke(R"({"prompt":"test"})"), NB_ERR_TIMEOUT);
	ASSERT_EQ(server.posts.load(), 1);
	db_close(&db);
	ASSERT_EQ(db_open(nullptr, &db, file), NB_OK);
	ASSERT_EQ(runtime_store_init(&db), NB_OK);
	model.poll_interval_seconds = 1;
	model.poll_timeout_seconds = 0;
	model.poll_idle_timeout_seconds = 3;
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(invoke(R"({"prompt":"test"})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_PENDING);
	EXPECT_EQ(server.posts.load(), 1);
	const char *resume = R"({"action":"resume","task_id":"task"})";
	runtime.user_id = "stranger";
	EXPECT_EQ(invoke(resume), NB_ERR_INVAL);
	EXPECT_EQ(server.polls.load(), 0);
	runtime.user_id = "owner";
	ASSERT_EQ(invoke(R"({"action":"list"})"), NB_OK);
	ASSERT_EQ(tool_result_finalize(&result), NB_OK);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "task (5s)"), nullptr);
	ASSERT_EQ(invoke(resume), NB_OK);
	ASSERT_EQ(result.artifacts.count, 1);
	unlink(result.artifacts.items[0].path);
	EXPECT_EQ(invoke(resume), NB_ERR_INVAL);
	EXPECT_EQ(server.posts.load(), 1);
	EXPECT_EQ(server.polls.load(), 4);
	db_close(&db);
	unlink(file);
}

class MediaRecoveryTest : public testing::Test
{
      protected:
	struct db database{};
	struct session conversation{};
	struct tool_registry tools{};
	struct tool_runtime_context runtime{};
	struct tool_result result{};
	struct model provider{};
	std::unique_ptr<guardrail_recovery, decltype(&guardrail_recovery_free)> state{
		guardrail_recovery_create(), guardrail_recovery_free};
	void SetUp() override
	{
		ASSERT_NE(state, nullptr);
		ASSERT_EQ(db_open(nullptr, &database, ":memory:"), NB_OK);
		ASSERT_EQ(db_init_schema(&database), NB_OK);
		ASSERT_EQ(runtime_store_init(&database), NB_OK);
		ASSERT_EQ(session_create(&database, "recovery", "mock", &conversation), NB_OK);
		runtime.db = &database;
		runtime.memory_session_id = conversation.id;
		runtime.recovery = state.get();
		runtime.user_id = "owner";
		tool_registry_init(nullptr, &tools);
		tool_result_init(&result);
		result.runtime = &runtime;
	}
	void TearDown() override
	{
		tool_result_cleanup(&result);
		tool_registry_cleanup(&tools);
		db_close(&database);
	}
	void Start(VideoTaskServer &server)
	{
		ASSERT_TRUE(server.start());
		provider = video_poll_model(server);
		ASSERT_EQ(vid_gen_init(&tools, &provider, nullptr), NB_OK);
	}
	int Submit(const char *args)
	{
		return tool_exec(&tools, "vid_gen", args, &result);
	}
};

TEST_F(MediaRecoveryTest, RejectsPrivacyReplayAcrossAgentModelAndTurn)
{
	VideoTaskServer server(VideoTaskServer::PRIVACY);
	Start(server);
	struct video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {
		"/tmp/morph_privacy_XXXXXX"};
	int fd = mkstemp(file.path);
	ASSERT_GE(fd, 0);
	close(fd);
	std::vector<unsigned char> pixels(512 * 512 * 3, 0x80);
	ASSERT_TRUE(stbi_write_png(file.path, 512, 512, 3, pixels.data(), 512 * 3));
	std::string refs = std::string(R"(,"reference_images":[")") + file.path + R"("]})";
	std::string first = R"({"prompt":"one")" + refs;
	std::string changed = R"({"prompt":"two")" + refs;
	ASSERT_NE(Submit(first.c_str()), NB_OK);
	ASSERT_EQ(result.failure.kind, TOOL_FAILURE_PRIVACY) << result.text.ptr;
	EXPECT_EQ(result.failure.input_index, 1);
	EXPECT_EQ(std::strstr(result.text.ptr, "secret"), nullptr);
	EXPECT_NE(std::strstr(result.text.ptr, "media_privacy"), nullptr);
	runtime.agent_id = "/root/other";
	std::strcpy(provider.model_id, "doubao-seedance-2-0-260128");
	EXPECT_EQ(Submit(R"({"prompt":"rewrite"})"), MORPH_ERR_RETRY_BLOCKED);
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(Submit(R"({"prompt":"one"})"), MORPH_ERR_RETRY_BLOCKED);
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(Submit(changed.c_str()), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.posts.load(), 1);
	guardrail_recovery_reset(state.get());
	pixels[0]++;
	ASSERT_TRUE(stbi_write_png(file.path, 512, 512, 3, pixels.data(), 512 * 3));
	EXPECT_NE(Submit(changed.c_str()), NB_OK);
	EXPECT_EQ(server.posts.load(), 2);
}

TEST_F(MediaRecoveryTest, StopsCopyrightAfterPollUntilContentChanges)
{
	VideoTaskServer server(VideoTaskServer::COPYRIGHT);
	Start(server);
	ASSERT_NE(Submit(R"({"prompt":"one"})"), NB_OK);
	ASSERT_EQ(result.failure.kind, TOOL_FAILURE_COPYRIGHT) << result.text.ptr;
	EXPECT_STREQ(result.failure.stage, "output");
	EXPECT_EQ(Submit(R"({"prompt":"rewrite"})"), MORPH_ERR_RETRY_BLOCKED);
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(Submit(R"({"prompt":" one ","duration":5})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.posts.load(), 1);
	guardrail_recovery_reset(state.get());
	EXPECT_NE(Submit(R"({"prompt":"new creative direction"})"), NB_OK);
	EXPECT_EQ(server.posts.load(), 2);
}

TEST_F(MediaRecoveryTest, OtherReviewNeedsExplicitSingleUseConfirmation)
{
	VideoTaskServer server(VideoTaskServer::OTHER_POLICY);
	Start(server);
	const char *args = R"({"prompt":"one"})";
	ASSERT_NE(Submit(args), NB_OK);
	ASSERT_EQ(result.failure.kind, TOOL_FAILURE_POLICY);
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(Submit(args), MORPH_ERR_RETRY_BLOCKED);
	guardrail_recovery_reset(state.get());
	int questions = 0;
	runtime.ask_user_user_data = &questions;
	runtime.ask_user_fn = [](const char *, const char *const *choices, int,
		const char *, int, int, const ask_user_options *options, char ***answers,
		int *count, void *data) {
		EXPECT_FALSE(options->optional);
		++*static_cast<int *>(data);
		*count = 1;
		*answers = static_cast<char **>(calloc(1, sizeof(char *)));
		(*answers)[0] = strdup(choices[1]);
		return 0;
	};
	EXPECT_NE(Submit(args), NB_OK);
	EXPECT_EQ(Submit(args), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.posts.load(), 2);
	EXPECT_EQ(questions, 1);
}

TEST_F(MediaRecoveryTest, RateLimitAllowsPacedRetriesWithoutRepeatingAutomaticBackoff)
{
	VideoTaskServer server(VideoTaskServer::BUSY);
	Start(server);
	const char *args = R"({"prompt":"one"})";
	ASSERT_NE(Submit(args), NB_OK);
	EXPECT_EQ(server.posts.load(), 3);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_RATE_LIMIT);
	const auto *info = cJSON_GetObjectItem(result.meta, "recovery");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(info, "retry")), "after_backoff");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(info, "retries")), 2);
	EXPECT_NE(strstr(result.text.ptr, "slower pace"), nullptr);
	runtime.agent_id = "/root/child";
	EXPECT_NE(Submit(args), NB_OK);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_RATE_LIMIT);
	EXPECT_EQ(server.posts.load(), 4);
	EXPECT_NE(Submit(args), NB_OK);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_LIMIT_EXHAUSTED);
	EXPECT_EQ(Submit(R"({ "prompt": "one" })"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.posts.load(), 5);
	EXPECT_NE(Submit(R"({"prompt":"two"})"), NB_OK);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_RATE_LIMIT);
	EXPECT_EQ(server.posts.load(), 8);
}

TEST_F(MediaRecoveryTest, ReviewAfterResumeReplacesPendingState)
{
	VideoTaskServer server(VideoTaskServer::COPYRIGHT);
	Start(server);
	ASSERT_EQ(guardrail_recovery_objective(state.get(), "first request"), NB_OK);
	provider.poll_interval_seconds = 2;
	provider.poll_timeout_seconds = 1;
	const char *args = R"({"prompt":"original creative content"})";
	ASSERT_EQ(Submit(args), NB_ERR_TIMEOUT);
	guardrail_recovery_reset(state.get());
	ASSERT_EQ(guardrail_recovery_objective(state.get(), "retry"), NB_OK);
	ASSERT_EQ(Submit(args), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_PENDING);
	provider.poll_timeout_seconds = 10;
	ASSERT_NE(Submit(R"({"action":"resume","task_id":"task"})"), NB_OK);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_COPYRIGHT) << result.text.ptr;
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(Submit(args), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_COPYRIGHT);
	EXPECT_EQ(server.posts.load(), 1);
	EXPECT_EQ(server.polls.load(), 1);
}

TEST_F(MediaRecoveryTest, RelatedWorkStopsButSiblingAndCancellationRemainAvailable)
{
	const tool_target rejected{"run", "first", "", 0};
	const tool_target sibling{"run", "second", "", 0};
	const tool_target other{"new", "second", "", 0};
	const tool_target unbound{};
	result.failure.kind = TOOL_FAILURE_COPYRIGHT;
	ASSERT_EQ(guardrail_after_tool("vid_gen", R"({"prompt":"one"})", &result, &rejected,
				       MORPH_ERR_API, 0), MORPH_ERR_API);
	auto before = [&](const char *name, const char *args, tool_target target) {
		tool_result_clear(&result);
		return guardrail_before_tool(name, args, &result, &target);
	};
	const char *changed = R"({"prompt":"new prompt"})";
	EXPECT_EQ(before("img_gen", changed, rejected), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(before("audio_gen", changed, other), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(before("img_gen", changed, sibling), NB_OK);
	EXPECT_EQ(before("spawn_agent", R"({"canvas_run_id":"run","canvas_node_id":"second"})",
			 unbound), NB_OK);
	EXPECT_EQ(before("spawn_agent", "{}", unbound), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(before("canvas_run", R"({"request_id":"new"})", unbound),
		  MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(before("canvas_run", R"({"request_id":"run","node_ids":["first"]})",
			 unbound),
		  MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(before("canvas_run", R"({"request_id":"run","node_ids":["second"]})",
			 unbound),
		  NB_OK);
	EXPECT_EQ(before("canvas_create", "{}", unbound), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(before("canvas_cancel", R"({"run_id":"run","node_id":"first"})", unbound),
		  NB_OK);
	EXPECT_EQ(before("wait_agent", "{}", unbound), NB_OK);
}

TEST_F(MediaRecoveryTest, GenericDispatchKeepsLocalRejectionsIndependent)
{
	int calls = 0;
	struct tool_spec spec{};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "layout";
	spec.description = "Arrange cells into complete rows";
	spec.input_schema = R"({"type":"object","required":["cells","columns"],"properties":{)"
		R"("cells":{"type":"integer","minimum":1},"columns":{"type":"integer","minimum":1}}})";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.user_data = &calls;
	spec.exec = [](const char *args, tool_result *output, void *data) -> int {
		++*static_cast<int *>(data);
		cJSON *input NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(args);
		if (!input)
			return NB_ERR_NOMEM;

		int cells = cJSON_GetObjectItem(input, "cells")->valueint;
		int columns = cJSON_GetObjectItem(input, "columns")->valueint;
		if (cells % columns == 0)
			return tool_result_success_text_copy(output, "Complete rows");

		output->failure.phase = MEDIA_PHASE_PREPARE;
		int rc = tool_result_error_copy(output, "invalid_arguments",
			"layout: columns must divide cells evenly");
		return rc ? rc : NB_ERR_RANGE;
	};
	ASSERT_EQ(tool_register_borrow(&tools, &spec), NB_OK);
	auto run = [&](const char *args) { return tool_exec(&tools, "layout", args, &result); };
	ASSERT_EQ(run(R"({"cells":6,"columns":4})"), NB_ERR_RANGE);
	EXPECT_NE(std::strstr(result.text.ptr, "layout: columns"), nullptr);
	ASSERT_EQ(run(R"({"cells":8,"columns":5})"), NB_ERR_RANGE);
	EXPECT_EQ(run(R"({ "cells": 6, "columns": 4 })"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	EXPECT_EQ(run(R"({"cells":6,"columns":3})"), NB_OK);
	EXPECT_EQ(run(R"({"cells":8,"columns":5})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(run(R"({"cells":8,"columns":4})"), NB_OK);
	EXPECT_EQ(calls, 4);
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(run(R"({"cells":6,"columns":4})"), NB_ERR_RANGE);
	EXPECT_EQ(calls, 5);
}

TEST_F(MediaRecoveryTest, GenericDispatchAllowsOneChangedCorrection)
{
	int calls = 0;
	struct tool_spec spec{};
	spec.origin = TOOL_ORIGIN_BUILTIN;
	spec.name = "example";
	spec.description = "Validate input";
	spec.input_schema = R"({"type":"object","properties":{"n":{"type":"integer"}}})";
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.user_data = &calls;
	spec.exec = [](const char *, tool_result *output, void *data) -> int {
		++*static_cast<int *>(data);
		output->failure.kind = TOOL_FAILURE_CORRECTABLE;
		int rc = tool_result_error_copy(output, "invalid_arguments", "example: change n");
		return rc ? rc : NB_ERR_INVAL;
	};
	ASSERT_EQ(tool_register_borrow(&tools, &spec), NB_OK);
	auto run = [&](const char *args) { return tool_exec(&tools, "example", args, &result); };
	ASSERT_EQ(run(R"({"n":1})"), NB_ERR_INVAL);
	EXPECT_EQ(run(R"({ "n": 1 })"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(run(R"({"n":2})"), NB_ERR_INVAL);
	EXPECT_EQ(run(R"({"n":3})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(calls, 2);
	guardrail_recovery_reset(state.get());
	EXPECT_EQ(run(R"({"n":3})"), NB_ERR_INVAL);
	EXPECT_EQ(calls, 3);
}

TEST_F(MediaRecoveryTest, ClosedEndpointStopsGenerationWithoutAssumingDeliveryOnTimeout)
{
	const char *body = R"({"error":{"code":"InvalidEndpoint.ClosedEndpoint"}})";
	volcengine_failure_body(&provider, 400, body);
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_ENDPOINT_CLOSED);
	EXPECT_TRUE(tool_failure_stops_generation(provider.result.failure.kind));
	EXPECT_STREQ(provider.result.failure.provider_code, "InvalidEndpoint.ClosedEndpoint");
	volcengine_failure_body(&provider, 503, body);
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_PENDING);
	volcengine_failure_body(&provider, 408, body);
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_PENDING);
}

TEST_F(MediaRecoveryTest, CredentialsQuotaAndUnknownDeliveryNeverReplay)
{
	const char *limit = R"({"error":{"code":"ModelAccountConcurrentRequestsLimitExceeded"}})";
	volcengine_failure_body(&provider, 429, limit);
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_CONCURRENCY_LIMIT);
	volcengine_failure_body(&provider, 503, limit);
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_PENDING);
	volcengine_failure_body(&provider, 429, R"({"error":{"code":"AccountQuotaExceeded"}})");
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_NEEDS_USER);
	volcengine_failure_body(&provider, 429, R"({"error":{"code":"content_filter"}})");
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_POLICY);
	volcengine_failure_body(&provider, 429, R"({"error":{"code":"insufficient_quota"}})");
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_NEEDS_USER);
	volcengine_failure_body(&provider, 401, R"({"error":{"message":"invalid token"}})");
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_NEEDS_USER);
	volcengine_failure_body(&provider, 503, nullptr);
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_PENDING);
	volcengine_failure_body(&provider, 400, R"({"error":{"code":"invalid_parameter"}})");
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	volcengine_failure_body(&provider, 400, R"({"error":{"code":"content_filter"}})");
	EXPECT_EQ(provider.result.failure.kind, TOOL_FAILURE_POLICY);
}

TEST_F(MediaRecoveryTest, SafeRetrySucceedsAndRecordsActualCount)
{
	VideoTaskServer server(VideoTaskServer::BUSY_ONCE);
	Start(server);
	ASSERT_EQ(Submit(R"({"prompt":"one"})"), NB_OK) << result.text.ptr;
	EXPECT_EQ(server.posts.load(), 2);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_NONE);
	const auto *info = cJSON_GetObjectItem(result.meta, "recovery");
	ASSERT_NE(info, nullptr);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(info, "retries")), 1);
	ASSERT_EQ(result.artifacts.count, 1);
	unlink(result.artifacts.items[0].path);
}

TEST_F(MediaRecoveryTest, UnknownSubmissionNeverReplaysAfterPromptRewrite)
{
	VideoTaskServer server(VideoTaskServer::UNCERTAIN);
	Start(server);
	ASSERT_EQ(guardrail_recovery_objective(state.get(), "Make a clip"), NB_OK);
	ASSERT_NE(Submit(R"({"prompt":"one"})"), NB_OK);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_PENDING);
	EXPECT_EQ(std::strstr(result.text.ptr, "hidden provider details"), nullptr);
	guardrail_recovery_reset(state.get());
	ASSERT_EQ(guardrail_recovery_objective(state.get(), "Make a clip"), NB_OK);
	EXPECT_EQ(Submit(R"({"prompt":"rephrased"})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(server.posts.load(), 1);
}

TEST_F(MediaRecoveryTest, BatchPendingWorkStaysBlockedWhenRetriedAlone)
{
	VideoTaskServer server(VideoTaskServer::UNCERTAIN);
	Start(server);
	ASSERT_EQ(guardrail_recovery_objective(state.get(), "Create two clips"), NB_OK);
	ASSERT_EQ(guardrail_reserve_media(state.get(), "vid_gen", "one"), NB_OK);
	ASSERT_EQ(guardrail_reserve_media(state.get(), "vid_gen", "two"), NB_OK);
	ASSERT_NE(Submit(R"({"prompt":"one"})"), NB_OK);
	ASSERT_EQ(result.failure.kind, TOOL_FAILURE_PENDING);
	guardrail_recovery_reset(state.get());
	ASSERT_EQ(guardrail_recovery_objective(state.get(), "Collect the clip"), NB_OK);
	EXPECT_EQ(Submit(R"({"prompt":"one"})"), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_PENDING);
	EXPECT_EQ(server.posts.load(), 1);
}

TEST_F(MediaRecoveryTest, IndependentChatRequestsSurviveReviewAcrossWorkers)
{
	for (auto kind : {TOOL_FAILURE_PRIVACY, TOOL_FAILURE_COPYRIGHT, TOOL_FAILURE_POLICY}) {
		guardrail_recovery_reset(state.get());
		runtime.memory_session_id = 0;
		ASSERT_EQ(guardrail_reserve_media(state.get(), "img_gen", "first"), NB_OK);
		ASSERT_EQ(guardrail_reserve_media(state.get(), "img_gen", "second"), NB_OK);
		tool_target first{};
		tool_result_clear(&result);
		const char *args = R"({"prompt":"first"})";
		ASSERT_EQ(guardrail_before_tool("img_gen", args, &result, &first), NB_OK);
		result.failure.kind = kind;
		result.failure.phase = MEDIA_PHASE_SUBMIT;
		ASSERT_EQ(guardrail_after_tool("img_gen", args, &result, &first, MORPH_ERR_API, 0),
			  MORPH_ERR_API);

		runtime.agent_id = "/root/sibling";
		auto before = [&](const char *input) {
			tool_result_clear(&result);
			tool_target target{};
			return guardrail_before_tool("img_gen", input, &result, &target);
		};
		EXPECT_EQ(before(R"({"prompt":"first","size":"2k"})"), MORPH_ERR_RETRY_BLOCKED);
		EXPECT_EQ(before(R"({"prompt":"rewrite"})"), MORPH_ERR_RETRY_BLOCKED);
		EXPECT_EQ(before(R"({"prompt":"second"})"), NB_OK);
		runtime.agent_id = "/root";
	}
}

TEST_F(MediaRecoveryTest, InvalidSchemaCannotConsumeProviderAttempts)
{
	VideoTaskServer server(VideoTaskServer::SUCCESS);
	Start(server);
	const char *invalid = R"({"prompt":"one","duration":"5"})";
	ASSERT_EQ(Submit(invalid), NB_ERR_INVAL);
	ASSERT_NE(std::strstr(result.text.ptr, "duration"), nullptr);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	EXPECT_EQ(Submit(invalid), NB_ERR_INVAL);
	EXPECT_EQ(server.posts.load(), 0);
	ASSERT_EQ(Submit(R"({"prompt":"one","duration":5})"), NB_OK) << result.text.ptr;
	EXPECT_EQ(server.posts.load(), 1);
	ASSERT_EQ(result.artifacts.count, 1);
	unlink(result.artifacts.items[0].path);
}

TEST_F(MediaRecoveryTest, UploadFailureDoesNotBlockAnUnsubmittedJob)
{
	VideoTaskServer server(VideoTaskServer::UPLOAD_BUSY);
	Start(server);
	runtime.models.video = &provider;
	video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {};
	ASSERT_EQ(video_reference_fixture(&file), NB_OK);
	std::string args = R"({"prompt":"clip","reference_videos":[")" +
		std::string(file.path) + R"("]})";
	ASSERT_LT(Submit(args.c_str()), NB_OK);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_PREPARATION);
	EXPECT_EQ(result.failure.phase, MEDIA_PHASE_PREPARE);
	EXPECT_EQ(server.posts.load(), 0);
	guardrail_recovery_reset(state.get());
	ASSERT_EQ(Submit(args.c_str()), NB_OK);
	EXPECT_EQ(server.posts.load(), 1);
	ASSERT_EQ(result.artifacts.count, 1);
	unlink(result.artifacts.items[0].path);
}

TEST_F(MediaRecoveryTest, DirectModelOverrideUsesTheActualEndpoint)
{
	VideoTaskServer server(VideoTaskServer::CLOSED);
	Start(server);
	runtime.models.video = &provider;
	const char *initial = R"({"prompt":"clip","model":"doubao-seedance-2-0-fast-test"})";
	ASSERT_LT(Submit(initial), NB_OK);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_ENDPOINT_CLOSED);
	EXPECT_EQ(Submit(initial), MORPH_ERR_RETRY_BLOCKED);
	ASSERT_EQ(Submit(R"({"prompt":"clip","model":"doubao-seedance-2-5-flash-test"})"), NB_OK);
	EXPECT_EQ(server.posts.load(), 2);
	EXPECT_NE(server.submitted_body.find("doubao-seedance-2-5-flash-test"), std::string::npos);
	ASSERT_EQ(result.artifacts.count, 1);
	unlink(result.artifacts.items[0].path);
}

TEST_F(MediaRecoveryTest, ParameterErrorIdentifiesFieldAndAllowsCorrection)
{
	VideoTaskServer server(VideoTaskServer::BAD_PARAM);
	Start(server);
	const char *initial = R"({"prompt":"clip","resolution":"720p"})";
	ASSERT_LT(Submit(initial), NB_OK);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "resolution"), nullptr);
	EXPECT_EQ(strstr(result.text.ptr, "private details"), nullptr);
	EXPECT_EQ(result.failure.phase, MEDIA_PHASE_SUBMIT);
	EXPECT_EQ(Submit(R"({"prompt":"other","resolution":7})"), NB_ERR_INVAL);
	EXPECT_EQ(result.failure.phase, MEDIA_PHASE_PREPARE);
	EXPECT_EQ(server.posts.load(), 1);
	EXPECT_EQ(Submit(initial), MORPH_ERR_RETRY_BLOCKED);
	EXPECT_EQ(result.failure.kind, TOOL_FAILURE_CORRECTABLE);
	ASSERT_EQ(Submit(R"({"prompt":"clip","resolution":"480p"})"), NB_OK);
	EXPECT_EQ(server.posts.load(), 2);
	ASSERT_EQ(result.artifacts.count, 1);
	unlink(result.artifacts.items[0].path);
}

TEST_F(MediaRecoveryTest, QueryAuthenticationPreservesTheAcceptedTask)
{
	VideoTaskServer server(VideoTaskServer::DENIED);
	Start(server);
	provider.poll_idle_timeout_seconds = 4;
	EXPECT_EQ(Submit(R"({"prompt":"clip"})"), MORPH_ERR_API);
	EXPECT_EQ(server.polls.load(), 1);
	EXPECT_STREQ(result.failure.provider_code, "AuthenticationFailed");
	EXPECT_EQ(result.failure.phase, MEDIA_PHASE_QUERY);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "credentials"), nullptr);
	ASSERT_EQ(Submit(R"({"action":"list"})"), NB_OK);
	ASSERT_NE(result.text.ptr, nullptr);
	EXPECT_NE(strstr(result.text.ptr, "task (5s)"), nullptr);
	EXPECT_EQ(server.posts.load(), 1);
}

TEST_F(MediaRecoveryTest, InvalidConfiguredOptionsAreRejectedBeforeUpload)
{
	VideoTaskServer server(VideoTaskServer::SUCCESS);
	Start(server);
	strcpy(provider.extra_body_json, R"({"resolution":"4k"})");
	strcpy(provider.model_id, "doubao-seedance-2-0-mini-260615");
	video_reference_file file NB_CLEANUP(video_reference_file_cleanup) = {};
	ASSERT_EQ(video_reference_fixture(&file), NB_OK);
	std::string args = R"({"prompt":"clip","reference_videos":[")" +
		std::string(file.path) + R"("]})";
	ASSERT_EQ(Submit(args.c_str()), NB_ERR_INVAL);
	EXPECT_EQ(server.uploads.load(), 0);
	EXPECT_EQ(server.posts.load(), 0);
}

TEST(VideoAdapterTest, FamilySuffixCanEndAtVersionOrDate)
{
	for (const char *suffix : {"flash", "mini", "fast"}) {
		std::string base = std::string("doubao-seedance-2-5-") + suffix;
		auto family = make_video_model("volcengine", "", base.c_str());
		auto dated = make_video_model("volcengine", "", (base + "-260901").c_str());
		EXPECT_EQ(model_reference_limits(&family, 1).images,
			  model_reference_limits(&dated, 1).images);
		EXPECT_EQ(video_gen_validate_resolution(&family, "4k"), NB_ERR_INVAL);
		EXPECT_EQ(video_gen_validate_resolution(&dated, "4k"), NB_ERR_INVAL);
	}
}
