#include <gtest/gtest.h>
#include "agent/tool.h"
#include "agent/react_tool_worker.h"
#include "agent/tool_runtime.h"
#include <nb/time.h>
#include "runtime/tool_concurrency.h"
#include "test_timing.h"

#include <nb/cleanup.h>
#include <nb/file.h>
#include <nb/process.h>
#include <nb/thread.h>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

namespace
{

using namespace std::chrono_literals;

struct Permit {
	tool_concurrency_permit token{};
	Permit() = default;
	Permit(const Permit &) = delete;
	Permit &operator=(const Permit &) = delete;
	~Permit()
	{
		reset();
	}

	void reset()
	{
		if (token.lease)
			token.release(token.lease);

		token = {};
	}
};

class ToolConcurrencyTest : public testing::Test
{
      protected:
	tool_concurrency *controller = nullptr;
	tool_runtime_context context{};
	std::unique_ptr<config> settings = std::make_unique<config>();

	void SetUp() override
	{
		ASSERT_EQ(NB_OK, tool_concurrency_open(&controller));
		tool_concurrency_bind(&context, controller);
		context.config = settings.get();
		settings->concurrency.group_count = 1;
		settings->concurrency.groups[0] = {"test", 1, 12, 4, 0};
	}

	void TearDown() override
	{
		tool_concurrency_stop(controller);
		tool_concurrency_free(controller);
	}

	int take(Permit &permit, const char *tool, int max = 0, const char *group = "test")
	{
		return context.acquire(&context, tool, group, max, &permit.token);
	}

	bool wait_for_queue(int count)
	{
		auto deadline = std::chrono::steady_clock::now() + 2s * morph_test_timeout_scale();
		while (std::chrono::steady_clock::now() < deadline) {
			tool_concurrency_status status{};
			if (tool_concurrency_snapshot(controller, "test", &status) == NB_OK &&
			    status.queued == count)
				return true;

			std::this_thread::sleep_for(1ms);
		}

		return false;
	}
};

TEST_F(ToolConcurrencyTest, UnconfiguredToolsAndIndependentGroups)
{
	Permit plain, active, other, standalone;
	EXPECT_EQ(0, context.concurrency_queue_seconds(&context, "plain", "", 0));
	ASSERT_EQ(NB_OK, take(plain, "plain", 0, ""));
	EXPECT_EQ(nullptr, plain.token.lease);
	ASSERT_EQ(NB_OK, take(active, "first"));
	ASSERT_EQ(NB_OK, take(other, "second", 0, "different"));
	ASSERT_EQ(NB_OK, take(standalone, "third", 2, ""));
	EXPECT_NE(nullptr, standalone.token.lease);
}

TEST_F(ToolConcurrencyTest, TenWorkersRespectFifoAndCancellation)
{
	Permit active;
	ASSERT_EQ(NB_OK, take(active, "first"));
	std::vector<int> order;
	std::vector<std::future<int>> jobs;
	nb_cancel token{};
	nb_cancel_init(&token);
	for (int i = 0; i < 10; i++) {
		jobs.push_back(std::async(std::launch::async, [&, i]() {
			auto child = context;
			child.http.cancel_token = i == 4 ? &token : nullptr;
			Permit permit;
			int rc = child.acquire(&child, "transform", "test", 0, &permit.token);
			if (rc == NB_OK)
				order.push_back(i);

			return rc;
		}));
		EXPECT_TRUE(wait_for_queue(i + 1));
	}

	nb_cancel_request(&token);
	EXPECT_TRUE(wait_for_queue(9));
	active.reset();
	for (size_t i = 0; i < jobs.size(); i++)
		EXPECT_EQ(i == 4 ? NB_ERR_CANCELLED : NB_OK, jobs[i].get());

	EXPECT_EQ((std::vector<int>{0, 1, 2, 3, 5, 6, 7, 8, 9}), order);
	EXPECT_TRUE(wait_for_queue(0));
}

TEST_F(ToolConcurrencyTest, ToolCeilingAndGroupLimitBothApply)
{
	settings->concurrency.groups[0] = {"test", 2, 1, 4, 0};
	settings->concurrency.tool_count = 1;
	settings->concurrency.tools[0] = {"depth", "test", 2};
	Permit first, second, third, fourth;
	ASSERT_EQ(NB_OK, take(first, "depth", 1, "old"));
	auto next =
		std::async(std::launch::async, [&]() { return take(second, "depth", 1, "old"); });
	EXPECT_TRUE(wait_for_queue(1));
	EXPECT_EQ(NB_OK, take(third, "upscale"));
	EXPECT_EQ(NB_ERR_BUSY, take(fourth, "upscale"));
	first.reset();
	EXPECT_EQ(NB_OK, next.get());
	EXPECT_TRUE(wait_for_queue(0));
}

TEST_F(ToolConcurrencyTest, WaitingBudgetAndShutdown)
{
	settings->concurrency.groups[0].queue_timeout_seconds = 1;
	Permit first, blocked;
	ASSERT_EQ(NB_OK, take(first, "depth"));
	std::vector<std::string> events;
	context.concurrency_event_data = &events;
	context.concurrency_event = [](void *data, const char *name,
				       const tool_concurrency_status *) {
		static_cast<std::vector<std::string> *>(data)->emplace_back(name);
	};
	auto start = std::chrono::steady_clock::now();
	EXPECT_EQ(NB_ERR_TIMEOUT, take(blocked, "later"));
	EXPECT_GE(std::chrono::steady_clock::now() - start, 990ms);
	EXPECT_EQ((std::vector<std::string>{"tool.queued", "tool.queue_timeout"}), events);
	EXPECT_TRUE(wait_for_queue(0));
	auto next = std::async(std::launch::async, [&]() { return take(blocked, "again"); });
	EXPECT_TRUE(wait_for_queue(1));
	tool_concurrency_stop(controller);
	EXPECT_EQ(NB_ERR_CANCELLED, next.get());
	EXPECT_TRUE(wait_for_queue(0));
}

TEST_F(ToolConcurrencyTest, RegistryCopiesShareAdmissionAndKeepAbsoluteDeadline)
{
	struct Observations {
		bool reject = false;
		int calls = 0;
		int64_t deadline = 0;
		bool fail = false;
	} seen;
	tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry child NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	tool_registry_init(nullptr, &child);

	tool_spec spec{};
	spec.name = "media";
	spec.description = "Mock local transform";
	spec.origin = TOOL_ORIGIN_EXT;
	spec.concurrency = {"test", 1};
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.user_data = &seen;
	spec.validate_call = [](void *opaque, const char *, const char *,
				const tool_runtime_context *, bool authorized) -> int {
		auto *state = static_cast<Observations *>(opaque);
		return state->reject && authorized ? NB_ERR_PERMISSION : NB_OK;
	};
	spec.exec = [](const char *, tool_result *result, void *opaque) -> int {
		auto *state = static_cast<Observations *>(opaque);
		const auto *runtime = result->runtime;
		if (!runtime || !runtime->concurrency_permit ||
		    !runtime->concurrency_permit->lease || runtime->worker_deadline_ms)
			return NB_ERR_STATE;

		state->calls++;
		state->deadline = runtime->deadline_ms;
		if (state->fail)
			return NB_ERR_IO;

		return tool_result_success_json_text_copy(result, "{}");
	};
	ASSERT_EQ(NB_OK, tool_register_borrow(&registry, &spec));
	ASSERT_EQ(NB_OK, tool_registry_copy(&child, &registry));
	auto run = [&](tool_runtime_context runtime) {
		tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		result.runtime = &runtime;
		int rc = tool_exec(&child, "media", "{}", &result);
		EXPECT_EQ(&runtime, result.runtime);
		return rc;
	};

	Permit blocking;
	ASSERT_EQ(NB_OK, take(blocking, "another"));
	seen.reject = true;
	EXPECT_EQ(NB_ERR_PERMISSION, run(context));
	seen.reject = false;
	auto capped = context;
	capped.deadline_ms = nb_time_monotonic_ms() + 90;
	capped.worker_deadline_ms = capped.deadline_ms + 1000;
	EXPECT_EQ(NB_ERR_TIMEOUT, run(capped));
	EXPECT_TRUE(wait_for_queue(0));
	EXPECT_EQ(0, seen.calls);

	nb_cancel cancellation{};
	nb_cancel_init(&cancellation);
	auto cancelled = context;
	cancelled.http.cancel_token = &cancellation;
	auto waiting = std::async(std::launch::async, run, cancelled);
	EXPECT_TRUE(wait_for_queue(1));
	nb_cancel_request(&cancellation);
	EXPECT_EQ(NB_ERR_CANCELLED, waiting.get());
	EXPECT_EQ(0, seen.calls);

	capped.deadline_ms = nb_time_monotonic_ms() + 2000 * morph_test_timeout_scale();
	capped.worker_deadline_ms = capped.deadline_ms + 1000;
	auto admitted = std::async(std::launch::async, run, capped);
	EXPECT_TRUE(wait_for_queue(1));
	blocking.reset();
	ASSERT_EQ(NB_OK, admitted.get());
	EXPECT_EQ(1, seen.calls);
	EXPECT_EQ(capped.deadline_ms, seen.deadline);
	nb_cancel_reset(&cancellation);
	cancelled.concurrency_event_data = &cancellation;
	cancelled.concurrency_event = [](void *data, const char *name,
					 const tool_concurrency_status *) {
		if (!strcmp(name, "tool.admitted"))
			nb_cancel_request(static_cast<nb_cancel *>(data));
	};
	EXPECT_EQ(NB_ERR_CANCELLED, run(cancelled));
	EXPECT_EQ(1, seen.calls);
	seen.fail = true;
	EXPECT_EQ(NB_ERR_IO, run(context));
	tool_concurrency_status status{};
	ASSERT_EQ(NB_OK, tool_concurrency_snapshot(controller, "test", &status));
	EXPECT_EQ(0, status.running);
	EXPECT_EQ(0, status.queued);
}

TEST_F(ToolConcurrencyTest, RetiredWorkerKeepsPermitAndPreservesRunningEvent)
{
	struct Probe {
		std::promise<void> started;
		std::promise<void> finish;
		std::vector<std::string> events;
		bool has_arguments = false;
	} probe;
	settings->concurrency.groups[0].max_queue_size = 0;
	tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
	tool_registry_init(nullptr, &registry);
	tool_spec spec{};
	spec.name = "transform";
	spec.title = "Local transform";
	spec.description = "Mock uncooperative transform";
	spec.origin = TOOL_ORIGIN_EXT;
	spec.concurrency = {"test", 1};
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.user_data = &probe;
	spec.exec = [](const char *, tool_result *result, void *data) -> int {
		auto *state = static_cast<Probe *>(data);
		state->started.set_value();
		state->finish.get_future().wait_for(5s * morph_test_timeout_scale());
		return tool_result_success_json_text_copy(result, "{}");
	};
	ASSERT_EQ(NB_OK, tool_register_borrow(&registry, &spec));
	std::unique_ptr<react_context, decltype(&react_context_destroy)> react(
		react_context_create(&registry, nullptr, nullptr, nullptr), react_context_destroy);
	ASSERT_NE(nullptr, react);
	react->tool_runtime = context;
	react->event_user_data = &probe;
	react->event_cb = [](const morph_event *event, void *opaque) -> int {
		auto *state = static_cast<Probe *>(opaque);
		state->events.emplace_back(event->name);
		if (!strcmp(event->name, "tool.running")) {
			state->has_arguments =
				cJSON_IsObject(cJSON_GetObjectItem(event->data, "args")) &&
				cJSON_IsString(cJSON_GetObjectItem(event->data, "toolTitle"));
		}

		return NB_OK;
	};
	std::unique_ptr<async_tool_call, decltype(&react_tool_worker_destroy)> call(
		react_tool_worker_create(&registry, react.get(), "transform", "{}", "call",
					 "provider", nullptr, nullptr),
		react_tool_worker_destroy);
	ASSERT_NE(nullptr, call);
	call->queue_seconds = 4;
	nb_thread *thread = nullptr;
	ASSERT_EQ(NB_OK, react_tool_worker_start(call.get(), &thread, 0));
	react_tool_worker_release(call.get());
	EXPECT_EQ(std::future_status::ready,
		  probe.started.get_future().wait_for(3s * morph_test_timeout_scale()));
	react_tool_worker_retire(react.get(), call.release(), thread);
	Permit other;
	EXPECT_EQ(NB_ERR_BUSY, take(other, "other"));
	probe.finish.set_value();
	react_drain_tools(react.get());
	EXPECT_EQ(NB_OK, take(other, "other"));
	EXPECT_TRUE(probe.has_arguments);
	EXPECT_EQ((std::vector<std::string>{"tool.admitted", "tool.running"}), probe.events);
}

class HostConcurrencyTest : public ToolConcurrencyTest
{
      protected:
	char directory[64] = "/tmp/morph-concurrency-XXXXXX";
	bool has_home = false;
	bool isolated = false;
	std::string original_home;

	void isolate()
	{
		const char *home = getenv("HOME");
		has_home = home != nullptr;
		original_home = home ? home : "";
		ASSERT_NE(nullptr, mkdtemp(directory));
		isolated = true;
		ASSERT_EQ(0, setenv("HOME", directory, 1));
	}

	void SetUp() override
	{
		ToolConcurrencyTest::SetUp();
		settings->concurrency.groups[0] = {"test", 1, 0, 1, 1};
	}

	void TearDown() override
	{
		ToolConcurrencyTest::TearDown();
		if (!isolated)
			return;

		if (has_home)
			EXPECT_EQ(0, setenv("HOME", original_home.c_str(), 1));
		else
			EXPECT_EQ(0, unsetenv("HOME"));

		EXPECT_EQ(NB_OK, nb_file_remove_all(directory, 0, nullptr));
	}
};

TEST_F(HostConcurrencyTest, IndependentProcessAndCrashRecovery)
{
	Permit active;
	if (const char *pid = getenv("MORPH_TEST_RUNNER_PID")) {
		ASSERT_EQ(NB_OK, take(active, "depth", 1));
		ASSERT_NE(nullptr, active.token.track_child);
		ASSERT_EQ(NB_OK, active.token.track_child(active.token.lease,
							  std::strtoll(pid, nullptr, 10)));
		/* Deliberately exit with the slot held and skip all cleanups. */
		_exit(0);
	}

	if (getenv("MORPH_TEST_HOST_CLAIM")) {
		EXPECT_EQ(NB_ERR_BUSY, take(active, "other"));
		settings->concurrency.groups[0].max_concurrency = 2;
		EXPECT_EQ(NB_ERR_STATE, take(active, "other"));
		return;
	}

	ASSERT_NO_FATAL_FAILURE(isolate());
	ASSERT_EQ(NB_OK, take(active, "depth", 1));
	nb_buf exe NB_CLEANUP(nb_buf_cleanup) = {};
	ASSERT_EQ(NB_OK, nb_path_executable(&exe, nullptr));
	const char *args[] = {
		nb_buf_cstr(&exe),
		"--gtest_filter=HostConcurrencyTest.IndependentProcessAndCrashRecovery", nullptr};
	std::string home = std::string("HOME=") + directory;
	const char *env[] = {home.c_str(), "MORPH_TEST_HOST_CLAIM=1", nullptr};
	nb_process_options options{};
	options.argv = args;
	options.env = env;
	options.close_fds = true;
	nb_process *probe NB_CLEANUP(nb_process_cleanup) = nullptr;
	ASSERT_EQ(NB_OK, nb_process_spawn(&options, &probe, nullptr));
	int status = 0;
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {};
	nb_buf errors NB_CLEANUP(nb_buf_cleanup) = {};
	nb_process_exchange_options exchange{};
	exchange.timeout_ms = 10000 * morph_test_timeout_scale();
	exchange.max_output = 32768;
	ASSERT_EQ(NB_OK,
		  nb_process_exchange(probe, "", 0, &exchange, &output, &errors, &status, nullptr));
	EXPECT_EQ(0, status) << nb_buf_cstr(&output) << nb_buf_cstr(&errors);

	/* Keep the runner here so the test can reap it after the independent
	 * lock owner exits without running any cleanup callbacks. */
	active.reset();
	nb_process_cleanup(&probe);
	const char *sleep_args[] = {"/bin/sleep", "60", nullptr};
	options.argv = sleep_args;
	options.new_session = true;
	nb_process *child NB_CLEANUP(nb_process_cleanup) = nullptr;
	ASSERT_EQ(NB_OK, nb_process_spawn(&options, &child, nullptr));
	std::string pid = "MORPH_TEST_RUNNER_PID=" + std::to_string(nb_process_id(child));
	env[1] = pid.c_str();
	options.argv = args;
	ASSERT_EQ(NB_OK, nb_process_spawn(&options, &probe, nullptr));
	ASSERT_EQ(NB_OK,
		  nb_process_exchange(probe, "", 0, &exchange, &output, &errors, &status, nullptr));
	ASSERT_EQ(0, status) << nb_buf_cstr(&output) << nb_buf_cstr(&errors);
	EXPECT_EQ(NB_ERR_BUSY, take(active, "other"));
	nb_process_cleanup(&child);
	ASSERT_EQ(NB_OK, take(active, "other"));
}

TEST_F(HostConcurrencyTest, ConcurrentCreationOfTheFirstHostSlot)
{
	ASSERT_NO_FATAL_FAILURE(isolate());
	/* Separate controller roots contend for fresh lock files just like
	 * independent processes. A lost creation race must become a busy
	 * response, never a missing-file error. Hold the winner to the end. */
	std::promise<void> start;
	auto ready = start.get_future().share();
	std::vector<std::future<int>> jobs;
	struct Root {
		tool_concurrency *owner = nullptr;
		Permit permit;

		~Root()
		{
			permit.reset();
			tool_concurrency_free(owner);
		}
	} roots[12];
	for (auto &root : roots) {
		ASSERT_EQ(NB_OK, tool_concurrency_open(&root.owner));
	}

	for (auto &root : roots) {
		jobs.push_back(std::async(std::launch::async, [&, ready]() {
			auto runtime = context;
			tool_concurrency_bind(&runtime, root.owner);
			ready.wait();
			return runtime.acquire(&runtime, "depth", "test", 1, &root.permit.token);
		}));
	}

	start.set_value();
	unsigned admitted = 0;
	for (auto &job : jobs) {
		int rc = job.get();
		if (rc == NB_OK)
			admitted++;
		else
			EXPECT_EQ(NB_ERR_BUSY, rc);
	}

	EXPECT_EQ(1U, admitted);
}

TEST_F(HostConcurrencyTest, UnsafeDirectoryFailsClosed)
{
	ASSERT_NO_FATAL_FAILURE(isolate());
	std::string path = std::string(directory) + "/.morph";
	ASSERT_EQ(0, symlink(directory, path.c_str()));
	Permit active;
	EXPECT_NE(NB_OK, take(active, "depth"));
	EXPECT_EQ(nullptr, active.token.lease);
}

}
