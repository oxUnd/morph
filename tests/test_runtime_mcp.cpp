#include "test_timing.h"
#include <gtest/gtest.h>
#include <nb/err.h>

extern "C" {
#include "runtime/runtime_internal.h"
#include "runtime/client.h"
#include "http/request.h"
}

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using McpClock = std::chrono::steady_clock;

class RuntimeMcpBackgroundTest : public ::testing::Test {
protected:
	std::string directory;
	std::string config_path;
	std::string db_path;
	struct runtime *instance = nullptr;
	std::mutex event_lock;
	std::vector<std::string> events;

	void SetUp() override
	{
		char pattern[] = "/tmp/morph-mcp-background-XXXXXX";
		ASSERT_NE(mkdtemp(pattern), nullptr);
		directory = pattern;
		config_path = directory + "/config.toml";
		db_path = directory + "/data.db";
		std::ofstream script(directory + "/server.sh");
		script << R"SH(
: > "$2"
while IFS= read -r line; do
 id=$(printf '%s' "$line" | sed -n 's/.*"id":\([0-9]*\).*/\1/p')
 case "$line" in
 *'"method":"server/discover"'*)
   printf '{"jsonrpc":"2.0","id":%s,"error":{"code":-32601,"message":"Method not found"}}\n' "$id"
   ;;
 *'"method":"initialize"'*)
   while [ ! -f "$1" ]; do sleep 0.02; done
   printf '%s\n' '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18","serverInfo":{"name":"mock","version":"1"},"capabilities":{"tools":{},"resources":{},"prompts":{}}}}' | sed "s/\"id\":1/\"id\":$id/"
   ;;
 *'"method":"tools/list"'*)
   if [ "$3" = refresh_hung ]; then
     if [ -f "$2.first-list" ]; then
       : > "$2.refresh-list"
       while :; do sleep 0.02; done
     fi
     : > "$2.first-list"
   fi
   if [ "$3" = large ]; then
     sed "s/\"id\":2/\"id\":$id/" "$(dirname "$1")/large.json"
   elif [ "$3" = invalid ]; then
     printf '%s\n' '{"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"valid","inputSchema":{"type":"object","properties":{}}},{"name":"bad","inputSchema":{"type":"invalid"}}]}}' | sed "s/\"id\":[0-9]*/\"id\":$id/"
   elif [ "$3" = two ]; then
     printf '%s\n' '{"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"first","inputSchema":{"type":"object","properties":{}}},{"name":"second","inputSchema":{"type":"object","properties":{}}}]}}' | sed "s/\"id\":[0-9]*/\"id\":$id/"
   else
     printf '%s\n' '{"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"echo","description":"Mock echo","inputSchema":{"type":"object","properties":{}}}]}}' | sed "s/\"id\":[0-9]*/\"id\":$id/"
   fi
   ;;
 *'"method":"resources/list"'*)
   printf '%s\n' '{"jsonrpc":"2.0","id":3,"result":{"resources":[]}}' | sed "s/\"id\":[0-9]*/\"id\":$id/"
   ;;
 *'"method":"prompts/list"'*)
   if [ "$3" = missing_prompt ]; then
     printf '{"jsonrpc":"2.0","id":%s,"error":{"code":-32601,"message":"Method not found: Unknown method: prompts/list","data":{"detail":"Unknown method: prompts/list"}}}\n' "$id"
   elif [ "$3" = prompt ]; then
     printf '%s\n' '{"jsonrpc":"2.0","id":4,"result":{"prompts":[{"name":"review","arguments":[{"name":"subject","description":"Review subject","required":true}]}]}}' | sed "s/\"id\":[0-9]*/\"id\":$id/"
   else
   printf '%s\n' '{"jsonrpc":"2.0","id":4,"result":{"prompts":[]}}' | sed "s/\"id\":[0-9]*/\"id\":$id/"
   fi
   ;;
 esac
done
)SH";
	}

	void TearDown() override
	{
		runtime_close(instance);
		std::filesystem::remove_all(directory);
	}

	void server(const char *name, int timeout = 0, bool auto_connect = true,
		const char *mode = "valid")
	{
		std::ofstream config(config_path, std::ios::app);
		config << "[[mcp.servers]]\nname = \"" << name << "\"\n"
			<< "transport = \"stdio\"\ncommand = \"/bin/sh\"\nargs = [\""
			<< directory << "/server.sh\", \"" << directory << "/" << name
			<< ".release\", \"" << directory << "/" << name
			<< ".started\", \"" << mode << "\"]\n"
			<< "auto_connect = " << (auto_connect ? "true" : "false") << "\n"
			<< "connect_timeout = " << timeout << "\n";
	}

	int open(bool background = true)
	{
		struct runtime_options options = {};
		options.config_path = config_path.c_str();
		options.db_path = db_path.c_str();
		options.workdir = directory.c_str();
		options.front_name = "test";
		options.auto_connect_mcp = 1;
		options.background_connect_mcp = background;
		options.event_cb = [](const morph_event *event, void *opaque) {
			auto *self = static_cast<RuntimeMcpBackgroundTest *>(opaque);
			char *json = morph_event_json_text_copy(event);
			if (json) {
				std::lock_guard<std::mutex> guard(self->event_lock);
				self->events.emplace_back(json);
				free(json);
			}
			return 0;
		};
		options.event_user_data = this;
		return runtime_open(&options, &instance);
	}

	bool wait(const std::function<bool()> &predicate, int milliseconds = 4000)
	{
		auto deadline = McpClock::now() + std::chrono::milliseconds(milliseconds);
		do {
			if (predicate())
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		} while (McpClock::now() < deadline);
		for (int i = 0; i < runtime_mcp_count(instance); i++) {
			struct runtime_mcp_status status = {};
			runtime_mcp_info(instance, i, &status);
			std::fprintf(stderr, "MCP test timeout: %s state=%d error=%d\n",
				status.config.name, status.state, status.error_code);
		}
		return false;
	}

	bool state(const char *name, enum runtime_mcp_state expected)
	{
		struct runtime_mcp_status status = {};
		return runtime_mcp_find(instance, name, &status) == 0 && status.state == expected;
	}

	void release(const char *name)
	{
		std::ofstream marker(directory + "/" + name + ".release");
	}
};

static void runtime_mcp_client_cleanup(struct runtime_client **owner)
{
	runtime_client_close(*owner);
	*owner = nullptr;
}

TEST_F(RuntimeMcpBackgroundTest, ClientCancelsOnlyItsOwnStalledManagementRequest)
{
	server("manual", 30, false);
	ASSERT_EQ(open(), 0);
	struct runtime_client *client NB_CLEANUP(runtime_mcp_client_cleanup) = nullptr;
	struct runtime_client *observer NB_CLEANUP(runtime_mcp_client_cleanup) = nullptr;
	ASSERT_EQ(runtime_client_open(instance, nullptr, &client), 0);
	struct runtime_client_options observer_options = {};
	observer_options.capabilities = RUNTIME_CLIENT_READ;
	ASSERT_EQ(runtime_client_open(instance, &observer_options, &observer), 0);

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	ASSERT_NE(params, nullptr);
	ASSERT_NE(cJSON_AddStringToObject(params, "name", "manual"), nullptr);
	struct runtime_command read_command = {"read-capabilities", "mcp.tools.list", params};
	ASSERT_EQ(runtime_client_request_copy(observer, &read_command), 0);
	struct runtime_message *denied NB_CLEANUP(runtime_message_cleanup) = nullptr;
	ASSERT_EQ(runtime_client_receive(observer, 2000, &denied), 0);
	ASSERT_NE(denied, nullptr);
	EXPECT_EQ(denied->error_code, NB_ERR_NOT_PERMITTED);
	EXPECT_FALSE(std::filesystem::exists(directory + "/manual.started"));

	struct runtime_command command = {"slow-connect", "mcp.connect", params};
	EXPECT_EQ(runtime_client_request_copy(client, &command), 0);
	EXPECT_TRUE(wait([&] {
		return std::filesystem::exists(directory + "/manual.started");
	}));
	EXPECT_EQ(runtime_client_cancel_request(observer, "slow-connect"), NB_ERR_NOT_FOUND);
	auto started = McpClock::now();
	EXPECT_EQ(runtime_client_cancel_request(client, "slow-connect"), 0);
	struct runtime_message *response NB_CLEANUP(runtime_message_cleanup) = nullptr;
	EXPECT_EQ(runtime_client_receive(client, 2000, &response), 0);
	if (response) {
		EXPECT_EQ(response->kind, RUNTIME_MESSAGE_RESPONSE);
		EXPECT_STREQ(response->id, "slow-connect");
		EXPECT_EQ(response->error_code, NB_ERR_CANCELLED);
	}

	EXPECT_LT(McpClock::now() - started, std::chrono::seconds(2));
	EXPECT_EQ(runtime_client_cancel_request(client, "slow-connect"), NB_ERR_NOT_FOUND);
	runtime_message_cleanup(&response);
	release("manual");
	EXPECT_EQ(runtime_client_request_copy(client, &command), 0);
	EXPECT_EQ(runtime_client_receive(client, 2000, &response), 0);
	if (response) {
		EXPECT_STREQ(response->id, "slow-connect");
		EXPECT_EQ(response->error_code, 0);
	}

}

TEST_F(RuntimeMcpBackgroundTest, ReturnsBeforeSlowServersAndConnectsIndependently)
{
	server("slow");
	server("fast");
	const auto startup_limit = std::chrono::seconds(2 * morph_test_timeout_scale());
	auto start = McpClock::now();
	ASSERT_EQ(open(), 0);
	EXPECT_LT(McpClock::now() - start, startup_limit);
	ASSERT_TRUE(wait([&] {
		return std::filesystem::exists(directory + "/slow.started") &&
			std::filesystem::exists(directory + "/fast.started");
	}));
	EXPECT_TRUE(state("slow", RUNTIME_MCP_CONNECTING));
	EXPECT_EQ(runtime_mcp_connect(instance, "slow"), NB_ERR_AGAIN);
	struct mcp_tool_desc *list = nullptr;
	int count = 0;
	EXPECT_EQ(runtime_mcp_list_tools(instance, "slow", &list, &count), NB_ERR_AGAIN);
	release("fast");
	ASSERT_TRUE(wait([&] { return state("fast", RUNTIME_MCP_READY); }));
	EXPECT_TRUE(state("slow", RUNTIME_MCP_CONNECTING));
	struct tool_desc desc = {};
	EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_fast__echo", &desc), 0);
	EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_slow__echo", &desc), NB_ERR_NOT_FOUND);
	release("slow");
	ASSERT_TRUE(wait([&] { return state("slow", RUNTIME_MCP_READY); }));
	EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_slow__echo", &desc), 0);
}

TEST_F(RuntimeMcpBackgroundTest, PublishesOnlyBetweenTurns)
{
	server("gated", 1);
	ASSERT_EQ(open(), 0);
	nb_mutex_lock(instance->context.execution_lock);
	int before = instance->context.tools.count;
	release("gated");
	bool registering = wait([&] { return state("gated", RUNTIME_MCP_REGISTERING); });
	EXPECT_TRUE(registering);
	/* Waiting for a turn boundary must not consume the connection timeout. */
	std::this_thread::sleep_for(std::chrono::milliseconds(1100));
	EXPECT_TRUE(state("gated", RUNTIME_MCP_REGISTERING));
	EXPECT_EQ(instance->context.tools.count, before);
	nb_mutex_unlock(instance->context.execution_lock);
	ASSERT_TRUE(wait([&] { return state("gated", RUNTIME_MCP_READY); }));
	EXPECT_EQ(runtime_tool_count(instance), before + 1);
}

TEST_F(RuntimeMcpBackgroundTest, PublicationWaitsForMutationWithoutBlockingCatalogQueries)
{
	server("mutation_gate", 1);
	ASSERT_EQ(open(), 0);
	nb_mutex_lock(instance->context.tools.mutation_mutex);
	int before = instance->context.tools.count;
	release("mutation_gate");
	EXPECT_TRUE(wait([&] { return state("mutation_gate", RUNTIME_MCP_REGISTERING); }));
	std::promise<int> queried;
	auto result = queried.get_future();
	std::thread query([&] { queried.set_value(runtime_tool_count(instance)); });
	auto status = result.wait_for(std::chrono::milliseconds(500));
	EXPECT_EQ(status, std::future_status::ready);
	if (status == std::future_status::ready) {
		EXPECT_EQ(result.get(), before);
	}
	EXPECT_FALSE(state("mutation_gate", RUNTIME_MCP_READY));
	nb_mutex_unlock(instance->context.tools.mutation_mutex);
	query.join();
	ASSERT_TRUE(wait([&] { return state("mutation_gate", RUNTIME_MCP_READY); }));
	EXPECT_EQ(runtime_tool_count(instance), before + 1);
}

TEST_F(RuntimeMcpBackgroundTest, TimeoutCleansConnectionAndAllowsRetry)
{
	server("retry", 1);
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return state("retry", RUNTIME_MCP_FAILED); }));
	struct runtime_mcp_status status = {};
	ASSERT_EQ(runtime_mcp_find(instance, "retry", &status), 0);
	EXPECT_EQ(status.error_code, NB_ERR_TIMEOUT);
	EXPECT_EQ(status.connected, 0);
	EXPECT_GE(status.elapsed_ms, 1000);
	EXPECT_EQ(instance->context.mcp.servers[0]->server_pid, -1);
	release("retry");
	ASSERT_EQ(runtime_mcp_connect(instance, "retry"), 0);
	int tools = 0, resources = 0, prompts = 0;
	ASSERT_EQ(runtime_mcp_discover(instance, "retry", &tools, &resources, &prompts), 0);
	EXPECT_EQ(tools, 1);
	EXPECT_TRUE(state("retry", RUNTIME_MCP_READY));
	ASSERT_EQ(runtime_mcp_disconnect(instance, "retry"), 0);
	EXPECT_TRUE(state("retry", RUNTIME_MCP_DISCONNECTED));
	ASSERT_EQ(runtime_mcp_connect(instance, "retry"), 0);
	EXPECT_EQ(runtime_mcp_discover(instance, "retry", &tools, &resources, &prompts), 0);
}

TEST_F(RuntimeMcpBackgroundTest, CloseCancelsUnresponsiveServer)
{
	server("hung");
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return std::filesystem::exists(directory + "/hung.started"); }));
	auto start = McpClock::now();
	runtime_close(instance);
	instance = nullptr;
	EXPECT_LT(McpClock::now() - start, std::chrono::seconds(2));
}

TEST_F(RuntimeMcpBackgroundTest, CloseCancelsPendingPublicationWithoutDeadlock)
{
	server("pending");
	ASSERT_EQ(open(), 0);
	nb_mutex_lock(instance->context.execution_lock);
	release("pending");
	EXPECT_TRUE(wait([&] { return state("pending", RUNTIME_MCP_REGISTERING); }));
	std::thread closing([&] { runtime_close(instance); });
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	nb_mutex_unlock(instance->context.execution_lock);
	closing.join();
	instance = nullptr;
}

TEST_F(RuntimeMcpBackgroundTest, CloseCancelsCatalogRefreshBeforeTheModelCall)
{
	server("catalog", 0, true, "refresh_hung");
	release("catalog");
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return state("catalog", RUNTIME_MCP_READY); }));
	struct mcp_client *client = mcp_registry_borrow(&instance->context.mcp, "catalog");
	ASSERT_NE(client, nullptr);
	client->tools_list_changed = 1;
	struct runtime_request request = {};
	request.model_input = "Refresh catalog before generation";
	struct runtime_result result = {};
	int rc = 0;
	std::thread caller([&] { rc = runtime_execute_turn(instance, &request, &result); });
	bool refreshing = wait([&] {
		return std::filesystem::exists(directory + "/catalog.started.refresh-list");
	});
	auto start = McpClock::now();
	runtime_close(instance);
	instance = nullptr;
	caller.join();
	EXPECT_TRUE(refreshing);
	EXPECT_LT(McpClock::now() - start, std::chrono::seconds(2));
	EXPECT_EQ(rc, NB_ERR_CANCELLED);
	EXPECT_EQ(result.outcome, RUNTIME_OUTCOME_CANCELLED);
}

TEST_F(RuntimeMcpBackgroundTest, DisconnectCancelsInitializationAndCanReconnect)
{
	server("cancel");
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return std::filesystem::exists(directory + "/cancel.started"); }));
	ASSERT_EQ(runtime_mcp_disconnect(instance, "cancel"), 0);
	EXPECT_TRUE(state("cancel", RUNTIME_MCP_DISCONNECTED));
	release("cancel");
	EXPECT_EQ(runtime_mcp_connect(instance, "cancel"), 0);
	EXPECT_EQ(runtime_mcp_discover(instance, "cancel", nullptr, nullptr, nullptr), 0);
	EXPECT_TRUE(state("cancel", RUNTIME_MCP_READY));
}

TEST_F(RuntimeMcpBackgroundTest, DiscoveryFailureDoesNotPublishPartialTools)
{
	server("invalid", 0, true, "invalid");
	release("invalid");
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return state("invalid", RUNTIME_MCP_FAILED); }));
	struct tool_desc desc = {};
	EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_invalid__valid", &desc),
		  NB_ERR_NOT_FOUND);
}

TEST_F(RuntimeMcpBackgroundTest, DisabledAutoConnectRemainsDisconnected)
{
	server("manual", 0, false);
	ASSERT_EQ(open(), 0);
	EXPECT_TRUE(state("manual", RUNTIME_MCP_DISCONNECTED));
	EXPECT_FALSE(std::filesystem::exists(directory + "/manual.started"));
}

TEST_F(RuntimeMcpBackgroundTest, SynchronousStartupRemainsAvailable)
{
	server("sync");
	release("sync");
	ASSERT_EQ(open(false), 0);
	EXPECT_TRUE(state("sync", RUNTIME_MCP_READY));
	struct tool_desc desc = {};
	EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_sync__echo", &desc), 0);
}

TEST_F(RuntimeMcpBackgroundTest, ExplicitReadOnlyClassificationAppliesToLateDiscovery)
{
	{
		std::ofstream config(config_path);
		config << "[react]\nreadonly_tools=[\"mcp_late__echo\"]\n";
	}
	server("late");
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return std::filesystem::exists(directory + "/late.started"); }));
	release("late");
	ASSERT_TRUE(wait([&] { return state("late", RUNTIME_MCP_READY); }));
	EXPECT_TRUE(tool_has_flag(&instance->context.tools, "mcp_late__echo", TOOL_FLAG_READONLY));
	EXPECT_TRUE(tool_has_flag(&instance->context.tools, "mcp_late__echo",
				  TOOL_FLAG_READONLY_CONFIGURED));
}

TEST_F(RuntimeMcpBackgroundTest, ExplicitReadOnlyClassificationSurvivesSyncRediscovery)
{
	{
		std::ofstream config(config_path);
		config << "[react]\nreadonly_tools=[\"mcp_sync__echo\"]\n";
	}
	server("sync");
	release("sync");
	ASSERT_EQ(open(false), 0);
	EXPECT_TRUE(tool_has_flag(&instance->context.tools, "mcp_sync__echo",
				  TOOL_FLAG_READONLY_CONFIGURED));
	ASSERT_EQ(runtime_mcp_discover(instance, "sync", nullptr, nullptr, nullptr), 0);
	EXPECT_TRUE(tool_has_flag(&instance->context.tools, "mcp_sync__echo", TOOL_FLAG_READONLY));
	EXPECT_TRUE(tool_has_flag(&instance->context.tools, "mcp_sync__echo",
				  TOOL_FLAG_READONLY_CONFIGURED));
}

TEST_F(RuntimeMcpBackgroundTest, PublicationCollisionRollsBackNewTools)
{
	server("capacity", 0, true, "two");
	ASSERT_EQ(open(), 0);
	int before = runtime_tool_count(instance);
	struct tool_spec spec = {};
	spec.name = "mcp_capacity__second";
	spec.input_schema = TOOL_EMPTY_INPUT_SCHEMA;
	spec.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA;
	spec.exec = [](const char *, struct tool_result *, void *) { return 0; };
	ASSERT_EQ(runtime_register_tool_borrow(instance, &spec), 0);
	release("capacity");
	ASSERT_TRUE(wait([&] { return state("capacity", RUNTIME_MCP_FAILED); }));
	struct runtime_mcp_status status = {};
	EXPECT_EQ(runtime_mcp_find(instance, "capacity", &status), 0);
	EXPECT_EQ(status.error_code, NB_ERR_EXISTS);
	struct tool_desc desc = {};
	EXPECT_EQ(runtime_tool_count(instance), before + 1);
	EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_capacity__first", &desc),
		  NB_ERR_NOT_FOUND);
	EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_capacity__second", &desc), 0);
}

#include <atomic>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>

class McpSilentHttpServer {
	int listener = -1;
	std::atomic<bool> stopping{false};
	std::thread thread;
public:
	std::atomic<bool> request_seen{false};
	unsigned port = 0;

	McpSilentHttpServer()
	{
		listener = socket(AF_INET, SOCK_STREAM, 0);
		if (listener < 0)
			return;
		struct sockaddr_in address = {};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		socklen_t length = sizeof(address);
		if (bind(listener, reinterpret_cast<sockaddr *>(&address), length) != 0 ||
		    getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length) != 0 ||
		    listen(listener, 1) != 0)
			return;
		port = ntohs(address.sin_port);
		thread = std::thread([this] {
			int connection = -1;
			while (!stopping) {
				struct pollfd descriptor = {};
				descriptor.fd = connection < 0 ? listener : connection;
				descriptor.events = POLLIN;
				if (poll(&descriptor, 1, 100) <= 0)
					continue;
				if (connection < 0) {
					connection = accept(listener, nullptr, nullptr);
				} else {
					char bytes[BUFSIZ];
					if (read(connection, bytes, sizeof(bytes)) <= 0)
						break;
					request_seen = true;
				}
			}
			if (connection >= 0)
				close(connection);
		});
	}

	~McpSilentHttpServer()
	{
		stopping = true;
		if (thread.joinable())
			thread.join();
		if (listener >= 0)
			close(listener);
	}
};

TEST_F(RuntimeMcpBackgroundTest, HttpCloseCancelsBlockedInitialization)
{
	McpSilentHttpServer http;
	ASSERT_NE(http.port, 0U);
	{
		std::ofstream config(config_path);
		config << "[[mcp.servers]]\nname = \"http\"\ntransport = \"http\"\n"
			<< "url = \"http://127.0.0.1:" << http.port << "/mcp\"\nauto_connect = true\n";
	}
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return http.request_seen.load(); }));
	auto start = McpClock::now();
	runtime_close(instance);
	instance = nullptr;
	EXPECT_LT(McpClock::now() - start, std::chrono::seconds(3));
}

TEST_F(RuntimeMcpBackgroundTest, HttpInitializationHonorsConfiguredDeadline)
{
	McpSilentHttpServer http;
	ASSERT_NE(http.port, 0U);
	{
		std::ofstream config(config_path);
		config << "[[mcp.servers]]\nname = \"http\"\ntransport = \"http\"\n"
			<< "url = \"http://127.0.0.1:" << http.port
			<< "/mcp\"\nauto_connect = true\nconnect_timeout = 1\n";
	}
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return state("http", RUNTIME_MCP_FAILED); }));
	struct runtime_mcp_status status = {};
	ASSERT_EQ(runtime_mcp_find(instance, "http", &status), 0);
	EXPECT_EQ(status.error_code, NB_ERR_TIMEOUT);
	EXPECT_EQ(status.connected, 0);
}

TEST_F(RuntimeMcpBackgroundTest, RegistersPromptArgumentsAsObjectSchema)
{
	server("prompt", 0, true, "prompt");
	release("prompt");
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return state("prompt", RUNTIME_MCP_READY); }));
	struct tool_desc desc = {};
	ASSERT_EQ(runtime_tool_find_borrow(instance, "mcp_prompt_prompt__review", &desc), 0);
	cJSON *schema = cJSON_Parse(desc.input_schema);
	ASSERT_NE(schema, nullptr);
	cJSON *properties = cJSON_GetObjectItem(schema, "properties");
	cJSON *subject = cJSON_GetObjectItem(properties, "subject");
	EXPECT_TRUE(cJSON_IsObject(subject));
	cJSON *required = cJSON_GetObjectItem(schema, "required");
	EXPECT_EQ(cJSON_GetArraySize(required), 1);
	cJSON_Delete(schema);
}

TEST_F(RuntimeMcpBackgroundTest, ToolSnapshotsRemainReadableDuringATurn)
{
	server("manual", 0, false);
	ASSERT_EQ(open(), 0);
	nb_mutex_lock(instance->context.execution_lock);
	EXPECT_GT(runtime_tool_count(instance), 0);
	struct tool_desc desc = {};
	EXPECT_EQ(runtime_tool_info_borrow(instance, 0, &desc), 0);
	nb_mutex_unlock(instance->context.execution_lock);
}

TEST_F(RuntimeMcpBackgroundTest, SynchronousDiscoveryFailureIsVisible)
{
	server("invalid", 0, true, "invalid");
	release("invalid");
	ASSERT_EQ(open(false), 0);
	EXPECT_TRUE(state("invalid", RUNTIME_MCP_FAILED));
	struct runtime_mcp_status status = {};
	EXPECT_EQ(runtime_mcp_find(instance, "invalid", &status), 0);
	EXPECT_LT(status.error_code, 0);
}

TEST_F(RuntimeMcpBackgroundTest, DiscoveryListsOwnStringsAfterDescriptorSourceIsReleased)
{
	server("lists", 0, true, "prompt");
	release("lists");
	ASSERT_EQ(open(false), 0);
	struct mcp_tool_desc *tools = nullptr;
	struct mcp_prompt_desc *prompts = nullptr;
	int tool_count = 0, prompt_count = 0;
	ASSERT_EQ(runtime_mcp_list_tools(instance, "lists", &tools, &tool_count), 0);
	ASSERT_EQ(runtime_mcp_list_prompts(instance, "lists", &prompts, &prompt_count), 0);
	ASSERT_EQ(tool_count, 1);
	ASSERT_EQ(prompt_count, 1);
	EXPECT_STREQ(tools[0].name, "echo");
	EXPECT_STREQ(tools[0].description, "Mock echo");
	EXPECT_STREQ(prompts[0].name, "review");
	EXPECT_NE(strstr(prompts[0].arguments_schema, "subject"), nullptr);
	runtime_mcp_list_free(tools);
	runtime_mcp_list_free(prompts);
}

TEST_F(RuntimeMcpBackgroundTest, PeekabooSizedSchemasDoNotDisconnectServer)
{
	server("peekaboo", 0, true, "large");
	const std::string prefix = "{\"type\":\"object\",\"description\":\"";
	const std::string suffix = "\"}";
	std::string verify = prefix + std::string(5200 - prefix.size() - suffix.size(), 'v') + suffix;
	std::string browser = prefix + std::string(5649 - prefix.size() - suffix.size(), 'b') + suffix;
	{
		std::ofstream response(directory + "/large.json");
		response << "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[{\"name\":\"verify_state\",\"inputSchema\":"
			<< verify << "},{\"name\":\"browser\",\"inputSchema\":" << browser << "}]}}\n";
	}
	release("peekaboo");
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] { return state("peekaboo", RUNTIME_MCP_READY); }));
	struct runtime_mcp_status status = {};
	ASSERT_EQ(runtime_mcp_find(instance, "peekaboo", &status), 0);
	EXPECT_EQ(status.connected, 1);
	EXPECT_EQ(status.error_code, 0);
	struct tool_desc desc = {};
	ASSERT_EQ(runtime_tool_find_borrow(instance, "mcp_peekaboo__verify_state", &desc), 0);
	EXPECT_EQ(std::string(desc.input_schema), verify);
	ASSERT_EQ(runtime_tool_find_borrow(instance, "mcp_peekaboo__browser", &desc), 0);
	EXPECT_EQ(std::string(desc.input_schema), browser);
}

TEST_F(RuntimeMcpBackgroundTest, PinnedVersionPassesThroughRuntimeConfiguration)
{
	server("pinned");
	{
		std::ofstream config(config_path, std::ios::app);
		config << "protocol_version = \"2025-06-18\"\n";
	}
	release("pinned");
	ASSERT_EQ(open(false), 0);
	EXPECT_TRUE(state("pinned", RUNTIME_MCP_READY));
	auto *client = mcp_registry_borrow(&instance->context.mcp, "pinned");
	ASSERT_NE(client, nullptr);
	EXPECT_STREQ(client->config.protocol_version, "2025-06-18");
	EXPECT_STREQ(client->negotiated_version, "2025-06-18");
}

TEST_F(RuntimeMcpBackgroundTest, MissingAdvertisedPromptHandlerPreservesTools)
{
	for (bool background : {false, true}) {
		SCOPED_TRACE(background);
		server("missing_prompt", 0, true, "missing_prompt");
		release("missing_prompt");
		ASSERT_EQ(open(background), 0);
		ASSERT_TRUE(wait([&] { return state("missing_prompt", RUNTIME_MCP_READY); }));
		struct runtime_mcp_status status = {};
		ASSERT_EQ(runtime_mcp_find(instance, "missing_prompt", &status), 0);
		EXPECT_EQ(status.connected, 1);
		EXPECT_EQ(status.error_code, 0);
		EXPECT_EQ(status.supports_tools, 1);
		EXPECT_EQ(status.supports_prompts, 0);
		struct tool_desc desc = {};
		EXPECT_EQ(runtime_tool_find_borrow(instance, "mcp_missing_prompt__echo", &desc), 0);
		runtime_close(instance);
		instance = nullptr;
		std::filesystem::remove(config_path);
	}
}

TEST_F(RuntimeMcpBackgroundTest, LiveServerPublishesToolsAndBecomesReady)
{
	const char *command = getenv("MORPH_TEST_MCP_COMMAND");
	if (!command || !command[0])
		GTEST_SKIP() << "Set MORPH_TEST_MCP_COMMAND to a stdio MCP server executable";
	cJSON *value = cJSON_CreateString(command);
	char *encoded = cJSON_PrintUnformatted(value);
	cJSON_Delete(value);
	ASSERT_NE(encoded, nullptr);
	{
		std::ofstream config(config_path);
		config << "[[mcp.servers]]\nname = \"live\"\ntransport = \"stdio\"\ncommand = "
			<< encoded << "\nauto_connect = true\nconnect_timeout = 90\n";
	}
	free(encoded);
	ASSERT_EQ(open(), 0);
	ASSERT_TRUE(wait([&] {
		return state("live", RUNTIME_MCP_READY) || state("live", RUNTIME_MCP_FAILED);
	}, 90000));
	struct runtime_mcp_status status = {};
	ASSERT_EQ(runtime_mcp_find(instance, "live", &status), 0);
	ASSERT_EQ(status.state, RUNTIME_MCP_READY)
		<< nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, status.error_code);
	EXPECT_EQ(status.connected, 1);
	EXPECT_EQ(status.error_code, 0);
	int published = 0;
	for (int i = 0; i < runtime_tool_count(instance); i++) {
		struct tool_desc descriptor = {};
		ASSERT_EQ(runtime_tool_info_borrow(instance, i, &descriptor), 0);
		if (strncmp(descriptor.name, "mcp_live__", strlen("mcp_live__")) == 0)
			published++;
	}
	struct mcp_tool_desc *tools = nullptr;
	int count = 0;
	int rc = runtime_mcp_list_tools(instance, "live", &tools, &count);
	runtime_mcp_list_free(tools);
	EXPECT_EQ(rc, 0);
	EXPECT_EQ(count, published);
	RecordProperty("state", "ready");
	RecordProperty("tools", published);
	RecordProperty("supports_prompts", status.supports_prompts);
	RecordProperty("protocol", status.negotiated_version);
}
