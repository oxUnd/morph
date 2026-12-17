#include <gtest/gtest.h>
#include <nb/err.h>

extern "C" {
#include "sapi/cli/application.h"
#include "sapi/cli/models/subagents.h"
#include "sapi/cli/models/transcript.h"
#include "sapi/cli/presentation/presenter.h"
#include "sapi/cli/presentation/presenter_state.h"
#include "sapi/cli/presentation/messages.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/presentation/subagents.h"
#include "cli_agents_browser_fixture.h"
#include <nothing/tui/input.h>
#include <nothing/tui/views/scroll_view.h>
#include "sapi/cli/presentation/transcript.h"
#include <nb/cleanup.h>
#include "cJSON.h"
#include <nb/utf8.h>
#include "terminal/text.h"
#include "sapi/cli/presentation/terminal_text.h"
}

#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <memory>
#include <sstream>
#include <string>

using SubagentThread =
	std::unique_ptr<cli_subagents_thread, decltype(&cli_subagents_thread_destroy)>;

TEST(CliAgentsBrowserTest, FiltersMapVisibleSelectionBackToTheSnapshot)
{
	agent_info agents[5]{};
	agents[0].status = AGENT_RUNNING;
	agents[1].status = AGENT_PENDING;
	agents[2].status = AGENT_COMPLETED;
	agents[3].status = AGENT_FAILED;
	agents[4].status = AGENT_CANCELLED;
	cli_agents_browser_data data{};
	data.agents = agents;
	data.count = 5;
	cli_agents_browser_state state NB_CLEANUP(cli_agents_browser_state_cleanup) = {};
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 0), 0);
	EXPECT_EQ(cli_agents_browser_selected(&state), 0u);
	for (int filter = CLI_AGENTS_BROWSER_RUNNING; filter < CLI_AGENTS_BROWSER_FILTER_COUNT; filter++) {
		state.filter = (cli_agents_browser_filter)filter;
		state.selected = 0;
		ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, SIZE_MAX), 0);
		EXPECT_EQ(cli_agents_browser_selected(&state), filter == CLI_AGENTS_BROWSER_INACTIVE
			? 0u : (size_t)filter);
	}

	state.filter = CLI_AGENTS_BROWSER_RUNNING;
	agents[0].status = AGENT_COMPLETED;
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 1), 0);
	EXPECT_EQ(cli_agents_browser_selected(&state), SIZE_MAX);
}

TEST(CliAgentsBrowserTest, RefreshKeepsTheSelectedAgentAcrossReorderAndFilterChanges)
{
	agent_info agents[3]{};
	strcpy(agents[0].id, "/a");
	strcpy(agents[1].id, "/b");
	strcpy(agents[2].id, "/c");
	agents[0].status = agents[2].status = AGENT_RUNNING;
	agents[1].status = AGENT_PENDING;
	cli_agents_browser_data data{};
	data.agents = agents;
	data.count = 3;
	cli_agents_browser_state state NB_CLEANUP(cli_agents_browser_state_cleanup) = {};
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 0), 0);
	state.filter = CLI_AGENTS_BROWSER_RUNNING;
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 3), 0);
	ASSERT_STREQ(agents[cli_agents_browser_selected(&state) - 1].id, "/c");

	std::swap(agents[0], agents[2]);
	data.root_running = 1;
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 1), 0);
	ASSERT_EQ(state.selected, 1u);
	ASSERT_EQ(cli_agents_browser_selected(&state), 1u);
	EXPECT_EQ(state.counts[CLI_AGENTS_BROWSER_ALL], 4u);
	EXPECT_EQ(state.counts[CLI_AGENTS_BROWSER_RUNNING], 3u);
	EXPECT_EQ(state.counts[CLI_AGENTS_BROWSER_INACTIVE], 0u);

	agents[0].status = AGENT_COMPLETED;
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 1), 0);
	EXPECT_EQ(cli_agents_browser_selected(&state), 3u);
	EXPECT_EQ(state.counts[CLI_AGENTS_BROWSER_COMPLETED], 1u);
}

TEST(CliAgentsBrowserTest, RowEllipsisPreservesWideGraphemesAtTheColumnEdge)
{
	agent_info agent{};
	strcpy(agent.id, "/a");
	agent.status = AGENT_RUNNING;
	std::string prompt = "中👩‍💻é12345";
	agent.description = prompt.data();
	cli_agents_browser_data data{};
	data.agents = &agent;
	data.count = 1;
	cli_agents_browser_state state NB_CLEANUP(cli_agents_browser_state_cleanup) = {};
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 1), 0);

	for (int width : {12, 13, 14}) {
		nb_buf output NB_CLEANUP(nb_buf_cleanup) = {};
		ASSERT_EQ(test_agents_browser_render(&output, &state, &data, width, 4, 0, nullptr), 0);
		std::string expected = width == 12 ? "中…" : width == 13 ? "中👩‍💻…" : "中👩‍💻é…";
		EXPECT_NE(std::string(nb_buf_cstr(&output)).find(expected), std::string::npos)
			<< nb_buf_cstr(&output);
	}
}

TEST(CliAgentsBrowserTest, ComponentBoundsAndSanitizesBothResponsiveLayouts)
{
	agent_info agent{};
	strcpy(agent.id, "/root/reader");
	agent.status = AGENT_RUNNING;
	std::string prompt = "TASK_SENTINEL\033[2J\n" + std::string(200, 'x');
	agent.description = prompt.data();
	cli_agents_browser_data data{};
	data.agents = &agent;
	data.count = 1;
	data.project = "/tmp/project";
	data.model = "test-model";
	for (int columns : {160, 120, 80, 60, 20, 12}) {
		for (int rows : {32, 24, 8, 4}) {
			for (int styled : {0, 1}) {
				cli_agents_browser_state state NB_CLEANUP(cli_agents_browser_state_cleanup) = {};
				ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 1), 0);
				nb_buf output NB_CLEANUP(nb_buf_cleanup) = {};
				ASSERT_EQ((nb_buf_init(&output),
					   nb_buf_reserve(&output, 128) ? 0 : NB_ERR_NOMEM),
					  0);
				ASSERT_EQ(test_agents_browser_render(&output, &state, &data,
					columns, rows, styled, nullptr), 0);
				char *plain NB_CLEANUP(nb_charp_cleanup) =
					morph_terminal_sanitize_dup(output.ptr, output.len,
								    MORPH_TERMINAL_TEXT_MULTILINE,
								    nullptr);
				ASSERT_NE(plain, nullptr);
				std::istringstream lines(plain);
				std::string line;
				int count = 0;
				while (std::getline(lines, line)) {
					EXPECT_LE(nb_utf8_width_cstr(line.c_str()),
						  static_cast<size_t>(columns));
					count++;
				}

				EXPECT_EQ(count, rows);
				EXPECT_EQ(std::string(output.ptr).find("\033[2J"),
					  std::string::npos);
				if (!styled) {
					const char *colors[] = {"38;5;", "38;2;", "48;5;", "48;2;"};
					std::string frame(output.ptr);
					for (const char *color : colors)
						EXPECT_EQ(frame.find(color), std::string::npos);
				} else {
					EXPECT_EQ(std::string(output.ptr).find("\033[44;"),
						  std::string::npos);
					EXPECT_EQ(std::string(output.ptr).find("\033[48;"),
						  std::string::npos);
					EXPECT_EQ(std::string(output.ptr).find("\033[7m"),
						  std::string::npos);
				}

				if (columns >= 100 && rows >= 24)
					EXPECT_NE(std::string(plain).find("Task details"), std::string::npos);
			}
		}
	}
}

TEST(CliAgentsBrowserTest, BatchedUpdatesRestoreTheOriginalHeadingAndHint)
{
	agent_info agent{};
	strcpy(agent.id, "/root/reader");
	cli_agents_browser_data data{};
	data.agents = &agent;
	data.count = 1;
	cli_agents_browser_state state NB_CLEANUP(cli_agents_browser_state_cleanup) = {};
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 0), 0);

	auto refresh = [](nt_view *view, cli_agents_browser_state *browser,
			  const cli_agents_browser_data *current, int styled) {
		cli_agents_browser_data empty = *current;
		empty.count = 0;
		browser->help = 1;
		int rc = cli_agents_browser_set_snapshot(browser, &empty, 0);
		if (!rc)
			rc = cli_agents_browser_sync(view, browser, &empty, styled);

		if (rc)
			return rc;

		browser->help = 0;
		rc = cli_agents_browser_set_snapshot(browser, current, 0);
		return rc ? rc : cli_agents_browser_sync(view, browser, current, styled);
	};

	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ(test_agents_browser_render(&output, &state, &data, 120, 12, 0, refresh), 0);
	char *plain NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		output.ptr, output.len, MORPH_TERMINAL_TEXT_MULTILINE, nullptr);
	ASSERT_NE(plain, nullptr);
	std::string screen(plain);
	EXPECT_NE(screen.find("Agents (1)"), std::string::npos);
	EXPECT_NE(screen.find("Tab filter · ? help"), std::string::npos);
}

TEST(CliAgentsBrowserTest, DetailScrollingKeepsItsHeadingAndTaskSelection)
{
	agent_info agent{};
	strcpy(agent.id, "/root/reader");
	agent.status = AGENT_RUNNING;
	std::string prompt;
	for (int i = 0; i < 40; i++)
		prompt += "A long assignment line\n";

	agent.description = prompt.data();
	cli_agents_browser_data data{};
	data.agents = &agent;
	data.count = 1;
	cli_agents_browser_state state NB_CLEANUP(cli_agents_browser_state_cleanup) = {};
	ASSERT_EQ(cli_agents_browser_set_snapshot(&state, &data, 1), 0);
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ((nb_buf_init(&output), nb_buf_reserve(&output, 128) ? 0 : NB_ERR_NOMEM), 0);
	auto scroll = [](nt_view *view, cli_agents_browser_state *, const cli_agents_browser_data *, int) {
		int rc = cli_agents_browser_focus(view, 1);
		if (rc)
			return rc;

		nt_view *viewport = nt_view_child(view, 6);
		rc = nt_scroll_view_handle_key(viewport, NT_KEY_PAGE_DOWN);
		EXPECT_GT(nt_scroll_view_offset(viewport), 0);
		return rc < 0 ? rc : 0;
	};
	ASSERT_EQ(test_agents_browser_render(&output, &state, &data, 120, 12, 0, scroll), 0);
	EXPECT_EQ(cli_agents_browser_selected(&state), 1u);
	EXPECT_NE(std::string(output.ptr).find("Task details"), std::string::npos);
	EXPECT_NE(std::string(output.ptr).find("scroll details"), std::string::npos);
}

static SubagentThread make_thread(const char *id)
{
	cli_subagents_thread *thread = nullptr;
	EXPECT_EQ(cli_subagents_thread_create(id, &thread), 0);
	return SubagentThread(thread, cli_subagents_thread_destroy);
}

TEST(CliSubagentsTest, ThreadReplayKeepsContentToolAndFollowupChronology)
{
	auto thread = make_thread("/root/worker");
	ASSERT_NE(thread, nullptr);
	const char *events[] = {
		R"({
  "type": "react",
  "name": "react.turn.begin",
  "data": {
    "agent_id": "/root/worker",
    "text": "FIRST_USER",
    "agent_event_sequence": 1
  }
})",
		R"({
  "type": "react",
  "name": "react.content.delta",
  "data": {
    "agent_id": "/root/worker",
    "text": "BEFORE_TOOL",
    "agent_event_sequence": 2
  }
})",
		R"({
  "type": "tool",
  "name": "tool.call",
  "data": {
    "agent_id": "/root/worker",
    "tool": "file_read",
    "tool_call_id": "same",
    "args": {
      "file_path": "FIRST_FILE"
    },
    "agent_event_sequence": 3
  }
})",
		R"({
  "type": "tool",
  "name": "tool.result",
  "data": {
    "agent_id": "/root/worker",
    "tool": "file_read",
    "tool_call_id": "same",
    "result": "first result",
    "agent_event_sequence": 4
  }
})",
		R"({
  "type": "react",
  "name": "react.content.delta",
  "data": {
    "agent_id": "/root/worker",
    "text": "AFTER_TOOL",
    "agent_event_sequence": 5
  }
})",
		R"({
  "type": "react",
  "name": "react.turn.begin",
  "data": {
    "agent_id": "/root/worker",
    "text": "FOLLOWUP_USER",
    "agent_event_sequence": 6
  }
})",
		R"({
  "type": "tool",
  "name": "tool.call",
  "data": {
    "agent_id": "/root/worker",
    "tool": "file_read",
    "tool_call_id": "same",
    "args": {
      "file_path": "SECOND_FILE"
    },
    "agent_event_sequence": 7
  }
})",
	};
	for (const char *event : events)
		ASSERT_EQ(cli_subagents_thread_replay(thread.get(), event), 0);

	struct cli_application ctx{};
	ctx.output.color_disabled = 1;
	nb_buf document NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ((nb_buf_init(&document), nb_buf_reserve(&document, 1024) ? 0 : NB_ERR_NOMEM), 0);
	ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &document, 80, 0), 0);
	std::string text = nb_buf_cstr(&document);
	EXPECT_LT(text.find("FIRST_USER"), text.find("BEFORE_TOOL"));
	EXPECT_LT(text.find("BEFORE_TOOL"), text.find("FIRST_FILE"));
	EXPECT_LT(text.find("FIRST_FILE"), text.find("AFTER_TOOL"));
	EXPECT_LT(text.find("AFTER_TOOL"), text.find("FOLLOWUP_USER"));
	EXPECT_LT(text.find("FOLLOWUP_USER"), text.find("SECOND_FILE"));
	EXPECT_EQ(thread->transcript->tools.len, 2u);
}

TEST(CliSubagentsTest, ReplayFrontierDropsQueuedDuplicatesAndOtherThreads)
{
	auto thread = make_thread("/root/a");
	ASSERT_NE(thread, nullptr);
	ASSERT_EQ(cli_subagents_thread_replay(thread.get(),
					      R"({
  "type": "react",
  "name": "react.content.delta",
  "data": {
    "agent_id": "/root/a",
    "text": "甲乙",
    "agent_event_sequence": 20
  }
})"),
		  0);
	ASSERT_EQ(cli_subagents_thread_replay(thread.get(),
					      R"({
  "type": "react",
  "name": "react.content.delta",
  "data": {
    "agent_id": "/root/a",
    "text": "duplicate",
    "agent_event_sequence": 20
  }
})"),
		  0);
	ASSERT_EQ(cli_subagents_thread_replay(thread.get(),
					      R"({
  "type": "react",
  "name": "react.content.delta",
  "data": {
    "agent_id": "/root/b",
    "text": "foreign",
    "agent_event_sequence": 21
  }
})"),
		  0);
	ASSERT_EQ(cli_subagents_thread_replay(thread.get(),
					      R"({
  "type": "react",
  "name": "react.content.delta",
  "data": {
    "agent_id": "/root/a",
    "text": "丙",
    "agent_event_sequence": 21
  }
})"),
		  0);
	ASSERT_EQ(thread->segments.len, 1u);
	auto *segment = static_cast<cli_subagents_segment *>(nb_vec_at(&thread->segments, 0));
	EXPECT_STREQ(nb_buf_cstr(&segment->text), "甲乙丙");
	EXPECT_EQ(thread->sequence, 21);
}

TEST(CliSubagentsTest, ClosedViewerCannotPollutePrimaryTranscriptWithScopedCallbacks)
{
	struct cli_application ctx{};
	ctx.presentation_mode = CLI_PRESENT_INTERACTIVE;
	ctx.presentation_ready = 1;
	ASSERT_EQ(cli_transcript_model_create(&ctx.transcript), 0);
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(R"({
		"agent_id":"/root/child","agent_event_sequence":1,"tool":"file_read",
		"tool_call_id":"same","args":{"file_path":"foreign"}})");
	struct morph_event event{};
	event.type = MORPH_EVENT_TOOL;
	event.name = "tool.call";
	event.data = data;
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_presentation_event(&ctx, &event), 0);
	std::string output = testing::internal::GetCapturedStdout();
	EXPECT_TRUE(output.empty());
	EXPECT_EQ(ctx.transcript->tools.len, 0u);
	cli_transcript_model_destroy(ctx.transcript);
}

TEST(CliSubagentsTest, LargeMessagesRetainCompleteUtf8Tail)
{
	auto thread = make_thread("/root/worker");
	std::string text(20000, 'x');
	text += "\n尾部_SENTINEL";
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON_AddStringToObject(data, "agent_id", "/root/worker");
	cJSON_AddNumberToObject(data, "agent_event_sequence", 1);
	cJSON_AddStringToObject(data, "text", text.c_str());
	struct morph_event event{};
	event.type = MORPH_EVENT_REACT;
	event.name = "react.content.delta";
	event.data = data;
	ASSERT_EQ(cli_subagents_thread_event(thread.get(), &event), 0);
	struct cli_application ctx{};
	ctx.output.color_disabled = 1;
	for (int columns : {120, 80, 60}) {
		nb_buf document NB_CLEANUP(nb_buf_cleanup) = {};
		ASSERT_EQ((nb_buf_init(&document),
			   nb_buf_reserve(&document, 1024) ? 0 : NB_ERR_NOMEM),
			  0);
		ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &document, columns, 0), 0);
		EXPECT_NE(strstr(nb_buf_cstr(&document), "尾部_SENTINEL"), nullptr);
	}
}

TEST(CliSubagentsTest, NonstreamedCommentsAndFinalOnlyResponsesRemainVisible)
{
	auto thread = make_thread("/root/worker");
	const char *events[] = {
		R"({"type":"react","name":"react.content.end","data":{
		"agent_id":"/root/worker","text":"Nonstreamed comment"}})",
		R"({"type":"tool","name":"tool.call","data":{
		"agent_id":"/root/worker","tool":"file_read","args":{"file_path":"test"}}})",
		R"({"type":"react","name":"react.final","data":{
		"agent_id":"/root/worker","text":"Final-only response"}})",
	};
	for (const char *event : events)
		ASSERT_EQ(cli_subagents_thread_replay(thread.get(), event), 0);

	ASSERT_EQ(thread->segments.len, 3u);
	auto *first = static_cast<cli_subagents_segment *>(nb_vec_at(&thread->segments, 0));
	auto *last = static_cast<cli_subagents_segment *>(nb_vec_at(&thread->segments, 2));
	EXPECT_STREQ(nb_buf_cstr(&first->text), "Nonstreamed comment");
	EXPECT_STREQ(nb_buf_cstr(&last->text), "Final-only response");
}

class SubagentsColumns
{
      public:
	SubagentsColumns()
	{
		const char *value = std::getenv("COLUMNS");
		had_value = value != nullptr;
		previous = value ? value : "";
		setenv("COLUMNS", "80", 1);
	}
	~SubagentsColumns()
	{
		if (had_value)
			setenv("COLUMNS", previous.c_str(), 1);
		else
			unsetenv("COLUMNS");
	}

      private:
	bool had_value = false;
	std::string previous;
};

static int subagents_text_event(struct cli_subagents_thread *thread, const char *name,
				const char *text)
{
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!data || !cJSON_AddStringToObject(data, "agent_id", thread->id) ||
	    !cJSON_AddStringToObject(data, "text", text))
		return NB_ERR_NOMEM;

	struct morph_event event{};
	event.name = name;
	event.type = MORPH_EVENT_REACT;
	event.data = data;
	return cli_subagents_thread_event(thread, &event);
}

static std::string subagents_plain(const nb_buf &document)
{
	char *plain NB_CLEANUP(nb_charp_cleanup) =
		cli_terminal_text_strip_ansi_dup(nb_buf_cstr(&document), document.len, nullptr);
	return plain ? plain : "";
}

static void subagents_expect_sgr_rows(const nb_buf &document, int columns,
				      bool full_background = false)
{
	std::string text = nb_buf_cstr(&document);
	EXPECT_EQ(nb_utf8_validate(nb_str_from_cstr(text.c_str()), NULL), NB_UTF8_OK);
	for (size_t offset = 0; offset < text.size(); offset++) {
		if (text[offset] != '\033')
			continue;

		ASSERT_LT(offset + 1, text.size());
		ASSERT_EQ(text[++offset], '[');
		while (++offset < text.size() && ((text[offset] >= '0' && text[offset] <= '9') ||
						  text[offset] == ';' || text[offset] == ':')) {}

		ASSERT_LT(offset, text.size());
		ASSERT_EQ(text[offset], 'm');
	}

	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line)) {
		EXPECT_LE(cli_terminal_text_width(line.c_str()),
			  static_cast<size_t>(full_background ? columns : columns - 1));
		if (!line.empty()) {
			EXPECT_EQ(line.find("\033[0m"), 0u);
			ASSERT_GE(line.size(), 4u);
			EXPECT_EQ(line.substr(line.size() - 4), "\033[0m");
		}
	}
}

TEST(CliSubagentsTest, UserBlocksMatchThePrimaryFeedWithoutCaptureOrCursorControls)
{
	SubagentsColumns columns;
	auto thread = make_thread("/root/worker");
	const char *text = "Review 中文🙂\nsecond line\033[31m RAW_COLOR\033[0m\033[2J";
	ASSERT_EQ(subagents_text_event(thread.get(), "react.turn.begin", text), 0);
	struct cli_application ctx{};
	ctx.composer.ultra = 1;
	testing::internal::CaptureStdout();
	cli_presentation_user_input(&ctx, text);
	std::string primary = testing::internal::GetCapturedStdout();
	nb_buf document NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ((nb_buf_init(&document), nb_buf_reserve(&document, 256) ? 0 : NB_ERR_NOMEM), 0);
	ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &document, 80, 0), 0);
	EXPECT_EQ(primary, nb_buf_cstr(&document));
	EXPECT_NE(primary.find("\033[48;5;237m"), std::string::npos);
	EXPECT_NE(primary.find("» "), std::string::npos);
	EXPECT_EQ(primary.find("\033[31m"), std::string::npos);
	EXPECT_EQ(primary.find("\033[K"), std::string::npos);
	EXPECT_EQ(primary.find("\033[2J"), std::string::npos);
	subagents_expect_sgr_rows(document, 80, true);
}

TEST(CliSubagentsTest, PlanUpdatesUseTheSameWidgetAndBoundaryAsThePrimaryFeed)
{
	struct cli_subagents_thread *owner = nullptr;
	ASSERT_EQ(cli_subagents_thread_create("/root/reader", &owner), 0);
	SubagentThread thread(owner, cli_subagents_thread_destroy);
	ASSERT_EQ(subagents_text_event(thread.get(), "react.content.end", "BEFORE_PLAN"), 0);
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(
		R"({"agent_id":"/root/reader","plans":[{"steps":[
		{"description":"Inspect parser","status":"in_progress"}]}]})");
	ASSERT_NE(data, nullptr);
	struct morph_event event{};
	event.name = "plan.updated";
	event.type = MORPH_EVENT_BACKGROUND;
	event.data = data;
	ASSERT_EQ(cli_subagents_thread_event(thread.get(), &event), 0);
	ASSERT_EQ(subagents_text_event(thread.get(), "react.content.end", "AFTER_PLAN"), 0);
	struct cli_application ctx{};
	cli_output_set_color_enabled(&ctx, 0);
	for (int columns : {120, 80, 60}) {
		nb_buf out NB_CLEANUP(nb_buf_cleanup) = {};
		ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &out, columns, 0), 0);
		std::string text = subagents_plain(out);
		EXPECT_NE(text.find("BEFORE_PLAN\n\n◉ Plan · 0/1 completed\n└ ◉ Inspect parser\n\n"),
			std::string::npos);
		EXPECT_NE(text.find("AFTER_PLAN"), std::string::npos);
	}
}

TEST(CliSubagentsTest, AssistantMarkdownUsesFeedStylesAndKeepsRootStreamsUntouched)
{
	auto thread = make_thread("/root/worker");
	ASSERT_EQ(subagents_text_event(
			  thread.get(), "react.content.delta",
			  "# Review heading\n\n**Strong answer**\n\n- First item\n- Second item\n\n"
			  "```c\nint answer = 42;\nreturn answer;\n```\n\n"
			  "[link](https://example.test)\033]52;c;PAYLOAD\a\033[2J"),
		  0);
	struct cli_application ctx{};
	struct cli_presenter_state presenter{};
	ctx.presenter = &presenter;
	ctx.output.trailing_newlines = 1;
	ctx.output.command_result_pending = 1;
	ctx.output.capture_styled = 1;
	ctx.output.capture_history = 1;
	presenter.markdown_stream_kind = 123;
	presenter.markdown_stream_visible = 1;
	presenter.reasoning_stream_offset = 7;
	ASSERT_EQ((nb_buf_init(&presenter.markdown_stream_text),
		   nb_buf_reserve(&presenter.markdown_stream_text, 32) ? 0 : NB_ERR_NOMEM),
		  0);
	ASSERT_EQ((nb_buf_append_cstr(&presenter.markdown_stream_text, "ROOT_STREAM")
			   ? 0
			   : NB_ERR_NOMEM),
		  0);
	nb_buf captured NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ((nb_buf_init(&captured), nb_buf_reserve(&captured, 32) ? 0 : NB_ERR_NOMEM), 0);
	ASSERT_EQ((nb_buf_append_cstr(&captured, "ROOT_CAPTURE") ? 0 : NB_ERR_NOMEM), 0);
	ctx.output.capture = &captured;
	nb_buf document NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ((nb_buf_init(&document), nb_buf_reserve(&document, 256) ? 0 : NB_ERR_NOMEM), 0);
	testing::internal::CaptureStdout();
	int rc = cli_subagents_transcript(&ctx, thread.get(), &document, 60, 0);
	std::string leaked = testing::internal::GetCapturedStdout();
	ASSERT_EQ(rc, 0);
	EXPECT_TRUE(leaked.empty());
	std::string plain = subagents_plain(document);
	EXPECT_NE(plain.find("● "), std::string::npos);
	EXPECT_NE(plain.find("Review heading"), std::string::npos);
	EXPECT_NE(plain.find("Strong answer"), std::string::npos);
	EXPECT_NE(plain.find("First item"), std::string::npos);
	EXPECT_NE(plain.find("int answer = 42;"), std::string::npos);
	EXPECT_EQ(plain.find("**"), std::string::npos);
	EXPECT_EQ(plain.find("```"), std::string::npos);
	EXPECT_EQ(plain.find("PAYLOAD"), std::string::npos);
	EXPECT_EQ(plain.find("Assistant\n"), std::string::npos);
	EXPECT_NE(strstr(nb_buf_cstr(&document), "\033[1m"), nullptr);
	EXPECT_NE(strstr(nb_buf_cstr(&document), "\033[38;"), nullptr);
	subagents_expect_sgr_rows(document, 60);
	EXPECT_EQ(ctx.output.capture, &captured);
	EXPECT_EQ(ctx.output.capture_styled, 1);
	EXPECT_EQ(ctx.output.capture_history, 1);
	EXPECT_EQ(ctx.output.trailing_newlines, 1);
	EXPECT_EQ(ctx.output.command_result_pending, 1);
	EXPECT_STREQ(nb_buf_cstr(&captured), "ROOT_CAPTURE");
	EXPECT_EQ(presenter.markdown_stream_kind, 123);
	EXPECT_EQ(presenter.markdown_stream_visible, 1);
	EXPECT_EQ(presenter.reasoning_stream_offset, 7u);
	EXPECT_STREQ(nb_buf_cstr(&presenter.markdown_stream_text), "ROOT_STREAM");
	nb_buf_cleanup(&presenter.markdown_stream_text);
}

TEST(CliSubagentsTest, CompactToolsReuseTheFeedAndDetailsRetainFullArgumentsAndResults)
{
	SubagentsColumns columns;
	auto thread = make_thread("/root/worker");
	ASSERT_EQ(cli_subagents_thread_replay(thread.get(), R"({"type":"tool","name":"tool.call",
		"data":{"agent_id":"/root/worker","tool":"file_read","tool_call_id":"read",
		"args":{"file_path":"src/example.c","hidden":"RAW_ARGUMENT_SENTINEL"}}})"),
		  0);
	ASSERT_EQ(cli_subagents_thread_replay(thread.get(), R"({"type":"tool","name":"tool.result",
		"data":{"agent_id":"/root/worker","tool":"file_read","tool_call_id":"read",
		"result":"{\"ok\":true,\"data\":{\"content\":\"FIRST_LINE\\nSECOND_LINE\\nTHIRD_LINE\\nRESULT_TAIL\"}}"}})"),
		  0);
	struct cli_application ctx{};
	nb_buf compact NB_CLEANUP(nb_buf_cleanup) = {};
	nb_buf details NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ((nb_buf_init(&compact), nb_buf_reserve(&compact, 256) ? 0 : NB_ERR_NOMEM), 0);
	ASSERT_EQ((nb_buf_init(&details), nb_buf_reserve(&details, 256) ? 0 : NB_ERR_NOMEM), 0);
	ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &compact, 80, 0), 0);
	auto *tool =
		static_cast<const cli_transcript_tool *>(nb_vec_at(&thread->transcript->tools, 0));
	ASSERT_NE(tool, nullptr);
	testing::internal::CaptureStdout();
	cli_transcript_render_tool(&ctx, tool, 1);
	std::string primary = testing::internal::GetCapturedStdout();
	EXPECT_EQ(primary, nb_buf_cstr(&compact));
	std::string plain = subagents_plain(compact);
	EXPECT_NE(plain.find("src/example.c"), std::string::npos);
	EXPECT_NE(plain.find("FIRST_LINE"), std::string::npos);
	EXPECT_EQ(plain.find("RAW_ARGUMENT_SENTINEL"), std::string::npos);
	EXPECT_EQ(plain.find("RESULT_TAIL"), std::string::npos);
	EXPECT_EQ(plain.find("\"content\""), std::string::npos);
	ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &details, 80, 1), 0);
	plain = subagents_plain(details);
	EXPECT_NE(plain.find("RAW_ARGUMENT_SENTINEL"), std::string::npos);
	EXPECT_NE(plain.find("RESULT_TAIL"), std::string::npos);
	subagents_expect_sgr_rows(details, 80);
}

TEST(CliSubagentsTest, ReasoningIsQuietByDefaultAndFullyScrollableInDetailsWithoutColor)
{
	auto thread = make_thread("/root/worker");
	std::string reasoning = "Check dependencies first.\n";
	for (int i = 0; i < 4000; i++)
		reasoning += "中文🙂";

	reasoning += "\nREASONING_TAIL";
	ASSERT_EQ(subagents_text_event(thread.get(), "react.reasoning.delta", reasoning.c_str()),
		  0);
	struct cli_application ctx{};
	ctx.output.color_disabled = 1;
	for (int width : {120, 80, 60}) {
		nb_buf compact NB_CLEANUP(nb_buf_cleanup) = {};
		nb_buf details NB_CLEANUP(nb_buf_cleanup) = {};
		ASSERT_EQ((nb_buf_init(&compact), nb_buf_reserve(&compact, 256) ? 0 : NB_ERR_NOMEM),
			  0);
		ASSERT_EQ(
			(nb_buf_init(&details), nb_buf_reserve(&details, 1024) ? 0 : NB_ERR_NOMEM),
			0);
		ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &compact, width, 0), 0);
		EXPECT_NE(strstr(compact.ptr, "Check dependencies first."), nullptr);
		EXPECT_EQ(strstr(compact.ptr, "REASONING_TAIL"), nullptr);
		EXPECT_EQ(strstr(compact.ptr, "Reasoning\n"), nullptr);
		ASSERT_EQ(cli_subagents_transcript(&ctx, thread.get(), &details, width, 1), 0);
		EXPECT_NE(strstr(details.ptr, "REASONING_TAIL"), nullptr);
		EXPECT_EQ(strchr(details.ptr, '\033'), nullptr);
		EXPECT_EQ(nb_utf8_validate(nb_str_from_cstr(details.ptr), NULL), NB_UTF8_OK);
		size_t emoji_count = 0;
		std::string full = details.ptr;
		for (size_t offset = 0; (offset = full.find("🙂", offset)) != std::string::npos;
		     offset += strlen("🙂"))
			emoji_count++;

		EXPECT_EQ(emoji_count, 4000u);
	}
}

TEST(CliSubagentsTest, InterruptionTargetsOnlyTheDisplayedChildTurn)
{
	auto thread = make_thread("/root/worker");
	ASSERT_NE(thread, nullptr);
	const auto replay = [&](const char *name, const char *turn, int sequence) {
		const std::string json =
			std::string("{\"name\":\"") + name + "\",\"turn_id\":\"" + turn +
			"\",\"data\":{\"agent_id\":\"/root/worker\",\"agent_event_sequence\":" +
			std::to_string(sequence) + "}}";
		return cli_subagents_thread_replay(thread.get(), json.c_str());
	};
	ASSERT_EQ(replay("react.turn.begin", "first", 1), NB_OK);
	EXPECT_STREQ(thread->turn_id, "first");
	ASSERT_EQ(replay("react.turn.begin", "followup", 3), NB_OK);
	ASSERT_EQ(replay("react.turn.end", "first", 2), NB_OK);
	EXPECT_STREQ(thread->turn_id, "followup");
	ASSERT_EQ(replay("react.turn.end", "followup", 4), NB_OK);
	EXPECT_STREQ(thread->turn_id, "");
	ASSERT_EQ(replay("react.turn.begin", "", 5), NB_OK);
	EXPECT_STREQ(thread->turn_id, "");
}
