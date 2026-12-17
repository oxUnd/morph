#include <gtest/gtest.h>
#include <nb/err.h>

extern "C" {
#include "sapi/cli/adapters/runtime/dispatch.h"
#include "sapi/cli/adapters/input/state.h"

#include "sapi/cli/presentation/output.h"
#include "sapi/cli/pages/question.h"
#include "sapi/cli/adapters/runtime/events.h"
#include "sapi/cli/presentation/presenter.h"
#include "sapi/cli/pages/approval.h"
#include "sapi/cli/application.h"
#include "sapi/cli/adapters/protocol/interaction.h"
#include "sapi/cli/services/command_job.h"
#include "sapi/cli/commands/registry.h"
#include "sapi/cli/presentation/feed.h"
#include "sapi/cli/services/event_queue.h"
#include "agent/tool_context.h"
#include "agent/tools/ask_user.h"
#include <nb/cancel.h>
#include <nb/cleanup.h>
#include "cJSON.h"
#include "event/event.h"
}

#include <poll.h>
#include <chrono>
#include <cerrno>
#include <functional>
#include <string>
#include <cstring>
#include <thread>
#include <vector>

class CliUiTest : public ::testing::Test
{
      protected:
	struct cli_application ctx{};

	void SetUp() override
	{
		cli_output_set_color_enabled(&ctx, 0);
		ctx.presentation_mode = CLI_PRESENT_INTERACTIVE;
		ctx.presentation_ready = 1;
		ctx.turn_active = 1;
		ASSERT_EQ(cli_feed_init(&ctx, stdout, STDOUT_FILENO), 0);
		ASSERT_EQ(cli_input_init(&ctx), 0);
		ASSERT_EQ(cli_presentation_init(&ctx), 0);
		ASSERT_EQ(cli_event_queue_init(&ctx, cli_dispatch_event), 0);
	}

	void TearDown() override
	{
		cli_event_queue_cleanup(&ctx);
		cli_presentation_cleanup(&ctx);
		cli_input_cleanup(&ctx);
		cli_feed_cleanup(&ctx);
		cli_output_set_color_enabled(&ctx, 1);
	}
};

static int cli_owner_call(struct cli_application *ctx, void *opaque)
{
	*static_cast<int *>(opaque) = cli_event_queue_is_owner(ctx);
	return 73;
}

static int cli_command_with_owner_call(struct cli_application *ctx, const char *input, void *opaque)
{
	(void)input;
	return cli_event_queue_call_owner(ctx, cli_owner_call, opaque);
}

TEST_F(CliUiTest, CrossThreadEventWaitsForOwnerDrain)
{
	cJSON *data = cJSON_CreateObject();
	ASSERT_NE(data, nullptr);
	cJSON_AddStringToObject(data, "detail", "owned copy");
	struct morph_event event{
		MORPH_EVENT_ERROR, "background.error", "end", "queued error", data, "turn-ui",
	};
	int callback_rc = -1;

	testing::internal::CaptureStdout();
	std::thread worker([&] { callback_rc = cli_runtime_events_callback(&event, &ctx); });
	worker.join();
	EXPECT_EQ(callback_rc, 0);
	EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
	cJSON_Delete(data);

	testing::internal::CaptureStdout();
	ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	EXPECT_NE(output.find("queued error"), std::string::npos);
}

TEST_F(CliUiTest, WorkerOutputOwnsItsTextAndWaitsForEnabledOwnerDelivery)
{
	ASSERT_EQ(cli_event_queue_set_events_enabled(&ctx, 0), 0);
	int result = 0;
	testing::internal::CaptureStdout();
	std::thread worker([&] {
		std::string text = "first worker output\n";
		result = cli_event_queue_post_output(&ctx, text.c_str());
		text.assign("second worker output\n");
		if (!result)
			result = cli_event_queue_post_output(&ctx, text.c_str());
	});
	worker.join();
	EXPECT_EQ(result, 0);
	EXPECT_FALSE(cli_event_queue_owner_call_pending(&ctx));
	EXPECT_EQ(cli_event_queue_drain(&ctx), 0);
	EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());

	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_event_queue_set_events_enabled(&ctx, 1), 0);
	EXPECT_EQ(cli_event_queue_drain(&ctx), 0);
	EXPECT_EQ(testing::internal::GetCapturedStdout(),
		  "first worker output\nsecond worker output\n");
}

TEST_F(CliUiTest, TaskMutationsAvoidDuplicateToolOutput)
{
	struct morph_event event{};
	event.type = MORPH_EVENT_TASK;
	event.phase = "end";
	event.message = "task changed";
	for (const char *name : {"task.created", "task.updated", "task.cancelled"}) {
		event.name = name;
		testing::internal::CaptureStdout();
		EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
		EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
	}

	event.name = "task.failed";
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	EXPECT_NE(testing::internal::GetCapturedStdout().find("task changed"), std::string::npos);
	ctx.turn_active = 0;
	event.name = "task.created";
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	EXPECT_NE(testing::internal::GetCapturedStdout().find("task changed"), std::string::npos);
}

TEST_F(CliUiTest, PausedEventsRetainOwnerWorkerAndNotificationOrderUntilPresentationStarts)
{
	ASSERT_EQ(cli_event_queue_set_events_enabled(&ctx, 0), 0);
	EXPECT_EQ(cli_event_queue_events_enabled(&ctx), 0);
	struct morph_event event{MORPH_EVENT_ERROR, "startup.error", "end",
		"first startup event", nullptr, nullptr};
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	event.message = "second startup event";
	int posted = -1;
	std::thread worker([&] { posted = cli_runtime_events_callback(&event, &ctx); });
	worker.join();
	EXPECT_EQ(posted, 0);
	struct notification notification{};
	std::strcpy(notification.title, "third startup notification");
	EXPECT_EQ(cli_event_queue_post_notification(&ctx, &notification), 0);
	EXPECT_EQ(cli_event_queue_drain(&ctx), 0);
	EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
	struct pollfd ready{};
	ready.fd = cli_event_queue_wake_fd(&ctx);
	ready.events = POLLIN;
	EXPECT_EQ(poll(&ready, 1, 0), 0);
	ASSERT_EQ(cli_event_queue_set_events_enabled(&ctx, 1), 0);
	EXPECT_EQ(poll(&ready, 1, 0), 1);
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_event_queue_drain(&ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	auto first = output.find("first startup event");
	auto second = output.find("second startup event");
	auto third = output.find("third startup notification");
	ASSERT_NE(first, std::string::npos);
	ASSERT_NE(second, std::string::npos);
	ASSERT_NE(third, std::string::npos);
	EXPECT_LT(first, second);
	EXPECT_LT(second, third);
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_event_queue_drain(&ctx), 0);
	EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
}

TEST_F(CliUiTest, PausedEventsAllowStartupOwnerCallsWithoutDeliveringTheirPredecessors)
{
	ASSERT_EQ(cli_event_queue_set_events_enabled(&ctx, 0), 0);
	struct morph_event event{MORPH_EVENT_ERROR, "startup.error", "end",
		"held startup event", nullptr, nullptr};
	ASSERT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
	int ran_on_owner = 0;
	int result = 0;
	std::thread worker(
		[&] { result = cli_event_queue_call_owner(&ctx, cli_owner_call, &ran_on_owner); });
	struct pollfd ready{};
	ready.fd = cli_event_queue_wake_fd(&ctx);
	ready.events = POLLIN;
	EXPECT_EQ(poll(&ready, 1, 1000), 1);
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_event_queue_drain_batch(&ctx), 0);
	worker.join();
	EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
	EXPECT_EQ(ran_on_owner, 1);
	EXPECT_EQ(result, 73);
	ASSERT_EQ(cli_event_queue_set_events_enabled(&ctx, 1), 0);
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_event_queue_drain(&ctx), 0);
	EXPECT_NE(testing::internal::GetCapturedStdout().find("held startup event"),
		std::string::npos);
}

TEST_F(CliUiTest, EventDeliveryGateRejectsWorkerMutationAndKeepsJsonContract)
{
	int result = 0;
	std::thread worker([&] { result = cli_event_queue_set_events_enabled(&ctx, 0); });
	worker.join();
	EXPECT_EQ(result, NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(cli_event_queue_events_enabled(&ctx), 1);
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.presentation_ready = 0;
	struct morph_event event{MORPH_EVENT_MCP, "mcp.failed", "failed",
		"MCP initialization finished", nullptr, nullptr};
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(output.c_str());
	ASSERT_NE(json, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "name")),
		"mcp.failed");
}

TEST_F(CliUiTest, CancelledOwnerPromptConsumesItsInterruptBeforeComposerRestore)
{
	int result = 0;
	std::thread worker([&] {
		result = cli_event_queue_call_owner(
			&ctx,
			+[](struct cli_application *owner, void *) -> int {
				nb_atomic_int_store(&owner->interrupted, 1);
				return NB_ERR_CANCELLED;
			},
			nullptr);
	});
	struct pollfd ready{};
	ready.fd = cli_event_queue_wake_fd(&ctx);
	ready.events = POLLIN;
	EXPECT_EQ(poll(&ready, 1, 1000), 1);
	EXPECT_EQ(cli_event_queue_drain_batch(&ctx), 0);
	worker.join();
	EXPECT_EQ(result, NB_ERR_CANCELLED);
	EXPECT_EQ(nb_atomic_int_load(&ctx.interrupted), 0);
}

TEST_F(CliUiTest, BoundedDrainYieldsAndKeepsQueuedEventsOrderedAndSignaled)
{
	struct morph_event event{};
	event.type = MORPH_EVENT_BACKGROUND;
	event.name = "session.title";
	event.phase = "begin";
	for (int i = 0; i < 130; i++)
		ASSERT_EQ(cli_event_queue_post_morph_event(&ctx, &event), 0);

	event.phase = "end";
	ASSERT_EQ(cli_event_queue_post_morph_event(&ctx, &event), 0);
	ASSERT_EQ(cli_event_queue_drain_batch(&ctx), 0);
	EXPECT_GT(ctx.input_status.session_titles_pending, 0);
	EXPECT_LT(ctx.input_status.session_titles_pending, 130);
	struct pollfd ready{};
	ready.fd = cli_event_queue_wake_fd(&ctx);
	ready.events = POLLIN;
	EXPECT_EQ(poll(&ready, 1, 0), 1);
	ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
	EXPECT_EQ(ctx.input_status.session_titles_pending, 129);
	EXPECT_EQ(poll(&ready, 1, 0), 0);
}

TEST_F(CliUiTest, TaskLifecycleWithNotificationDoesNotRepeatResult)
{
	struct morph_event event{};
	event.type = MORPH_EVENT_TASK;
	event.phase = "end";
	event.message = "task lifecycle";
	event.data = cJSON_CreateObject();
	cJSON_AddNumberToObject(event.data, "notification_id", 42);
	ctx.input_status.enabled = 1;
	for (const char *name : {"task.claimed", "task.started", "task.completed",
				 "task.notification", "task.rescheduled", "task.failed"}) {
		event.name = name;
		testing::internal::CaptureStdout();
		EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
		EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
	}

	cJSON_DeleteItemFromObject(event.data, "notification_id");
	event.name = "task.failed";
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	EXPECT_NE(testing::internal::GetCapturedStdout().find("task lifecycle"), std::string::npos);
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	event.name = "task.notification";
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	EXPECT_NE(testing::internal::GetCapturedStdout().find("task.notification"),
		  std::string::npos);
	cJSON_Delete(event.data);
}

TEST_F(CliUiTest, NotificationSeverityUsesDistinctMarkers)
{
	struct notification notification NB_CLEANUP(notification_cleanup) = {};
	notification.id = 43;
	std::snprintf(notification.title, sizeof(notification.title), "network check");
	for (const char *level : {"error", "warning"}) {
		std::snprintf(notification.level, sizeof(notification.level), "%s", level);
		ASSERT_EQ(cli_event_queue_post_notification(&ctx, &notification), 0);
		testing::internal::CaptureStdout();
		ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
		std::string output = testing::internal::GetCapturedStdout();
		EXPECT_EQ(output.find("completed"), std::string::npos);
		EXPECT_NE(output.find(std::strcmp(level, "error") == 0 ? "✖" : "⚠"),
			  std::string::npos);
	}
}

TEST_F(CliUiTest, WakePipeSignalsQueuedWorkAndDrains)
{
	struct notification notification NB_CLEANUP(notification_cleanup) = {};
	notification.id = 42;
	notification.task_id = 17;
	notification.created_at = 1792639574;
	std::snprintf(notification.title, sizeof(notification.title), "nightly task");
	notification.body = strdup("**finished safely**\n\n"
				   "| Item | Value |\n|---|---|\n| DNS | 10.1.0.2 |\n");
	ASSERT_NE(notification.body, nullptr);
	int callback_rc = -1;

	std::thread worker(
		[&] { callback_rc = cli_event_queue_post_notification(&ctx, &notification); });
	worker.join();
	ASSERT_EQ(callback_rc, 0);

	struct pollfd fd{};
	fd.fd = cli_event_queue_wake_fd(&ctx);
	fd.events = POLLIN;
	ASSERT_EQ(poll(&fd, 1, 0), 1);
	EXPECT_NE(fd.revents & POLLIN, 0);

	testing::internal::CaptureStdout();
	ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	EXPECT_NE(output.find("nightly task"), std::string::npos);
	EXPECT_NE(output.find("finished safely"), std::string::npos);
	EXPECT_EQ(output.find("**"), std::string::npos);
	EXPECT_NE(output.find("DNS"), std::string::npos);
	EXPECT_NE(output.find("10.1.0.2"), std::string::npos);
	EXPECT_EQ(output.find("|---|---|"), std::string::npos);
	EXPECT_NE(output.find("inbox #42"), std::string::npos);
	EXPECT_NE(output.find("#17"), std::string::npos);
	EXPECT_NE(output.find("completed"), std::string::npos);

	fd.revents = 0;
	EXPECT_EQ(poll(&fd, 1, 0), 0);
}

TEST_F(CliUiTest, OwnerThreadEventsRemainImmediate)
{
	struct morph_event event{
		MORPH_EVENT_ERROR, "owner.error", "end", "immediate error", nullptr, "turn-ui",
	};

	ASSERT_TRUE(cli_event_queue_is_owner(&ctx));
	testing::internal::CaptureStdout();
	ASSERT_EQ(cli_runtime_events_callback(&event, &ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	EXPECT_NE(output.find("immediate error"), std::string::npos);
}

TEST_F(CliUiTest, QueuedEventsRenderBeforeFollowingOwnerEvent)
{
	struct morph_event queued_event{
		MORPH_EVENT_ERROR, "background.error", "end", "first queued error",
		nullptr,	   "turn-ui",
	};
	struct morph_event owner_event{
		MORPH_EVENT_ERROR, "owner.error", "end", "second owner error", nullptr, "turn-ui",
	};
	int callback_rc = -1;

	std::thread worker([&] { callback_rc = cli_runtime_events_callback(&queued_event, &ctx); });
	worker.join();
	ASSERT_EQ(callback_rc, 0);

	testing::internal::CaptureStdout();
	ASSERT_EQ(cli_runtime_events_callback(&owner_event, &ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	size_t queued_offset = output.find("first queued error");
	size_t owner_offset = output.find("second owner error");
	ASSERT_NE(queued_offset, std::string::npos);
	ASSERT_NE(owner_offset, std::string::npos);
	EXPECT_LT(queued_offset, owner_offset);
}

TEST_F(CliUiTest, ConcurrentProducersPreserveEveryNotification)
{
	constexpr int worker_count = 4;
	constexpr int events_per_worker = 12;
	std::vector<std::thread> workers;
	std::vector<int> results(worker_count, 0);

	for (int worker = 0; worker < worker_count; worker++) {
		workers.emplace_back([&, worker] {
			for (int index = 0; index < events_per_worker; index++) {
				struct notification notification NB_CLEANUP(
					notification_cleanup) = {};

				notification.id = worker * events_per_worker + index;
				std::snprintf(notification.title, sizeof(notification.title),
					      "queued-item-%d-%d", worker, index);
				int rc = cli_event_queue_post_notification(&ctx, &notification);
				if (rc != 0)
					results[worker] = rc;
			}
		});
	}

	for (auto &worker : workers)
		worker.join();

	for (int rc : results)
		ASSERT_EQ(rc, 0);

	testing::internal::CaptureStdout();
	ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	int found = 0;
	size_t offset = 0;
	while ((offset = output.find("queued-item-", offset)) != std::string::npos) {
		found++;
		offset += sizeof("queued-item-") - 1;
	}

	EXPECT_EQ(found, worker_count * events_per_worker);
}

TEST_F(CliUiTest, NonOwnerCannotDrainPresentationState)
{
	int drain_rc = 0;
	std::thread worker([&] { drain_rc = cli_event_queue_drain(&ctx); });
	worker.join();
	EXPECT_EQ(drain_rc, NB_ERR_NOT_PERMITTED);
}

TEST_F(CliUiTest, SynchronousOwnerCallRunsOnUiThread)
{
	int ran_on_owner = 0;
	int call_rc = 0;
	std::thread worker(
		[&] { call_rc = cli_event_queue_call_owner(&ctx, cli_owner_call, &ran_on_owner); });

	struct pollfd fd{};
	fd.fd = cli_event_queue_wake_fd(&ctx);
	fd.events = POLLIN;
	ASSERT_EQ(poll(&fd, 1, 1000), 1);
	ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
	worker.join();
	EXPECT_EQ(call_rc, 73);
	EXPECT_EQ(ran_on_owner, 1);
}

static void cli_ui_application_cleanup(struct nt_application **owner)
{
	nt_application_deinit(*owner);
	*owner = nullptr;
}

TEST_F(CliUiTest, OwnerCannotBypassBackgroundCommandDispatch)
{
	struct nt_application *app NB_CLEANUP(cli_ui_application_cleanup) = &ctx.base;
	struct nt_application_options options = {};
	options.input = stdin;
	options.output = stdout;
	ASSERT_EQ(nt_application_init(app, &options), 0);
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ(cli_output_capture_begin(&ctx, &output), 0);
	EXPECT_EQ(cli_command_dispatch(&ctx, "/mcp connect missing"), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(cli_command_dispatch(&ctx, "/cp"), NB_ERR_NOT_PERMITTED);
	EXPECT_EQ(cli_command_dispatch(&ctx, "/help /share"), 0);
	cli_output_capture_end(&ctx);
	EXPECT_NE(std::string(nb_buf_cstr(&output)).find("background execution"), std::string::npos);
	EXPECT_NE(std::string(nb_buf_cstr(&output)).find("offline HTML"), std::string::npos);
}

TEST_F(CliUiTest, CommandWaitPumpsSynchronousOwnerCall)
{
	struct cli_command_job job{};
	int ran_on_owner = 0;

	ASSERT_EQ(cli_command_job_init(&job), 0);
	ASSERT_EQ(cli_command_job_start_fn(&job, &ctx, "test", cli_command_with_owner_call,
					   &ran_on_owner),
		  0);
	EXPECT_EQ(cli_command_job_wait(&job), 73);
	EXPECT_EQ(ran_on_owner, 1);
	cli_command_job_cleanup(&job);
}

TEST_F(CliUiTest, ShutdownCancelsQueuedAndFutureOwnerCallsWithoutDroppingOutput)
{
	struct cli_command_job job{};
	int ran_on_owner = 0;

	ASSERT_EQ(cli_command_job_init(&job), 0);
	ASSERT_EQ(cli_command_job_start_fn(&job, &ctx, "test", cli_command_with_owner_call,
					   &ran_on_owner),
		  0);
	struct pollfd fd{};
	fd.fd = cli_event_queue_wake_fd(&ctx);
	fd.events = POLLIN;
	EXPECT_EQ(poll(&fd, 1, 1000), 1);
	struct morph_event event{
		MORPH_EVENT_ERROR, "background.error", "end", "shutdown output", nullptr, nullptr};
	ASSERT_EQ(cli_event_queue_post_morph_event(&ctx, &event), 0);
	ASSERT_EQ(cli_event_queue_stop_owner_calls(&ctx), 0);
	ASSERT_EQ(cli_event_queue_post_output(&ctx, "command shutdown output\n"), 0);
	EXPECT_FALSE(cli_event_queue_owner_call_pending(&ctx));
	/* Joining cannot depend on pumping a prompt after the UI has stopped. */
	EXPECT_EQ(cli_command_job_finish(&job), NB_ERR_CANCELLED);
	EXPECT_EQ(ran_on_owner, 0);
	EXPECT_EQ(cli_event_queue_call_owner(&ctx, cli_owner_call, &ran_on_owner),
		  NB_ERR_CANCELLED);
	ASSERT_EQ(cli_command_job_start_fn(&job, &ctx, "late test", cli_command_with_owner_call,
					   &ran_on_owner),
		  0);
	EXPECT_EQ(cli_command_job_finish(&job), NB_ERR_CANCELLED);
	EXPECT_EQ(ran_on_owner, 0);
	testing::internal::CaptureStdout();
	EXPECT_EQ(cli_event_queue_drain(&ctx), 0);
	std::string output = testing::internal::GetCapturedStdout();
	EXPECT_NE(output.find("shutdown output"), std::string::npos);
	EXPECT_NE(output.find("command shutdown output"), std::string::npos);
	cli_command_job_cleanup(&job);
}

TEST_F(CliUiTest, PendingOwnerCallSurvivesConsumedWakeSignal)
{
	int ran_on_owner = 0;
	int call_rc = 0;
	std::thread worker(
		[&] { call_rc = cli_event_queue_call_owner(&ctx, cli_owner_call, &ran_on_owner); });

	struct pollfd fd{};
	fd.fd = cli_event_queue_wake_fd(&ctx);
	fd.events = POLLIN;
	ASSERT_EQ(poll(&fd, 1, 1000), 1);
	unsigned char wake_byte = 0;
	ASSERT_EQ(read(fd.fd, &wake_byte, sizeof(wake_byte)), 1);
	fd.revents = 0;
	EXPECT_EQ(poll(&fd, 1, 0), 0);
	ASSERT_EQ(cli_event_queue_drain(&ctx), 0);
	worker.join();
	EXPECT_EQ(call_rc, 73);
	EXPECT_EQ(ran_on_owner, 1);
}

static std::string run_structured_interaction(struct cli_application *ctx, const std::string &input,
					      const std::function<void()> &worker_fn,
					      const std::function<void(int)> &feed = {})
{
	int input_pipe[2];
	int saved_stdin;

	if (pipe(input_pipe) != 0)
		return {};

	saved_stdin = dup(STDIN_FILENO);
	if (saved_stdin < 0) {
		close(input_pipe[0]);
		close(input_pipe[1]);
		return {};
	}

	if (write(input_pipe[1], input.data(), input.size()) !=
	    static_cast<ssize_t>(input.size())) {
		close(input_pipe[0]);
		close(input_pipe[1]);
		close(saved_stdin);
		return {};
	}

	std::thread feeder;
	if (feed) {
		feeder = std::thread([fd = input_pipe[1], feed] {
			feed(fd);
			close(fd);
		});
	} else {
		close(input_pipe[1]);
	}

	if (dup2(input_pipe[0], STDIN_FILENO) < 0) {
		close(input_pipe[0]);
		close(saved_stdin);
		return {};
	}

	close(input_pipe[0]);
	clearerr(stdin);

	testing::internal::CaptureStdout();
	std::thread worker(worker_fn);
	struct pollfd fd{};
	fd.fd = cli_event_queue_wake_fd(ctx);
	fd.events = POLLIN;
	(void)poll(&fd, 1, 1000);
	(void)cli_event_queue_drain(ctx);
	worker.join();
	if (feeder.joinable())
		feeder.join();

	std::string output = testing::internal::GetCapturedStdout();

	(void)dup2(saved_stdin, STDIN_FILENO);
	close(saved_stdin);
	clearerr(stdin);
	return output;
}

static cJSON *find_json_event(const std::string &output, const char *name)
{
	size_t offset = 0;

	while (offset < output.size()) {
		size_t end = output.find('\n', offset);
		std::string line =
			output.substr(offset, end == std::string::npos ? end : end - offset);
		cJSON *event = cJSON_Parse(line.c_str());

		if (event) {
			cJSON *event_name = cJSON_GetObjectItemCaseSensitive(event, "name");
			if (cJSON_IsString(event_name) && event_name->valuestring &&
			    std::strcmp(event_name->valuestring, name) == 0)
				return event;

			cJSON_Delete(event);
		}

		if (end == std::string::npos)
			break;

		offset = end + 1;
	}

	return nullptr;
}

TEST_F(CliUiTest, StructuredInteractionRejectsMismatchedResponseThenResolves)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	cJSON *request = cJSON_CreateObject();
	cJSON *response = nullptr;
	int call_rc = -1;
	ASSERT_NE(request, nullptr);
	cJSON_AddStringToObject(request, "prompt", "continue?");
	std::string input = "{\"type\":\"interaction.response\",\"request_id\":"
			    "\"wrong\",\"data\":{\"answer\":\"yes\"}}\n"
			    "{\"type\":\"interaction.response\",\"request_id\":"
			    "\"interaction-1\",\"data\":{\"answer\":\"yes\"}}\n";

	std::string output = run_structured_interaction(&ctx, input, [&] {
		call_rc =
			cli_interaction_request(&ctx, "test", request, nullptr, nullptr, &response);
	});
	EXPECT_EQ(call_rc, 0);
	ASSERT_NE(response, nullptr);
	EXPECT_STREQ(cJSON_GetObjectItem(response, "answer")->valuestring, "yes");
	EXPECT_NE(output.find("interaction.invalid_response"), std::string::npos);
	EXPECT_NE(output.find("interaction.resolved"), std::string::npos);
	cJSON_Delete(response);
	cJSON_Delete(request);
}

TEST_F(CliUiTest, StructuredAskUserReturnsValidatedAnswers)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	const char *choices[] = {"red", "blue"};
	char **answers = nullptr;
	int answers_count = 0;
	int call_rc = -1;
	std::string input = "{\"type\":\"interaction.response\",\"request_id\":"
			    "\"interaction-1\",\"data\":{\"answers\":[\"blue\"]}}\n";

	std::string output = run_structured_interaction(&ctx, input, [&] {
		call_rc = cli_question_callback("pick a color", choices, 2, "single", 1, 1, nullptr,
						&answers, &answers_count, &ctx);
	});
	EXPECT_EQ(call_rc, 0);
	ASSERT_EQ(answers_count, 1);
	EXPECT_STREQ(answers[0], "blue");
	cJSON *event = find_json_event(output, "interaction.request");
	ASSERT_NE(event, nullptr);
	cJSON *data = cJSON_GetObjectItem(event, "data");
	EXPECT_STREQ(cJSON_GetObjectItem(data, "kind")->valuestring, "ask_user");
	cJSON *payload = cJSON_GetObjectItem(data, "request");
	EXPECT_STREQ(cJSON_GetObjectItem(payload, "question")->valuestring, "pick a color");
	cJSON_Delete(event);
	for (int i = 0; i < answers_count; i++)
		free(answers[i]);

	free(answers);
}

TEST_F(CliUiTest, StructuredAskUserAllowsCustomAnswersButChecksLimitsAndDuplicates)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	const char *choices[] = {"red", "blue"};
	char **answers = nullptr;
	int count = 0;
	int rc = 0;
	std::string input = "{\"type\":\"interaction.response\",\"request_id\":\"interaction-1\","
			    "\"data\":{\"answers\":[\"red\"]}}\n"
			    "{\"type\":\"interaction.response\",\"request_id\":\"interaction-1\","
			    "\"data\":{\"answers\":[\"gold\",\"gold\"]}}\n"
			    "{\"type\":\"interaction.response\",\"request_id\":\"interaction-1\","
			    "\"data\":{\"answers\":[\"red\",\"gold\"]}}\n";
	std::string output = run_structured_interaction(&ctx, input, [&] {
		rc = cli_question_callback("pick two colors", choices, 2, "multi", 2, 2, nullptr,
					   &answers, &count, &ctx);
	});
	ASSERT_EQ(rc, 0);
	ASSERT_EQ(count, 2);
	EXPECT_STREQ(answers[0], "red");
	EXPECT_STREQ(answers[1], "gold");
	EXPECT_NE(output.find("interaction.invalid_response"), std::string::npos);
	for (int i = 0; i < count; i++)
		free(answers[i]);

	free(answers);
}

TEST_F(CliUiTest, StructuredOperationApprovalMapsSessionDecision)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	const char *programs[] = {"make", "ctest"};
	struct tool_operation operation{
		TOOL_OP_COMMAND,
		"exec",
		"agent",
		"make test",
		nullptr,
		"/workspace",
		"{}",
		"Programs are not trusted yet.",
		programs,
		2,
	};
	operation.agent_id = "/root/worker";
	operation.source_turn_id = "worker_turn";
	enum tool_operation_verdict verdict = TOOL_OP_DENY;
	std::string input = "{\"type\":\"interaction.response\",\"request_id\":"
			    "\"interaction-1\",\"data\":{\"decision\":\"session\"}}\n";

	std::string output = run_structured_interaction(
		&ctx, input, [&] { verdict = cli_approval_operation_callback(&operation, &ctx); });
	EXPECT_EQ(verdict, TOOL_OP_SESSION);
	cJSON *event = find_json_event(output, "interaction.request");
	ASSERT_NE(event, nullptr);
	cJSON *data = cJSON_GetObjectItem(event, "data");
	EXPECT_STREQ(cJSON_GetObjectItem(data, "kind")->valuestring, "operation_approval");
	cJSON *payload = cJSON_GetObjectItem(data, "request");
	EXPECT_STREQ(cJSON_GetObjectItem(payload, "operation")->valuestring, "command");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "agent_id")),
		     "/root/worker");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "source_turn_id")),
		     "worker_turn");
	EXPECT_STREQ(cJSON_GetObjectItem(payload, "reason")->valuestring,
		     "Programs are not trusted yet.");
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(payload, "programs")), 2);
	cJSON_Delete(event);
}

TEST_F(CliUiTest, StructuredToolApprovalMapsPersistentDecision)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	enum hitl_verdict verdict = HITL_DENY;
	std::string input = "{\"type\":\"interaction.response\",\"request_id\":"
			    "\"interaction-1\",\"data\":{\"decision\":\"always\"}}\n";

	std::string output = run_structured_interaction(&ctx, input, [&] {
		tool_operation source{};
		source.tool_name = "remote_tool";
		source.details_json = "{\"query\":\"status\"}";
		source.agent_id = "/root/reader";
		source.source_turn_id = "reader_turn";
		source.reason = "Review the external query";
		verdict = cli_approval_tool_review(&ctx, &source);
	});
	EXPECT_EQ(verdict, HITL_ALWAYS);
	cJSON *event = find_json_event(output, "interaction.request");
	ASSERT_NE(event, nullptr);
	cJSON *data = cJSON_GetObjectItem(event, "data");
	EXPECT_STREQ(cJSON_GetObjectItem(data, "kind")->valuestring, "tool_approval");
	cJSON *payload = cJSON_GetObjectItem(data, "request");
	EXPECT_STREQ(cJSON_GetObjectItem(payload, "tool_name")->valuestring, "remote_tool");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "agent_id")),
		     "/root/reader");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "source_turn_id")),
		     "reader_turn");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "reason")),
		     "Review the external query");
	EXPECT_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(payload, "allowed_decisions")), 3);
	cJSON_Delete(event);
}

TEST(CliCommandPrompts, PreservesOrderPayloadLifetimeAndCompletionTail)
{
	struct cli_command_job job;
	struct react_action action;
	ASSERT_EQ(cli_command_job_init(&job), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, "改成中文🙂", nullptr), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, "second\nline", nullptr), 0);
	EXPECT_EQ(cli_command_job_prompt_pending(&job), 0);
	ASSERT_EQ(cli_command_job_expedite_prompts(&job), 1);
	EXPECT_EQ(cli_command_job_prompt_pending(&job), 1);
	char *snapshot[2] = {nullptr, nullptr};
	size_t total = 0;
	ASSERT_EQ(cli_command_job_prompts_copy(&job, snapshot, 2, &total), 0);
	ASSERT_EQ(total, 2);
	EXPECT_STREQ(snapshot[0], "改成中文🙂");
	EXPECT_STREQ(snapshot[1], "second\nline");
	snapshot[0][0] = 'X';
	free(snapshot[0]);
	free(snapshot[1]);
	ASSERT_EQ(cli_command_job_drain(&job, &action, 0), 1);
	EXPECT_STREQ(action.type, "prompt");
	std::string delivered = action.payload_json;
	const char *borrowed = action.payload_json;
	/* Grow the queue while the consumer still owns the previous payload. */
	for (int i = 0; i < 100; i++)
		ASSERT_EQ(cli_command_job_prompt(&job, "tail", nullptr), 0);

	EXPECT_EQ(delivered, borrowed);
	char *pending = cli_command_job_take_prompt(&job, nullptr);
	ASSERT_NE(pending, nullptr);
	EXPECT_STREQ(pending, "second\nline");
	free(pending);
	for (int i = 0; i < 100; i++) {
		pending = cli_command_job_take_prompt(&job, nullptr);
		ASSERT_NE(pending, nullptr);
		EXPECT_STREQ(pending, "tail");
		free(pending);
	}

	EXPECT_EQ(cli_command_job_prompt_pending(&job), 0);
	EXPECT_EQ(cli_command_job_take_prompt(&job, nullptr), nullptr);
	EXPECT_EQ(cli_command_job_expedite_prompts(&job), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, "new queue", nullptr), 0);
	EXPECT_EQ(cli_command_job_prompt_pending(&job), 0);
	cli_command_job_cleanup(&job);
}

TEST(CliCommandPrompts, DrainingExpeditedQueueResetsInterruption)
{
	struct cli_command_job job{};
	struct react_action action{};
	ASSERT_EQ(cli_command_job_init(&job), 0);
	EXPECT_EQ(cli_command_job_expedite_prompts(&job), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, "first", nullptr), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, "second", nullptr), 0);
	ASSERT_EQ(cli_command_job_expedite_prompts(&job), 1);
	ASSERT_EQ(cli_command_job_drain(&job, &action, 0), 1);
	EXPECT_EQ(cli_command_job_prompt_pending(&job), 1);
	ASSERT_EQ(cli_command_job_drain(&job, &action, 0), 1);
	EXPECT_EQ(cli_command_job_prompt_pending(&job), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, "next", nullptr), 0);
	EXPECT_EQ(cli_command_job_prompt_pending(&job), 0);
	cli_command_job_cleanup(&job);
}

TEST(CliCommandPrompts, SnapshotRevisionTracksReplacementsAndBothConsumers)
{
	struct cli_command_job job NB_CLEANUP(cli_command_job_cleanup) = {};
	ASSERT_EQ(cli_command_job_init(&job), 0);
	int64_t revision = 0;
	char *item NB_CLEANUP(nb_charp_cleanup) = nullptr;
	size_t total = 0;
	auto snapshot = [&]() {
		nb_charp_cleanup(&item);
		return cli_command_job_prompts_copy_since(&job, &item, 1, &total, &revision);
	};

	EXPECT_EQ(snapshot(), NB_ERR_AGAIN);
	ASSERT_EQ(cli_command_job_prompt(&job, "first", nullptr), 0);
	ASSERT_EQ(snapshot(), 0);
	EXPECT_EQ(total, 1U);
	EXPECT_STREQ(item, "first");
	EXPECT_EQ(snapshot(), NB_ERR_AGAIN);
	EXPECT_EQ(item, nullptr);

	struct react_action action{};
	ASSERT_EQ(cli_command_job_drain(&job, &action, 0), 1);
	ASSERT_EQ(cli_command_job_prompt(&job, "second payload", "second"), 0);
	ASSERT_EQ(snapshot(), 0);
	EXPECT_EQ(total, 1U);
	EXPECT_STREQ(item, "second");
	char *pending NB_CLEANUP(nb_charp_cleanup) = cli_command_job_take_prompt(&job, nullptr);
	ASSERT_STREQ(pending, "second payload");
	EXPECT_EQ(snapshot(), 0);
	EXPECT_EQ(total, 0U);
	EXPECT_EQ(snapshot(), NB_ERR_AGAIN);
}

TEST(CliCommandPrompts, CopyRejectsOccupiedSlotsAndPreservesTheirOwners)
{
	struct cli_command_job job{};
	ASSERT_EQ(cli_command_job_init(&job), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, "queued", nullptr), 0);
	char *retained NB_CLEANUP(nb_charp_cleanup) = strdup("retained");
	ASSERT_NE(retained, nullptr);
	char *items[2] = {retained, nullptr};
	size_t total = 17;

	EXPECT_EQ(cli_command_job_prompts_copy(&job, items, 2, &total), NB_ERR_EXISTS);
	EXPECT_EQ(items[0], retained);
	EXPECT_STREQ(items[0], "retained");
	EXPECT_EQ(items[1], nullptr);
	EXPECT_EQ(total, 17U);
	EXPECT_EQ(cli_command_job_prompts_copy(&job, nullptr, 0, &total), 0);
	EXPECT_EQ(total, 1U);
	cli_command_job_cleanup(&job);
}

TEST_F(CliUiTest, QueuePreservesDisplayTextForSteeringAndNextTurn)
{
	struct cli_command_job job;
	struct react_action action{};
	ASSERT_EQ(cli_command_job_init(&job), 0);
	const char *model_input = "Inspect [Image #1] [Image: /tmp/attachment.png]";
	const char *display_input = "Inspect [Image #1]";
	ASSERT_EQ(cli_command_job_prompt(&job, model_input, display_input), 0);
	ASSERT_EQ(cli_command_job_prompt(&job, model_input, display_input), 0);
	char *snapshot[1] = {nullptr};
	size_t total = 0;
	ASSERT_EQ(cli_command_job_prompts_copy(&job, snapshot, 1, &total), 0);
	EXPECT_EQ(total, 2U);
	EXPECT_STREQ(snapshot[0], display_input);
	free(snapshot[0]);
	ASSERT_EQ(cli_command_job_drain(&job, &action, 0), 1);
	cJSON *payload = cJSON_Parse(action.payload_json);
	ASSERT_NE(payload, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "text")), model_input);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(payload, "display_text")),
		     display_input);
	cJSON_Delete(payload);
	char *display = nullptr;
	char *pending = cli_command_job_take_prompt(&job, &display);
	ASSERT_NE(pending, nullptr);
	ASSERT_NE(display, nullptr);
	EXPECT_STREQ(pending, model_input);
	EXPECT_STREQ(display, display_input);
	free(pending);
	free(display);
	display = reinterpret_cast<char *>(1);
	EXPECT_EQ(cli_command_job_take_prompt(&job, &display), nullptr);
	EXPECT_EQ(display, nullptr);
	cli_command_job_cleanup(&job);
}

TEST_F(CliUiTest, StructuredDirectoryApprovalIncludesTheCombinedAccess)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	struct tool_operation operation = {};
	operation.kind = TOOL_OP_PATH_DELETE;
	operation.tool_name = "request_permissions";
	operation.principal = "*";
	operation.target = "/workspace/project";
	operation.scope = "session";
	operation.path_access = TOOL_PATH_ACCESS_ALL;
	enum tool_operation_verdict verdict = TOOL_OP_DENY;
	std::string input = "{\"type\":\"interaction.response\",\"request_id\":"
			    "\"interaction-1\",\"data\":{\"decision\":\"session\"}}\n";
	std::string output = run_structured_interaction(
		&ctx, input, [&] { verdict = cli_approval_operation_callback(&operation, &ctx); });
	EXPECT_EQ(verdict, TOOL_OP_SESSION);
	cJSON *event = find_json_event(output, "interaction.request");
	ASSERT_NE(event, nullptr);
	cJSON *payload = cJSON_GetObjectItem(cJSON_GetObjectItem(event, "data"), "request");
	ASSERT_NE(payload, nullptr);
	EXPECT_STREQ(cJSON_GetObjectItem(payload, "operation")->valuestring, "directory_access");
	EXPECT_STREQ(cJSON_GetObjectItem(payload, "access")->valuestring, "read/write/delete");
	EXPECT_STREQ(cJSON_GetObjectItem(payload, "scope")->valuestring, "session");
	cJSON_Delete(event);
}

TEST_F(CliUiTest, OptionalStructuredQuestionExpiresWithoutAReply)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	const char *choices[] = {"red", "blue"};
	ask_user_options options{};
	options.optional = 1;
	options.timeout_seconds = 1;
	options.recommended_count = 1;
	options.recommended_indices[0] = 1;
	char **answers = nullptr;
	int count = 0;
	int rc = 0;
	std::string output = run_structured_interaction(
		&ctx, "",
		[&] {
			rc = cli_question_callback("Pick", choices, 2, "single", 1, 1, &options,
						   &answers, &count, &ctx);
		},
		[](int) { std::this_thread::sleep_for(std::chrono::milliseconds(1400)); });
	EXPECT_EQ(rc, NB_ERR_TIMEOUT);
	EXPECT_EQ(answers, nullptr);
	EXPECT_EQ(count, 0);
	cJSON *event = find_json_event(output, "interaction.request");
	ASSERT_NE(event, nullptr);
	cJSON *request = cJSON_GetObjectItem(cJSON_GetObjectItem(event, "data"), "request");
	EXPECT_EQ(cJSON_GetObjectItem(request, "timeout_seconds")->valueint, 1);
	EXPECT_EQ(cJSON_GetArrayItem(cJSON_GetObjectItem(request, "recommended_indices"), 0)
			  ->valueint,
		  1);
	cJSON_Delete(event);
	EXPECT_NE(output.find("timeout_recommended"), std::string::npos);
	EXPECT_EQ(output.find("interaction.cancelled"), std::string::npos);
}

TEST_F(CliUiTest, StructuredEditingActivityPreventsAutomaticFallback)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	ask_user_options options{};
	options.optional = 1;
	options.timeout_seconds = 1;
	char **answers = nullptr;
	int count = 0;
	int rc = 0;
	std::string output = run_structured_interaction(
		&ctx, "{\"type\":\"interaction.progress\",\"request_id\":\"interaction-1\"}\n",
		[&] {
			rc = cli_question_callback("Describe", nullptr, 0, "single", 0, 0, &options,
						   &answers, &count, &ctx);
		},
		[](int fd) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1400));
			const char *reply = "{\"type\":\"interaction.response\","
					    "\"request_id\":\"interaction-1\",\"data\":{"
					    "\"answers\":[\"custom\"]}}\n";
			(void)write(fd, reply, strlen(reply));
		});
	ASSERT_EQ(rc, 0);
	ASSERT_EQ(count, 1);
	EXPECT_STREQ(answers[0], "custom");
	free(answers[0]);
	free(answers);
	EXPECT_EQ(output.find("timeout_no_input"), std::string::npos);
}

TEST_F(CliUiTest, StaleReplyDoesNotDisableNextQuestionDeadline)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	ask_user_options options{};
	options.optional = 1;
	options.timeout_seconds = 1;
	char **answers = nullptr;
	int count = 0;
	int rc = 0;
	std::string output = run_structured_interaction(
		&ctx,
		"{\"type\":\"interaction.response\",\"request_id\":\"expired\","
		"\"data\":{\"answers\":[\"late\"]}}\n",
		[&] {
			rc = cli_question_callback("New question", nullptr, 0, "single", 0, 0,
						   &options, &answers, &count, &ctx);
		},
		[](int) { std::this_thread::sleep_for(std::chrono::milliseconds(1400)); });
	EXPECT_EQ(rc, NB_ERR_TIMEOUT);
	EXPECT_EQ(answers, nullptr);
	EXPECT_NE(output.find("interaction.invalid_response"), std::string::npos);
	EXPECT_NE(output.find("timeout_no_input"), std::string::npos);
	EXPECT_TRUE(cli_interaction_is_frame(
		"{\"type\":\"interaction.response\",\"request_id\":\"expired\",\"data\":{}}"));
	EXPECT_FALSE(cli_interaction_is_frame("Hello"));
}

TEST_F(CliUiTest, RequiredStructuredQuestionObservesRuntimeCancellation)
{
	ctx.presentation_mode = CLI_PRESENT_EVENTS_JSON;
	ctx.event_cb = cli_runtime_events_callback;
	ctx.event_user_data = &ctx;
	nb_cancel cancel{};
	ask_user_options options{};
	options.cancel_token = &cancel;
	char **answers = nullptr;
	int count = 0;
	int rc = 0;
	std::string output = run_structured_interaction(
		&ctx, "",
		[&] {
			rc = cli_question_callback("Required", nullptr, 0, "single", 0, 0, &options,
						   &answers, &count, &ctx);
		},
		[&cancel](int) {
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			nb_cancel_request(&cancel);
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
		});
	EXPECT_EQ(rc, NB_ERR_CANCELLED);
	EXPECT_EQ(answers, nullptr);
	EXPECT_EQ(ctx.input->input_cancel_token, nullptr);
	EXPECT_NE(output.find("interaction.cancelled"), std::string::npos);
	EXPECT_EQ(output.find("timeout_no_input"), std::string::npos);
}
