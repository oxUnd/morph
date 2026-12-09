#include "exec_jobs.h"
#include <nb/vec.h>
#include <nb/cleanup.h>
#include <nb/buf.h>
#include <nb/utf8.h>
#include "errors.h"
#include "cJSON.h"

#include <errno.h>
#include <nb/thread.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

struct exec_job {
	cJSON *data;
	int announced;
	int completed;
	int observed;
	struct process_cursor monitor_cursor;
	nb_buf monitor_line;
	int monitor_truncated;
	int monitor_ended;
	size_t monitor_omitted;
	cJSON *monitor_events;
};

struct exec_jobs {
	nb_mutex *lock;
	nb_vec entries;
	struct process_manager *manager;
	morph_event_cb event_cb;
	void *event_user_data;
};

static const char *job_string(const cJSON *data, const char *key)
{
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, key));
	return text ? text : "";
}

static struct exec_job *find_job(struct exec_jobs *jobs, const char *id)
{
	struct exec_job *job;
	for (size_t _i_ = 0; _i_ < nb_vec_len(&jobs->entries) &&
			     (job = (struct exec_job *)nb_vec_at(&jobs->entries, _i_));
	     _i_++) {
		if (!strcmp(job_string(job->data, "session_id"), id))
			return job;
	}
	return NULL;
}

static int job_owned(const cJSON *data, int64_t owner)
{
	return cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(data, "owner_session_id")) ==
	       (double)owner;
}

static int add_status(cJSON *data, const struct process_snapshot *snapshot)
{
	cJSON_DeleteItemFromObjectCaseSensitive(data, "status");
	cJSON_DeleteItemFromObjectCaseSensitive(data, "duration_ms");
	cJSON_DeleteItemFromObjectCaseSensitive(data, "exit_code");
	cJSON_DeleteItemFromObjectCaseSensitive(data, "signal");
	if (!cJSON_AddStringToObject(data, "status", process_state_name(snapshot->state)) ||
	    !cJSON_AddNumberToObject(data, "duration_ms", (double)snapshot->duration_ms) ||
	    (snapshot->state == PROCESS_EXITED &&
	     !cJSON_AddNumberToObject(data, "exit_code", snapshot->exit_code)) ||
	    (snapshot->signal_number &&
	     !cJSON_AddNumberToObject(data, "signal", snapshot->signal_number)))
		return NB_ERR_NOMEM;
	return 0;
}

static void emit_job(struct exec_jobs *jobs, const char *name, cJSON *data)
{
	morph_event_cb cb;
	void *user_data;
	nb_mutex_lock(jobs->lock);
	cb = jobs->event_cb;
	user_data = jobs->event_user_data;
	nb_mutex_unlock(jobs->lock);
	(void)morph_event_emit_simple(cb, user_data, MORPH_EVENT_BACKGROUND, name,
				      !strcmp(name, "process.started") ||
				      !strcmp(name, "background.wait.begin") ? "begin" : "end", NULL,
				      data);
}

void exec_jobs_wait_event(struct exec_jobs *jobs, const char *id, int begin)
{
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();

	if (!data || !cJSON_AddStringToObject(data, "session_id", id))
		return;
	emit_job(jobs, begin ? "background.wait.begin" : "background.wait.end", data);
}

int exec_jobs_create(struct exec_jobs **out)
{
	struct exec_job entry;
	struct exec_jobs *jobs;

	if (!out)
		return NB_ERR_INVAL;
	if (*out)
		return NB_ERR_STATE;
	jobs = calloc(1, sizeof(*jobs));
	if (!jobs)
		return NB_ERR_NOMEM;
	int rc = ((jobs->lock = nb_mutex_new(0)) ? NB_OK : NB_ERR_NOMEM);
	if (rc) {
		free(jobs);
		return rc;
	}
	rc = (nb_vec_init(&jobs->entries, sizeof(entry)),
	      nb_vec_reserve(&jobs->entries, 8) ? 0 : NB_ERR_NOMEM);
	if (rc) {
		(nb_mutex_free(jobs->lock), jobs->lock = NULL);
		free(jobs);
		return rc;
	}
	*out = jobs;
	return 0;
}

void exec_jobs_destroy(struct exec_jobs *jobs)
{
	if (!jobs)
		return;
	struct exec_job *job;
	for (size_t _i_ = 0; _i_ < nb_vec_len(&jobs->entries) &&
			     (job = (struct exec_job *)nb_vec_at(&jobs->entries, _i_));
	     _i_++) {
		cJSON_Delete(job->data);
		nb_buf_destroy(&job->monitor_line);
		cJSON_Delete(job->monitor_events);
	}

	nb_vec_cleanup(&jobs->entries);
	(nb_mutex_free(jobs->lock), jobs->lock = NULL);
	free(jobs);
}

void exec_jobs_bind(struct exec_jobs *jobs, struct process_manager *manager, morph_event_cb cb,
		    void *user_data)
{
	nb_mutex_lock(jobs->lock);
	jobs->manager = manager;
	jobs->event_cb = cb;
	jobs->event_user_data = user_data;
	nb_mutex_unlock(jobs->lock);
}

void exec_jobs_complete(const char *session_id, void *user_data)
{
	struct exec_jobs *jobs = user_data;
	struct process_snapshot snapshot = {0};
	cJSON *event = NULL;
	if (process_session_status(jobs->manager, session_id, &snapshot) != 0 ||
	    snapshot.state < PROCESS_EXITED)
		return;
	nb_mutex_lock(jobs->lock);
	struct exec_job *job = find_job(jobs, session_id);
	if (job && job->announced && !job->completed) {
		(void)add_status(job->data, &snapshot);
		event = cJSON_Duplicate(job->data, 1);
		if (event)
			job->completed = 1;
	}

	nb_mutex_unlock(jobs->lock);
	if (event) {
		cJSON *details = NULL;
		int64_t owner = (int64_t)cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(event, "owner_session_id"));
		if (!exec_jobs_read(jobs, owner, session_id, &details)) {
			cJSON_Delete(event);
			event = details;
		}
		emit_job(jobs, "process.completed", event);
		cJSON_Delete(event);
	}
}

int exec_jobs_add(struct exec_jobs *jobs, const char *id, const char *command,
		  const char *description, const char *workdir, int64_t owner, const char *turn_id,
		  int service, int notify_only, int host, int network, int monitor)
{
	cJSON *data = cJSON_CreateObject();
	char *safe_command = process_redact_text_copy(jobs->manager, command);
	char *safe_description =
		process_redact_text_copy(jobs->manager, description ? description : "");
	if (!data || !safe_command || !safe_description) {
		cJSON_Delete(data);
		free(safe_command);
		free(safe_description);
		return NB_ERR_NOMEM;
	}
	struct process_snapshot initial = {0};
	(void)process_session_status(jobs->manager, id, &initial);
	int ok = cJSON_AddStringToObject(data, "session_id", id) &&
		 cJSON_AddStringToObject(data, "command", safe_command) &&
		 cJSON_AddStringToObject(data, "description", safe_description) &&
		 cJSON_AddStringToObject(data, "workdir", workdir ? workdir : "") &&
		 cJSON_AddStringToObject(data, "turn_id", turn_id ? turn_id : "") &&
		 cJSON_AddNumberToObject(data, "owner_session_id", (double)owner) &&
		 cJSON_AddBoolToObject(data, "service", service) &&
		 cJSON_AddBoolToObject(data, "notify_only", notify_only) &&
		 cJSON_AddBoolToObject(data, "host", host) &&
		 cJSON_AddBoolToObject(data, "network", network) &&
		 cJSON_AddStringToObject(data, "status", "running") &&
		 cJSON_AddNumberToObject(data, "duration_ms", (double)initial.duration_ms);
	if (ok && monitor)
		ok = cJSON_AddBoolToObject(data, "monitor", 1) != NULL;

	free(safe_command);
	free(safe_description);
	cJSON *event = ok ? cJSON_Duplicate(data, 1) : NULL;
	if (!event) {
		cJSON_Delete(data);
		return NB_ERR_NOMEM;
	}
	nb_mutex_lock(jobs->lock);
	if (monitor) {
		size_t active = 0;
		for (size_t i = 0; i < jobs->entries.len; i++) {
			const struct exec_job *watch = nb_vec_at(&jobs->entries, i);
			if (job_owned(watch->data, owner) && !watch->completed &&
			    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(watch->data, "monitor")))
				active++;
		}

		if (active >= 8) {
			nb_mutex_unlock(jobs->lock);
			cJSON_Delete(data);
			cJSON_Delete(event);
			return NB_ERR_AGAIN;
		}
	}

	struct exec_job *job = nb_vec_push(&jobs->entries);
	if (job)
		*job = (struct exec_job){.data = data};

	if (job)
		nb_buf_init(&job->monitor_line);
	nb_mutex_unlock(jobs->lock);
	if (!job) {
		cJSON_Delete(data);
		cJSON_Delete(event);
		return NB_ERR_NOMEM;
	}
	emit_job(jobs, "process.started", event);
	cJSON_Delete(event);
	nb_mutex_lock(jobs->lock);
	find_job(jobs, id)->announced = 1;
	nb_mutex_unlock(jobs->lock);
	/* Covers exits before registration, including the start-notice race. */
	exec_jobs_complete(id, jobs);
	exec_jobs_update(id, jobs);

	return 0;
}

int exec_jobs_list(struct exec_jobs *jobs, int64_t owner, cJSON **out)
{
	cJSON *array;
	int rc = 0;

	if (!jobs || !out)
		return NB_ERR_INVAL;
	if (*out)
		return NB_ERR_STATE;
	array = cJSON_CreateArray();
	if (!array)
		return NB_ERR_NOMEM;
	nb_mutex_lock(jobs->lock);
	struct exec_job *job;
	for (size_t _i_ = 0; _i_ < nb_vec_len(&jobs->entries) &&
			     (job = (struct exec_job *)nb_vec_at(&jobs->entries, _i_));
	     _i_++) {
		struct process_snapshot snapshot = {0};
		if (!job_owned(job->data, owner))
			continue;
		int status_rc = process_session_status(
			jobs->manager, job_string(job->data, "session_id"), &snapshot);
		cJSON *data = cJSON_Duplicate(job->data, 1);
		if (!data || (status_rc == 0 && add_status(data, &snapshot) != 0) ||
		    !cJSON_AddItemToArray(array, data)) {
			cJSON_Delete(data);
			rc = NB_ERR_NOMEM;
			break;
		}
	}
	nb_mutex_unlock(jobs->lock);
	if (rc) {
		cJSON_Delete(array);
		return rc;
	}
	*out = array;
	return 0;
}

static int read_job(struct exec_jobs *jobs, int64_t owner, const char *id, int full_output,
		    cJSON **out)
{
	if (!jobs || !id || !out)
		return NB_ERR_INVAL;
	if (*out)
		return NB_ERR_STATE;
	nb_mutex_lock(jobs->lock);
	struct exec_job *job = find_job(jobs, id);
	int owned = job && job_owned(job->data, owner);
	cJSON *data = owned ? cJSON_Duplicate(job->data, 1) : NULL;
	nb_mutex_unlock(jobs->lock);
	if (!data)
		return owned ? NB_ERR_NOMEM : NB_ERR_NOT_FOUND;
	struct process_snapshot snapshot = {0};
	int rc = process_session_inspect(jobs->manager, id, full_output, &snapshot);
	if (rc) {
		cJSON_Delete(data);
		return rc;
	}
	if (add_status(data, &snapshot) != 0 ||
	    !cJSON_AddStringToObject(data, "stdout",
				     snapshot.stdout_text ? snapshot.stdout_text : "") ||
	    !cJSON_AddStringToObject(data, "stderr",
				     snapshot.stderr_text ? snapshot.stderr_text : "") ||
	    !cJSON_AddStringToObject(data, "stdout_path", snapshot.stdout_path) ||
	    !cJSON_AddStringToObject(data, "stderr_path", snapshot.stderr_path) ||
	    !cJSON_AddNumberToObject(data, "stdout_total_bytes",
				     (double)snapshot.stdout_total_bytes) ||
	    !cJSON_AddNumberToObject(data, "stderr_total_bytes",
				     (double)snapshot.stderr_total_bytes) ||
	    !cJSON_AddNumberToObject(data, "stdout_path_bytes",
				     (double)snapshot.stdout_path_bytes) ||
	    !cJSON_AddNumberToObject(data, "stderr_path_bytes",
				     (double)snapshot.stderr_path_bytes) ||
	    !cJSON_AddNumberToObject(data, "stdout_retained_from",
				     (double)snapshot.stdout_retained_from) ||
	    !cJSON_AddNumberToObject(data, "stderr_retained_from",
				     (double)snapshot.stderr_retained_from) ||
	    !cJSON_AddNumberToObject(data, "stdout_unrecoverable_bytes",
				     (double)snapshot.stdout_unrecoverable_bytes) ||
	    !cJSON_AddNumberToObject(data, "stderr_unrecoverable_bytes",
				     (double)snapshot.stderr_unrecoverable_bytes) ||
	    !cJSON_AddBoolToObject(data, "stdout_path_truncated", snapshot.stdout_path_truncated) ||
	    !cJSON_AddBoolToObject(data, "stderr_path_truncated", snapshot.stderr_path_truncated) ||
	    (snapshot.stdout_capture_error &&
	     !cJSON_AddStringToObject(data, "stdout_capture_error",
				      nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT,
						 snapshot.stdout_capture_error))) ||
	    (snapshot.stderr_capture_error &&
	     !cJSON_AddStringToObject(data, "stderr_capture_error",
				      nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT,
						 snapshot.stderr_capture_error))) ||
	    !cJSON_AddBoolToObject(data, "stdout_truncated", snapshot.stdout_truncated) ||
	    !cJSON_AddBoolToObject(data, "stderr_truncated", snapshot.stderr_truncated)) {
		process_snapshot_cleanup(&snapshot);
		cJSON_Delete(data);
		return NB_ERR_NOMEM;
	}
	process_snapshot_cleanup(&snapshot);
	*out = data;
	return 0;
}

int exec_jobs_read(struct exec_jobs *jobs, int64_t owner, const char *id, cJSON **out)
{
	return read_job(jobs, owner, id, 0, out);
}

int exec_jobs_read_retained(struct exec_jobs *jobs, int64_t owner, const char *id, cJSON **out)
{
	return read_job(jobs, owner, id, 1, out);
}

void exec_jobs_observed(struct exec_jobs *jobs, const char *id)
{
	nb_mutex_lock(jobs->lock);
	struct exec_job *job = find_job(jobs, id);
	if (job)
		job->observed = 1;
	nb_mutex_unlock(jobs->lock);
}

#define MONITOR_LINE_MAX 4096u
#define MONITOR_BATCH_MAX 16

static int monitor_record(struct exec_job *job, const char *kind, const char *text,
			 const struct process_snapshot *snapshot, cJSON *records)
{
	cJSON *record NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!record || !cJSON_AddStringToObject(record, "record_type", "monitor") ||
	    !cJSON_AddStringToObject(record, "kind", kind) ||
	    !cJSON_AddStringToObject(record, "session_id", job_string(job->data, "session_id")) ||
	    !cJSON_AddStringToObject(record, "text", text) ||
	    !cJSON_AddBoolToObject(record, "line_truncated", job->monitor_truncated) ||
	    add_status(record, snapshot) || !cJSON_AddItemToArray(records, record))
		return NB_ERR_NOMEM;

	record = NULL;
	/* Keep recent evidence and the terminal record instead of stale progress. */
	if (cJSON_GetArraySize(records) > MONITOR_BATCH_MAX) {
		cJSON_DeleteItemFromArray(records, 0);
		if (job->monitor_omitted < SIZE_MAX)
			job->monitor_omitted++;
	}

	return 0;
}

static int monitor_lines(struct exec_job *job, const struct process_snapshot *snapshot,
			 cJSON *records)
{
	const char *text = snapshot->stdout_text ? snapshot->stdout_text : "";
	size_t length = strlen(text);
	for (size_t offset = 0; offset < length;) {
		if (text[offset] == '\n') {
			int rc = monitor_record(job, "output", nb_buf_cstr(&job->monitor_line),
						snapshot, records);
			if (rc)
				return rc;

			nb_buf_clear(&job->monitor_line);
			job->monitor_truncated = 0;
			offset++;
			continue;
		}

		unsigned codepoint = 0;
		size_t bytes = 0;
		int valid = nb_utf8_read(text + offset, length - offset, &codepoint, &bytes);
		if (!valid || !bytes)
			bytes = 1;

		if (!job->monitor_truncated && nb_buf_len(&job->monitor_line) + bytes <=
		    MONITOR_LINE_MAX) {
			if (!nb_buf_append(&job->monitor_line, text + offset, bytes))
				return NB_ERR_NOMEM;
		} else {
			job->monitor_truncated = 1;
		}

		offset += bytes;
	}

	if (snapshot->state >= PROCESS_EXITED) {
		if (!nb_buf_empty(&job->monitor_line)) {
			int rc = monitor_record(job, "output", nb_buf_cstr(&job->monitor_line),
						snapshot, records);
			if (rc)
				return rc;

			nb_buf_clear(&job->monitor_line);
		}

		int rc = monitor_record(job, "ended",
			"The monitor ended. Inspect its status and stderr. If the relevant work is "
			"still running, renew monitoring before waiting again. Stop obsolete watches.",
			snapshot, records);
		if (rc)
			return rc;

		job->monitor_ended = 1;
		job->observed = 1;
	}

	return 0;
}

void exec_jobs_update(const char *id, void *opaque)
{
	struct exec_jobs *jobs = opaque;
	cJSON *notice NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	nb_mutex_lock(jobs->lock);
	struct exec_job *job = find_job(jobs, id);
	if (!job || !job->announced || job->monitor_ended ||
	    !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(job->data, "monitor"))) {
		nb_mutex_unlock(jobs->lock);
		return;
	}

	if (!job->monitor_events)
		job->monitor_events = cJSON_CreateArray();

	struct process_snapshot snapshot NB_CLEANUP(process_snapshot_cleanup) = {0};
	int rc = job->monitor_events ? process_session_poll(jobs->manager, id,
		&job->monitor_cursor, 0, NULL, NULL, &snapshot) : NB_ERR_NOMEM;
	int was_empty = cJSON_GetArraySize(job->monitor_events) == 0;
	if (!rc && snapshot.stdout_omitted_bytes) {
		nb_buf_clear(&job->monitor_line);
		rc = monitor_record(job, "output_gap",
			"Monitor output was omitted; inspect its retained output files.",
			&snapshot, job->monitor_events);
	}

	if (!rc)
		rc = monitor_lines(job, &snapshot, job->monitor_events);

	if (!rc) {
		job->monitor_cursor = snapshot.next_cursor;
		cJSON *first = cJSON_GetArrayItem(job->monitor_events, 0);
		if (was_empty && first)
			notice = cJSON_Duplicate(job->data, 1);
	}

	nb_mutex_unlock(jobs->lock);
	if (notice)
		emit_job(jobs, "monitor.ready", notice);
}

int exec_jobs_monitor_pending(struct exec_jobs *jobs, int64_t owner)
{
	int pending = 0;
	if (!jobs)
		return 0;
	nb_mutex_lock(jobs->lock);
	for (size_t i = 0; i < jobs->entries.len; i++) {
		const struct exec_job *job = nb_vec_at(&jobs->entries, i);
		if (job_owned(job->data, owner) && cJSON_GetArraySize(job->monitor_events)) {
			pending = 1;
			break;
		}
	}

	nb_mutex_unlock(jobs->lock);
	return pending;
}

int exec_jobs_monitor_collect(struct exec_jobs *jobs, int64_t owner, cJSON **out)
{
	if (!jobs || !out)
		return NB_ERR_INVAL;

	if (*out)
		return NB_ERR_STATE;

	cJSON *records NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!records)
		return NB_ERR_NOMEM;

	int rc = 0;
	nb_mutex_lock(jobs->lock);
	for (size_t i = 0; i < jobs->entries.len; i++) {
		struct exec_job *job = nb_vec_at(&jobs->entries, i);
		if (!job_owned(job->data, owner))
			continue;

		while (cJSON_GetArraySize(records) < MONITOR_BATCH_MAX &&
		       cJSON_GetArraySize(job->monitor_events)) {
			cJSON *first = cJSON_GetArrayItem(job->monitor_events, 0);
			if (job->monitor_omitted &&
			    !cJSON_AddNumberToObject(first, "omitted_events",
				(double)job->monitor_omitted)) {
				rc = NB_ERR_NOMEM;
				break;
			}

			cJSON *record NB_CLEANUP(cJSON_DeleteOwner) =
				cJSON_DetachItemFromArray(job->monitor_events, 0);
			if (!cJSON_AddItemToArray(records, record)) {
				rc = NB_ERR_NOMEM;
				break;
			}

			record = NULL;
			job->monitor_omitted = 0;
		}

		if (rc)
			break;
	}

	nb_mutex_unlock(jobs->lock);
	if (rc)
		return rc;

	const cJSON *record;
	cJSON_ArrayForEach(record, records) {
		emit_job(jobs, !strcmp(job_string(record, "kind"), "ended") ?
			"monitor.completed" : "monitor.output", (cJSON *)record);
	}

	*out = cJSON_StealOwner(&records);
	return 0;
}

struct monitor_wait {
	struct exec_jobs *jobs;
	int64_t owner;
	cJSON **records;
};

static int monitor_wait_ready(void *opaque)
{
	struct monitor_wait *wait = opaque;
	if (*wait->records)
		return cJSON_GetArraySize(*wait->records) > 0;

	int rc = exec_jobs_monitor_collect(wait->jobs, wait->owner, wait->records);
	if (rc)
		return rc;

	int ready = cJSON_GetArraySize(*wait->records) > 0;
	if (!ready) {
		cJSON_Delete(*wait->records);
		*wait->records = NULL;
	}

	return ready;
}

int exec_jobs_wait(struct exec_jobs *jobs, int64_t owner, const char *id,
	const struct process_cursor *cursor, uint64_t wait_ms,
	int (*cancelled)(void *), void *cancel_data, struct process_snapshot *snapshot,
	cJSON **notifications)
{
	if (!jobs || !notifications)
		return NB_ERR_INVAL;

	if (*notifications)
		return NB_ERR_STATE;

	struct monitor_wait wait = {.jobs = jobs, .owner = owner,
		.records = notifications};
	return process_session_wait_notified(jobs->manager, id, cursor, wait_ms,
		cancelled, cancel_data, monitor_wait_ready, &wait, snapshot);
}

int exec_jobs_collect(struct exec_jobs *jobs, int64_t owner, const char *turn_id, bool wait,
		      int (*cancelled)(void *), void *cancel_data, cJSON **out, bool *pending)
{
	if (!jobs || !out)
		return NB_ERR_INVAL;
	if (*out)
		return NB_ERR_STATE;
	cJSON *results NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int monitor_rc = exec_jobs_monitor_collect(jobs, owner, &results);
	if (monitor_rc)
		return monitor_rc;

	if (cJSON_GetArraySize(results)) {
		if (pending)
			*pending = true;

		*out = cJSON_StealOwner(&results);
		return 0;
	}

	bool unfinished = false;
	size_t next = 0;
	int rc = 0;
	for (;;) {
		char id[PROCESS_SESSION_ID_MAX] = {0};
		nb_mutex_lock(jobs->lock);
		for (; next < nb_vec_len(&jobs->entries); next++) {
			const struct exec_job *job = nb_vec_at(&jobs->entries, next);
			if (job->observed || !job_owned(job->data, owner) ||
			    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(job->data, "service")) ||
			    cJSON_IsTrue(
				    cJSON_GetObjectItemCaseSensitive(job->data, "notify_only")) ||
			    strcmp(job_string(job->data, "turn_id"), turn_id ? turn_id : ""))
				continue;
			const char *job_id = job_string(job->data, "session_id");
			if (!wait) {
				struct process_snapshot status = {0};
				rc = process_session_status(jobs->manager, job_id, &status);
				if (rc)
					break;
				if (status.state < PROCESS_EXITED) {
					unfinished = true;
					continue;
				}
			}
			snprintf(id, sizeof(id), "%s", job_id);
			break;
		}
		nb_mutex_unlock(jobs->lock);
		if (rc || !id[0])
			break;
		if (wait) {
			struct process_snapshot snapshot NB_CLEANUP(process_snapshot_cleanup) = {0};
			const struct process_cursor cursor = {0};
			cJSON *notifications NB_CLEANUP(cJSON_DeleteOwner) = NULL;
			struct monitor_wait monitor = {.jobs = jobs, .owner = owner,
				.records = &notifications};
			exec_jobs_wait_event(jobs, id, 1);
			rc = process_session_wait_notified(jobs->manager, id, &cursor, 30000,
				cancelled, cancel_data, monitor_wait_ready, &monitor, &snapshot);
			exec_jobs_wait_event(jobs, id, 0);
			if (rc)
				break;

			if (cJSON_GetArraySize(notifications)) {
				while (notifications->child) {
					cJSON *record NB_CLEANUP(cJSON_DeleteOwner) =
						cJSON_DetachItemFromArray(notifications, 0);
					if (!cJSON_AddItemToArray(results, record)) {
						rc = NB_ERR_NOMEM;
						break;
					}

					record = NULL;
				}

				unfinished = true;
				break;
			}

			if (snapshot.state < PROCESS_EXITED)
				continue;
		}
		cJSON *data = NULL;
		rc = exec_jobs_read(jobs, owner, id, &data);
		if (rc)
			break;
		if (!cJSON_AddItemToArray(results, data)) {
			cJSON_Delete(data);
			rc = NB_ERR_NOMEM;
			break;
		}
		exec_jobs_observed(jobs, id);
		next++;
	}
	if (rc == NB_ERR_CANCELLED && cJSON_GetArraySize(results))
		rc = 0;
	if (rc)
		return rc;
	if (pending)
		*pending = unfinished;
	*out = cJSON_StealOwner(&results);
	return 0;
}

void exec_jobs_cancel_turn(struct exec_jobs *jobs, int64_t owner, const char *turn_id)
{
	if (!jobs || !turn_id || !turn_id[0])
		return;
	nb_mutex_lock(jobs->lock);
	struct exec_job *job;
	for (size_t _i_ = 0; _i_ < nb_vec_len(&jobs->entries) &&
			     (job = (struct exec_job *)nb_vec_at(&jobs->entries, _i_));
	     _i_++) {
		if (job_owned(job->data, owner) &&
		    !strcmp(job_string(job->data, "turn_id"), turn_id))
			(void)process_session_kill(jobs->manager,
				job_string(job->data, "session_id"));
	}
	nb_mutex_unlock(jobs->lock);
}

int exec_jobs_authorize(struct exec_jobs *jobs, const char *id, int64_t owner)
{
	nb_mutex_lock(jobs->lock);
	struct exec_job *job = find_job(jobs, id);
	int allowed = !job || job_owned(job->data, owner);
	nb_mutex_unlock(jobs->lock);
	return allowed ? 0 : NB_ERR_NOT_FOUND;
}

int exec_jobs_stop(struct exec_jobs *jobs, int64_t owner, const char *id)
{
	cJSON *data = NULL;
	int rc = exec_jobs_read(jobs, owner, id, &data);
	if (!rc && strcmp(job_string(data, "status"), "running") &&
	    strcmp(job_string(data, "status"), "starting"))
		rc = NB_ERR_STATE;
	cJSON_Delete(data);
	if (rc)
		return rc;
	return process_session_kill(jobs->manager, id);
}

int exec_jobs_write(struct exec_jobs *jobs, int64_t owner, const char *id,
	const char *text, size_t length)
{
	cJSON *data NB_CLEANUP(cJSON_DeleteOwner) = NULL;

	if (!jobs || !id || (!text && length > 0))
		return NB_ERR_INVAL;

	int rc = exec_jobs_read(jobs, owner, id, &data);

	if (rc != 0)
		return rc;

	if (strcmp(job_string(data, "status"), "running") &&
	    strcmp(job_string(data, "status"), "starting"))
		return NB_ERR_STATE;

	return process_session_write(jobs->manager, id, text, length);
}

int exec_jobs_active(struct exec_jobs *jobs)
{
	struct exec_job *job;
	int active = 0;

	if (!jobs)
		return 0;
	nb_mutex_lock(jobs->lock);
	for (size_t _i_ = 0; _i_ < nb_vec_len(&jobs->entries) &&
			     (job = (struct exec_job *)nb_vec_at(&jobs->entries, _i_));
	     _i_++) {
		struct process_snapshot snapshot = {0};

		int rc = process_session_status(jobs->manager,
			job_string(job->data, "session_id"), &snapshot);
		if ((rc == 0 && snapshot.state < PROCESS_EXITED) || (rc != 0 && !job->completed))
			active = 1;
		process_snapshot_cleanup(&snapshot);
		if (active)
			break;
	}
	nb_mutex_unlock(jobs->lock);
	return active;
}

int exec_jobs_authority(struct exec_jobs *jobs, const char *id, int *host, int *network)
{
	struct exec_job *job;
	int rc = 0;

	if (!jobs || !id || !host || !network)
		return NB_ERR_INVAL;
	nb_mutex_lock(jobs->lock);
	job = find_job(jobs, id);
	if (!job) {
		rc = NB_ERR_NOT_FOUND;
	} else {
		*host = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(job->data, "host"));
		*network = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(job->data, "network"));
	}
	nb_mutex_unlock(jobs->lock);
	return rc;
}
