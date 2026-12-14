#include "sapi/fastcgi/services/video_clip.h"
#include <nb/cleanup.h>
#include <nb/log.h>
#include <nb/process.h>
#include <nb/time.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct video_clip_job {
	request_t *request;
	int output;
	int extra;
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
		/* A second read-only input occupies descriptor 2 in quiet mode. */
		.stderr_mode = job->extra >= 0 ? NB_PROCESS_FD : NB_PROCESS_PIPE,
		.stderr_fd = job->extra,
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
		.extra = -1,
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

/* No user strings, network protocols or filesystem paths enter the command. */
#define EDIT_START "ffmpeg", "-nostdin", "-v", "quiet", "-filter_complex_threads", "2"
#define EDIT_INPUT(number) "-threads", "2", "-protocol_whitelist", "fd", \
	"-format_whitelist", "mov,matroska,ogg,avi,mp3,wav,aac,flac", "-fd", number, "-i", "fd:"
#define EDIT_OUTPUT(format) "-map_metadata", "-1", "-map_chapters", "-1", \
	"-threads", "2", "-f", format, "-fd", "1", "fd:", NULL
#define EDIT_VIDEO "-c:v", "libx264", "-preset", "fast", "-pix_fmt", "yuv420p", "-c:a", "aac"

int fcgi_media_edit_write(request_t *request, const struct fcgi_media_edit *edit,
			  int source, int extra, int destination, size_t max_bytes)
{
	struct video_clip_job job = {
		.request = request,
		.output = destination,
		.extra = extra,
		.max_bytes = max_bytes,
		.deadline = nb_time_deadline_after_ns(INT64_C(120000000000)),
	};
	char start[64], length[64];
	snprintf(start, sizeof(start), "%.6f", edit->start);
	snprintf(length, sizeof(length), "%.6f", edit->duration);
	const char *const extract[] = {
		EDIT_START, EDIT_INPUT("0"), "-map", "0:a:0", "-c:a", "aac", EDIT_OUTPUT("ipod"),
	};
	const char *const replace[] = {
		EDIT_START, EDIT_INPUT("0"), EDIT_INPUT("2"), "-map", "0:v:0", "-map", "1:a:0",
		"-c:v", "copy", "-af", "apad", "-shortest", "-c:a", "aac", EDIT_OUTPUT("mp4"),
	};
	const char *const mix[] = {
		EDIT_START, EDIT_INPUT("0"), EDIT_INPUT("2"),
		"-filter_complex", "[0:a:0][1:a:0]amix=inputs=2:duration=longest,apad[a]",
		"-map", "0:v:0", "-map", "[a]", "-c:v", "copy", "-shortest",
		"-c:a", "aac", EDIT_OUTPUT("mp4"),
	};
	const char *const add[] = {
		EDIT_START, EDIT_INPUT("0"), EDIT_INPUT("2"), "-map", "0:v:0",
		"-map", "0:a:0", "-map", "1:a:0", "-c:v", "copy", "-af", "apad",
		"-shortest", "-c:a", "aac", EDIT_OUTPUT("mp4"),
	};
	const char *const frame[] = {
		EDIT_START, "-ss", start, EDIT_INPUT("0"), "-map", "0:v:0", "-frames:v", "1",
		"-c:v", "png", EDIT_OUTPUT("image2pipe"),
	};
	const char *const trim[] = {
		EDIT_START, "-ss", start, EDIT_INPUT("0"), "-t", length,
		"-map", "0:v:0", "-map", "0:a:0?", EDIT_VIDEO, EDIT_OUTPUT("mp4"),
	};
	const char *const convert[] = {
		EDIT_START, EDIT_INPUT("0"), "-map", "0:v:0", "-map", "0:a:0?",
		EDIT_VIDEO, EDIT_OUTPUT("mp4"),
	};
	const char *const merge[] = {
		EDIT_START, EDIT_INPUT("0"), EDIT_INPUT("2"), "-filter_complex",
		"[0:v:0]setpts=PTS-STARTPTS,setsar=1[v];"
		"[1:v:0]setpts=PTS-STARTPTS,setsar=1[w];"
		"[v][0:a:0][w][1:a:0]concat=n=2:v=1:a=1[video][audio]",
		"-map", "[video]", "-map", "[audio]", EDIT_VIDEO, EDIT_OUTPUT("mp4"),
	};
	const char *op = edit->operation;
	const char *const *args = NULL;
	if (!strcmp(op, "extract_audio"))
		args = extract;
	else if (!strcmp(op, "replace_audio"))
		args = replace;
	else if (!strcmp(op, "mix_audio"))
		args = mix;
	else if (!strcmp(op, "add_audio"))
		args = add;
	else if (!strcmp(op, "trim_video"))
		args = trim;
	else if (!strcmp(op, "extract_frame"))
		args = frame;
	else if (!strcmp(op, "convert_video"))
		args = convert;
	else if (!strcmp(op, "merge_video"))
		args = merge;
	else
		return NB_ERR_INVAL;

	nb_buf result NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = video_clip_run(&job, args, source, destination, &result);
	if (!rc && video_clip_cancelled(&job))
		rc = job.failure;

	return rc;
}
