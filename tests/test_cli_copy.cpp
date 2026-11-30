#include "runtime_test_support.hpp"
#include <nb/time.h>
#include <string.h>
#include <nb/err.h>

extern "C" {
#include "sapi/cli/application.h"
#include "sapi/cli/commands/registry.h"
#include "sapi/cli/adapters/clipboard/clipboard.h"
#include "sapi/cli/adapters/clipboard/dib.h"
#include "sapi/cli/adapters/runtime/events.h"
#include "sapi/cli/presentation/output.h"
#include <nb/file.h>
#include <nb/cleanup.h>
#include <nb/time.h>
}

#include <optional>
#include <cstdlib>
#include <vector>
#include <sys/stat.h>

class CliCopyTest : public RuntimeFacadeTest {
protected:
	struct db db{};
	struct session current{};
	struct cli_application ctx{};
	std::string binaries;
	std::string copied;
	std::vector<std::pair<std::string, std::optional<std::string>>> environment;

	void SetUp() override
	{
		RuntimeFacadeTest::SetUp();
		WriteConfig("[memory]\nenabled=false\n[features]\nhooks=false\n");
		struct runtime_options options{};
		options.config_path = config_path.c_str();
		Open(&options);
		ASSERT_EQ(runtime_session_create_and_select(instance, "copy-test", &current), 0);
		ASSERT_EQ(db_open(nullptr, &db, database.c_str()), 0);
		ctx.runtime = instance;
		cli_output_set_color_enabled(&ctx, 0);
		binaries = directory + "/bin";
		copied = directory + "/copied.txt";
		ASSERT_TRUE(std::filesystem::create_directory(binaries));
		SetEnvironment("PATH", binaries + ":" + (getenv("PATH") ? getenv("PATH") : "/bin"));
		SetEnvironment("MORPH_COPY_TEST_FILE", copied);
		Backends("/bin/cat > \"$MORPH_COPY_TEST_FILE\"");
	}

	void TearDown() override
	{
		for (auto it = environment.rbegin(); it != environment.rend(); ++it) {
			if (it->second)
				setenv(it->first.c_str(), it->second->c_str(), 1);
			else
				unsetenv(it->first.c_str());
		}
		db_close(&db);
		RuntimeFacadeTest::TearDown();
	}

	void SetEnvironment(const char *name, const std::string &value)
	{
		const char *old = getenv(name);
		environment.emplace_back(name,
			old ? std::make_optional(std::string(old)) : std::nullopt);
		ASSERT_EQ(setenv(name, value.c_str(), 1), 0);
	}

	void Backends(const std::string &body)
	{
		for (const char *name : {"pbcopy", "wl-copy", "xclip", "xsel"}) {
			std::string path = binaries + "/" + name;
			std::string script = "#!/bin/sh\n" + body + "\n";
			ASSERT_EQ(nb_file_write_all(path.c_str(), script.c_str(), script.size(),
						    NULL),
				  0);
			ASSERT_EQ(chmod(path.c_str(), 0700), 0);
		}
	}

	void Add(const char *kind, const char *content, bool active = true)
	{
		struct model_history_insert item{};
		item.session_id = current.id;
		item.kind = kind;
		item.role = "assistant";
		item.content = content;
		item.active = active;
		ASSERT_EQ(model_history_add(&db, &item, nullptr), 0);
	}

	std::string Clipboard()
	{
		nb_buf copied_contents_buffer NB_CLEANUP(nb_buf_destroy) = {};
		char *copied_contents_copy NB_CLEANUP(nb_charp_cleanup) = NULL;

		size_t length = 0;
		char *bytes =
			(nb_file_read_all(copied.c_str(), &copied_contents_buffer, 0, NULL) ==
						 NB_OK &&
					 (copied_contents_copy = (char *)malloc(
						  nb_buf_len(&copied_contents_buffer) + 1)) != NULL
				 ? (memcpy(copied_contents_copy,
					   nb_buf_cstr(&copied_contents_buffer),
					   nb_buf_len(&copied_contents_buffer) + 1),
				    *(&length) = nb_buf_len(&copied_contents_buffer),
				    nb_charp_steal(&copied_contents_copy))
				 : NULL);
		if (!bytes)
			return {};
		std::string result(bytes, length);
		free(bytes);
		return result;
	}
};

TEST_F(CliCopyTest, SelectsLastAnswerWithoutPreamblesToolsOrCompactionFiltering)
{
	const char *answer = "# Answer\r\n\r\n中文🙂  \r\n```sh\r\necho '$HOME'  \r\n```\r\n";
	Add("assistant_message", "Old answer");
	Add("assistant_message", answer, false);
	Add("assistant_tool_calls", "Preamble");
	Add("tool_result", "Tool output");
	Add("compaction_summary", "Internal summary");
	Add("assistant_message", "");
	char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(runtime_session_last_answer_copy(instance, &text), 0);
	ASSERT_NE(text, nullptr);
	EXPECT_STREQ(text, answer);
	nb_charp_cleanup(&text);
	testing::internal::CaptureStdout();
	int rc = cli_command_dispatch(&ctx, "/copy");
	std::string receipt = testing::internal::GetCapturedStdout();
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(Clipboard(), answer);
	EXPECT_NE(receipt.find("copied last answer to clipboard"), std::string::npos);
	EXPECT_EQ(receipt.find("$HOME"), std::string::npos);
}

TEST_F(CliCopyTest, LegacyAnswersSurviveReloadAndNeverCrossSessions)
{
	ASSERT_EQ(message_add(&db, current.id, "assistant", "Legacy answer", 1), 0);
	ASSERT_EQ(message_add(&db, current.id, "user", "Unanswered question", 1), 0);
	ASSERT_EQ(runtime_session_reload_current(instance), 0);
	char *text NB_CLEANUP(nb_charp_cleanup) = nullptr;
	ASSERT_EQ(runtime_session_last_answer_copy(instance, &text), 0);
	EXPECT_STREQ(text, "Legacy answer");
	nb_charp_cleanup(&text);
	ASSERT_EQ(runtime_session_create_and_select(instance, "empty", &current), 0);
	EXPECT_EQ(runtime_session_last_answer_copy(instance, &text), NB_ERR_NO_DATA);
	EXPECT_EQ(text, nullptr);
	testing::internal::CaptureStdout();
	int rc = cli_command_dispatch(&ctx, "/copy");
	std::string receipt = testing::internal::GetCapturedStdout();
	EXPECT_EQ(rc, NB_ERR_NO_DATA);
	EXPECT_NE(receipt.find("no assistant answer"), std::string::npos);
	EXPECT_FALSE(nb_file_exists(copied.c_str()));
}

TEST_F(CliCopyTest, NativeClipboardPreservesAnswersBeyondPipeAndOsc52Limits)
{
	std::string answer;
	for (int i = 0; i < 20000; i++)
		answer += "**中文🙂** with `code` and trailing spaces  \n";
	ASSERT_GT(answer.size(), 100000u);
	ASSERT_EQ(cli_clipboard_copy_text(&ctx, answer.c_str()), CLI_CLIPBOARD_COPIED);
	EXPECT_EQ(Clipboard(), answer);
}

TEST_F(CliCopyTest, ReadsMultilineUnicodeClipboardAndFiltersTerminalControls)
{
	const char *answer = "first\n中文🙂\n\033[31mred\033[0m\003\r\nlast\n";
	ASSERT_EQ(nb_file_write_all(copied.c_str(), answer, strlen(answer), nullptr), 0);
	for (const char *name : {"pbpaste", "wl-paste", "xclip", "xsel"}) {
		std::string path = binaries + "/" + name;
		std::string script = "#!/bin/sh\n/bin/cat \"$MORPH_COPY_TEST_FILE\"\n";
		ASSERT_EQ(nb_file_write_all(path.c_str(), script.data(), script.size(), nullptr), 0);
		ASSERT_EQ(chmod(path.c_str(), 0700), 0);
	}
	nb_buf text NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ(cli_clipboard_read_text(&text), 0);
	EXPECT_STREQ(nb_buf_cstr(&text), "first\n中文🙂\nred\\x03\nlast\n");
	ASSERT_EQ(nb_file_write_all(copied.c_str(), "", 0, nullptr), 0);
	EXPECT_EQ(cli_clipboard_read_text(&text), NB_ERR_NO_DATA);
	EXPECT_STREQ(nb_buf_cstr(&text), "first\n中文🙂\nred\\x03\nlast\n");
	const char invalid[] = {'x', '\0', 'y'};
	ASSERT_EQ(nb_file_write_all(copied.c_str(), invalid, sizeof(invalid), nullptr), 0);
	EXPECT_EQ(cli_clipboard_read_text(&text), NB_ERR_FORMAT);
	EXPECT_STREQ(nb_buf_cstr(&text), "first\n中文🙂\nred\\x03\nlast\n");
	std::string large(1024u * 1024u + 1u, 'x');
	ASSERT_EQ(nb_file_write_all(copied.c_str(), large.data(), large.size(), nullptr), 0);
	EXPECT_EQ(cli_clipboard_read_text(&text), NB_ERR_TOO_BIG);
	EXPECT_STREQ(nb_buf_cstr(&text), "first\n中文🙂\nred\\x03\nlast\n");
	ASSERT_TRUE(std::filesystem::remove(copied));
	EXPECT_EQ(cli_clipboard_read_text(&text), NB_ERR_IO);
	EXPECT_STREQ(nb_buf_cstr(&text), "first\n中文🙂\nred\\x03\nlast\n");
	EXPECT_EQ(cli_clipboard_read_text(nullptr), NB_ERR_INVAL);
}

TEST_F(CliCopyTest, ClipboardErrorsDoNotKillTheHostOrReportSuccess)
{
	Backends("exit 1");
	Add("assistant_message", std::string(200000, 'x').c_str());
	testing::internal::CaptureStdout();
	int rc = cli_command_dispatch(&ctx, "/copy");
	std::string receipt = testing::internal::GetCapturedStdout();
	EXPECT_LT(rc, 0);
	EXPECT_NE(receipt.find("copy failed"), std::string::npos);
	EXPECT_EQ(receipt.find("copied last answer"), std::string::npos);
	EXPECT_FALSE(nb_file_exists(copied.c_str()));
}

TEST_F(CliCopyTest, ClipboardHelperTimeoutIsBounded)
{
	Backends("exec /bin/sleep 30");
	int64_t started = nb_time_monotonic_ms();
	EXPECT_EQ(cli_clipboard_copy_text(&ctx, "Answer"), NB_ERR_TIMEOUT);
	EXPECT_LT(nb_time_monotonic_ms() - started, 8000);
}

TEST_F(CliCopyTest, CommandArgumentsAndEmptyInputLeaveClipboardAlone)
{
	EXPECT_NE(cli_command_find_borrow("/copy"), nullptr);
	testing::internal::CaptureStdout();
	int rc = cli_command_dispatch(&ctx, "/copy other");
	std::string receipt = testing::internal::GetCapturedStdout();
	EXPECT_EQ(rc, NB_ERR_INVAL);
	EXPECT_NE(receipt.find("usage: /copy"), std::string::npos);
	EXPECT_EQ(cli_clipboard_copy_text(&ctx, ""), NB_ERR_NO_DATA);
	EXPECT_EQ(runtime_session_last_answer_copy(nullptr, nullptr), NB_ERR_INVAL);
	EXPECT_FALSE(nb_file_exists(copied.c_str()));
}

TEST_F(CliCopyTest, JsonCopyKeepsAnswerOutOfEventsAndReportsNativeFailure)
{
	Add("assistant_message", "PRIVATE_ANSWER");
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	for (bool fail : {false, true}) {
		if (fail)
			Backends("exit 1");
		testing::internal::CaptureStdout();
		int rc = cli_command_dispatch(&ctx, "/copy");
		std::string output = testing::internal::GetCapturedStdout();
		EXPECT_EQ(rc == 0, !fail);
		EXPECT_NE(output.find(fail ? "command.failed" : "command.completed"),
			  std::string::npos);
		EXPECT_EQ(output.find("PRIVATE_ANSWER"), std::string::npos);
		EXPECT_EQ(output.find("\033"), std::string::npos);
	}
	EXPECT_EQ(Clipboard(), "PRIVATE_ANSWER");
}

namespace {

std::vector<unsigned char> ClipboardDib(int height, unsigned int bits, size_t header = 40)
{
	std::vector<unsigned char> data(header + 8, 0);
	auto put = [&](size_t offset, uint32_t value) {
		for (unsigned int byte = 0; byte < 4; byte++)
			data[offset + byte] = static_cast<unsigned char>(value >> (byte * 8));
	};
	put(0, static_cast<uint32_t>(header));
	put(4, 1);
	put(8, static_cast<uint32_t>(height));
	data[12] = 1;
	data[14] = static_cast<unsigned char>(bits);
	return data;
}

void ClipboardPixelsCleanup(unsigned char **owner)
{
	free(*owner);
}

}

TEST(CliClipboardDibTest, DecodesBottomUpBgrWithPaddedRows)
{
	auto data = ClipboardDib(2, 24);
	data[40] = 255;
	data[46] = 255;
	unsigned char *pixels NB_CLEANUP(ClipboardPixelsCleanup) = nullptr;
	int width = 0, height = 0;
	ASSERT_EQ(cli_clipboard_dib_decode(data.data(), data.size(), &pixels, &width, &height), 0);
	EXPECT_EQ(width, 1);
	EXPECT_EQ(height, 2);
	EXPECT_EQ(std::vector<unsigned char>(pixels, pixels + 8),
		(std::vector<unsigned char>{255, 0, 0, 255, 0, 0, 255, 255}));
}

TEST(CliClipboardDibTest, DecodesTopDownAndLegacyZeroAlpha)
{
	auto data = ClipboardDib(-2, 32);
	data[42] = 255;
	data[44] = 255;
	unsigned char *pixels NB_CLEANUP(ClipboardPixelsCleanup) = nullptr;
	int width = 0, height = 0;
	ASSERT_EQ(cli_clipboard_dib_decode(data.data(), data.size(), &pixels, &width, &height), 0);
	EXPECT_EQ(std::vector<unsigned char>(pixels, pixels + 8),
		(std::vector<unsigned char>{255, 0, 0, 255, 0, 0, 255, 255}));
}

TEST(CliClipboardDibTest, PreservesExplicitTransparentAlpha)
{
	auto data = ClipboardDib(-1, 32, 108);
	data[16] = 3;
	data[42] = 255;
	data[45] = 255;
	data[48] = 255;
	data[55] = 255;
	data[110] = 255;
	unsigned char *pixels NB_CLEANUP(ClipboardPixelsCleanup) = nullptr;
	int width = 0, height = 0;
	ASSERT_EQ(cli_clipboard_dib_decode(data.data(), data.size(), &pixels, &width, &height), 0);
	EXPECT_EQ(pixels[0], 255);
	EXPECT_EQ(pixels[3], 0);
}

TEST(CliClipboardDibTest, RejectsTruncatedAndOverlappingMasks)
{
	auto data = ClipboardDib(2, 32);
	unsigned char *pixels NB_CLEANUP(ClipboardPixelsCleanup) = nullptr;
	int width = 0, height = 0;
	EXPECT_EQ(cli_clipboard_dib_decode(data.data(), 43, &pixels, &width, &height),
		NB_ERR_FORMAT);
	data = ClipboardDib(1, 32, 108);
	data[16] = 3;
	data[40] = 255;
	data[44] = 255;
	data[48] = 255;
	EXPECT_EQ(cli_clipboard_dib_decode(data.data(), data.size(), &pixels, &width, &height),
		NB_ERR_FORMAT);
	EXPECT_EQ(pixels, nullptr);
}

TEST(CliClipboardDibTest, RejectsOversizedDimensionsAndPalette)
{
	auto data = ClipboardDib(1, 32);
	unsigned char *pixels NB_CLEANUP(ClipboardPixelsCleanup) = nullptr;
	int width = 0, height = 0;
	data[7] = 127;
	EXPECT_EQ(cli_clipboard_dib_decode(data.data(), data.size(), &pixels, &width, &height),
		NB_ERR_TOO_BIG);
	data = ClipboardDib(1, 32);
	data[33] = 1;
	EXPECT_EQ(cli_clipboard_dib_decode(data.data(), data.size(), &pixels, &width, &height),
		NB_ERR_FORMAT);
	EXPECT_EQ(pixels, nullptr);
}
