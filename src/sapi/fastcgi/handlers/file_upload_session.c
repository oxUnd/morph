#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/services/media_info.h"
#include "sapi/fastcgi/services/file_manager.h"
#include "persistence/orm/fcgi_quota.h"
#include "persistence/orm/fcgi_uploads.h"
#include <nb/cleanup.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define UPLOAD_LIMIT (64LL * 1024 * 1024 * 1024)
struct upload {
	request_t *request;
	struct file_state state;
	cJSON *entry;
	const char *id;
	int staging;
	int target;
	int64_t size;
	int64_t offset;
};

static void upload_cleanup(struct upload *upload)
{
	file_descriptor_cleanup(&upload->staging);
	file_descriptor_cleanup(&upload->target);
	file_state_cleanup(&upload->state);
}

static int start_upload(struct upload *upload, const cJSON *body)
{
	cJSON *entries = upload->state.data;
	int pending = 0;
	cJSON *entry = NULL, *oldest = NULL;
	cJSON_ArrayForEach (entry, entries) {
		if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "done")))
			pending++;
		else if (!oldest)
			oldest = entry;
	}

	if (pending >= 16)
		return NB_ERR_TOO_BIG;

	if (oldest && cJSON_GetArraySize(entries) - pending >= 32)
		cJSON_Delete(cJSON_DetachItemViaPointer(entries, oldest));

	int fd NB_CLEANUP(file_descriptor_cleanup) =
		openat(upload->staging, upload->id,
		       O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return nb_status_from_errno(errno, NULL);

	struct stat info;
	nb_buf identity NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = fstat(fd, &info) ? NB_ERR_IO : fcgi_file_identity(&identity, &info);
	entry = cJSON_AddObjectToObject(entries, upload->id);
	if (!rc && (!entry ||
		    !cJSON_AddStringToObject(entry, "session_id",
					     path_param_borrow(upload->request, "id")) ||
		    !cJSON_AddStringToObject(entry, "root", file_string(body, "root")) ||
		    !cJSON_AddStringToObject(entry, "path", file_string(body, "path")) ||
		    !cJSON_AddStringToObject(entry, "name", file_string(body, "name")) ||
		    !cJSON_AddStringToObject(entry, "identity", nb_buf_cstr(&identity)) ||
		    !cJSON_AddNumberToObject(entry, "size", (double)upload->size) ||
		    !cJSON_AddNumberToObject(entry, "offset", 0) ||
		    !cJSON_AddStringToObject(entry, "prefix", "")))
		rc = NB_ERR_NOMEM;

	int64_t charge = 0;
	request_t *request = upload->request;
	if (!rc && upload->size)
		rc = store_quota_reserve_storage(request->store, request->user_id, upload->size,
						 upload->size, &charge);

	if (!rc)
		rc = file_state_save(&upload->state);

	if (rc) {
		unlinkat(upload->staging, upload->id, 0);
		if (charge && store_quota_release_storage(request->store, request->user_id, charge))
			return NB_ERR_IO;
	}

	upload->entry = entry;
	return rc;
}

static int check_identity(struct upload *upload, int fd)
{
	struct stat info;
	nb_buf id NB_CLEANUP(nb_buf_cleanup) = {0};
	if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_nlink != 1 ||
	    info.st_size < upload->offset || fcgi_file_identity(&id, &info) ||
	    strcmp(nb_buf_cstr(&id), file_string(upload->entry, "identity")))
		return NB_ERR_AGAIN;

	return NB_OK;
}

static int finish_upload(struct upload *upload, int fd)
{
	if (upload->offset != upload->size)
		return NB_ERR_AGAIN;

	cJSON *entry = upload->entry;
	const char *name = file_string(entry, "name");
	if (fd < 0) {
		name = file_string(entry, "final_name");
		if (!name)
			return NB_ERR_AGAIN;

		int published NB_CLEANUP(file_descriptor_cleanup) = openat(
			upload->target, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
		if (published < 0 || check_identity(upload, published))
			return NB_ERR_AGAIN;
	} else {
		if (ftruncate(fd, upload->size) || fsync(fd))
			return NB_ERR_IO;

		int rc = NB_ERR_EXISTS;
		for (int suffix = 0; suffix <= 1024 && rc == NB_ERR_EXISTS; suffix++) {
			nb_buf candidate NB_CLEANUP(nb_buf_cleanup) = {0};
			if (file_candidate(&candidate, name, 0, suffix))
				return NB_ERR_NOMEM;

			struct stat existing;
			if (!fstatat(upload->target, nb_buf_cstr(&candidate), &existing,
				     AT_SYMLINK_NOFOLLOW))
				continue;

			if (errno != ENOENT)
				return nb_status_from_errno(errno, NULL);

			cJSON_DeleteItemFromObjectCaseSensitive(entry, "final_name");
			if (!cJSON_AddStringToObject(entry, "final_name", nb_buf_cstr(&candidate)))
				return NB_ERR_NOMEM;

			rc = file_state_save(&upload->state);
			if (!rc)
				rc = file_publish(upload->staging, upload->id, upload->target,
						  nb_buf_cstr(&candidate));
		}

		if (rc)
			return rc;
	}

	/* A retry after publication reaches this point through the inode check
	 * above. Bind to the session that started the transfer, even after resume. */
	const char *session = file_string(entry, "session_id");
	const char *parent = file_string(entry, "path");
	nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&path, "%s%s%s", parent, *parent ? "/" : "",
			   file_string(entry, "final_name")))
		return NB_ERR_NOMEM;

	const struct session_upload record = {
		.root = file_string(entry, "root"),
		.path = nb_buf_cstr(&path),
		.file_id = file_string(entry, "identity"),
	};
	request_t *request = upload->request;
	int rc =
		store_session_upload(request->store, request->user_id,
				     session ? session : path_param_borrow(request, "id"), &record);
	if (rc)
		return rc;

	if (!cJSON_AddBoolToObject(entry, "done", 1))
		return NB_ERR_NOMEM;

	return file_state_save(&upload->state);
}

static int append_chunk(struct upload *upload, int fd, const char *data, size_t length)
{
	request_t *request = upload->request;
	int64_t offset = 0;
	char expected[65], digest[65];
	if (fcgi_query_i64(request, "offset", -1, &offset) || offset != upload->offset)
		return NB_ERR_AGAIN;

	int64_t remaining = upload->size - offset;
	if (!remaining || length != (size_t)(remaining < FILE_CHUNK ? remaining : FILE_CHUNK) ||
	    fcgi_file_query_string(request, "sha256", expected, sizeof(expected)) ||
	    file_hash(data, length, digest) || strcmp(expected, digest))
		return NB_ERR_INVAL;

	char pair[129], prefix[65];
	int count =
		snprintf(pair, sizeof(pair), "%s%s", file_string(upload->entry, "prefix"), digest);
	if (count < 0 || (size_t)count >= sizeof(pair) || file_hash(pair, (size_t)count, prefix))
		return NB_ERR_IO;

	size_t written = 0;
	while (written < length) {
		ssize_t n = pwrite(fd, data + written, length - written, offset + (int64_t)written);
		if (n < 0 && errno == EINTR)
			continue;

		if (n <= 0)
			return NB_ERR_IO;

		written += (size_t)n;
	}

	if (fsync(fd))
		return NB_ERR_IO;

	cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(upload->entry, "offset"),
			     (double)offset + (double)length);
	if (!cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(upload->entry, "prefix"),
				  prefix))
		return NB_ERR_NOMEM;

	return file_state_save(&upload->state);
}

static int upload_request(struct upload *upload, const cJSON *body, const char *data, size_t length)
{
	request_t *request = upload->request;
	int rc = file_state_open(&upload->state, request->store, request->user_id, "uploads");
	if (rc)
		return rc;

	cJSON *entry = cJSON_GetObjectItemCaseSensitive(upload->state.data, upload->id);
	upload->entry = entry;
	if (!entry && !body)
		return NB_ERR_NOT_FOUND;

	const cJSON *source = body ? body : entry;
	const char *root = file_string(source, "root"), *path = file_string(source, "path"),
		   *name = file_string(source, "name");
	double bytes = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(source, "size"));
	if (!root || (strcmp(root, "workspace") && strcmp(root, "output")) || !path ||
	    *path == '/' || !file_name_valid(name) || !isfinite(bytes) || bytes < 0 ||
	    bytes > UPLOAD_LIMIT || floor(bytes) != bytes)
		return NB_ERR_INVAL;

	upload->size = (int64_t)bytes;
	if (entry) {
		if (strcmp(root, file_string(entry, "root")) ||
		    strcmp(path, file_string(entry, "path")) ||
		    strcmp(name, file_string(entry, "name")) ||
		    bytes != cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(entry, "size")))
			return NB_ERR_AGAIN;

		upload->offset = (int64_t)cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(entry, "offset"));
		if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "done")) || body)
			return NB_OK;
	}

	char workspace[PATH_MAX], output[PATH_MAX];
	rc = fcgi_bridge_file_roots(request->bridge, request->user_id, workspace, output,
				    sizeof(workspace));
	if (rc)
		return rc;

	const char *mount = !strcmp(root, "workspace") ? workspace : output;
	rc = file_private_open(mount, &upload->staging);
	if (rc)
		return rc;

	int fd NB_CLEANUP(file_descriptor_cleanup) = -1;
	if (entry) {
		fd = openat(upload->staging, upload->id,
			    O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
		if (fd < 0 && errno != ENOENT)
			return NB_ERR_IO;

		if (fd >= 0 && check_identity(upload, fd))
			return NB_ERR_AGAIN;

		if (query_i64(request, "cancel", 0)) {
			if (fd < 0 || unlinkat(upload->staging, upload->id, 0))
				return NB_ERR_AGAIN;

			cJSON_DeleteItemFromObjectCaseSensitive(upload->state.data, upload->id);
			upload->entry = NULL;
			rc = file_state_save(&upload->state);
			if (!rc && upload->size)
				rc = store_quota_release_storage(request->store, request->user_id,
								 upload->size);

			return rc;
		}

		if (!query_i64(request, "finish", 0))
			return fd < 0 ? NB_ERR_AGAIN : append_chunk(upload, fd, data, length);
	}

	struct stat info;
	rc = fcgi_open_under(&upload->target, &info, mount, path);
	if (rc || !S_ISDIR(info.st_mode))
		return NB_ERR_INVAL;

	if (!entry)
		return start_upload(upload, body);

	return finish_upload(upload, fd);
}

static void dispatch_upload(request_t *request, int start)
{
	if (!file_operation_owner(request))
		return;

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	char *data NB_CLEANUP(nb_charp_cleanup) = NULL;
	size_t length = 0;
	int rc = start ? file_operation_body(request, &body)
		       : fcgi_read_body(request, &data, &length);
	const char *id =
		start ? file_string(body, "request_id") : path_param_borrow(request, "item");
	if (!rc && !file_id_valid(id))
		rc = NB_ERR_INVAL;

	struct upload upload NB_CLEANUP(upload_cleanup) = {
		.request = request, .id = id, .staging = -1, .target = -1};
	char workspace[PATH_MAX], output[PATH_MAX];
	int lock NB_CLEANUP(file_descriptor_cleanup) = -1;
	if (!rc)
		rc = fcgi_bridge_file_roots(request->bridge, request->user_id, workspace, output,
					    sizeof(workspace));

	if (!rc)
		rc = file_private_open(workspace, &lock);

	if (!rc && flock(lock, LOCK_EX | LOCK_NB))
		rc = NB_ERR_AGAIN;

	if (!rc)
		rc = upload_request(&upload, body, data, length);

	file_descriptor_cleanup(&lock);
	lock = -1;
	if (rc)
		file_operation_failure(request, rc);
	else if (upload.entry)
		file_operation_reply(request, upload.entry);
	else
		reply_200_json(request, "{\"cancelled\":true}");
}

void handle_file_upload_session(request_t *request)
{
	dispatch_upload(request, 1);
}
void handle_file_chunk(request_t *request)
{
	dispatch_upload(request, 0);
}
