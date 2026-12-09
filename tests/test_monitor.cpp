#include "agent/tools/exec_tool.h"
#include "agent/tools/exec_jobs.h"
#include "agent/tool_runtime.h"
#include "permission/context.h"
#include <nb/cleanup.h>
#include <nb/utf8.h>
#include "cJSON.h"

#include <gtest/gtest.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

class MonitorTest : public ::testing::Test {
protected:
	void SetUp() override
	{
		tool_registry_init(nullptr, &registry);
		ASSERT_EQ(exec_tool_init(&registry, nullptr, nullptr), 0);
		tool_result_init(&result);
		context.memory_session_id = 42;
		context.turn_id = "monitor-turn";
		result.runtime = &context;
		ASSERT_EQ(exec_tool_jobs_acquire(&registry, &jobs), 0);
	}

	void TearDown() override
	{
		tool_result_cleanup(&result);
		exec_tool_jobs_release(&jobs);
		tool_registry_cleanup(&registry);
	}

	int run(const char *tool, cJSON *args)
	{
		char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(args);
		return tool_exec(&registry, tool, json, &result);
	}

	std::string start(const char *command = "sleep 10")
	{
		cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON_AddStringToObject(args, "command", command);
		cJSON_AddBoolToObject(args, "background", true);
		cJSON_AddNumberToObject(args, "yield_time_ms", 0);
		EXPECT_EQ(run("exec", args), 0) << result.text.ptr;
		const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "session_id"));
		return id ? id : "";
	}

	int watch(const char *command, double timeout = 300000)
	{
		cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON_AddStringToObject(args, "command", command);
		cJSON_AddNumberToObject(args, "timeout_ms", timeout);
		return run("monitor", args);
	}

	int wait(const std::string &target, int duration = 3000)
	{
		cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON_AddStringToObject(args, "session_id", target.c_str());
		cJSON_AddStringToObject(args, "action", "wait");
		cJSON_AddNumberToObject(args, "wait_ms", duration);
		return run("background", args);
	}

	std::string result_id()
	{
		const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "session_id"));
		return id ? id : "";
	}

	bool await_watch(const std::string &id, const char *text, bool ended = false)
	{
		auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		while (std::chrono::steady_clock::now() < deadline) {
			cJSON *status NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
			if (exec_tool_job_read(&registry, 42, id.c_str(), &status) != 0)
				return false;

			const char *output = cJSON_GetStringValue(cJSON_GetObjectItem(status, "stdout"));
			const char *state = cJSON_GetStringValue(cJSON_GetObjectItem(status, "status"));
			if (output && strstr(output, text) && state &&
			    (!ended || strcmp(state, "running"))) {
				exec_jobs_update(id.c_str(), jobs.jobs);
				return true;
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}

		return false;
	}

	tool_registry registry{};
	tool_result result{};
	tool_runtime_context context{};
	exec_tool_jobs_handle jobs{};
};

TEST_F(MonitorTest, StandaloneWatcherCollectsEventsWithoutHoldingFinalization)
{
	ASSERT_EQ(watch("sleep .2; printf 'standalone event\n'; sleep 10"), 0);
	cJSON *empty NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	auto began = std::chrono::steady_clock::now();
	ASSERT_EQ(exec_jobs_collect(jobs.jobs, 42, context.turn_id, true, nullptr, nullptr,
		&empty, nullptr), 0);
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::milliseconds(100));
	EXPECT_EQ(cJSON_GetArraySize(empty), 0);
	auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	while (!exec_jobs_monitor_pending(jobs.jobs, 42) &&
	       std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

	ASSERT_TRUE(exec_jobs_monitor_pending(jobs.jobs, 42));
	cJSON *events NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(exec_jobs_monitor_collect(jobs.jobs, 42, &events), 0);
	ASSERT_EQ(cJSON_GetArraySize(events), 1);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(events, 0),
		"text")), "standalone event");
	EXPECT_FALSE(exec_jobs_monitor_pending(jobs.jobs, 42));
}

TEST_F(MonitorTest, ObservationWakesWaitWithoutStoppingTargetOrConsumingOutput)
{
	std::string target = start("printf target-output; sleep 10");
	ASSERT_FALSE(target.empty());
	ASSERT_EQ(watch("sleep .15; printf 'transfer stalled\n'; sleep 10"), 0);
	std::string monitor = result_id();
	auto began = std::chrono::steady_clock::now();
	ASSERT_EQ(wait(target), 0);
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(2));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "status")), "running");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "stdout")), "target-output");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "wait_reason")), "monitor_event");
	cJSON *events = cJSON_GetObjectItem(result.data, "monitor_events");
	ASSERT_EQ(cJSON_GetArraySize(events), 1);
	cJSON *event = cJSON_GetArrayItem(events, 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(event, "text")), "transfer stalled");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(event, "session_id")), monitor.c_str());
	ASSERT_EQ(wait(target, 100), 0);
	EXPECT_FALSE(cJSON_HasObjectItem(result.data, "monitor_events"));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "stdout")), "");
}

TEST_F(MonitorTest, TurnEndCollectionReturnsAnObservationBeforeTargetExit)
{
	std::string target = start();
	ASSERT_EQ(watch("sleep .15; printf 'zero transferred bytes\n'; sleep 10"), 0);
	cJSON *records NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	bool pending = false;
	auto began = std::chrono::steady_clock::now();
	ASSERT_EQ(exec_jobs_collect(jobs.jobs, 42, context.turn_id, true, nullptr, nullptr,
		&records, &pending), 0);
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(2));
	EXPECT_TRUE(pending);
	ASSERT_EQ(cJSON_GetArraySize(records), 1);
	cJSON *event = cJSON_GetArrayItem(records, 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(event, "record_type")), "monitor");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(event, "text")), "zero transferred bytes");
	cJSON *status NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(exec_tool_job_read(&registry, 42, target.c_str(), &status), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(status, "status")), "running");
}

TEST_F(MonitorTest, PartialLinesWaitForNewlineAndAreDeliveredOnce)
{
	std::string target = start();
	ASSERT_EQ(watch("printf partial; sleep .25; printf ' line\n'; sleep 10"), 0);
	ASSERT_EQ(wait(target, 100), 0);
	EXPECT_FALSE(cJSON_HasObjectItem(result.data, "monitor_events"));
	ASSERT_EQ(wait(target), 0);
	cJSON *event = cJSON_GetArrayItem(cJSON_GetObjectItem(result.data, "monitor_events"), 0);
	ASSERT_NE(event, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(event, "text")), "partial line");
}

TEST_F(MonitorTest, QuietMonitorDoesNotImposeARuntimeLimitOnTarget)
{
	std::string target = start();
	ASSERT_EQ(watch("sleep 10"), 0);
	auto began = std::chrono::steady_clock::now();
	ASSERT_EQ(wait(target, 200), 0);
	EXPECT_GE(std::chrono::steady_clock::now() - began, std::chrono::milliseconds(180));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "status")), "running");
	EXPECT_FALSE(cJSON_HasObjectItem(result.data, "monitor_events"));
}

TEST_F(MonitorTest, MonitorDeadlineNotifiesWithoutKillingTarget)
{
	std::string target = start();
	ASSERT_EQ(watch("sleep 10", 100), 0);
	ASSERT_EQ(wait(target), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "status")), "running");
	cJSON *event = cJSON_GetArrayItem(cJSON_GetObjectItem(result.data, "monitor_events"), 0);
	ASSERT_NE(event, nullptr);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(event, "kind")), "ended");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(event, "status")), "timed_out");
}

TEST_F(MonitorTest, FailedMonitorFlushesLastLineAndPreservesDiagnostics)
{
	std::string target = start();
	ASSERT_EQ(watch("printf last-line; printf diagnostic >&2; exit 7"), 0);
	std::string monitor = result_id();
	ASSERT_EQ(wait(target), 0);
	cJSON *events = cJSON_GetObjectItem(result.data, "monitor_events");
	ASSERT_EQ(cJSON_GetArraySize(events), 2);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(events, 0), "text")),
		"last-line");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetArrayItem(events, 1), "exit_code")), 7);
	cJSON *details NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(exec_tool_job_read(&registry, 42, monitor.c_str(), &details), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(details, "stderr")), "diagnostic");
}

TEST_F(MonitorTest, IndependentWatcherSurvivesUnrelatedJobExit)
{
	std::string target = start("sleep .2");
	ASSERT_EQ(watch("sleep 10"), 0);
	std::string monitor = result_id();
	ASSERT_EQ(wait(target), 0);
	ASSERT_EQ(wait(monitor, 100), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "status")), "running");
}

TEST_F(MonitorTest, KillingMonitorLeavesTargetAliveAndTurnCancellationStopsBoth)
{
	std::string target = start();
	ASSERT_EQ(watch("sleep 10"), 0);
	std::string monitor = result_id();
	ASSERT_EQ(exec_jobs_stop(jobs.jobs, 42, monitor.c_str()), 0);
	ASSERT_EQ(wait(target), 0);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "status")), "running");
	ASSERT_EQ(watch("sleep 10"), 0);
	monitor = result_id();
	exec_jobs_cancel_turn(jobs.jobs, 42, context.turn_id);
	ASSERT_EQ(wait(target), 0);
	EXPECT_STRNE(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "status")), "running");
	ASSERT_EQ(wait(monitor), 0);
	EXPECT_STRNE(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "status")), "running");
}

TEST_F(MonitorTest, IndependentWatchersDeliverOnlyToTheirConversation)
{
	ASSERT_EQ(watch("sleep .15; printf 'independent observation\\n'; sleep 10"), 0);
	std::string monitor = result_id();
	context.memory_session_id = 43;
	EXPECT_EQ(wait(monitor, 0), NB_ERR_NOT_FOUND);
	context.memory_session_id = 42;
	std::string unrelated = start();
	ASSERT_EQ(wait(unrelated), 0);
	ASSERT_GT(cJSON_GetArraySize(cJSON_GetObjectItem(result.data, "monitor_events")), 0);
	cJSON *other NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(exec_jobs_monitor_collect(jobs.jobs, 43, &other), 0);
	EXPECT_EQ(cJSON_GetArraySize(other), 0);
}

TEST_F(MonitorTest, InvalidArgumentsDoNotStartWatchers)
{
	for (double duration : {0.0, -1.0, 1.5, 1800001.0}) {
		EXPECT_EQ(watch("printf invalid", duration), NB_ERR_INVAL);
	}

	EXPECT_EQ(tool_exec(&registry, "monitor",
		R"({"command":"sleep 10","background":false})", &result), NB_ERR_INVAL);
	EXPECT_EQ(tool_exec(&registry, "monitor",
		R"({"command":"sleep 10","timeout_ms":1,"timeout_ms":0})", &result), NB_ERR_INVAL);
	EXPECT_EQ(tool_exec(&registry, "monitor",
		R"({"command":"sleep 10","session_id":"not-a-target"})", &result), NB_ERR_INVAL);
	cJSON *listed NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(exec_tool_jobs_list(&registry, 42, &listed), 0);
	EXPECT_EQ(cJSON_GetArraySize(listed), 0);
}

TEST_F(MonitorTest, OutputFloodKeepsLatestObservationAndEndedWithAccurateOmissions)
{
	std::string target = start();
	ASSERT_EQ(watch("i=0; while [ $i -lt 100 ]; do printf 'line\n'; i=$((i+1)); done; "
		"printf 'DOWNLOAD_STALLED\n'; exit 7"), 0);
	std::string monitor = result_id();
	ASSERT_TRUE(await_watch(monitor, "DOWNLOAD_STALLED", true));
	ASSERT_EQ(wait(target), 0);

	cJSON *events = cJSON_GetObjectItem(result.data, "monitor_events");
	ASSERT_EQ(cJSON_GetArraySize(events), 16);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetArrayItem(events, 0),
		"omitted_events")), 86);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(events, 14),
		"text")), "DOWNLOAD_STALLED");
	cJSON *ended = cJSON_GetArrayItem(events, 15);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(ended, "kind")), "ended");
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(ended, "exit_code")), 7);
	ASSERT_EQ(wait(target, 0), 0);
	EXPECT_FALSE(cJSON_HasObjectItem(result.data, "monitor_events"));
}

TEST_F(MonitorTest, OmissionCountSurvivesLaterEvictionsAndResetsAfterCollection)
{
	ASSERT_EQ(watch("i=0; while [ $i -lt 20 ]; do printf 'first\n'; i=$((i+1)); done; "
		"printf 'first-ready\n'; read first; "
		"i=0; while [ $i -lt 20 ]; do printf 'second\n'; i=$((i+1)); done; "
		"printf 'second-ready\n'; read second; printf 'last\n'"), 0);
	std::string monitor = result_id();
	ASSERT_TRUE(await_watch(monitor, "first-ready"));
	ASSERT_EQ(exec_jobs_write(jobs.jobs, 42, monitor.c_str(), "release\n", 8), 0);
	ASSERT_TRUE(await_watch(monitor, "second-ready"));
	cJSON *events NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(exec_jobs_monitor_collect(jobs.jobs, 42, &events), 0);
	ASSERT_EQ(cJSON_GetArraySize(events), 16);
	EXPECT_EQ(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetArrayItem(events, 0),
		"omitted_events")), 26);
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(events, 15),
		"text")), "second-ready");
	ASSERT_EQ(exec_jobs_write(jobs.jobs, 42, monitor.c_str(), "release\n", 8), 0);
	ASSERT_TRUE(await_watch(monitor, "last", true));
	cJSON *final NB_CLEANUP(cJSON_DeleteOwner) = nullptr;
	ASSERT_EQ(exec_jobs_monitor_collect(jobs.jobs, 42, &final), 0);
	ASSERT_EQ(cJSON_GetArraySize(final), 2);
	EXPECT_FALSE(cJSON_HasObjectItem(cJSON_GetArrayItem(final, 0), "omitted_events"));
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(final, 1),
		"kind")), "ended");
}

TEST_F(MonitorTest, ActiveWatcherLimitRejectsAnExtraWatcher)
{
	std::string target = start();
	for (int count = 0; count < 8; count++) {
		ASSERT_EQ(watch("sleep 10"), 0);
	}

	EXPECT_EQ(watch("sleep 10"), NB_ERR_AGAIN);
	cJSON *error = cJSON_GetObjectItem(result.envelope, "error");
	EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(error, "code")), "monitor_limit");
}

TEST_F(MonitorTest, LongUnicodeLineIsTruncatedAtACharacterBoundary)
{
	std::string target = start();
	std::string line;
	for (int i = 0; i < 2000; i++) {
		line += "进";
	}

	std::string command = "printf '" + line + "\n'; sleep 10";
	ASSERT_EQ(watch(command.c_str()), 0);
	ASSERT_EQ(wait(target), 0);
	cJSON *event = cJSON_GetArrayItem(cJSON_GetObjectItem(result.data, "monitor_events"), 0);
	ASSERT_NE(event, nullptr);
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItem(event, "text"));
	ASSERT_NE(text, nullptr);
	EXPECT_LE(strlen(text), 4096u);
	EXPECT_EQ(nb_utf8_validate(nb_str_from_cstr(text), nullptr), NB_UTF8_OK);
	EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(event, "line_truncated")));
}

struct MonitorReview {
	int calls = 0;
	tool_operation_verdict verdict = TOOL_OP_DENY;
};

static int review_monitor(const tool_operation *, permission_review *review, void *opaque)
{
	auto *state = static_cast<MonitorReview *>(opaque);
	state->calls++;
	review->verdict = state->verdict;
	std::snprintf(review->reason, sizeof(review->reason), "Monitor policy regression");
	return 0;
}

static void monitor_permissions_cleanup(tool_context **context)
{
	tool_context_destroy(*context);
	*context = nullptr;
}

TEST(MonitorPermissionTest, FullAndRestrictedPoliciesUseSharedReviewAndPreserveDeniedFiles)
{
	struct PolicyCase {
		permission_policy policy;
		bool adapter;
		bool allow;
		bool reuse = false;
	};

	const PolicyCase cases[] = {
		{{PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER}, false, true},
		{{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER}, true, true},
		{{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER}, true, true, true},
		{{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER}, true, false},
		{{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER}, false, false},
		{{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL}, true, true},
		{{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL}, true, false},
		{{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL}, false, false},
		{{PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER}, true, false},
		{{PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER}, false, false},
		{{PERMISSION_WORKSPACE, PERMISSION_NEVER, PERMISSION_USER}, true, false},
	};

	for (const auto &item : cases) {
		SCOPED_TRACE(::testing::Message() << item.policy.access << "/" <<
			item.policy.approval << "/" << item.policy.reviewer << " adapter=" <<
			item.adapter << " allow=" << item.allow);
		char directory[] = "/tmp/morph_monitor_policy_XXXXXX";
		ASSERT_NE(mkdtemp(directory), nullptr);
		std::string marker = std::string(directory) + "/marker";
		std::ofstream(marker) << "unchanged";
		{
			tool_context *permissions NB_CLEANUP(monitor_permissions_cleanup) =
				tool_context_create(nullptr, directory, directory);
			ASSERT_NE(permissions, nullptr);
			permission_policy full{PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
			ASSERT_EQ(tool_context_set_permission_policy(permissions, &full), 0);
			tool_registry registry NB_CLEANUP(tool_registry_cleanup) = {};
			tool_registry_init(nullptr, &registry);
			ASSERT_EQ(exec_tool_init(&registry, permissions, nullptr), 0);
			tool_result result NB_CLEANUP(tool_result_cleanup) = {};
			tool_result_init(&result);
			ASSERT_EQ(tool_exec(&registry, "exec",
				R"({"command":"sleep 10","background":true,"yield_time_ms":0})",
				&result), 0);
			std::string target = cJSON_GetStringValue(cJSON_GetObjectItem(result.data,
				"session_id"));
			ASSERT_EQ(tool_context_set_permission_policy(permissions, &item.policy), 0);
			MonitorReview state;
			state.verdict = item.reuse ? TOOL_OP_SESSION :
				item.allow ? TOOL_OP_ALLOW : TOOL_OP_DENY;
			if (item.adapter) {
				tool_context_set_review_adapters(permissions, review_monitor, &state,
					review_monitor, &state);
			}

			cJSON *args NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			std::string command = "printf changed > '" + marker +
				"'; printf 'probe finished\n'; sleep 10";
			cJSON_AddStringToObject(args, "command", command.c_str());
			cJSON_AddBoolToObject(args, "host", !item.reuse);
			if (item.reuse)
				cJSON_AddStringToObject(args, "workdir", "/");

			char *json NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(args);
			int rc = tool_exec(&registry, "monitor", json, &result);
			if (item.allow) {
				ASSERT_EQ(rc, 0) << result.text.ptr;
				std::string request = "{\"action\":\"wait\",\"session_id\":\"" +
					target + "\",\"wait_ms\":3000}";
				ASSERT_EQ(tool_exec(&registry, "background", request.c_str(), &result), 0);
				ASSERT_TRUE(cJSON_HasObjectItem(result.data, "monitor_events"));
				if (item.reuse) {
					tool_context_set_review_adapters(permissions, nullptr, nullptr,
						nullptr, nullptr);
					EXPECT_EQ(tool_exec(&registry, "monitor", json, &result), 0);
				}

			} else {
				EXPECT_TRUE(rc == NB_ERR_PERMISSION || rc == NB_ERR_NOT_PERMITTED);
			}

			EXPECT_EQ(state.calls, item.adapter && item.policy.approval != PERMISSION_NEVER ? 1 : 0);
			std::string contents;
			std::ifstream(marker) >> contents;
			EXPECT_EQ(contents, item.allow ? "changed" : "unchanged");
		}

		std::filesystem::remove_all(directory);
	}
}

}
