#include "sapi/fastcgi/services/media_info.h"
#include "models/image_gen.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/process.h>
#include <nb/time.h>
#include <nb/str.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

struct media_info_job {
	nb_atomic_int *shutdown;
	int64_t deadline;
};

static int media_info_cancelled(void *context)
{
	const struct media_info_job *job = context;
	return (job->shutdown && nb_atomic_int_load(job->shutdown)) ||
		!nb_time_remaining_ns(job->deadline);
}

static double media_number(const cJSON *value)
{
	double number = 0;
	if (cJSON_IsNumber(value)) {
		number = value->valuedouble;
	} else if (cJSON_IsString(value)) {
		char *end = NULL;
		errno = 0;
		number = strtod(value->valuestring, &end);
		if (errno || end == value->valuestring || *end)
			return 0;
	}

	return isfinite(number) && number > 0 ? number : 0;
}

static int media_fraction(const char *text, char separator, double *numerator,
	double *denominator)
{
	if (!text)
		return 0;

	char *middle = NULL, *end = NULL;
	errno = 0;
	double top = strtod(text, &middle);
	if (errno || middle == text || *middle != separator)
		return 0;

	double bottom = strtod(middle + 1, &end);
	if (errno || end == middle + 1 || *end || !isfinite(top) || !isfinite(bottom) ||
	    top <= 0 || bottom <= 0)
		return 0;

	*numerator = top;
	*denominator = bottom;
	return 1;
}

static int media_rotation(const cJSON *stream)
{
	const cJSON *side_data = cJSON_GetObjectItemCaseSensitive(stream, "side_data_list");
	for (const cJSON *entry = side_data ? side_data->child : NULL; entry; entry = entry->next) {
		const cJSON *rotation = cJSON_GetObjectItemCaseSensitive(entry, "rotation");
		if (cJSON_IsNumber(rotation) && isfinite(rotation->valuedouble)) {
			double quarter = fmod(fabs(rotation->valuedouble), 180);
			if (fabs(quarter - 90) < 0.01)
				return 1;
		}
	}

	return 0;
}

static int media_image_rotation(int descriptor)
{
	unsigned char magic[2] = {0};
	if (pread(descriptor, magic, sizeof(magic), 0) != (ssize_t)sizeof(magic) ||
	    magic[0] != 0xff || magic[1] != 0xd8)
		return 1;

	nb_buf header NB_CLEANUP(nb_buf_cleanup) = {0};
	unsigned char block[BUFSIZ];
	while (nb_buf_len(&header) < 1024U * 1024U) {
		ssize_t count = pread(descriptor, block, sizeof(block), (off_t)nb_buf_len(&header));
		if (count < 0) {
			if (errno == EINTR)
				continue;

			return 0;
		}

		if (!count)
			break;

		if (!nb_buf_append(&header, block, (size_t)count))
			return 0;
	}

	return image_source_orientation((const unsigned char *)nb_buf_cstr(&header),
		nb_buf_len(&header));
}

static int media_duration_info(const cJSON *probe, const cJSON *stream, cJSON *result)
{
	const cJSON *format = cJSON_GetObjectItemCaseSensitive(probe, "format");
	double duration = media_number(cJSON_GetObjectItemCaseSensitive(stream, "duration"));
	if (duration <= 0)
		duration = media_number(cJSON_GetObjectItemCaseSensitive(format, "duration"));

	if (duration > 0 && !cJSON_AddNumberToObject(result, "duration_seconds", duration))
		return NB_ERR_NOMEM;

	return NB_OK;
}

static int media_audio_info(const cJSON *audio, cJSON *result)
{
	const char *codec = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(audio, "codec_name"));
	if (!cJSON_AddBoolToObject(result, "has_audio", audio != NULL) ||
	    (codec && !cJSON_AddStringToObject(result, "audio_codec", codec)))
		return NB_ERR_NOMEM;

	static const struct {
		const char *source;
		const char *name;
	} fields[] = {
		{"sample_rate", "audio_sample_rate"},
		{"channels", "audio_channels"},
		{"bit_rate", "audio_bit_rate"},
		{"bits_per_sample", "audio_bit_depth"},
	};
	for (size_t index = 0; index < sizeof(fields) / sizeof(fields[0]); index++) {
		double value = media_number(
			cJSON_GetObjectItemCaseSensitive(audio, fields[index].source));
		if (value > 0 && value <= INT_MAX &&
		    !cJSON_AddNumberToObject(result, fields[index].name, value))
			return NB_ERR_NOMEM;
	}

	return NB_OK;
}

static int media_info_parse(const cJSON *probe, enum fcgi_media_kind kind, int orientation,
	cJSON *result)
{
	const cJSON *streams = cJSON_GetObjectItemCaseSensitive(probe, "streams");
	const cJSON *selected = NULL, *audio = NULL;
	for (const cJSON *stream = streams ? streams->child : NULL; stream; stream = stream->next) {
		const char *type = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(stream, "codec_type"));
		const cJSON *disposition = cJSON_GetObjectItemCaseSensitive(stream, "disposition");
		double attached = cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(disposition, "attached_pic"));
		if (type && !strcmp(type, "video") && !selected &&
		    (kind == FCGI_MEDIA_IMAGE || attached != 1))
			selected = stream;
		else if (type && !strcmp(type, "audio") && !audio)
			audio = stream;
	}

	if (kind == FCGI_MEDIA_AUDIO) {
		if (!audio)
			return NB_ERR_FORMAT;

		int rc = media_duration_info(probe, audio, result);
		return rc ? rc : media_audio_info(audio, result);
	}

	double width = media_number(cJSON_GetObjectItemCaseSensitive(selected, "width"));
	double height = media_number(cJSON_GetObjectItemCaseSensitive(selected, "height"));
	if (width <= 0 || height <= 0 || width > INT_MAX || height > INT_MAX)
		return NB_ERR_FORMAT;

	double aspect_width = width, aspect_height = height;
	const char *ratio = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(selected, "display_aspect_ratio"));
	media_fraction(ratio, ':', &aspect_width, &aspect_height);
	if (media_rotation(selected) || orientation >= 5) {
		double encoded_width = width;
		width = height;
		height = encoded_width;
		double numerator = aspect_width;
		aspect_width = aspect_height;
		aspect_height = numerator;
	}

	if (!cJSON_AddNumberToObject(result, "width", width) ||
	    !cJSON_AddNumberToObject(result, "height", height) ||
	    !cJSON_AddNumberToObject(result, "aspect_width", aspect_width) ||
	    !cJSON_AddNumberToObject(result, "aspect_height", aspect_height))
		return NB_ERR_NOMEM;

	if (kind == FCGI_MEDIA_IMAGE)
		return NB_OK;

	double frames = 0, seconds = 0;
	const char *rate = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(selected, "avg_frame_rate"));
	if (media_fraction(rate, '/', &frames, &seconds) &&
	    !cJSON_AddNumberToObject(result, "frame_rate", frames / seconds))
		return NB_ERR_NOMEM;

	int rc = media_duration_info(probe, selected, result);
	if (rc)
		return rc;

	const char *codec = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(selected, "codec_name"));
	if (codec && !cJSON_AddStringToObject(result, "video_codec", codec))
		return NB_ERR_NOMEM;

	return media_audio_info(audio, result);
}

int fcgi_media_info_copy(nb_atomic_int *shutdown, int descriptor, enum fcgi_media_kind kind,
	cJSON **out)
{
	if (descriptor < 0 || !out || *out || kind < FCGI_MEDIA_IMAGE ||
	    kind > FCGI_MEDIA_AUDIO)
		return NB_ERR_INVAL;

	int orientation = kind == FCGI_MEDIA_IMAGE ? media_image_rotation(descriptor) : 1;
	if (orientation < 1 || orientation > 8)
		return NB_ERR_FORMAT;

	struct media_info_job job = {.shutdown = shutdown,
		.deadline = nb_time_deadline_after_ns(INT64_C(5000000000))};
	const char *const argv[] = {
		"ffprobe", "-v", "error", "-threads", "1", "-max_alloc", "67108864",
		"-probesize", "1048576",
		"-analyzeduration", "1000000", "-protocol_whitelist", "fd",
		"-format_whitelist", "mov,matroska,ogg,avi,png_pipe,jpeg_pipe,webp_pipe,"
			"gif,bmp_pipe,tiff_pipe,mp3,wav,flac,aac,aiff",
		"-fd", "0", "-i", "fd:", "-show_entries",
		"stream=codec_type,codec_name,width,height,display_aspect_ratio,avg_frame_rate,"
			"duration,sample_rate,channels,bit_rate,bits_per_sample:"
			"stream_disposition=attached_pic,default:"
			"stream_side_data=rotation:format=duration",
		"-of", "json", NULL,
	};
	const nb_process_options options = {.argv = argv, .search_path = true,
		.close_fds = true, .new_group = true, .stdin_mode = NB_PROCESS_FD,
		.stdin_fd = descriptor, .stdout_mode = NB_PROCESS_PIPE,
		.stderr_mode = NB_PROCESS_PIPE};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (rc)
		return rc;

	const nb_process_exchange_options exchange = {.timeout_ms = 5000,
		.max_output = 32768, .cancelled = media_info_cancelled, .cancel_ctx = &job};
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf errors NB_CLEANUP(nb_buf_cleanup) = {0};
	int code = 0;
	rc = nb_process_exchange(child, NULL, 0, &exchange, &output, &errors, &code, NULL);
	if (rc || code)
		return rc ? rc : code == 127 ? NB_ERR_NOT_FOUND : NB_ERR_FORMAT;

	cJSON *probe NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(nb_buf_cstr(&output));
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!probe || !result)
		return NB_ERR_NOMEM;

	rc = media_info_parse(probe, kind, orientation, result);
	if (rc)
		return rc;

	*out = result;
	result = NULL;
	return NB_OK;
}

int fcgi_open_under(int *fd, struct stat *info, const char *root, const char *path)
{
	*fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (*fd < 0)
		return nb_status_from_errno(errno, NULL);

	char relative[PATH_MAX];
	int rc = nb_str_copy_to(nb_str_from_cstr(path), relative, sizeof(relative));
	if (rc)
		return rc;

	char *save = NULL;
	char *part = strtok_r(relative, "/", &save);
	while (part) {
		if (!strcasecmp(part, ".morph-private") || !strncasecmp(part, ".morph-stage-", 13) ||
		    !strcmp(part, "..") || !strcmp(part, ".") || strchr(part, '\\'))
			return NB_ERR_NOT_PERMITTED;

		char *next = strtok_r(NULL, "/", &save);
		int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
		if (next)
			flags |= O_DIRECTORY;

		int descriptor = openat(*fd, part, flags);
		if (descriptor < 0)
			return nb_status_from_errno(errno, NULL);

		close(*fd);
		*fd = descriptor;
		part = next;
	}

	if (fstat(*fd, info))
		return nb_status_from_errno(errno, NULL);

	return S_ISREG(info->st_mode) || S_ISDIR(info->st_mode)
		       ? NB_OK : NB_ERR_NOT_PERMITTED;
}
