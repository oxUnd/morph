#include "runtime/mcp.h"
#include "permission/context.h"
#include "runtime/mcp_elicitation.h"
#include "runtime/mcp_sampling.h"
#include "agent/tool_runtime.h"
#include <nb/str.h>
#include <nb/utf8.h>
#include <nb/cleanup.h>

#include <nb/buf.h>
#include "errors.h"
#include <nb/log.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void runtime_mcp_notification(const char *server, const char *method, const cJSON *params,
				     const void *opaque, void *user_data)
{
	(void)user_data;
	const struct tool_runtime_context *context = opaque;
	if (!context || !context->event_cb)
		return;

	if (!strcmp(method, "notifications/progress")) {
		const char *token = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(params, "progressToken"));
		if (!context->tool_call_id || !token || strcmp(token, context->tool_call_id))
			return;
	}

	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = params && cJSON_IsObject(params)
							    ? cJSON_Duplicate(params, 1)
							    : cJSON_CreateObject();
	if (!data || !cJSON_AddStringToObject(data, "server", server) ||
	    !cJSON_AddStringToObject(data, "method", method))
		return;

	const char *message =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "message"));
	if (!message)
		message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "data"));

	(void)morph_event_emit_simple(context->event_cb, context->event_user_data, MORPH_EVENT_MCP,
				      "mcp.notification", "notification",
				      message ? message : method, data);
}

static const char *runtime_mcp_transport_name(
	enum mcp_transport_type transport)
{
	return transport == MCP_TRANSPORT_STDIO ? "stdio" : "http";
}

static const char *runtime_mcp_error_text(
	const struct mcp_server_config *server, int error_code,
	char *buf, size_t buf_cap)
{
	const char *token;

	if (!server || !buf || buf_cap == 0)
		return nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, error_code);
	if (server->transport != MCP_TRANSPORT_STREAMABLE_HTTP ||
	    error_code != MORPH_ERR_NOT_CONFIGURED)
		return nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, error_code);
	if (!server->http_auth_token_env[0]) {
		snprintf(buf, buf_cap, "MCP authentication token is not configured");
		return buf;
	}
	token = getenv(server->http_auth_token_env);
	if (!token || !token[0]) {
		snprintf(buf, buf_cap,
			 "Missing MCP token: environment variable '%s' is not set",
			 server->http_auth_token_env);
		return buf;
	}
	return nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, error_code);
}

void runtime_mcp_emit(morph_event_cb cb, void *user_data,
			     const char *name, const char *phase,
			     const char *message,
			     const struct mcp_server_config *server,
			     int tools, int resources, int prompts,
			     int error_code)
{
	cJSON *data;
	nb_buf message_buf NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *effective_message = message;
	const char *error_text;
	char error_buf[256];

	if (!cb || !server)
		return;
	error_text = runtime_mcp_error_text(server, error_code, error_buf,
					    sizeof(error_buf));
	memset(&message_buf, 0, sizeof(message_buf));
	if ((nb_buf_init(&message_buf), nb_buf_reserve(&message_buf, 128) ? 0 : NB_ERR_NOMEM) ==
	    0) {
		if (strcmp(name, "mcp.connecting") == 0)
			(void)nb_buf_printf(&message_buf, "Connecting to %s", server->name);
		else if (strcmp(name, "mcp.connected") == 0)
			(void)nb_buf_printf(&message_buf, "%s connected", server->name);
		else if (strcmp(name, "mcp.discovering") == 0)
			(void)nb_buf_printf(&message_buf, "Discovering %s capabilities",
					    server->name);
		else if (strcmp(name, "mcp.ready") == 0) {
			if (tools >= 0 || resources >= 0 || prompts >= 0)
				(void)nb_buf_printf(&message_buf,
						    "%s ready (%d tools, %d resources, "
						    "%d prompts)",
						    server->name, tools, resources, prompts);
			else
				(void)nb_buf_printf(&message_buf, "%s ready", server->name);
		}
		else if (strcmp(name, "mcp.failed") == 0)
			(void)nb_buf_printf(&message_buf, "%s failed: %s", server->name,
					    error_text);
		else if (strcmp(name, "mcp.disconnected") == 0)
			(void)nb_buf_printf(&message_buf, "%s disconnected", server->name);
		if (message_buf.len > 0)
			effective_message = nb_buf_cstr(&message_buf);
	}
	data = cJSON_CreateObject();
	if (!data) {
		nb_buf_cleanup(&message_buf);
		return;
	}
	cJSON_AddStringToObject(data, "server", server->name);
	cJSON_AddStringToObject(data, "transport",
				runtime_mcp_transport_name(server->transport));
	cJSON_AddBoolToObject(data, "auto_connect",
			      server->auto_connect ? 1 : 0);
	if (server->connect_timeout > 0)
		cJSON_AddNumberToObject(data, "timeout_seconds",
					server->connect_timeout);
	if (tools >= 0)
		cJSON_AddNumberToObject(data, "tools", tools);
	if (resources >= 0)
		cJSON_AddNumberToObject(data, "resources", resources);
	if (prompts >= 0)
		cJSON_AddNumberToObject(data, "prompts", prompts);
	if (error_code < 0) {
		cJSON_AddNumberToObject(data, "error_code", error_code);
		cJSON_AddStringToObject(data, "error", error_text);
	}
	(void)morph_event_emit_simple(cb, user_data, MORPH_EVENT_MCP,
				     name, phase, effective_message, data);
	cJSON_Delete(data);
	nb_buf_cleanup(&message_buf);
}

int runtime_mcp_server_config_from_config(const struct config_mcp_server *config,
					  struct mcp_server_config *out)
{
	if (!config || !out)
		return NB_ERR_INVAL;
	if (config->args_count < 0 || config->args_count > MCP_CMD_MAX ||
	    config->env_count < 0 || config->env_count > MCP_ENV_MAX ||
	    config->env_vars_count < 0 || config->env_vars_count > MCP_ENV_MAX)
		return NB_ERR_TOO_BIG;
	memset(out, 0, sizeof(*out));
	(void)nb_str_copy_to(nb_str_from_parts(config->name,
					       nb_utf8_clamp_bytes(config->name, MCP_NAME_MAX - 1)),
			     out->name, (MCP_NAME_MAX - 1) + 1);
	out->transport = strcmp(config->transport, "http") == 0
		? MCP_TRANSPORT_STREAMABLE_HTTP
		: MCP_TRANSPORT_STDIO;
	if (out->transport == MCP_TRANSPORT_STDIO) {
		(void)nb_str_copy_to(
			nb_str_from_parts(
				config->command,
				nb_utf8_clamp_bytes(config->command, sizeof(out->command) - 1)),
			out->command, (sizeof(out->command) - 1) + 1);
		out->cmd_args_count = config->args_count;
		for (int i = 0; i < out->cmd_args_count; i++)
			(void)nb_str_copy_to(
				nb_str_from_parts(
					config->args[i],
					nb_utf8_clamp_bytes(config->args[i], MCP_CMD_ARG_MAX - 1)),
				out->cmd_args[i], (MCP_CMD_ARG_MAX - 1) + 1);
		out->env_count = config->env_count;
		out->env_vars_count = config->env_vars_count;
		memcpy(out->env_vars, config->env_vars, sizeof(out->env_vars));
		for (int i = 0; i < out->env_count; i++) {
			(void)nb_str_copy_to(
				nb_str_from_parts(
					config->env_keys[i],
					nb_utf8_clamp_bytes(config->env_keys[i],
							    sizeof(out->env_keys[i]) - 1)),
				out->env_keys[i], (sizeof(out->env_keys[i]) - 1) + 1);
			(void)nb_str_copy_to(
				nb_str_from_parts(config->env_vals[i],
						  nb_utf8_clamp_bytes(config->env_vals[i],
								      MCP_ENV_VAL_MAX - 1)),
				out->env_vals[i], (MCP_ENV_VAL_MAX - 1) + 1);
		}
	} else {
		(void)nb_str_copy_to(
			nb_str_from_parts(
				config->http_url,
				nb_utf8_clamp_bytes(config->http_url, sizeof(out->http_url) - 1)),
			out->http_url, (sizeof(out->http_url) - 1) + 1);
		(void)nb_str_copy_to(
			nb_str_from_parts(
				config->http_auth_token_env,
				nb_utf8_clamp_bytes(config->http_auth_token_env,
						    sizeof(out->http_auth_token_env) - 1)),
			out->http_auth_token_env, (sizeof(out->http_auth_token_env) - 1) + 1);
	}
	memcpy(out->protocol_version, config->protocol_version, sizeof(out->protocol_version));
	out->auto_connect = config->auto_connect;
	out->connect_timeout = config->connect_timeout;
	return 0;
}

int runtime_mcp_client_connect(struct mcp_client *client,
			       morph_event_cb event_cb,
			       void *event_user_data)
{
	int rc;

	if (!client)
		return NB_ERR_INVAL;
	runtime_mcp_emit(event_cb, event_user_data, "mcp.connecting",
			 "begin", "Connecting MCP server", &client->config,
			 -1, -1, -1, 0);
	rc = mcp_ensure_connected(client);
	client->discovery_error = rc;
	if (rc != 0) {
		runtime_mcp_emit(event_cb, event_user_data, "mcp.failed",
				 "failed", "MCP server unavailable",
				 &client->config, -1, -1, -1, rc);
		return rc;
	}
	runtime_mcp_emit(event_cb, event_user_data, "mcp.connected",
			 "end", "MCP server connected", &client->config,
			 -1, -1, -1, 0);
	return 0;
}

int runtime_mcp_client_disconnect(struct mcp_client *client,
				  morph_event_cb event_cb,
				  void *event_user_data)
{
	if (!client)
		return NB_ERR_INVAL;

	/* A shared transport must finish its current RPC before it is released. */
	nb_mutex_lock(client->lock);
	if (client->connecting) {
		nb_mutex_unlock(client->lock);
		return NB_ERR_AGAIN;
	}

	mcp_disconnect(client);
	client->discovery_error = 0;
	client->capabilities_registered = 0;
	nb_mutex_unlock(client->lock);
	runtime_mcp_emit(event_cb, event_user_data, "mcp.disconnected",
			 "end", "MCP server disconnected", &client->config,
			 -1, -1, -1, 0);
	return 0;
}

int runtime_mcp_client_discover(struct mcp_client *client,
				struct tool_registry *tools,
				morph_event_cb event_cb,
				void *event_user_data,
				int *tools_count,
				int *resources_count,
				int *prompts_count)
{
	int t = -1;
	int r = -1;
	int p = -1;
	int rc;

	if (!client || !tools)
		return NB_ERR_INVAL;
	runtime_mcp_emit(event_cb, event_user_data, "mcp.discovering",
			 "begin", "Discovering MCP capabilities",
			 &client->config, -1, -1, -1, 0);
	t = mcp_register_server_tools(client, tools);
	r = mcp_register_server_resources(client, tools);
	p = mcp_register_server_prompts(client, tools);
	if (tools_count)
		*tools_count = t;
	if (resources_count)
		*resources_count = r;
	if (prompts_count)
		*prompts_count = p;
	rc = t < 0 ? t : (r < 0 ? r : (p < 0 ? p : 0));
	if (rc == 0)
		rc = mcp_listen_catalog_changes(client);

	client->discovery_error = rc;
	client->capabilities_registered = rc == 0;
	if (rc < 0) {
		runtime_mcp_emit(event_cb, event_user_data, "mcp.failed",
				 "failed", "MCP discovery failed",
				 &client->config, t, r, p, rc);
		return rc;
	}
	runtime_mcp_emit(event_cb, event_user_data, "mcp.ready",
			 "ready", "MCP server ready", &client->config,
			 t, r, p, 0);
	return 0;
}

int runtime_mcp_init_from_config_controlled(struct nb_log *logger,
	struct mcp_registry *registry, const struct config_mcp *config,
	struct tool_registry *tools, int connect_configured, morph_event_cb event_cb,
	void *event_user_data, int (*interrupt_check)(void *), void *interrupt_user_data)
{
	int rc;

	if (!registry || !config)
		return NB_ERR_INVAL;
	mcp_registry_init(logger, registry);
	for (int i = 0; i < config->server_count; i++) {
		struct mcp_server_config server;
		struct mcp_client *client;

		if (interrupt_check && interrupt_check(interrupt_user_data))
			return NB_ERR_INTERRUPTED;

		rc = runtime_mcp_server_config_from_config(&config->servers[i],
							   &server);
		if (rc != 0) {
			nb_log_write(logger, NB_LOG_WARN,
				     "runtime: mcp config skipped at index %d: %s", i,
				     nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
			continue;
		}
		server.environment = tool_context_environment_borrow(
			tools ? tools->permission_context : NULL);
		rc = mcp_registry_add(registry, &server);
		if (rc != 0) {
			nb_log_write(logger, NB_LOG_WARN, "runtime: mcp add failed for '%s': %s",
				     server.name,
				     nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
			continue;
		}
		client = mcp_registry_borrow(registry, server.name);
		if (!client)
			continue;

		client->handlers.elicitation = runtime_mcp_elicitation;
		client->handlers.sampling = runtime_mcp_sampling;
		client->handlers.sampling_tools = 1;
		client->handlers.roots = runtime_mcp_roots;
		client->handlers.notification = runtime_mcp_notification;
		client->handlers.user_data = tools ? tools->permission_context : NULL;
		client->interrupt_check = interrupt_check;
		client->interrupt_user_data = interrupt_user_data;
		if (!connect_configured || !server.auto_connect)
			continue;

		rc = runtime_mcp_client_connect(client, event_cb,
						event_user_data);
		if (rc != 0) {
			nb_log_write(logger, NB_LOG_WARN,
				     "runtime: mcp connect failed for '%s': %s", server.name,
				     nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
			continue;
		}
		if (tools) {
			rc = runtime_mcp_client_discover(
				client, tools, event_cb, event_user_data,
				NULL, NULL, NULL);
			if (rc != 0)
				nb_log_write(logger, NB_LOG_WARN,
					     "runtime: mcp discovery failed for "
					     "'%s': %s",
					     server.name,
					     nb_err_str(morph_error_descriptions(),
							MORPH_ERROR_COUNT, rc));
		} else {
			runtime_mcp_emit(event_cb, event_user_data, "mcp.ready",
					 "ready", "MCP server ready", &server,
					 -1, -1, -1, 0);
		}
		nb_log_write(logger, NB_LOG_INFO, "runtime: mcp auto-connected '%s'", server.name);
	}
	return 0;
}
