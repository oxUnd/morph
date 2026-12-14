#include "runtime/tool_concurrency.h"
#include "runtime/tool_concurrency_host.h"
#include "agent/tool_runtime.h"

#include <nb/cleanup.h>
#include <nb/queue.h>
#include <nb/thread.h>
#include <nb/time.h>

#include <stdlib.h>
#include <string.h>

/* One process-local queue in submission order. Entries borrow names from
 * the retained tool handle and the active runtime configuration through
 * release. No idle pools or unfinished callbacks survive worker drain. */
struct tool_concurrency {
	nb_mutex *lock;
	nb_cond *changed;
	nb_queue entries;
	bool stopped;
};

struct admission_policy {
	const char *group;
	const char *tool;
	int capacity;
	int tool_limit;
	int max_waiters;
	int timeout_seconds;
	bool host;
	bool standalone;
};

struct admission {
	nb_queue link;
	struct tool_concurrency *owner;
	struct admission_policy policy;
	struct concurrency_host_slot host;
	int64_t started;
	bool running;
	bool blocked_by_host;
};

void tool_concurrency_free(struct tool_concurrency *controller)
{
	if (!controller)
		return;

	nb_cond_free(controller->changed);
	nb_mutex_free(controller->lock);
	free(controller);
}

static void controller_cleanup(struct tool_concurrency **owner)
{
	tool_concurrency_free(*owner);
	*owner = NULL;
}

int tool_concurrency_open(struct tool_concurrency **out)
{
	if (!out || *out)
		return NB_ERR_INVAL;

	struct tool_concurrency *owner NB_CLEANUP(controller_cleanup) = calloc(1, sizeof(*owner));
	if (!owner)
		return NB_ERR_NOMEM;

	nb_queue_init(&owner->entries);
	owner->lock = nb_mutex_new(0);
	owner->changed = nb_cond_new();
	if (!owner->lock || !owner->changed)
		return NB_ERR_NOMEM;

	*out = owner;
	owner = NULL;
	return NB_OK;
}

void tool_concurrency_stop(struct tool_concurrency *controller)
{
	if (!controller)
		return;

	nb_mutex_lock(controller->lock);
	controller->stopped = true;
	nb_cond_broadcast(controller->changed);
	nb_mutex_unlock(controller->lock);
}

static struct admission_policy resolve_policy(const struct tool_runtime_context *ctx,
					      const char *tool, const char *group, int limit)
{
	const struct config_concurrency *config = ctx->config ? &ctx->config->concurrency : NULL;
	for (int i = 0; config && i < config->tool_count; i++) {
		const struct config_concurrency_tool *option = &config->tools[i];
		if (strcmp(tool, option->name))
			continue;

		if (*option->group)
			group = option->group;

		if (option->max_concurrency && (!limit || option->max_concurrency < limit))
			limit = option->max_concurrency;

		break;
	}

	bool standalone = !group || !*group;
	if (standalone && !limit)
		return (struct admission_policy){0};

	struct admission_policy policy = {
		.group = standalone ? tool : group,
		.tool = tool,
		.capacity = standalone ? limit : 1,
		.tool_limit = limit,
		.max_waiters = TOOL_CONCURRENCY_DEFAULT_QUEUE_SIZE,
		.timeout_seconds = TOOL_CONCURRENCY_DEFAULT_TIMEOUT_SECONDS,
		.host = !standalone && !strcmp(group, "gpu"),
		.standalone = standalone,
	};
	for (int i = 0; !standalone && config && i < config->group_count; i++) {
		const struct config_concurrency_group *option = &config->groups[i];
		if (strcmp(group, option->name))
			continue;

		policy.capacity = option->max_concurrency;
		policy.max_waiters = option->max_queue_size;
		policy.timeout_seconds = option->queue_timeout_seconds;
		policy.host = option->host != 0;
		break;
	}

	return policy;
}

static int queue_seconds(const struct tool_runtime_context *ctx, const char *tool,
			 const char *group, int limit)
{
	return resolve_policy(ctx, tool, group, limit).timeout_seconds;
}

static bool same_pool(const struct admission *left, const struct admission *right)
{
	return left->policy.standalone == right->policy.standalone &&
	       !strcmp(left->policy.group, right->policy.group);
}

static struct tool_concurrency_status snapshot_locked(struct tool_concurrency *controller,
						      const char *group,
						      const struct admission *selected)
{
	struct tool_concurrency_status status = {.group = group};
	if (selected) {
		status.limit = selected->policy.capacity;
		status.wait_ms = nb_time_monotonic_ms() - selected->started;
	}

	nb_queue *node;
	NB_QUEUE_FOREACH (node, &controller->entries) {
		struct admission *entry = NB_QUEUE_DATA(node, struct admission, link);
		if (selected ? !same_pool(selected, entry) : strcmp(group, entry->policy.group))
			continue;

		status.limit = entry->policy.capacity;
		if (entry->running)
			status.running++;
		else
			status.queued++;

		if (entry == selected && !entry->running)
			status.position = status.queued;
	}

	return status;
}

int tool_concurrency_snapshot(struct tool_concurrency *controller, const char *group,
			      struct tool_concurrency_status *out)
{
	if (!controller || !group || !out)
		return NB_ERR_INVAL;

	nb_mutex_lock(controller->lock);
	*out = snapshot_locked(controller, group, NULL);
	nb_mutex_unlock(controller->lock);
	return NB_OK;
}

static bool tool_full(const struct admission *candidate)
{
	int remaining = candidate->policy.tool_limit;
	if (!remaining)
		return false;

	nb_queue *node;
	NB_QUEUE_FOREACH (node, &candidate->owner->entries) {
		struct admission *entry = NB_QUEUE_DATA(node, struct admission, link);
		if (entry->running && !strcmp(entry->policy.tool, candidate->policy.tool) &&
		    --remaining == 0)
			return true;
	}

	return false;
}

/* Earlier blocked tools must not reserve free group slots. Always keep
 * callers of one tool in order, including during external contention. */
static int try_admit(struct admission *candidate, int running)
{
	const struct admission_policy *policy = &candidate->policy;
	if (running >= policy->capacity || tool_full(candidate))
		return NB_ERR_AGAIN;

	nb_queue *node;
	NB_QUEUE_FOREACH (node, &candidate->owner->entries) {
		struct admission *entry = NB_QUEUE_DATA(node, struct admission, link);
		if (entry == candidate)
			break;

		if (!same_pool(entry, candidate))
			continue;

		if (entry->policy.capacity != policy->capacity ||
		    entry->policy.host != policy->host)
			return NB_ERR_STATE;

		if (!entry->running && (!strcmp(entry->policy.tool, policy->tool) ||
					(!entry->blocked_by_host && !tool_full(entry))))
			return NB_ERR_AGAIN;
	}

	if (!policy->host)
		return NB_OK;

	int rc = concurrency_host_claim(&candidate->host, policy->group, policy->capacity,
					policy->tool, policy->tool_limit);
	candidate->blocked_by_host = rc == NB_ERR_AGAIN;
	return rc;
}

static void remove_entry(struct admission *entry)
{
	if (entry->link.next)
		nb_queue_remove(&entry->link);

	nb_cond_broadcast(entry->owner->changed);
}

static void release(void *opaque)
{
	struct admission *entry = opaque;
	nb_mutex_lock(entry->owner->lock);
	concurrency_host_release(&entry->host);
	remove_entry(entry);
	nb_mutex_unlock(entry->owner->lock);
	free(entry);
}

static int track_child(void *opaque, int64_t pid)
{
	const struct admission *entry = opaque;
	return concurrency_host_track(&entry->host, pid);
}

static void emit_locked(const struct tool_runtime_context *ctx, struct admission *entry,
			const char *name)
{
	if (!ctx->concurrency_event)
		return;

	struct tool_concurrency_status status =
		snapshot_locked(entry->owner, entry->policy.group, entry);
	nb_mutex_unlock(entry->owner->lock);
	ctx->concurrency_event(ctx->concurrency_event_data, name, &status);
	nb_mutex_lock(entry->owner->lock);
}

static int acquire_locked(const struct tool_runtime_context *ctx, struct admission *entry)
{
	struct tool_concurrency *controller = entry->owner;
	int64_t deadline = entry->started + (int64_t)entry->policy.timeout_seconds * 1000;
	if (ctx->deadline_ms > 0 && ctx->deadline_ms < deadline)
		deadline = ctx->deadline_ms;

	int position = 0;
	for (;;) {
		/* Cancellation checks may invoke host callbacks. */
		nb_mutex_unlock(controller->lock);
		int rc = http_wait_cancelable(&ctx->http, 0);
		nb_mutex_lock(controller->lock);
		if (controller->stopped || rc != NB_OK)
			return NB_ERR_CANCELLED;

		if (nb_time_monotonic_ms() >= deadline) {
			emit_locked(ctx, entry, "tool.queue_timeout");
			return NB_ERR_TIMEOUT;
		}

		struct tool_concurrency_status status =
			snapshot_locked(controller, entry->policy.group, entry);
		rc = try_admit(entry, status.running);
		if (rc == NB_OK) {
			if (!entry->link.next)
				nb_queue_insert_tail(&controller->entries, &entry->link);

			entry->running = true;
			nb_cond_broadcast(controller->changed);
			emit_locked(ctx, entry, "tool.admitted");
			return controller->stopped ? NB_ERR_CANCELLED : NB_OK;
		}

		if (rc != NB_ERR_AGAIN)
			return rc;

		if (!entry->link.next) {
			if (status.queued >= entry->policy.max_waiters) {
				emit_locked(ctx, entry, "tool.queue_rejected");
				return NB_ERR_BUSY;
			}

			nb_queue_insert_tail(&controller->entries, &entry->link);
			status.position = status.queued + 1;
		}

		if (position != status.position) {
			position = status.position;
			emit_locked(ctx, entry, "tool.queued");
			continue;
		}

		/* External process releases and cancellation tokens do not
		 * signal this condition. Poll both within a bounded interval. */
		int64_t remaining = deadline - nb_time_monotonic_ms();
		if (remaining <= 0)
			continue;

		int64_t wait_ns = (remaining > 50 ? 50 : remaining) * INT64_C(1000000);
		rc = nb_cond_timedwait(controller->changed, controller->lock, wait_ns);
		if (rc != NB_OK && rc != NB_ERR_TIMEOUT)
			return rc;
	}
}

static void admission_cleanup(struct admission **entry)
{
	if (*entry)
		release(*entry);
}

static int acquire(const struct tool_runtime_context *ctx, const char *tool, const char *group,
		   int limit, struct tool_concurrency_permit *out)
{
	if (!ctx || !ctx->concurrency || !tool || !out || out->lease)
		return NB_ERR_INVAL;

	struct admission_policy policy = resolve_policy(ctx, tool, group, limit);
	if (!policy.group)
		return NB_OK;

	if ((!policy.standalone && !tool_concurrency_group_valid(nb_str_from_cstr(policy.group))) ||
	    policy.capacity < 1 || policy.capacity > TOOL_CONCURRENCY_LIMIT ||
	    policy.tool_limit < 0 || policy.tool_limit > TOOL_CONCURRENCY_LIMIT)
		return NB_ERR_INVAL;

	struct admission *entry NB_CLEANUP(admission_cleanup) = calloc(1, sizeof(*entry));
	if (!entry)
		return NB_ERR_NOMEM;

	entry->host = (struct concurrency_host_slot)CONCURRENCY_HOST_SLOT_INIT;
	entry->owner = ctx->concurrency;
	entry->policy = policy;
	entry->started = nb_time_monotonic_ms();
	nb_mutex_lock(entry->owner->lock);
	int rc = acquire_locked(ctx, entry);
	nb_mutex_unlock(entry->owner->lock);
	if (rc != NB_OK)
		return rc;

	*out = (struct tool_concurrency_permit){
		.lease = entry,
		.release = release,
		.track_child = policy.host ? track_child : NULL,
	};
	entry = NULL;
	return NB_OK;
}

void tool_concurrency_bind(struct tool_runtime_context *context,
			   struct tool_concurrency *controller)
{
	if (!context || !controller)
		return;

	context->concurrency = controller;
	context->acquire = acquire;
	context->concurrency_queue_seconds = queue_seconds;
}
