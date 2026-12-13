#include "runtime_test_support.hpp"

extern "C" {
#include "sapi/cli/application.h"
#include "sapi/cli/components/selector.h"
#include "sapi/cli/models/composer.h"
#include "sapi/cli/pages/chat.h"
#include "sapi/cli/pages/model.h"
#include "sapi/cli/pages/memory.h"
#include "sapi/cli/pages/permissions.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/services/command_job.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/services/memory.h"
#include "runtime/client_internal.h"
#include "runtime/runtime_internal.h"
#include "persistence/orm/test_fixture.h"
#include <nb/utf8.h>
#include <nb/time.h>
#include <nothing/tui/canvas.h>
#include <nothing/tui/capabilities.h>
#include <nothing/tui/controls/list_view.h>
#include <nothing/tui/controls/text_field.h>
#include <nothing/tui/terminal/text.h>
#include <nothing/tui/window.h>
}

#include <cstdio>
#include <atomic>
#include <memory>
#include <vector>

class CliSelectorTest : public RuntimeFacadeTest
{
      protected:
	cli_application ctx{};
	cli_command_job job{};
	FILE *input = nullptr;
	FILE *output = nullptr;
	size_t applied = SIZE_MAX;

	static void Apply(cli_application *app, size_t selected)
	{
		*static_cast<size_t *>(app->event_user_data) = selected;
	}

	void SetUp() override
	{
		RuntimeFacadeTest::SetUp();
		Open();
		ctx.runtime = instance;
		ctx.running = 1;
		ctx.event_user_data = &applied;
		ASSERT_EQ(cli_composer_model_init(&ctx.composer), 0);
		ASSERT_EQ(cli_command_job_init(&job), 0);
		ASSERT_EQ(
			cli_event_queue_init(&ctx, [](cli_application *,
						      const cli_event_queue_item *) { return 0; }),
			0);
		ctx.input_job = &job;
		input = tmpfile();
		output = tmpfile();
		ASSERT_NE(input, nullptr);
		ASSERT_NE(output, nullptr);
		nt_application_options options{};
		options.input = input;
		options.output = output;
		options.external_signals = 1;
		ASSERT_EQ(nt_application_init(&ctx.base, &options), 0);
		ASSERT_EQ(cli_chat_present(&ctx), 0);
		ASSERT_EQ(nt_application_step(&ctx.base, 0), 0);
	}

	void TearDown() override
	{
		if (cli_chat_panel_active(&ctx))
			cli_chat_panel_close(&ctx, NB_ERR_CANCELLED);

		nt_application_deinit(&ctx.base);
		EXPECT_EQ(ctx.chat, nullptr);
		ctx.input_job = nullptr;
		cli_command_job_cleanup(&job);
		cli_composer_model_cleanup(&ctx.composer);
		cli_event_queue_cleanup(&ctx);
		if (input)
			fclose(input);

		if (output)
			fclose(output);

		RuntimeFacadeTest::TearDown();
	}

	nt_view *List()
	{
		return nt_window_focused_view(nt_application_window(&ctx.base));
	}

	std::string Frame(int width)
	{
		nt_surface *surface = nullptr;
		nb_buf rows{};
		auto *root = nt_window_root_view(nt_application_window(&ctx.base));
		EXPECT_EQ(nt_surface_create(&surface), 0);
		nt_terminal_capabilities caps{};
		caps.color_profile = NT_COLOR_PROFILE_256;
		nt_surface_set_capabilities(surface, &caps);
		EXPECT_EQ(nt_surface_resize(surface, width, 32), 0);
		EXPECT_EQ(nt_view_render(root, surface), 0);
		EXPECT_EQ(nt_surface_rows(surface, &rows), 0);
		std::string result(nb_buf_cstr(&rows), rows.len);
		nt_surface_destroy(surface);
		nb_buf_destroy(&rows);
		return result;
	}

	static std::string Plain(const std::string &s)
	{
		std::string out(s.size() + 1, '\0');
		out.resize(nt_terminal_strip_ansi(out.data(), s.data(), s.size()));
		return out;
	}
};

TEST_F(CliSelectorTest, PendingRootReleasesBorrowOnShutdownBeforeItsFirstFrame)
{
	ASSERT_TRUE(cli_chat_active(&ctx));
	nt_application_deinit(&ctx.base);
	ASSERT_EQ(ctx.chat, nullptr);

	auto options = cli_chat_options();
	options.input = input;
	options.output = output;
	ASSERT_EQ(nt_application_init(&ctx.base, &options), 0);
	ASSERT_EQ(cli_chat_present(&ctx), 0);
	EXPECT_NE(ctx.chat, nullptr);
	EXPECT_FALSE(cli_chat_active(&ctx));
	nt_application_deinit(&ctx.base);
	EXPECT_EQ(ctx.chat, nullptr);
	EXPECT_EQ(cli_chat_present(&ctx), NB_ERR_INVAL);
	EXPECT_EQ(ctx.chat, nullptr);
}

TEST_F(CliSelectorTest, ControllerRetiresInlinePanelOnceOnShutdown)
{
	struct Completion {
		cli_application *app;
		int calls;
		int result;
	} completion{};

	const auto build = [](nt_builder *builder, nt_view *parent, void *) {
		return nt_list_view_add(builder, parent, nullptr, 0, 0, nullptr);
	};
	const auto complete = [](cli_application *app, void *data, int result) {
		auto *observed = static_cast<Completion *>(data);
		observed->app = app;
		observed->calls++;
		observed->result = result;
		EXPECT_FALSE(cli_chat_active(app));
	};
	ASSERT_EQ(cli_chat_panel_mount(&ctx, build, &completion, complete), 0);
	nt_application_deinit(&ctx.base);
	EXPECT_EQ(completion.app, &ctx);
	EXPECT_EQ(completion.calls, 1);
	EXPECT_EQ(completion.result, NB_ERR_CANCELLED);
	EXPECT_EQ(ctx.chat, nullptr);
}

TEST_F(CliSelectorTest, FocusFailureRetiresPanelAfterItsInputCallbackReturns)
{
	struct Observation {
		int result = 0;
		int calls = 0;
		bool returned = false;
		bool released = false;
	} observed;

	const auto build = [](nt_builder *builder, nt_view *parent, void *data) {
		auto *list = nt_list_view_add(builder, parent, nullptr, 0, 0, nullptr);
		nt_view_listener_options listener{};
		listener.data = data;
		listener.callback = [](void *payload, const nt_view_event *event) {
			auto &state = *static_cast<Observation *>(payload);
			auto *app = cli_application_from_view(event->current);
			EXPECT_EQ(cli_chat_panel_close(app, 0), NB_ERR_STATE);
			EXPECT_FALSE(cli_chat_panel_active(app));
			EXPECT_FALSE(state.released);
			EXPECT_EQ(state.calls, 0);
			state.returned = true;
			return 1;
		};
		listener.release = [](void *payload) {
			auto &state = *static_cast<Observation *>(payload);
			EXPECT_TRUE(state.returned);
			EXPECT_EQ(state.calls, 0);
			state.released = true;
		};
		EXPECT_NE(nt_view_on_full(list, NT_VIEW_EVENT_ACTIVATE, &listener), 0u);
		return list;
	};
	const auto complete = [](cli_application *, void *data, int result) {
		auto &state = *static_cast<Observation *>(data);
		EXPECT_TRUE(state.released);
		state.calls++;
		state.result = result;
	};
	auto *editor = List();
	ASSERT_NE(editor, nullptr);
	ASSERT_EQ(cli_chat_panel_mount(&ctx, build, &observed, complete), 0);
	ASSERT_EQ(nt_view_set_enabled(editor, 0), 0);
	ASSERT_GT(nt_view_emit(List(), NT_VIEW_EVENT_ACTIVATE, 0, nullptr), 0);
	EXPECT_EQ(observed.calls, 1);
	EXPECT_EQ(observed.result, NB_ERR_STATE);
	EXPECT_EQ(cli_chat_panel_close(&ctx, 0), 0);
}

TEST_F(CliSelectorTest, NavigationChangesDescriptionAndAppliesOnlyOnActivation)
{
	const cli_selector_choice choices[] = {{"First", "First description"},
					       {"Second", "New description"}};
	char subtitle[] = "Subtitle", detail[] = "Detail";
	ASSERT_EQ(cli_selector_show(&ctx, "Pick one", subtitle, detail, choices, 2, 0, Apply), 0);
	subtitle[0] = detail[0] = 'X';
	std::string first = Plain(Frame(72));
	EXPECT_NE(first.find("Subtitle"), std::string::npos);
	EXPECT_NE(first.find("Detail"), std::string::npos);
	EXPECT_NE(first.find("> 1. First (current)"), std::string::npos);
	EXPECT_NE(first.find("First description"), std::string::npos);
	ASSERT_NE(List(), nullptr);
	ASSERT_EQ(nt_list_view_select(List(), 1), 0);
	std::string next = Plain(Frame(72));
	EXPECT_NE(next.find("> 2. Second"), std::string::npos);
	EXPECT_NE(next.find("New description"), std::string::npos);
	EXPECT_EQ(next.find("First description"), std::string::npos);
	EXPECT_EQ(applied, SIZE_MAX);
	EXPECT_GE(nt_view_emit(List(), NT_VIEW_EVENT_ACTIVATE, 1, nullptr), 0);
	EXPECT_EQ(applied, 1u);
	EXPECT_FALSE(cli_chat_panel_active(&ctx));
}

TEST_F(CliSelectorTest, ClipsUnicodeAndRemovesControlSequences)
{
	const cli_selector_choice choices[] = {{"中文🙂abc\033]0;ROW_INJECTION\a", "details"}};
	ASSERT_EQ(cli_selector_show(&ctx, "Pick", "safe\033]0;UNTRUSTED_TITLE\a text", nullptr,
				    choices, 1, -1, Apply),
		  0);
	const std::string wide = Frame(48);
	EXPECT_NE(Plain(wide).find("safe text"), std::string::npos);
	EXPECT_EQ(wide.find("UNTRUSTED_TITLE"), std::string::npos);
	EXPECT_EQ(wide.find("ROW_INJECTION"), std::string::npos);
	EXPECT_NE(wide.find("48;5;4"), std::string::npos);
	const std::string narrow = Plain(Frame(8));
	EXPECT_EQ(nb_utf8_validate(nb_str_from_cstr(narrow.c_str()), nullptr), NB_UTF8_OK);
	EXPECT_NE(narrow.find("> 1. 中"), std::string::npos);
	EXPECT_EQ(narrow.find("中文🙂abc"), std::string::npos);
}

TEST_F(CliSelectorTest, DynamicCatalogOwnsLabelsAndReleasesCallbackDataExactlyOnce)
{
	struct Payload {
		size_t *selected;
		int *released;
	};
	int released = 0;
	for (bool confirm : {false, true}) {
		std::vector<std::string> labels, descriptions;
		std::vector<cli_selector_choice> choices;
		for (int index = 0; index < 35; index++) {
			labels.push_back("Configured option " + std::to_string(index));
			descriptions.push_back("Provider details " + std::to_string(index));
		}

		for (size_t index = 0; index < labels.size(); index++)
			choices.push_back({labels[index].c_str(), descriptions[index].c_str()});

		char title[] = "Dynamic catalog";
		cli_selector_options options{};
		options.title = title;
		options.choices = choices.data();
		options.count = choices.size();
		options.current = 1;
		options.data = new Payload{&applied, &released};
		options.apply = [](cli_application *, size_t selected, void *data) {
			*static_cast<Payload *>(data)->selected = selected;
		};
		options.release = [](void *data) {
			auto *payload = static_cast<Payload *>(data);
			++*payload->released;
			delete payload;
		};
		ASSERT_EQ(cli_selector_show_options(&ctx, &options), NB_OK);
		labels.clear();
		descriptions.clear();
		choices.clear();
		title[0] = 'X';
		ASSERT_EQ(nt_list_view_select(List(), 34), NB_OK);
		for (int width : {120, 80, 60}) {
			std::string frame = Plain(Frame(width));
			EXPECT_NE(frame.find("Dynamic catalog"), std::string::npos);
			EXPECT_NE(frame.find("Configured option 34"), std::string::npos);
			EXPECT_NE(frame.find("Provider details 34"), std::string::npos);
		}

		if (confirm)
			ASSERT_GE(nt_view_emit(List(), NT_VIEW_EVENT_ACTIVATE, 34, nullptr), 0);
		else
			ASSERT_GE(cli_chat_panel_close(&ctx, NB_ERR_CANCELLED), NB_OK);

		EXPECT_EQ(applied, confirm ? 34u : SIZE_MAX);
		EXPECT_EQ(released, confirm ? 2 : 1);
	}
}

TEST_F(CliSelectorTest, ImmediateSelectionWaitsForQueryWithoutBlockingTheOwner)
{
	nt_application_deinit(&ctx.base);
	auto options = cli_chat_options();
	options.input = input;
	options.output = output;
	ASSERT_EQ(nt_application_init(&ctx.base, &options), NB_OK);
	ASSERT_EQ(cli_chat_present(&ctx), NB_OK);
	ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);

	struct Work {
		std::atomic<bool> release{false};
		std::atomic<bool> applied{false};
		nb_thread_id owner;
		bool ran_on_owner = true;
	} work;
	work.owner = nb_thread_current_id();
	ctx.event_user_data = &work;
	ctx.input_execute = [](cli_application *app, const char *) -> int {
		auto *state = static_cast<Work *>(app->event_user_data);
		while (!state->release.load())
			nb_time_sleep_ms(1);

		return NB_OK;
	};
	auto release = [&work](cli_command_job *owner) {
		work.release.store(true);
		if (owner->active)
			cli_command_job_finish(owner);
	};
	std::unique_ptr<cli_command_job, decltype(release)> guard(&job, release);
	ASSERT_EQ(cli_chat_command_start(&ctx, "/model"), NB_OK);
	ASSERT_EQ(cli_chat_command_start_fn(&ctx, "/model selection",
		[](cli_application *, const char *, void *data) -> int {
			auto *state = static_cast<Work *>(data);
			state->ran_on_owner = nb_thread_id_equal(state->owner, nb_thread_current_id());
			state->applied.store(true);
			return NB_OK;
		}, &work, [](void *) {}), NB_OK);
	ASSERT_EQ(nt_text_field_set_text(List(), "draft during query handoff"), NB_OK);
	EXPECT_NE(Plain(Frame(60)).find("draft during query handoff"), std::string::npos);
	EXPECT_FALSE(work.applied.load());
	work.release.store(true);
	int64_t deadline = nb_time_monotonic_ms() + 3000;
	while (job.active && nb_time_monotonic_ms() < deadline) {
		ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
		nb_time_sleep_ms(1);
	}

	EXPECT_FALSE(job.active);
	EXPECT_TRUE(work.applied.load());
	EXPECT_FALSE(work.ran_on_owner);
}

TEST_F(CliSelectorTest, CancelledQueryReleasesItsPendingSelectionWithoutApplyingIt)
{
	nt_application_deinit(&ctx.base);
	auto options = cli_chat_options();
	options.input = input;
	options.output = output;
	ASSERT_EQ(nt_application_init(&ctx.base, &options), NB_OK);
	ASSERT_EQ(cli_chat_present(&ctx), NB_OK);
	ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
	ctx.input_execute = [](cli_application *app, const char *) -> int {
		while (!nb_cancel_requested(&app->input_job->cancel))
			nb_time_sleep_ms(1);

		return NB_OK;
	};
	struct Selection {
		bool applied = false;
		int released = 0;
	} selection;
	auto cancel = [](cli_command_job *owner) {
		cli_command_job_cancel(owner);
		if (owner->active)
			cli_command_job_finish(owner);
	};
	std::unique_ptr<cli_command_job, decltype(cancel)> guard(&job, cancel);
	ASSERT_EQ(cli_chat_command_start(&ctx, "/model"), NB_OK);
	ASSERT_EQ(cli_chat_command_start_fn(&ctx, "/model selection",
		[](cli_application *, const char *, void *data) -> int {
			static_cast<Selection *>(data)->applied = true;
			return NB_OK;
		}, &selection, [](void *data) {
			++static_cast<Selection *>(data)->released;
		}), NB_OK);
	cli_command_job_cancel(&job);
	int64_t deadline = nb_time_monotonic_ms() + 3000;
	while (job.active && nb_time_monotonic_ms() < deadline) {
		ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
		nb_time_sleep_ms(1);
	}

	EXPECT_FALSE(job.active);
	EXPECT_FALSE(selection.applied);
	EXPECT_EQ(selection.released, 1);
}

TEST_F(CliSelectorTest, SettingsSelectionsRunOnTheCommandWorkerAndKeepTheDraftEditable)
{
	nt_application_deinit(&ctx.base);
	auto options = cli_chat_options();
	options.input = input;
	options.output = output;
	ASSERT_EQ(nt_application_init(&ctx.base, &options), 0);
	ASSERT_EQ(cli_chat_present(&ctx), 0);
	ASSERT_EQ(nt_application_step(&ctx.base, 0), 0);

	struct Work {
		std::atomic<bool> started{false};
		std::atomic<bool> release{false};
		nb_thread_id owner;
		bool on_owner = true;
		std::string command;
	} work;
	work.owner = nb_thread_current_id();
	ctx.event_user_data = &work;
	ctx.input_execute = [](cli_application *app, const char *input) -> int {
		auto &state = *static_cast<Work *>(app->event_user_data);
		state.on_owner = nb_thread_id_equal(state.owner, nb_thread_current_id()) != 0;
		state.command = input;
		state.started.store(true);
		while (!state.release.load())
			nb_time_sleep_ms(1);

		return NB_OK;
	};
	auto release = [&work](cli_command_job *owner) {
		work.release.store(true);
		if (owner->active)
			cli_command_job_finish(owner);
	};
	std::unique_ptr<cli_command_job, decltype(release)> guard(&job, release);
	for (bool permissions : {false, true}) {
		work.started.store(false);
		work.release.store(false);
		ASSERT_EQ(cli_chat_command_input(&ctx, permissions ? "/permissions" : "/model"), 0);
		ASSERT_EQ(permissions ? cli_permissions_show(&ctx) : cli_model_show(&ctx), 0);
		ctx.application_command = 1;
		ASSERT_EQ(nt_list_view_select(List(), 1), 0);
		ASSERT_GE(nt_view_emit(List(), NT_VIEW_EVENT_ACTIVATE, 1, nullptr), 0);
		ASSERT_FALSE(cli_chat_panel_active(&ctx));
		ASSERT_TRUE(job.active);
		EXPECT_FALSE(ctx.application_command);
		int64_t deadline = nb_time_monotonic_ms() + 3000;
		while (!work.started.load() && nb_time_monotonic_ms() < deadline)
			nb_time_sleep_ms(1);

		ASSERT_TRUE(work.started.load());
		EXPECT_FALSE(work.on_owner);
		EXPECT_EQ(work.command, permissions ? "/permissions mode auto" : "/model ultra");
		ASSERT_EQ(nt_text_field_set_text(List(), "protected selector draft"), 0);
		for (int width : {120, 80, 60}) {
			EXPECT_NE(Plain(Frame(width)).find("protected selector draft"), std::string::npos);
			EXPECT_FALSE(work.release.load());
			EXPECT_FALSE(cli_command_job_done(&job));
		}

		work.release.store(true);
		deadline = nb_time_monotonic_ms() + 3000;
		while (job.active && nb_time_monotonic_ms() < deadline) {
			ASSERT_EQ(nt_application_step(&ctx.base, 0), 0);
			nb_time_sleep_ms(1);
		}

		ASSERT_FALSE(job.active);
		EXPECT_FALSE(ctx.turn_active);
	}
}

TEST_F(CliSelectorTest, MemoryPanelRemainsEditableAndClosesWhileItsReportIsBlocked)
{
	struct session selected{};
	ASSERT_EQ(runtime_session_create_and_select(instance, "Memory panel", &selected), NB_OK);
	struct cli_memory_query *warm = nullptr;
	ASSERT_EQ(cli_memory_query_start(&ctx, "", &warm), NB_OK);
	std::unique_ptr<cli_memory_query, void (*)(cli_memory_query *)> query(
		warm, [](cli_memory_query *value) { cli_memory_query_cleanup(&value); });
	cJSON *report = nullptr;
	int rc = NB_ERR_AGAIN;
	int64_t deadline = nb_time_monotonic_ms() + 5000;
	while (rc == NB_ERR_AGAIN && nb_time_monotonic_ms() < deadline) {
		rc = cli_memory_query_poll(query.get(), &report);
		nb_time_sleep_ms(1);
	}

	std::unique_ptr<cJSON, decltype(&cJSON_Delete)> initial(report, cJSON_Delete);
	ASSERT_EQ(rc, NB_OK);
	query.reset();
	struct runtime_client_lane *lane = nullptr;
	ASSERT_EQ(runtime_client_lane_create(instance->clients, selected.id, &lane), NB_OK);
	ASSERT_NE(lane->actor, nullptr);
	struct HeldReport {
		std::atomic<bool> started{false};
		std::atomic<bool> released{false};
	} held;
	auto release = [&held](struct db *database) {
		held.released.store(true);
		orm_fixture_trace_hook(database, nullptr, nullptr);
	};
	std::unique_ptr<struct db, decltype(release)> guard(&lane->actor->context.database, release);
	ASSERT_EQ(orm_fixture_trace_hook(guard.get(), [](void *opaque, const char *) {
		auto &state = *static_cast<HeldReport *>(opaque);
		state.started.store(true);
		while (!state.released.load())
			nb_time_sleep_ms(1);
	}, &held), NB_OK);
	ASSERT_EQ(nt_text_field_set_text(List(), "preserved memory draft"), NB_OK);
	ASSERT_EQ(cli_memory_page_show(&ctx), NB_OK);
	ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
	deadline = nb_time_monotonic_ms() + 3000;
	while (!held.started.load() && nb_time_monotonic_ms() < deadline)
		nb_time_sleep_ms(1);

	ASSERT_TRUE(held.started.load());
	auto *controller = nt_view_controller(nt_window_root_view(nt_application_window(&ctx.base)));
	ASSERT_NE(controller, nullptr);
	for (int width : {120, 80, 60}) {
		SCOPED_TRACE(width);
		EXPECT_NE(Plain(Frame(width)).find("Loading memories..."), std::string::npos);
		ASSERT_EQ(nt_list_view_select(List(), 7), NB_OK);
		ASSERT_GE(nt_view_emit(List(), NT_VIEW_EVENT_ACTIVATE, 7, nullptr), 0);
		nt_event search{};
		search.type = NT_EVENT_KEY;
		search.key = '/';
		ASSERT_GE(controller->type->handle_event(controller, &search), 0);
		ASSERT_EQ(nt_text_field_set_text(List(), "pending 中文"), NB_OK);
		EXPECT_NE(Plain(Frame(width)).find("pending 中文"), std::string::npos);
		ASSERT_GE(nt_view_emit(List(), NT_VIEW_EVENT_SUBMIT, 0, "pending 中文"), 0);
		search.key = 27;
		ASSERT_GE(controller->type->handle_event(controller, &search), 0);
		EXPECT_FALSE(held.released.load());
	}

	nt_event close{};
	close.type = NT_EVENT_KEY;
	close.key = 27;
	ASSERT_GE(controller->type->handle_event(controller, &close), 0);
	ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
	EXPECT_FALSE(held.released.load());
	EXPECT_NE(Plain(Frame(80)).find("preserved memory draft"), std::string::npos);
	guard.reset();
	bool managing = true;
	deadline = nb_time_monotonic_ms() + 5000;
	while (managing && nb_time_monotonic_ms() < deadline) {
		nb_mutex_lock(instance->clients->lock);
		managing = lane->managing != 0;
		nb_mutex_unlock(instance->clients->lock);
		nb_time_sleep_ms(1);
	}

	ASSERT_FALSE(managing);
	ASSERT_EQ(cli_memory_page_show(&ctx), NB_OK);
	deadline = nb_time_monotonic_ms() + 5000;
	std::string frame;
	do {
		ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
		frame = Plain(Frame(80));
		nb_time_sleep_ms(1);
	} while (frame.find("All project memories") == std::string::npos &&
		 nb_time_monotonic_ms() < deadline);

	EXPECT_NE(frame.find("All project memories"), std::string::npos) << frame;
}

TEST_F(CliSelectorTest, MemoryPanelReportsLoadFailureAndCanRetryWithoutExiting)
{
	struct runtime_client *opened = nullptr;
	ASSERT_EQ(runtime_client_open(instance, nullptr, &opened), NB_OK);
	std::unique_ptr<runtime_client, decltype(&runtime_client_close)> client(opened,
		runtime_client_close);
	int64_t session_id = 0;
	ASSERT_EQ(runtime_session_current_id(instance, &session_id), NB_OK);
	struct runtime_client_lane *lane = nullptr;
	ASSERT_EQ(runtime_client_lane_create(instance->clients, session_id, &lane), NB_OK);
	auto release = [](runtime_client_lane *value) {
		nb_mutex_lock(value->service->lock);
		value->managing = 0;
		nb_mutex_unlock(value->service->lock);
	};
	std::unique_ptr<runtime_client_lane, decltype(release)> guard(lane, release);
	nb_mutex_lock(instance->clients->lock);
	lane->managing = 1;
	nb_mutex_unlock(instance->clients->lock);
	ASSERT_EQ(cli_memory_page_show(&ctx), NB_OK);
	int64_t deadline = nb_time_monotonic_ms() + 5000;
	std::string frame;
	do {
		ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
		frame = Plain(Frame(120));
		nb_time_sleep_ms(1);
	} while (frame.find("Could not load memories") == std::string::npos &&
		 nb_time_monotonic_ms() < deadline);

	ASSERT_NE(frame.find("Could not load memories"), std::string::npos) << frame;
	EXPECT_NE(frame.find("Press R to retry"), std::string::npos);
	ASSERT_EQ(nt_list_view_select(List(), 7), NB_OK);
	ASSERT_GE(nt_view_emit(List(), NT_VIEW_EVENT_ACTIVATE, 7, nullptr), 0);
	EXPECT_NE(Plain(Frame(120)).find("No memory report available"), std::string::npos);
	guard.reset();
	auto *controller = nt_view_controller(nt_window_root_view(nt_application_window(&ctx.base)));
	nt_event retry{};
	retry.type = NT_EVENT_KEY;
	retry.key = 'r';
	ASSERT_GE(controller->type->handle_event(controller, &retry), 0);
	EXPECT_NE(Plain(Frame(120)).find("Loading memories..."), std::string::npos);
	deadline = nb_time_monotonic_ms() + 5000;
	do {
		ASSERT_EQ(nt_application_step(&ctx.base, 0), NB_OK);
		frame = Plain(Frame(120));
		nb_time_sleep_ms(1);
	} while (frame.find("All project memories") == std::string::npos &&
		 nb_time_monotonic_ms() < deadline);

	EXPECT_NE(frame.find("All project memories"), std::string::npos) << frame;
}

TEST_F(CliSelectorTest, PlainModeAndCancellationLeaveSelectionUnapplied)
{
	const cli_selector_choice choices[] = {{"One", "Single choice"}};
	cli_output_set_color_enabled(&ctx, 0);
	EXPECT_EQ(cli_selector_show(&ctx, "Pick", nullptr, nullptr, choices, 1, 1, Apply),
		  NB_ERR_INVAL);
	ASSERT_EQ(cli_selector_show(&ctx, "Pick", nullptr, nullptr, choices, 1, 0, Apply), 0);
	EXPECT_EQ(cli_selector_show(&ctx, "Other", nullptr, nullptr, choices, 1, 0, Apply),
		  NB_ERR_BUSY);
	const std::string frame = Frame(42);
	EXPECT_NE(Plain(frame).find("> 1. One (current)"), std::string::npos);
	EXPECT_EQ(frame.find("48;5;4"), std::string::npos);
	EXPECT_GE(cli_chat_panel_close(&ctx, NB_ERR_CANCELLED), 0);
	EXPECT_FALSE(cli_chat_panel_active(&ctx));
	EXPECT_EQ(applied, SIZE_MAX);
}
