#include "models/video_provider.h"
#include "models/model.h"
#include "models/media_output.h"
#include "tool_liveness.h"
#include "errors.h"
#include <nb/log.h>
#include <nb/time.h>
#include <nb/cleanup.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void video_report_usage(struct model *self, const char *model_id, const char *task_id,
			       const struct video_result *result)
{
	struct model_usage usage;

	memset(&usage, 0, sizeof(usage));
	snprintf(usage.provider, sizeof(usage.provider), "%s", self->provider);
	snprintf(usage.model, sizeof(usage.model), "%s", model_id);
	snprintf(usage.kind, sizeof(usage.kind), "model_video");
	snprintf(usage.usage_source, sizeof(usage.usage_source), "estimated");
	if (task_id && task_id[0])
		snprintf(usage.response_id, sizeof(usage.response_id), "%s", task_id);
	usage.video_seconds = result && result->duration_seconds > 0 ? result->duration_seconds : 1;
	model_report_usage(self, &usage);
}

static void video_submission_cleanup(struct video_submission *submission)
{
	if (submission->release)
		submission->release(submission->resources, submission->remote_in_use);
}

static int video_poll(struct model *self, const struct video_provider_ops *ops,
		      struct video_result *result)
{
	int idle = self->poll_idle_timeout_seconds > 0 ? self->poll_idle_timeout_seconds : 180;
	int64_t interval = self->poll_interval_seconds > 0 ? self->poll_interval_seconds : 5;
	int64_t now = nb_time_monotonic_ms();
	struct tool_liveness timer = tool_liveness_start(now, idle, self->poll_timeout_seconds);
	int64_t delay = interval * 1000;
	const char *task_id = result->task_id;

	if (now <= 0)
		return NB_ERR_IO;

	for (;;) {
		int64_t remaining = tool_liveness_remaining(&timer, nb_time_monotonic_ms());
		if (remaining <= 0)
			break;

		int64_t wait = delay < remaining ? delay : remaining;
		if (wait > timer.idle_ms / 2)
			wait = timer.idle_ms / 2;

		if (wait > UINT_MAX)
			wait = UINT_MAX;

		int rc = http_wait_cancelable(&self->request.http, (unsigned int)wait);
		if (rc != NB_OK)
			return rc;

		remaining = tool_liveness_remaining(&timer, nb_time_monotonic_ms());
		if (remaining <= 0)
			break;

		rc = ops->query(self, result, remaining);
		if (rc != NB_OK && rc != NB_ERR_AGAIN)
			return rc;

		now = nb_time_monotonic_ms();
		if (tool_liveness_remaining(&timer, now) <= 0)
			break;

		if (rc == NB_ERR_AGAIN) {
			delay = delay < 15000 ? delay * 2 : 30000;
			continue;
		}

		if (result->url[0])
			return NB_OK;

		tool_liveness_renew(&timer, now);
		delay = interval * 1000;
	}

	snprintf(result->error_msg, sizeof(result->error_msg),
		"video_gen: timed out for task %s (%s)", task_id,
		timer.limit <= timer.expires ? "configured total limit" : "no valid status");
	return NB_ERR_TIMEOUT;
}

int video_task_run(struct model *model, const struct video_provider_ops *ops,
		   const struct video_request *request, const struct video_options *options,
		   const char *output_dir, const struct video_task_observer *observer,
		   struct video_result *result)
{
	struct video_submission submission NB_CLEANUP(video_submission_cleanup) = {0};
	int duration = request->duration;
	if (!result->task_id[0]) {
		int rc = ops->submit(model, request, options, &submission, result);
		if (rc)
			return rc;

		if (observer && observer->accepted &&
		    observer->accepted(observer->context, result->task_id, duration))
			nb_log_write(model->request.http.logger, NB_LOG_ERROR,
				     "Cannot persist video task %s", result->task_id);
	}

	if (!result->url[0]) {
		int rc = video_poll(model, ops, result);
		if (result->terminal_failure)
			submission.remote_in_use = false;

		if (rc) {
			model->result.failure.phase = MEDIA_PHASE_QUERY;
			return rc;
		}
	}

	submission.remote_in_use = false;
	int rc = media_output_download(&model->request.http, result->url, output_dir, "vid", "mp4",
				       result->path, sizeof(result->path));
	if (rc) {
		model->result.failure = (struct tool_failure){
			.kind = TOOL_FAILURE_PENDING, .phase = MEDIA_PHASE_DOWNLOAD};
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "Video generation finished but the output could not be saved");
		return rc;
	}

	result->duration_seconds = duration > 0 ? duration : 5;
	result->status = 1;
	model->result.failure = (struct tool_failure){0};
	/* A concurrent collector can own the one usage event for this task. */
	if (!observer || !observer->collected ||
	    observer->collected(observer->context, result->task_id) != NB_ERR_NO_DATA)
		video_report_usage(model, model->model_id, result->task_id, result);

	return NB_OK;
}
