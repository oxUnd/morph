#include "models/media_output.h"
#include "http/request.h"
#include "media/image.h"
#include "media/validate.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/file.h>
#include <nb/random.h>
#include <nb/log.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

struct output_file {
	nb_buf directory;
	nb_buf temporary;
	int fd;
	size_t length;
};

static void output_cleanup(struct output_file *file)
{
	if (file->fd >= 0)
		close(file->fd);

	if (file->temporary.len)
		nb_file_remove(nb_buf_cstr(&file->temporary), NULL);

	nb_buf_destroy(&file->temporary);
	nb_buf_destroy(&file->directory);
}

static int output_open(struct output_file *file, const char *directory)
{
	int rc = nb_path_expand(&file->directory,
		directory && *directory ? directory : "~/.morph/output", NULL);
	if (!rc)
		rc = nb_file_mkdir(nb_buf_cstr(&file->directory), true, NULL);

	if (!rc)
		rc = nb_file_temp_in(&file->temporary, nb_buf_cstr(&file->directory),
				     &file->fd, NULL);

	return rc;
}

static nb_status output_receive(nb_http_call *call, nb_str data, void *ctx, nb_err *error)
{
	struct output_file *file = ctx;
	(void)call;
	while (data.len) {
		ssize_t n = write(file->fd, data.ptr, data.len);
		if (n < 0) {
			if (errno == EINTR)
				continue;

			return nb_status_from_errno(errno, error);
		}

		if (!n)
			return NB_ERR_IO;

		file->length += (size_t)n;
		data.ptr += n;
		data.len -= (size_t)n;
	}

	return NB_OK;
}

static int output_publish(struct output_file *file, const char *prefix, const char *extension,
			  char *path, size_t capacity)
{
	if (!prefix || !*prefix || !extension || !*extension || strchr(prefix, '/') ||
	    strchr(extension, '/'))
		return NB_ERR_INVAL;

	if (fsync(file->fd))
		return nb_status_from_errno(errno, NULL);

	int fd = file->fd;
	file->fd = -1;
	if (close(fd))
		return nb_status_from_errno(errno, NULL);

	const char *directory = nb_buf_cstr(&file->directory);
	for (int attempt = 0; attempt < 16; attempt++) {
		nb_buf name NB_CLEANUP(nb_buf_cleanup) = {0};
		nb_buf destination NB_CLEANUP(nb_buf_cleanup) = {0};
		if (!nb_buf_printf(&name, "%s_", prefix))
			return nb_buf_status(&name);

		int rc = nb_random_hex(&name, 8, NULL);
		if (rc)
			return rc;

		if (!nb_buf_printf(&name, ".%s", extension))
			return nb_buf_status(&name);

		rc = nb_path_concat(&destination, directory, nb_buf_cstr(&name));
		if (rc)
			return rc;

		if (destination.len >= capacity)
			return NB_ERR_NAME_TOO_LONG;

		const char *target = nb_buf_cstr(&destination);
		rc = nb_file_rename_noreplace(nb_buf_cstr(&file->temporary), target, NULL);
		if (rc == NB_ERR_EXISTS)
			continue;

		if (rc)
			return rc;

		nb_buf_clear(&file->temporary);
		rc = nb_file_sync_dir(directory, NULL);
		if (rc) {
			nb_file_remove(target, NULL);
			return rc;
		}

		memcpy(path, target, destination.len + 1);
		return NB_OK;
	}

	return NB_ERR_EXISTS;
}

int media_output_download(const struct http_control *control, const char *url,
	const char *output_dir, const char *prefix, const char *extension,
	char *path, size_t path_size)
{
	int width, height;
	return media_output_download_timed(control, url, output_dir, prefix, extension,
		path, path_size, NULL, &width, &height);
}

int media_output_download_timed(
	const struct http_control *control, const char *url,
	const char *output_dir, const char *prefix, const char *extension,
	char *path, size_t path_size, const nb_http_timeouts *timeouts, int *width, int *height)
{
	if (!url || !prefix || !path || !path_size || !width || !height)
		return NB_ERR_INVAL;

	path[0] = '\0';
	if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8))
		return NB_ERR_PROTOCOL;

	struct output_file file NB_CLEANUP(output_cleanup) = {.fd = -1};
	nb_http_client *client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *call NB_CLEANUP(http_call_cleanup) = NULL;
	nb_http_handler handler = {.ctx = &file, .on_data = output_receive};
	nb_http_request request;
	http_request_init(&request, "GET", url);
	request.max_body_bytes = !extension ? MORPH_MEDIA_MAX_FILE_BYTES :
		(!strcmp(extension, "mp4") ? 1024U : 256U) * 1024U * 1024U;
	if (timeouts)
		request.timeouts = *timeouts;

	int rc = output_open(&file, output_dir);
	if (!rc)
		rc = http_client_open(control, &client);

	if (!rc)
		rc = http_request_run(control, client, &request, &handler, &call);

	if (rc)
		return rc;

	const nb_http_result *result = nb_http_call_result(call);
	const nb_http_response *response = result ? result->response : NULL;
	if (!response)
		return NB_ERR_PROTOCOL;

	if (response->status_code != 200) {
		nb_log_write(control ? control->logger : NULL, NB_LOG_ERROR,
			"media download returned HTTP %d", response->status_code);
		return MORPH_ERR_API;
	}

	if (!extension) {
		nb_buf image NB_CLEANUP(nb_buf_cleanup) = {0};
		rc = nb_file_read_all(nb_buf_cstr(&file.temporary), &image,
				      MORPH_MEDIA_MAX_FILE_BYTES, NULL);
		if (!rc)
			rc = media_validate_image((const unsigned char *)image.ptr, image.len,
						  &extension, width, height);
	} else {
		rc = media_validate_stream(file.fd, file.length, extension);
	}

	return rc ? rc : output_publish(&file, prefix, extension, path, path_size);
}

int media_output_write(const char *output_dir, const char *prefix, const char *extension,
		       const void *data, size_t len, char *path, size_t path_size)
{
	if (!path || !path_size || (!data && len))
		return NB_ERR_INVAL;

	path[0] = '\0';
	struct output_file file NB_CLEANUP(output_cleanup) = {.fd = -1};
	int rc = output_open(&file, output_dir);
	if (!rc)
		rc = output_receive(NULL, nb_str_from_parts(data, len), &file, NULL);

	return rc ? rc : output_publish(&file, prefix, extension, path, path_size);
}
