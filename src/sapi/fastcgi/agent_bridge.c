#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/presentation/session_title.h"
#include "sapi/fastcgi/services/turn_job_internal.h"
#include "sapi/fastcgi/adapters/turn_events.h"
#include "sapi/fastcgi/event_store.h"
#include "sapi/fastcgi/security.h"
#include "sapi/fastcgi/services/canvas_tools.h"
#include "sapi/fastcgi/services/canvas_execution.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_canvas_resources.h"
#include "persistence/orm/fcgi_quota.h"
#include "runtime/runtime.h"
#include "runtime/client.h"
#include "config/edit.h"
#include "config/models.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/file.h>
#include <nb/log.h>
#include <nb/map.h>
#include <nb/queue.h>
#include <nb/str.h>
#include <nb/thread.h>
#include <nb/time.h>
#include <stdlib.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define BRIDGE_USERS_MAX 64U
#define BRIDGE_CHANNELS_MAX 256U
#define BRIDGE_CALL_NS INT64_C(30000000000)

struct fcgi_tenant {
	nb_queue link;
	char user[64];
	char database[PATH_MAX];
	char output[PATH_MAX];
	char workspace[PATH_MAX];
	struct runtime *runtime;
};

struct bridge_pending {
	nb_queue link;
	char id[64];
	struct runtime_message *response;
};

struct fcgi_channel {
	nb_queue link;
	struct fcgi_turn_job view;
	struct runtime_client *client;
	nb_thread *thread;
	nb_mutex *lock;
	nb_mutex *submit_lock;
	nb_cond *changed;
	nb_queue pending;
	nb_map *interactions;
	int64_t runtime_id;
	int64_t heartbeat;
	char reservation[64];
	int stopping;
	int dead;
	unsigned references;
};

struct fcgi_bridge {
	struct session_store *store;
	nb_mutex *lock;
	nb_queue tenants;
	nb_queue channels;
	size_t users;
	size_t sessions;
	unsigned share_operations;
	int stopping;
	char config[PATH_MAX];
	char state[PATH_MAX];
	char output[PATH_MAX];
	struct nb_log *logger;
	struct canvas_execution *canvas;
};

int fcgi_bridge_share_acquire(struct fcgi_bridge *bridge)
{
	if (!bridge)
		return NB_ERR_INVAL;

	nb_mutex_lock(bridge->lock);
	int rc = bridge->stopping ? NB_ERR_CLOSED
		: bridge->share_operations >= 2 ? NB_ERR_RESOURCE : NB_OK;
	if (!rc)
		bridge->share_operations++;

	nb_mutex_unlock(bridge->lock);
	return rc;
}

void fcgi_bridge_share_release(struct fcgi_bridge *bridge)
{
	nb_mutex_lock(bridge->lock);
	if (bridge->share_operations)
		bridge->share_operations--;

	nb_mutex_unlock(bridge->lock);
}

static int bridge_canvas_tools(struct tool_registry *tools, struct tool_context *context,
			       void *user_data)
{
	struct fcgi_bridge *bridge = user_data;
	int rc = fcgi_canvas_tools_register(tools, context, bridge->store);
	return rc ? rc : canvas_execution_tools_register(tools, context, bridge, bridge->store);
}

static void tenant_cleanup(struct fcgi_tenant **owner)
{
	struct fcgi_tenant *tenant = *owner;
	if (tenant) {
		runtime_close(tenant->runtime);
		free(tenant);
		*owner = NULL;
	}
}

static int bridge_path(char *out, size_t capacity, const char *root, const char *leaf)
{
	nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = nb_path_concat(&path, root, leaf);
	return rc ? rc : nb_str_copy_to(nb_buf_str(&path), out, capacity);
}

static int bridge_expand(char *out, size_t capacity, const char *path)
{
	nb_buf expanded NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = nb_path_expand(&expanded, path, NULL);
	if (!rc)
		rc = nb_path_canonical_missing(&expanded, nb_buf_cstr(&expanded), NULL);

	return rc ? rc : nb_str_copy_to(nb_buf_str(&expanded), out, capacity);
}

static void client_cleanup(struct runtime_client **client)
{
	runtime_client_close(*client);
	*client = NULL;
}

static int client_open(struct fcgi_tenant *tenant, struct runtime_client **out)
{
	const struct runtime_client_options options = {
		.user_id = tenant->user,
		.capabilities = RUNTIME_CLIENT_READ | RUNTIME_CLIENT_EXECUTE |
				RUNTIME_CLIENT_INTERACT | RUNTIME_CLIENT_MANAGE,
		.request_capacity = 64,
		.event_capacity = 512,
	};
	return runtime_client_open(tenant->runtime, &options, out);
}

static int client_call(struct runtime_client *client, const char *method, const cJSON *params,
		       cJSON **out)
{
	char id[64];
	int rc = fcgi_random_id("web_", id, sizeof(id));
	if (rc)
		return rc;

	const struct runtime_command command = {.id = id, .method = method, .params = params};
	rc = runtime_client_request_copy(client, &command);
	int64_t deadline = nb_time_deadline_after_ns(BRIDGE_CALL_NS);
	while (!rc) {
		if (!nb_time_remaining_ns(deadline))
			return NB_ERR_TIMEOUT;

		struct runtime_message *message NB_CLEANUP(runtime_message_cleanup) = NULL;
		rc = runtime_client_receive(client, 100, &message);
		if (rc == NB_ERR_AGAIN || rc == NB_ERR_TIMEOUT) {
			rc = NB_OK;
			continue;
		}

		if (rc)
			return rc;

		if (message->kind != RUNTIME_MESSAGE_RESPONSE || strcmp(message->id, id))
			continue;

		if (message->error_code)
			return message->error_code;

		if (out) {
			*out = message->data;
			message->data = NULL;
		}

		return NB_OK;
	}

	return rc;
}

static int tenant_open_locked(struct fcgi_bridge *bridge, const char *user,
			      struct fcgi_tenant **out)
{
	if (bridge->stopping)
		return NB_ERR_CLOSED;

	if (!user || !*user || !strcmp(user, ".") || !strcmp(user, "..") ||
	    !nb_str_is_alnum(nb_str_from_cstr(user), "_-.") || strlen(user) >= sizeof((*out)->user))
		return NB_ERR_INVAL;

	nb_queue *entry;
	NB_QUEUE_FOREACH (entry, &bridge->tenants) {
		struct fcgi_tenant *tenant = NB_QUEUE_DATA(entry, struct fcgi_tenant, link);
		if (!strcmp(tenant->user, user)) {
			*out = tenant;
			return NB_OK;
		}
	}

	if (bridge->users >= BRIDGE_USERS_MAX)
		return NB_ERR_RESOURCE;

	struct fcgi_tenant *tenant NB_CLEANUP(tenant_cleanup) = calloc(1, sizeof(*tenant));
	if (!tenant)
		return NB_ERR_NOMEM;

	char directory[PATH_MAX];
	int rc = nb_str_copy_to(nb_str_from_cstr(user), tenant->user, sizeof(tenant->user));
	if (!rc)
		rc = bridge_path(directory, sizeof(directory), bridge->state, user);

	if (!rc)
		rc = nb_file_mkdir(directory, true, NULL);

	if (!rc && chmod(directory, 0700))
		rc = nb_status_from_errno(errno, NULL);

	if (!rc)
		rc = bridge_path(tenant->database, sizeof(tenant->database), directory, "core.db");

	if (!rc)
		rc = bridge_path(tenant->output, sizeof(tenant->output), bridge->output, user);

	if (!rc)
		rc = bridge_path(tenant->workspace, sizeof(tenant->workspace), directory,
				 "workspace");

	if (!rc)
		rc = nb_file_mkdir(tenant->workspace, true, NULL);

	const struct runtime_options options = {
		.logger = bridge->logger,
		.config_path = bridge->config,
		.db_path = tenant->database,
		.workdir = tenant->workspace,
		.output_dir_override = tenant->output,
		.front_name = "fastcgi",
		.platform_tools_cb = bridge_canvas_tools,
		.platform_tools_user_data = bridge,
		.enable_exec = 1,
		.enable_apply_patch = 1,
		.enable_config_validate = 1,
		.enable_shell_exts = 1,
		.enable_multi_agent = 1,
		.allocate_skill_registry = 1,
		.auto_connect_mcp = 1,
		.background_connect_mcp = 1,
	};
	if (!rc)
		rc = runtime_open(&options, &tenant->runtime);

	if (rc)
		return rc;

	nb_queue_insert_tail(&bridge->tenants, &tenant->link);
	bridge->users++;
	*out = tenant;
	tenant = NULL;
	return NB_OK;
}

static int bridge_tenant(struct fcgi_bridge *bridge, const char *user, struct fcgi_tenant **out)
{
	nb_mutex_lock(bridge->lock);
	int rc = tenant_open_locked(bridge, user, out);
	nb_mutex_unlock(bridge->lock);
	return rc;
}

int fcgi_bridge_request(struct fcgi_bridge *bridge, const char *user, const char *method,
			const cJSON *params, cJSON **out)
{
	if (!bridge || !method || (out && *out))
		return NB_ERR_INVAL;

	struct fcgi_tenant *tenant = NULL;
	struct runtime_client *client NB_CLEANUP(client_cleanup) = NULL;
	int rc = bridge_tenant(bridge, user, &tenant);
	if (!rc && (!strcmp(method, "session.create") || !strcmp(method, "session.update"))) {
		const cJSON *workdir = cJSON_GetObjectItemCaseSensitive(params, "workdir");
		if (workdir) {
			char canonical[PATH_MAX];
			const char *path = cJSON_GetStringValue(workdir);
			rc = path ? bridge_expand(canonical, sizeof(canonical), path)
				  : NB_ERR_INVAL;
			if (!rc && !nb_path_is_within(canonical, tenant->workspace, false))
				rc = NB_ERR_NOT_PERMITTED;
		}
	}

	if (!rc)
		rc = client_open(tenant, &client);

	return rc ? rc : client_call(client, method, params, out);
}

int fcgi_bridge_session_request(struct fcgi_bridge *bridge, const char *user, const char *session,
				const char *method, const cJSON *params, cJSON **out)
{
	if (!bridge || !user || !session || !method || (params && !cJSON_IsObject(params)))
		return NB_ERR_INVAL;

	if (out && *out)
		return NB_ERR_EXISTS;

	int64_t id;
	int rc = store_session_resolve(bridge->store, session, user, &id);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) =
		params ? cJSON_Duplicate(params, 1) : cJSON_CreateObject();
	if (rc)
		return rc;

	if (!request)
		return NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(request, "session_id");
	if (!cJSON_AddNumberToObject(request, "session_id", (double)id))
		return NB_ERR_NOMEM;

	return fcgi_bridge_request(bridge, user, method, request, out);
}

static void channel_response(struct fcgi_channel *channel, struct runtime_message **owner)
{
	struct runtime_message *message = *owner;
	nb_mutex_lock(channel->lock);
	nb_queue *entry;
	NB_QUEUE_FOREACH (entry, &channel->pending) {
		struct bridge_pending *pending = NB_QUEUE_DATA(entry, struct bridge_pending, link);
		if (strcmp(pending->id, message->id))
			continue;

		pending->response = message;
		*owner = NULL;
		nb_cond_broadcast(channel->changed);
		break;
	}

	nb_mutex_unlock(channel->lock);
}

static void channel_reservation_end(struct fcgi_channel *channel)
{
	nb_mutex_lock(channel->lock);
	char reservation[64];
	memcpy(reservation, channel->reservation, sizeof(reservation));
	channel->reservation[0] = '\0';
	nb_mutex_unlock(channel->lock);
	if (reservation[0])
		store_quota_end_turn(channel->view.store, reservation);
}

static void *channel_main(void *data)
{
	struct fcgi_channel *channel = data;
	for (;;) {
		nb_mutex_lock(channel->lock);
		int stopping = channel->stopping;
		if (channel->reservation[0] &&
		    nb_time_monotonic_ms() - channel->heartbeat >= 15000) {
			store_turn_heartbeat(channel->view.store, channel->reservation);
			channel->heartbeat = nb_time_monotonic_ms();
		}

		nb_mutex_unlock(channel->lock);
		if (stopping)
			break;

		struct runtime_message *message NB_CLEANUP(runtime_message_cleanup) = NULL;
		int rc = runtime_client_receive(channel->client, 100, &message);
		if (rc == NB_ERR_AGAIN || rc == NB_ERR_TIMEOUT)
			continue;

		if (rc)
			break;

		if (message->kind == RUNTIME_MESSAGE_RESPONSE) {
			if (!strcmp(message->id, "recover") && !message->error_code) {
				const char *status = cJSON_GetStringValue(
					cJSON_GetObjectItemCaseSensitive(message->data, "status"));
				if (status && strcmp(status, "queued") &&
				    strcmp(status, "running") && strcmp(status, "waiting"))
					channel_reservation_end(channel);

				char *json NB_CLEANUP(nb_charp_cleanup) =
					cJSON_PrintUnformatted(message->data);
				if (json)
					events_publish(channel->view.store,
						       channel->view.session_id, "snapshot", json);
			}

			channel_response(channel, &message);
			continue;
		}

		if (!strcmp(message->method, "turn.completed")) {
			channel_reservation_end(channel);
			nb_mutex_lock(channel->lock);
			nb_map_clear(channel->interactions);
			nb_mutex_unlock(channel->lock);
		}

		if (message->kind == RUNTIME_MESSAGE_SERVER_REQUEST) {
			nb_mutex_lock(channel->lock);
			bool stored =
				nb_map_put_cstr(channel->interactions, message->id, channel, NULL);
			nb_mutex_unlock(channel->lock);
			if (!stored)
				break;
		}

		if (channel->view.canvas_lane && !strcmp(message->method, "turn.started")) {
			nb_mutex_lock(channel->lock);
			int copy_rc = nb_str_copy_to(nb_str_from_cstr(message->turn_id),
						     channel->view.turn_id,
						     sizeof(channel->view.turn_id));
			channel->view.artifacts_count = 0;
			nb_mutex_unlock(channel->lock);
			if (copy_rc)
				break;
		}

		int event_rc = fcgi_turn_events_message(&channel->view, message);
		if (event_rc) {
			events_invalidate(channel->view.store);
			nb_log_write(channel->view.bridge->logger, NB_LOG_DEBUG,
				     "Web event delivery requires snapshot recovery: %d", event_rc);
		}

		if (!strcmp(message->method, "runtime.resync_required")) {
			cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
			if (params) {
				cJSON_AddNumberToObject(params, "session_id",
							(double)channel->runtime_id);
				const struct runtime_command command = {.id = "recover",
									.method =
										"session.subscribe",
									.params = params};
				runtime_client_request_copy(channel->client, &command);
			}
		}
	}

	channel_reservation_end(channel);
	nb_mutex_lock(channel->lock);
	channel->dead = 1;
	nb_cond_broadcast(channel->changed);
	nb_mutex_unlock(channel->lock);
	return NULL;
}

static void channel_destroy(struct fcgi_channel *channel)
{
	if (channel->thread)
		nb_thread_join_take(&channel->thread, NULL);

	runtime_client_close(channel->client);
	cJSON_Delete(channel->view.generations);
	nb_map_free(channel->interactions);
	nb_cond_free(channel->changed);
	nb_mutex_free(channel->submit_lock);
	nb_mutex_free(channel->lock);
	free(channel);
}

static void channel_cleanup(struct fcgi_channel **owner)
{
	if (*owner) {
		channel_destroy(*owner);
		*owner = NULL;
	}
}

static int bridge_channel_slot(struct fcgi_bridge *bridge, const char *user, const char *session,
			       int slot, struct fcgi_channel **out)
{
	int64_t id;
	int rc = slot ? canvas_lane_get(bridge->store, session, user, slot, &id)
		      : store_session_resolve(bridge->store, session, user, &id);
	if (rc)
		return rc;

	struct fcgi_tenant *tenant = NULL;
	nb_mutex_lock(bridge->lock);
	rc = tenant_open_locked(bridge, user, &tenant);
	if (rc) {
		nb_mutex_unlock(bridge->lock);
		return rc;
	}

	nb_queue *entry;
	NB_QUEUE_FOREACH (entry, &bridge->channels) {
		struct fcgi_channel *channel = NB_QUEUE_DATA(entry, struct fcgi_channel, link);
		if (channel->runtime_id == id && !strcmp(channel->view.session_id, session) &&
		    !strcmp(channel->view.user_id, user)) {
			channel->references++;
			*out = channel;
			nb_mutex_unlock(bridge->lock);
			return NB_OK;
		}
	}

	if (bridge->sessions >= BRIDGE_CHANNELS_MAX) {
		nb_mutex_unlock(bridge->lock);
		return NB_ERR_RESOURCE;
	}

	struct fcgi_channel *channel NB_CLEANUP(channel_cleanup) = calloc(1, sizeof(*channel));
	if (!channel) {
		nb_mutex_unlock(bridge->lock);
		return NB_ERR_NOMEM;
	}

	channel->view.bridge = bridge;
	channel->view.store = bridge->store;
	channel->runtime_id = id;
	channel->view.canvas_lane = slot != 0;
	channel->lock = nb_mutex_new(0);
	channel->submit_lock = nb_mutex_new(0);
	channel->changed = nb_cond_new();
	channel->interactions = nb_map_new();
	nb_queue_init(&channel->pending);
	rc = nb_str_copy_to(nb_str_from_cstr(user), channel->view.user_id,
			    sizeof(channel->view.user_id));
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(session), channel->view.session_id,
				    sizeof(channel->view.session_id));

	if (!channel->lock || !channel->submit_lock || !channel->changed || !channel->interactions)
		rc = NB_ERR_NOMEM;

	if (!rc)
		rc = client_open(tenant, &channel->client);

	if (!rc)
		rc = nb_thread_create(&channel->thread, channel_main, channel, NULL);

	if (rc) {
		nb_mutex_unlock(bridge->lock);
		return rc;
	}

	nb_queue_insert_tail(&bridge->channels, &channel->link);
	bridge->sessions++;
	channel->references = 1;
	*out = channel;
	channel = NULL;
	nb_mutex_unlock(bridge->lock);
	return NB_OK;
}

static int bridge_channel(struct fcgi_bridge *bridge, const char *user, const char *session,
			  struct fcgi_channel **out)
{
	return bridge_channel_slot(bridge, user, session, 0, out);
}

static void channel_release(struct fcgi_channel **owner)
{
	struct fcgi_channel *channel = *owner;
	if (!channel)
		return;

	struct fcgi_bridge *bridge = channel->view.bridge;
	nb_mutex_lock(bridge->lock);
	channel->references--;
	int retire = channel->stopping && !bridge->stopping && !channel->references;
	if (retire) {
		nb_queue_remove(&channel->link);
		bridge->sessions--;
	}

	nb_mutex_unlock(bridge->lock);
	if (retire)
		channel_destroy(channel);

	*owner = NULL;
}

void fcgi_bridge_session_removed(struct fcgi_bridge *bridge, const char *user, const char *session)
{
	nb_queue retired;
	nb_queue_init(&retired);
	nb_mutex_lock(bridge->lock);
	nb_queue *entry, *next;
	NB_QUEUE_FOREACH_SAFE (entry, next, &bridge->channels) {
		struct fcgi_channel *channel = NB_QUEUE_DATA(entry, struct fcgi_channel, link);
		if (strcmp(channel->view.session_id, session) ||
		    strcmp(channel->view.user_id, user))
			continue;

		nb_mutex_lock(channel->lock);
		channel->stopping = 1;
		nb_cond_broadcast(channel->changed);
		nb_mutex_unlock(channel->lock);
		if (!channel->references) {
			nb_queue_remove(&channel->link);
			bridge->sessions--;
			nb_queue_insert_tail(&retired, &channel->link);
		}
	}

	nb_mutex_unlock(bridge->lock);
	while (!nb_queue_empty(&retired)) {
		struct fcgi_channel *channel =
			NB_QUEUE_DATA(nb_queue_head(&retired), struct fcgi_channel, link);
		nb_queue_remove(&channel->link);
		channel_destroy(channel);
	}
}

static int channel_call(struct fcgi_channel *channel, const char *method, const cJSON *params,
			cJSON **out)
{
	struct bridge_pending pending = {0};
	int rc = fcgi_random_id("web_", pending.id, sizeof(pending.id));
	if (rc)
		return rc;

	const struct runtime_command command = {
		.id = pending.id, .method = method, .params = params};
	nb_mutex_lock(channel->lock);
	if (channel->stopping || channel->dead) {
		nb_mutex_unlock(channel->lock);
		return NB_ERR_CLOSED;
	}

	nb_queue_insert_tail(&channel->pending, &pending.link);
	rc = runtime_client_request_copy(channel->client, &command);
	int64_t deadline = nb_time_deadline_after_ns(BRIDGE_CALL_NS);
	while (!rc && !pending.response && !channel->stopping && !channel->dead)
		rc = nb_cond_wait_until(channel->changed, channel->lock, deadline);

	nb_queue_remove(&pending.link);
	if (!rc && !pending.response)
		rc = NB_ERR_CLOSED;

	nb_mutex_unlock(channel->lock);
	struct runtime_message *response NB_CLEANUP(runtime_message_cleanup) = pending.response;
	if (!rc)
		rc = response->error_code;

	if (!rc && out) {
		*out = response->data;
		response->data = NULL;
	}

	return rc;
}

int fcgi_bridge_start(struct fcgi_bridge *bridge, const char *user, const char *session,
		      const char *input, cJSON **out)
{
	return fcgi_bridge_start_inputs(bridge, user, session, input, input, out);
}

int fcgi_bridge_start_inputs(struct fcgi_bridge *bridge, const char *user, const char *session,
			     const char *input, const char *display, cJSON **out)
{
	return fcgi_bridge_start_key(bridge, user, session, input, display, NULL, out);
}

int fcgi_bridge_canvas_start(struct fcgi_bridge *bridge, const char *user, const char *session,
			     int slot, const char *input, const char *display, const char *key,
			     cJSON **out)
{
	if (!bridge || !user || !session || !input || !*input)
		return NB_ERR_INVAL;

	if (out && *out)
		return NB_ERR_EXISTS;

	struct fcgi_channel *channel NB_CLEANUP(channel_release) = NULL;
	int rc = bridge_channel_slot(bridge, user, session, slot, &channel);
	if (rc)
		return rc;

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !cJSON_AddStringToObject(params, "input", input) ||
	    !cJSON_AddStringToObject(params, "stored_user_input", display) ||
	    (key && !cJSON_AddStringToObject(params, "idempotency_key", key)) ||
	    !cJSON_AddNumberToObject(params, "session_id", (double)channel->runtime_id))
		return NB_ERR_NOMEM;

	nb_mutex_lock(channel->submit_lock);
	if (key) {
		rc = channel_call(channel, "turn.get", params, out);
		if (rc != NB_ERR_NOT_FOUND) {
			nb_mutex_unlock(channel->submit_lock);
			return rc;
		}
	}

	nb_mutex_lock(channel->lock);
	if (channel->reservation[0]) {
		nb_mutex_unlock(channel->lock);
		nb_mutex_unlock(channel->submit_lock);
		return NB_ERR_BUSY;
	}

	char *previous_title NB_CLEANUP(nb_charp_cleanup) = NULL;
	nb_mutex_unlock(channel->lock);
	rc = fcgi_session_title_restore_copy(bridge, bridge->store, user, session, &previous_title);
	nb_mutex_lock(channel->lock);
	if (!rc)
		rc = store_quota_begin_turn(bridge->store, user, session, channel->reservation);

	channel->heartbeat = nb_time_monotonic_ms();
	nb_mutex_unlock(channel->lock);
	if (!rc) {
		rc = channel_call(channel, "turn.start", params, out);
		if (!rc && !slot && !previous_title) {
			int title_rc =
				fcgi_session_title_capture(bridge->store, user, session, display);
			if (title_rc)
				nb_log_write(bridge->logger, NB_LOG_DEBUG,
					     "Web session title capture failed: %d", title_rc);
		}

		if (rc && rc != NB_ERR_TIMEOUT && rc != NB_ERR_CLOSED) {
			nb_mutex_lock(channel->lock);
			store_quota_abort_turn(bridge->store, channel->reservation);
			channel->reservation[0] = '\0';
			nb_mutex_unlock(channel->lock);
		}
	}

	nb_mutex_unlock(channel->submit_lock);
	return rc;
}

int fcgi_bridge_start_key(struct fcgi_bridge *bridge, const char *user, const char *session,
			  const char *input, const char *display, const char *key, cJSON **out)
{
	return fcgi_bridge_canvas_start(bridge, user, session, 0, input, display, key, out);
}

int fcgi_bridge_canvas_request(struct fcgi_bridge *bridge, const char *user, const char *session,
			       int slot, const char *method, const cJSON *params, cJSON **out)
{
	struct fcgi_channel *channel NB_CLEANUP(channel_release) = NULL;
	int rc = bridge_channel_slot(bridge, user, session, slot, &channel);
	cJSON *request NB_CLEANUP(cJSON_DeleteOwner) =
		params ? cJSON_Duplicate(params, true) : cJSON_CreateObject();
	if (rc || !request)
		return rc ? rc : NB_ERR_NOMEM;

	cJSON_DeleteItemFromObjectCaseSensitive(request, "session_id");
	if (!cJSON_AddNumberToObject(request, "session_id", (double)channel->runtime_id))
		return NB_ERR_NOMEM;

	return channel_call(channel, method, request, out);
}

int fcgi_bridge_canvas_prepare(struct fcgi_bridge *bridge, const char *user, const char *session,
			       int slot)
{
	int64_t runtime_id = 0;
	int rc = canvas_lane_get(bridge->store, session, user, slot, &runtime_id);
	if (rc == NB_ERR_NOT_FOUND) {
		cJSON *parent NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON *created NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		nb_buf name NB_CLEANUP(nb_buf_destroy) = {0};
		if (!nb_buf_printf(&name, "Canvas %s lane %d", session, slot))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_session_request(bridge, user, session, "session.get", NULL,
						 &parent);
		if (!rc &&
		    (!params || !cJSON_AddStringToObject(params, "name", nb_buf_cstr(&name)) ||
		     !cJSON_AddItemToObject(
			     params, "workdir",
			     cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(parent, "workdir"),
					     true)) ||
		     !cJSON_AddItemToObject(
			     params, "model",
			     cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(parent, "model"),
					     true))))
			rc = NB_ERR_NOMEM;

		if (!rc)
			rc = fcgi_bridge_request(bridge, user, "session.create", params, &created);

		if (!rc) {
			runtime_id = (int64_t)cJSON_GetNumberValue(
				cJSON_GetObjectItemCaseSensitive(created, "id"));
			rc = canvas_lane_attach(bridge->store, session, user, slot, runtime_id);
		}
	}

	if (rc)
		return rc;

	cJSON *models NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = fcgi_bridge_session_request(bridge, user, session, "model.get", NULL, &models);
	const cJSON *keys = cJSON_GetObjectItemCaseSensitive(models, "model_keys");
	for (size_t i = 0; rc == NB_OK && i < CONFIG_MODEL_KIND_COUNT; i++) {
		const char *type = config_model_type_name(i);
		const char *key =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(keys, type));
		cJSON *options NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!options || !key || !cJSON_AddStringToObject(options, "type", type) ||
		    !cJSON_AddStringToObject(options, "model_key", key))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_canvas_request(bridge, user, session, slot,
			"model.update", options, NULL);
	}

	if (rc)
		return rc;

	const char *text_key =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(keys, "text"));
	if (text_key && !*text_key) {
		cJSON *options NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		const char *model =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(models, "model"));
		if (!options || !model || !cJSON_AddStringToObject(options, "model", model))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_canvas_request(bridge, user, session, slot,
			"model.update", options, NULL);
		if (rc)
			return rc;
	}

	cJSON *policy NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = fcgi_bridge_session_request(bridge, user, session, "permission.get", NULL, &policy);
	return rc ? rc
		  : fcgi_bridge_canvas_request(bridge, user, session, slot, "permission.update",
					       policy, NULL);
}

int fcgi_bridge_canvas_clear(struct fcgi_bridge *bridge, const char *user, const char *session)
{
	char *runs NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = canvas_resource_list(bridge->store, session, user, "run", &runs);
	if (rc)
		return rc;

	cJSON *list NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(runs);
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(list, "items");
	for (const cJSON *item = items ? items->child : NULL; item; item = item->next) {
		const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, "value");
		const char *status =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(value, "status"));
		if (!status || (!strcmp(status, "completed") || !strcmp(status, "failed") ||
				!strcmp(status, "cancelled")))
			continue;

		const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "id"));
		char *cancelled NB_CLEANUP(nb_charp_cleanup) = NULL;
		rc = canvas_execution_cancel(bridge, bridge->store, session, user, id, &cancelled);
		if (rc)
			return rc;
	}

	for (int slot = 1; slot <= 3; slot++) {
		int64_t runtime_id = 0;
		rc = canvas_lane_get(bridge->store, session, user, slot, &runtime_id);
		if (rc == NB_ERR_NOT_FOUND)
			continue;

		if (rc)
			return rc;

		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!params || !cJSON_AddNumberToObject(params, "session_id", (double)runtime_id))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_request(bridge, user, "session.delete", params, NULL);
		if (rc && rc != NB_ERR_NOT_FOUND)
			return rc;
	}

	return NB_OK;
}

int fcgi_bridge_action(struct fcgi_bridge *bridge, const char *user, const char *session,
		       const char *type, const cJSON *payload)
{
	if (!bridge || !user || !session || !type || !cJSON_IsObject(payload))
		return NB_ERR_INVAL;

	if (strcmp(type, "cancel") && strcmp(type, "prompt") && strcmp(type, "answer") &&
	    strcmp(type, "progress") && strcmp(type, "approve") && strcmp(type, "always") &&
	    strcmp(type, "reject"))
		return NB_ERR_INVAL;

	const cJSON *request_id = cJSON_GetObjectItemCaseSensitive(payload, "request_id");
	const cJSON *turn_id = cJSON_GetObjectItemCaseSensitive(payload, "turn_id");
	const cJSON *always_value = cJSON_GetObjectItemCaseSensitive(payload, "always");
	if ((request_id && !cJSON_IsString(request_id)) || (turn_id && !cJSON_IsString(turn_id)) ||
	    (always_value && !cJSON_IsBool(always_value)))
		return NB_ERR_INVAL;

	const char *id = cJSON_GetStringValue(request_id);
	const char *turn =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "turn_id"));
	if ((!strcmp(type, "cancel") || (!strcmp(type, "prompt") && !id)) && (!turn || !*turn))
		return NB_ERR_INVAL;

	if (strcmp(type, "cancel") && strcmp(type, "prompt") && (!id || !*id))
		return NB_ERR_INVAL;

	struct fcgi_channel *channel NB_CLEANUP(channel_release) = NULL;
	int rc = bridge_channel(bridge, user, session, &channel);
	if (rc)
		return rc;

	if ((turn && *turn) || (id && *id)) {
		nb_mutex_lock(bridge->lock);
		nb_queue *entry;
		struct fcgi_channel *matched = NULL;
		NB_QUEUE_FOREACH (entry, &bridge->channels) {
			struct fcgi_channel *candidate =
				NB_QUEUE_DATA(entry, struct fcgi_channel, link);
			nb_mutex_lock(candidate->lock);
			bool matches = candidate->view.canvas_lane &&
				       !strcmp(candidate->view.user_id, user) &&
				       !strcmp(candidate->view.session_id, session) &&
				       ((turn && !strcmp(candidate->view.turn_id, turn)) ||
					(id && nb_map_has_cstr(candidate->interactions, id)));
			nb_mutex_unlock(candidate->lock);
			if (matches) {
				candidate->references++;
				matched = candidate;
				break;
			}
		}

		nb_mutex_unlock(bridge->lock);
		if (matched) {
			channel_release(&channel);
			channel = matched;
		}
	}

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(payload, 1);
	cJSON *reply NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !reply)
		return NB_ERR_NOMEM;

	cJSON_AddNumberToObject(params, "session_id", (double)channel->runtime_id);
	if (!strcmp(type, "cancel") || (!strcmp(type, "prompt") && !id)) {
		if (!turn || !*turn)
			return NB_ERR_INVAL;

		const cJSON *text = cJSON_GetObjectItemCaseSensitive(payload, "text");
		if (!strcmp(type, "prompt")) {
			if (!cJSON_IsString(text) || !text->valuestring[0])
				return NB_ERR_INVAL;

			cJSON_AddStringToObject(params, "input", text->valuestring);
		}

		int control_rc = channel_call(
			channel, !strcmp(type, "cancel") ? "turn.interrupt" : "turn.steer", params,
			NULL);
		return control_rc == NB_ERR_NOT_FOUND ? NB_ERR_STALE : control_rc;
	}

	if (!id || !*id)
		return NB_ERR_INVAL;

	if (!strcmp(type, "progress"))
		return channel_call(channel, "interaction.progress", params, NULL);

	if (!strcmp(type, "answer") || !strcmp(type, "prompt")) {
		const cJSON *answers = cJSON_GetObjectItemCaseSensitive(payload, "answers");
		if (cJSON_IsArray(answers))
			cJSON_AddItemToObject(reply, "answers", cJSON_Duplicate(answers, 1));
		else {
			const char *text = cJSON_GetStringValue(
				cJSON_GetObjectItemCaseSensitive(payload, "text"));
			if (!text || !*text)
				return NB_ERR_INVAL;

			cJSON *array = cJSON_AddArrayToObject(reply, "answers");
			cJSON_AddItemToArray(array, cJSON_CreateString(text));
		}
	} else if (!strcmp(type, "approve") || !strcmp(type, "always") || !strcmp(type, "reject")) {
		int always = !strcmp(type, "always") ||
			     cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(payload, "always"));
		cJSON_AddStringToObject(reply, "decision",
					!strcmp(type, "reject") ? "deny"
					: always		? "always"
								: "allow");
	} else {
		return NB_ERR_INVAL;
	}

	const struct runtime_reply response = {.id = id, .result = reply};
	int reply_rc = runtime_client_reply_copy(channel->client, &response);
	if (!reply_rc) {
		nb_mutex_lock(channel->lock);
		nb_map_del_cstr(channel->interactions, id);
		nb_mutex_unlock(channel->lock);
	}

	return reply_rc;
}

int fcgi_bridge_snapshot(struct fcgi_bridge *bridge, const char *user, const char *session,
			 cJSON **out)
{
	return fcgi_bridge_session_request(bridge, user, session, "session.subscribe", NULL, out);
}

static int bridge_configuration(struct fcgi_bridge *bridge, const char *state_path)
{
	const char *root = getenv("MORPH_FCGI_RUNTIME_DIR");
	const char *output = getenv("MORPH_FCGI_OUTPUT_DIR");
	const char *source = getenv("MORPH_FCGI_CONFIG");
	char fallback[PATH_MAX];
	int length = snprintf(fallback, sizeof(fallback), "%s.runtime", state_path);
	if (length < 0 || (size_t)length >= sizeof(fallback))
		return NB_ERR_NAME_TOO_LONG;

	int rc = bridge_expand(bridge->state, sizeof(bridge->state), root ? root : fallback);
	if (!rc)
		rc = nb_file_mkdir(bridge->state, true, NULL);

	if (!rc && chmod(bridge->state, 0700))
		rc = nb_status_from_errno(errno, NULL);

	if (!rc)
		rc = bridge_expand(bridge->output, sizeof(bridge->output),
				   output ? output : "~/.morph/output/fastcgi");

	if (!rc)
		rc = nb_file_mkdir(bridge->output, true, NULL);

	char config_source[PATH_MAX];
	if (!rc)
		rc = bridge_expand(config_source, sizeof(config_source),
				   source ? source : "~/.morph/config.toml");

	nb_buf original NB_CLEANUP(nb_buf_cleanup) = {0};
	char *merged NB_CLEANUP(nb_charp_cleanup) = NULL;
	if (!rc && (source || nb_file_exists(config_source)))
		rc = nb_file_read_all(config_source, &original, 4U * 1024U * 1024U, NULL);

	/* Runtime opens isolated per-user SQLite stores; the Web database may use
	 * PostgreSQL. This private configuration copy never changes the user's file. */
	if (!rc)
		rc = config_text_merge_copy(nb_buf_cstr(&original),
					    "[database]\ndriver = \"sqlite\"\n", &merged);

	if (!rc)
		rc = bridge_path(bridge->config, sizeof(bridge->config), bridge->state,
				 "runtime.toml");

	const nb_file_write_options options = {.mode = 0600, .new_file_mode = 0600};
	if (!rc)
		rc = nb_file_write_all_atomic(bridge->config, merged, strlen(merged), &options,
					      NULL);

	return rc;
}

static void bridge_cleanup(struct fcgi_bridge **owner)
{
	fcgi_bridge_shutdown(*owner);
	*owner = NULL;
}

int fcgi_bridge_init(struct fcgi_bridge **out, struct session_store *store, const char *state_path)
{
	if (!out || *out || !store || !state_path)
		return NB_ERR_INVAL;

	struct fcgi_bridge *bridge NB_CLEANUP(bridge_cleanup) = calloc(1, sizeof(*bridge));
	if (!bridge)
		return NB_ERR_NOMEM;

	bridge->store = store;
	bridge->lock = nb_mutex_new(0);
	nb_queue_init(&bridge->tenants);
	nb_queue_init(&bridge->channels);
	int rc = bridge->lock ? bridge_configuration(bridge, state_path) : NB_ERR_NOMEM;
	const char *log = getenv("MORPH_FCGI_LOG_FILE");
	if (!rc)
		bridge->logger = nb_log_new_file(NB_LOG_INFO, log ? log : "/tmp/morph-fastcgi.log",
						 5 * 1024 * 1024, 3);

	if (rc)
		return rc;

	rc = canvas_execution_open(bridge, store, &bridge->canvas);
	if (rc)
		return rc;

	*out = bridge;
	bridge = NULL;
	return NB_OK;
}

void fcgi_bridge_stop(struct fcgi_bridge *bridge)
{
	if (!bridge || !bridge->lock)
		return;

	canvas_execution_stop(bridge->canvas);
	nb_mutex_lock(bridge->lock);
	bridge->stopping = 1;
	nb_queue *entry;
	NB_QUEUE_FOREACH (entry, &bridge->channels) {
		struct fcgi_channel *channel = NB_QUEUE_DATA(entry, struct fcgi_channel, link);
		nb_mutex_lock(channel->lock);
		channel->stopping = 1;
		nb_cond_broadcast(channel->changed);
		nb_mutex_unlock(channel->lock);
	}

	nb_mutex_unlock(bridge->lock);
}

void fcgi_bridge_shutdown(struct fcgi_bridge *bridge)
{
	if (!bridge)
		return;

	fcgi_bridge_stop(bridge);
	canvas_execution_close(bridge->canvas);
	bridge->canvas = NULL;
	while (!nb_queue_empty(&bridge->channels)) {
		struct fcgi_channel *channel =
			NB_QUEUE_DATA(nb_queue_head(&bridge->channels), struct fcgi_channel, link);
		nb_queue_remove(&channel->link);
		channel_destroy(channel);
	}

	while (!nb_queue_empty(&bridge->tenants)) {
		struct fcgi_tenant *tenant =
			NB_QUEUE_DATA(nb_queue_head(&bridge->tenants), struct fcgi_tenant, link);
		nb_queue_remove(&tenant->link);
		runtime_close(tenant->runtime);
		free(tenant);
	}

	nb_log_free(bridge->logger);
	nb_mutex_free(bridge->lock);
	free(bridge);
}

void fcgi_bridge_status(struct fcgi_bridge *bridge, int *users, int *sessions)
{
	nb_mutex_lock(bridge->lock);
	*users = (int)bridge->users;
	*sessions = (int)bridge->sessions;
	nb_mutex_unlock(bridge->lock);
}

const char *fcgi_artifact_output_dir_borrow(struct fcgi_bridge *bridge)
{
	return bridge->output;
}

const char *fcgi_bridge_state_dir_borrow(struct fcgi_bridge *bridge)
{
	return bridge->state;
}

int fcgi_bridge_file_roots(struct fcgi_bridge *bridge, const char *user,
			   char *workspace, char *output, size_t capacity)
{
	struct fcgi_tenant *tenant = NULL;
	int rc = bridge_tenant(bridge, user, &tenant);
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(tenant->workspace), workspace, capacity);

	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(tenant->output), output, capacity);

	return rc;
}
