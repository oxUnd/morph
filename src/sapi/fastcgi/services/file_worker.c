#include "sapi/fastcgi/services/file_manager.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_file_tags.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <stdlib.h>
#include <string.h>

#define FILE_WORKERS 4
struct worker {
	nb_thread *thread;
	struct file_progress progress;
	nb_atomic_int done;
	request_t request;
	char session[64];
	cJSON *body;
	cJSON *results;
	int status;
};
struct file_workers {
	nb_mutex *lock;
	int stopping;
	struct worker slots[FILE_WORKERS];
};

int file_workers_open(struct file_workers **out)
{
	struct file_workers *pool = calloc(1, sizeof(*pool));
	if (!pool)
		return NB_ERR_NOMEM;

	pool->lock = nb_mutex_new(0);
	if (!pool->lock) {
		free(pool);
		return NB_ERR_NOMEM;
	}

	*out = pool;
	return NB_OK;
}

void file_workers_stop(struct file_workers *pool)
{
	if (!pool)
		return;

	nb_mutex_lock(pool->lock);
	pool->stopping = 1;
	for (int i = 0; i < FILE_WORKERS; i++)
		nb_atomic_int_store(&pool->slots[i].progress.cancel, 1);

	nb_mutex_unlock(pool->lock);
}

static void clear_slot(struct worker *slot)
{
	if (slot->thread)
		nb_thread_join_take(&slot->thread, NULL);

	cJSON_Delete(slot->body);
	cJSON_Delete(slot->results);
	memset(slot, 0, sizeof(*slot));
}

void file_workers_join(struct file_workers *pool)
{
	if (!pool)
		return;

	for (int i = 0; i < FILE_WORKERS; i++)
		clear_slot(&pool->slots[i]);
}

void file_workers_close(struct file_workers *pool)
{
	if (!pool)
		return;

	nb_mutex_free(pool->lock);
	free(pool);
}

static void *run_transfer(void *data)
{
	struct worker *slot = data;
	slot->status =
		store_session_owned_by(slot->request.store, slot->session, slot->request.user_id)
			? file_operation_run(&slot->request, slot->body, &slot->progress,
					     &slot->results)
			: NB_ERR_NOT_PERMITTED;
	nb_atomic_int_store(&slot->done, 1);
	return NULL;
}

static int snapshot(struct worker *slot, cJSON *response, int cancel)
{
	int done = nb_atomic_int_load(&slot->done);
	if (cancel && !done)
		nb_atomic_int_store(&slot->progress.cancel, 1);

	if (!cJSON_AddStringToObject(response, "request_id",
				     file_string(slot->body, "request_id")) ||
	    !cJSON_AddNumberToObject(response, "bytes",
				     (double)nb_atomic_i64_load(&slot->progress.bytes)) ||
	    !cJSON_AddNumberToObject(response, "completed",
				     nb_atomic_int_load(&slot->progress.completed)) ||
	    !cJSON_AddBoolToObject(response, "done", done))
		return NB_ERR_NOMEM;

	if (!done)
		return NB_OK;

	if (slot->status)
		return slot->status;

	cJSON *copy = cJSON_Duplicate(slot->results, 1);
	if (!copy || !cJSON_AddItemToObject(response, "results", copy)) {
		cJSON_Delete(copy);
		return NB_ERR_NOMEM;
	}

	return NB_OK;
}

static int worker_request(struct file_workers *pool, request_t *request, const char *id,
			  cJSON **body, cJSON *response, int cancel)
{
	if (pool->stopping)
		return NB_ERR_CLOSED;

	struct worker *available = NULL;
	for (int i = 0; i < FILE_WORKERS; i++) {
		struct worker *slot = &pool->slots[i];
		if (!slot->thread || nb_atomic_int_load(&slot->done)) {
			if (!available || !slot->thread)
				available = slot;
		}

		if (!slot->thread || strcmp(slot->request.user_id, request->user_id))
			continue;

		int running = !nb_atomic_int_load(&slot->done);
		if ((!id && running) ||
		    (id && !strcmp(id, file_string(slot->body, "request_id")))) {
			if (body && !cJSON_Compare(*body, slot->body, 1))
				return NB_ERR_EXISTS;

			return snapshot(slot, response, cancel);
		}

		if (body && running)
			return NB_ERR_AGAIN;
	}

	if (!body)
		return NB_ERR_NOT_FOUND;

	if (!available)
		return NB_ERR_AGAIN;

	clear_slot(available);
	int rc = nb_str_copy_to(nb_str_from_cstr(request->user_id), available->request.user_id,
				sizeof(available->request.user_id));
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(path_param_borrow(request, "id")),
				    available->session, sizeof(available->session));

	if (rc)
		return rc;

	available->request.bridge = request->bridge;
	available->request.store = request->store;
	available->body = *body;
	*body = NULL;
	rc = nb_thread_create(&available->thread, run_transfer, available, NULL);
	if (rc) {
		clear_slot(available);
		return rc;
	}

	return snapshot(available, response, 0);
}

static void dispatch(request_t *request, int submit, int cancel)
{
	if (!file_operation_owner(request))
		return;

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	int rc = submit ? file_operation_body(request, &body) : NB_OK;
	const char *id =
		submit ? file_string(body, "request_id") : path_param_borrow(request, "item");
	if (rc || !file_id_valid(id) || !response) {
		file_operation_failure(request, NB_ERR_INVAL);
		return;
	}

	struct file_workers *pool = fcgi_file_workers(request->bridge);
	nb_mutex_lock(pool->lock);
	rc = worker_request(pool, request, id, submit ? &body : NULL, response, cancel);
	nb_mutex_unlock(pool->lock);
	if (rc == NB_ERR_NOT_FOUND && !submit) {
		struct file_state state NB_CLEANUP(file_state_cleanup) = {0};
		rc = file_state_open(&state, request->store, request->user_id, "files");
		const cJSON *record = cJSON_GetObjectItemCaseSensitive(
			cJSON_GetObjectItemCaseSensitive(state.data, "commands"), id);
		if (!rc && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "done"))) {
			cJSON *results = cJSON_Duplicate(
				cJSON_GetObjectItemCaseSensitive(record, "results"), 1);
			if (!results || !cJSON_AddItemToObject(response, "results", results)) {
				cJSON_Delete(results);
				rc = NB_ERR_NOMEM;
			} else if (!cJSON_AddBoolToObject(response, "done", 1))
				rc = NB_ERR_NOMEM;
		} else
			rc = NB_ERR_NOT_FOUND;
	}

	if (rc)
		file_operation_failure(request, rc);
	else
		file_operation_reply(request, response);
}

void handle_file_command(request_t *request)
{
	dispatch(request, 1, 0);
}
void handle_file_job(request_t *request)
{
	dispatch(request, 0, 0);
}
void handle_file_cancel(request_t *request)
{
	dispatch(request, 0, 1);
}

void handle_file_state(request_t *request)
{
	if (!file_operation_owner(request))
		return;

	struct file_state state NB_CLEANUP(file_state_cleanup) = {0};
	int rc = file_state_open(&state, request->store, request->user_id, "files");
	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *running = response ? cJSON_AddObjectToObject(response, "job") : NULL;
	cJSON *trash = cJSON_GetObjectItemCaseSensitive(state.data, "trash");
	cJSON *copy NB_CLEANUP(cJSON_DeleteOwner) =
		trash ? cJSON_Duplicate(trash, 1) : cJSON_CreateObject();
	if (!rc && (!running || !copy ||
		    !cJSON_AddNumberToObject(response, "revision", (double)state.revision) ||
		    !cJSON_AddItemToObject(response, "trash", copy)))
		rc = NB_ERR_NOMEM;

	if (!rc) {
		copy = NULL;
		struct file_workers *pool = fcgi_file_workers(request->bridge);
		nb_mutex_lock(pool->lock);
		rc = worker_request(pool, request, NULL, NULL, running, 0);
		nb_mutex_unlock(pool->lock);
		if (rc == NB_ERR_NOT_FOUND)
			rc = NB_OK;
	}

	struct file_state uploads NB_CLEANUP(file_state_cleanup) = {0};
	if (!rc)
		rc = file_state_open(&uploads, request->store, request->user_id, "uploads");
	if (!rc) {
		cJSON *pending = cJSON_AddObjectToObject(response, "uploads");
		if (!pending ||
		    !cJSON_AddNumberToObject(response, "upload_revision", (double)uploads.revision))
			rc = NB_ERR_NOMEM;

		cJSON *entry = NULL;
		cJSON_ArrayForEach (entry, uploads.data) {
			if (rc || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "done")))
				continue;

			cJSON *value = cJSON_Duplicate(entry, 1);
			if (!value || !cJSON_AddItemToObject(pending, entry->string, value)) {
				cJSON_Delete(value);
				rc = NB_ERR_NOMEM;
			}
		}
	}

	if (rc)
		file_operation_failure(request, rc);
	else
		file_operation_reply(request, response);
}
