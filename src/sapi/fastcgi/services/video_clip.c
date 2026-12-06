#include "sapi/fastcgi/services/video_clip.h"
#include <nb/cleanup.h>
#include <nb/log.h>
#include <nb/process.h>
#include <nb/time.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

struct video_clip_job {
	request_t *request;
	int output;
	size_t max_bytes;
	int failure;
	int64_t deadline;
};

static int video_clip_cancelled(void *context)
{
	struct video_clip_job *job = context;
	if (job->request->shutdown && nb_atomic_int_load(job->request->shutdown))
		job->failure = NB_ERR_CANCELLED;

	if (!nb_time_remaining_ns(job->deadline))
		job->failure = NB_ERR_TIMEOUT;

	struct stat info;
	if (fstat(job->output, &info))
		job->failure = nb_status_from_errno(errno, NULL);
	else if (info.st_size > (off_t)job->max_bytes)
		job->failure = NB_ERR_TOO_BIG;

	return job->failure != NB_OK;
}

static int video_clip_run(struct video_clip_job *job, const char *const *argv,
			  int input, int output, nb_buf *result)
{
	if (video_clip_cancelled(job))
		return job->failure;

	if (lseek(input, 0, SEEK_SET) < 0)
		return nb_status_from_errno(errno, NULL);

	const nb_process_options options = {
		.argv = argv,
		.search_path = true,
		.close_fds = true,
		.new_group = true,
		.stdin_mode = NB_PROCESS_FD,
		.stdin_fd = input,
		.stdout_mode = output >= 0 ? NB_PROCESS_FD : NB_PROCESS_PIPE,
		.stdout_fd = output,
		.stderr_mode = NB_PROCESS_PIPE,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (rc)
		return rc;

	int remaining = (int)(nb_time_remaining_ns(job->deadline) / 1000000);
	if (remaining <= 0)
		return NB_ERR_TIMEOUT;

	const nb_process_exchange_options exchange = {
		.timeout_ms = remaining,
		.max_output = BUFSIZ,
		.cancelled = video_clip_cancelled,
		.cancel_ctx = job,
	};
	nb_buf errors NB_CLEANUP(nb_buf_cleanup) = {0};
	int code = 0;
	rc = nb_process_exchange(child, NULL, 0, &exchange, result, &errors, &code, NULL);
	if (nb_buf_len(&errors))
		nb_log_write(job->request->logger, NB_LOG_DEBUG, "Video clipping: %s",
			     nb_buf_cstr(&errors));

	if (job->failure)
		return job->failure;

	if (!rc && code)
		return code == 127 ? NB_ERR_NOT_FOUND : NB_ERR_INVAL;

	return rc;
}

static int video_clip_duration(struct video_clip_job *job, int source, double *duration)
{
	const char *const argv[] = {
		"ffprobe", "-v", "error", "-protocol_whitelist", "fd",
		"-format_whitelist", "mov,matroska,ogg,avi", "-fd", "0", "-i", "fd:",
		"-select_streams", "v:0", "-show_entries", "stream=codec_type:format=duration",
		"-of", "json", NULL,
	};
	nb_buf result NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = video_clip_run(job, argv, source, -1, &result);
	if (rc)
		return rc;

	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(nb_buf_cstr(&result));
	const cJSON *streams = cJSON_GetObjectItemCaseSensitive(metadata, "streams");
	const cJSON *format = cJSON_GetObjectItemCaseSensitive(metadata, "format");
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(format, "duration"));
	if (!cJSON_GetArraySize(streams) || !text)
		return NB_ERR_INVAL;

	char *end = NULL;
	errno = 0;
	double seconds = strtod(text, &end);
	if (errno || end == text || *end || !isfinite(seconds) || seconds <= 0)
		return NB_ERR_INVAL;

	*duration = seconds;
	return NB_OK;
}

int fcgi_video_clip_write(request_t *request, const struct fcgi_video_clip *clip,
			  int source, int destination, size_t max_bytes)
{
	struct video_clip_job job = {
		.request = request,
		.output = destination,
		.max_bytes = max_bytes,
		.deadline = nb_time_deadline_after_ns(INT64_C(120000000000)),
	};
	double duration = 0;
	int rc = video_clip_duration(&job, source, &duration);
	if (rc)
		return rc;

	if (clip->start >= duration || clip->end > duration + 0.05)
		return NB_ERR_RANGE;

	char start[64], length[64];
	snprintf(start, sizeof(start), "%.6f", clip->start);
	snprintf(length, sizeof(length), "%.6f", clip->end - clip->start);
	nb_buf filter NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&filter,
		"crop=w='max(2,trunc(iw*%.9f/2)*2)':h='max(2,trunc(ih*%.9f/2)*2)':"
		"x='min(trunc(iw*%.9f),iw-ow)':y='min(trunc(ih*%.9f),ih-oh)'",
		clip->width / 100, clip->height / 100, clip->x / 100, clip->y / 100))
		return NB_ERR_NOMEM;

	const char *const argv[] = {
		"ffmpeg", "-v", "error", "-nostdin", "-threads", "2", "-filter_threads", "2",
		"-protocol_whitelist", "fd", "-format_whitelist", "mov,matroska,ogg,avi",
		"-ss", start, "-fd", "0", "-i", "fd:", "-t", length,
		"-map", "0:v:0", "-map", "0:a:0?", "-map_metadata", "-1", "-map_chapters", "-1",
		"-vf", nb_buf_cstr(&filter), "-c:v", "libx264", "-preset", "fast", "-crf", "23",
		"-threads", "2", "-pix_fmt", "yuv420p", "-c:a", "aac", "-f", "mp4", "-fd", "1",
		"fd:", NULL,
	};
	nb_buf result NB_CLEANUP(nb_buf_cleanup) = {0};
	rc = video_clip_run(&job, argv, source, destination, &result);
	if (!rc && video_clip_cancelled(&job))
		rc = job.failure;

	return rc;
}
