#define _GNU_SOURCE
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/services/file_manager.h"
#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "persistence/orm/fcgi_quota.h"
#include "persistence/orm/fcgi_uploads.h"
#include "persistence/orm/fcgi_canvas_board.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "sapi/fastcgi/security.h"
#include "sapi/fastcgi/auth.h"
#include "sapi/fastcgi/services/video_clip.h"
#include "sapi/fastcgi/services/media_info.h"
#include "sapi/fastcgi/services/thumbnail.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/log.h>
#include <nb/utf8.h>
#include <nb/vec.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define FILE_DIRECTORY_MAX 10000U
#define FILE_UPLOAD_MAX_BYTES (64 * 1024 * 1024)

struct file_upload {
	request_t *request;
	int64_t reserved_bytes;
	int parent;
	int directory;
	int descriptor;
	int committed;
	char id[64];
	char name[241];
};

struct managed_file {
	int fd;
	char root[16];
	char path[PATH_MAX];
	char native_path[PATH_MAX];
	struct stat info;
};

struct file_entry {
	char *name;
	time_t modified;
	int directory;
};

static void file_entries_cleanup(nb_vec *entries)
{
	for (size_t index = 0; index < nb_vec_len(entries); index++) {
		struct file_entry *entry = nb_vec_at(entries, index);
		free(entry->name);
	}

	nb_vec_cleanup(entries);
}

static void file_cleanup(struct managed_file *file)
{
	if (file->fd >= 0)
		close(file->fd);
}

void fcgi_directory_cleanup(DIR **directory)
{
	if (*directory)
		closedir(*directory);
}

int fcgi_directory_next(DIR *directory, struct dirent **out)
{
	for (;;) {
		errno = 0;
		*out = readdir(directory);
		if (!*out)
			return errno ? nb_status_from_errno(errno, NULL) : NB_OK;

		const char *name = (*out)->d_name;
		if (strcmp(name, ".") && strcmp(name, ".."))
			return NB_OK;
	}
}

int fcgi_file_query_string(request_t *request, const char *name, char *out, size_t capacity)
{
	const char *cursor = request->query ? request->query : "";
	out[0] = '\0';
	while (*cursor) {
		const char *end = strchr(cursor, '&');
		if (!end)
			end = cursor + strlen(cursor);

		const char *equals = memchr(cursor, '=', (size_t)(end - cursor));
		if (equals && (size_t)(equals - cursor) == strlen(name) &&
		    !memcmp(cursor, name, strlen(name))) {
			nb_buf decoded NB_CLEANUP(nb_buf_cleanup) = {0};
			int rc = nb_url_decode(nb_str_from_parts(equals + 1,
							 (size_t)(end - equals - 1)),
					       true, &decoded, NULL);
			if (!rc && (memchr(nb_buf_cstr(&decoded), 0, nb_buf_len(&decoded)) ||
				    nb_utf8_validate(nb_buf_str(&decoded), NULL) != NB_UTF8_OK))
				rc = NB_ERR_INVAL;

			return rc ? rc : nb_str_copy_to(nb_buf_str(&decoded), out, capacity);
		}

		cursor = *end ? end + 1 : end;
	}

	return NB_OK;
}

static const char *file_mime(const char *path)
{
	const char *extension = strrchr(path, '.');
	static const struct {
		const char *extension;
		const char *mime;
	} types[] = {
		{".html", "text/html; charset=utf-8"},
		{".htm", "text/html; charset=utf-8"},
		{".md", "text/markdown; charset=utf-8"},
		{".txt", "text/plain; charset=utf-8"},
		{".json", "application/json"},
		{".css", "text/css; charset=utf-8"},
		{".js", "text/javascript; charset=utf-8"},
		{".svg", "image/svg+xml"},
		{".png", "image/png"},
		{".jpg", "image/jpeg"},
		{".jpeg", "image/jpeg"},
		{".gif", "image/gif"},
		{".webp", "image/webp"},
		{".avif", "image/avif"},
		{".bmp", "image/bmp"},
		{".heic", "image/heic"},
		{".heif", "image/heif"},
		{".mp4", "video/mp4"},
		{".webm", "video/webm"},
		{".mov", "video/quicktime"},
		{".m4v", "video/mp4"},
		{".ogv", "video/ogg"},
		{".mkv", "video/x-matroska"},
		{".mp3", "audio/mpeg"},
		{".wav", "audio/wav"},
		{".ogg", "audio/ogg"},
		{".m4a", "audio/mp4"},
		{".aac", "audio/aac"},
		{".flac", "audio/flac"},
		{".opus", "audio/ogg"},
		{".weba", "audio/webm"},
		{".pcm", "audio/pcm"},
		{".pdf", "application/pdf"},
		{".woff2", "font/woff2"},
	};
	for (size_t index = 0; extension && index < sizeof(types) / sizeof(types[0]); index++) {
		if (!strcasecmp(extension, types[index].extension))
			return types[index].mime;
	}

	return "application/octet-stream";
}

/* Walk descriptor-relative paths with no symlink following. The last descriptor
 * is also nonblocking: FIFOs/devices cannot hang a request before fstat. */
static int file_open_under(struct managed_file *file, const char *root, const char *path)
{
	return fcgi_open_under(&file->fd, &file->info, root, path);
}

static int reference_part(request_t *request, const cJSON *reference, const char *key, char *out,
			  size_t capacity)
{
	if (!reference)
		return fcgi_file_query_string(request, key, out, capacity);

	const cJSON *value = cJSON_GetObjectItemCaseSensitive(reference, key);
	if (value && !cJSON_IsString(value))
		return NB_ERR_INVAL;

	return nb_str_copy_to(nb_str_from_cstr(value ? value->valuestring : ""), out, capacity);
}

static int file_resolve_reference(request_t *request, struct managed_file *file,
				  const cJSON *reference)
{
	const char *session = path_param_borrow(request, "id");
	if (!session || !store_session_owned_by(request->store, session, request->user_id))
		return NB_ERR_NOT_PERMITTED;

	char workspace[PATH_MAX], output[PATH_MAX], path[PATH_MAX], root[16], artifact[64];
	int rc = reference_part(request, reference, "path", path, sizeof(path));
	if (!rc)
		rc = reference_part(request, reference, "root", root, sizeof(root));

	if (!rc)
		rc = reference_part(request, reference, "artifact", artifact, sizeof(artifact));

	if (!rc)
		rc = fcgi_bridge_file_roots(request->bridge, request->user_id, workspace, output,
					    sizeof(workspace));

	if (rc)
		return rc;

	if (artifact[0]) {
		struct artifact_record record;
		rc = store_artifact_get(request->store, artifact, request->user_id, &record);
		if (rc || strcmp(record.session_id, session))
			return NB_ERR_NOT_PERMITTED;

		nb_buf absolute NB_CLEANUP(nb_buf_cleanup) = {0};
		rc = nb_path_concat(&absolute, fcgi_artifact_output_dir_borrow(request->bridge),
				    record.relative_path);
		if (!rc)
			rc = nb_str_copy_to(nb_buf_str(&absolute), path, sizeof(path));

		if (rc)
			return rc;
	}

	if (root[0] && strcmp(root, "workspace") && strcmp(root, "output"))
		return NB_ERR_INVAL;

	nb_buf joined NB_CLEANUP(nb_buf_cleanup) = {0};
	if (path[0] != '/' && !root[0]) {
		cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		rc = fcgi_bridge_session_request(request->bridge, request->user_id, session,
						 "session.get", NULL, &metadata);
		const char *workdir = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(metadata, "workdir"));
		if (rc || !workdir || !nb_path_is_within(workdir, workspace, false))
			return rc ? rc : NB_ERR_NOT_PERMITTED;

		rc = nb_path_concat(&joined, workdir, path);
		if (rc)
			return rc;
	}

	nb_buf canonical NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *candidate = nb_buf_empty(&joined) ? path : nb_buf_cstr(&joined);
	if (path[0] == '/') {
		rc = nb_path_canonical(&canonical, path, NULL);
		if (rc)
			return rc;

		candidate = nb_buf_cstr(&canonical);
	}

	const char *mount = !strcmp(root, "output") ? output : workspace;
	const char *mount_name = !strcmp(root, "output") ? "output" : "workspace";
	if (candidate[0] == '/') {
		if (nb_path_is_within(candidate, workspace, false)) {
			mount = workspace;
			mount_name = "workspace";
		} else if (nb_path_is_within(candidate, output, false)) {
			mount = output;
			mount_name = "output";
		} else {
			return NB_ERR_NOT_PERMITTED;
		}

		candidate += strlen(mount);
		while (*candidate == '/')
			candidate++;
	}

	rc = nb_str_copy_to(nb_str_from_cstr(candidate), file->path, sizeof(file->path));
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(mount_name), file->root, sizeof(file->root));

	if (!rc)
		rc = file_open_under(file, mount, file->path);

	if (rc == NB_ERR_NOT_FOUND) {
		rc = file_journal_follow(request->bridge, request->user_id, file->root,
					 file->path, &file->fd, &file->info);
		mount = !strcmp(file->root, "output") ? output : workspace;
	}

	nb_buf native_path NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!rc)
		rc = nb_path_concat(&native_path, mount, file->path);

	if (!rc)
		rc = nb_str_copy_to(nb_buf_str(&native_path), file->native_path,
				    sizeof(file->native_path));

	return rc;
}

static int file_resolve(request_t *request, struct managed_file *file)
{
	return file_resolve_reference(request, file, NULL);
}

int fcgi_file_snapshot_changed(const struct stat *before, const struct stat *after)
{
	if (before->st_size != after->st_size || before->st_mtime != after->st_mtime ||
	    before->st_ctime != after->st_ctime)
		return 1;

#ifdef __APPLE__
	return before->st_mtimespec.tv_nsec != after->st_mtimespec.tv_nsec ||
		before->st_ctimespec.tv_nsec != after->st_ctimespec.tv_nsec;
#else
	return before->st_mtim.tv_nsec != after->st_mtim.tv_nsec ||
		before->st_ctim.tv_nsec != after->st_ctim.tv_nsec;
#endif
}

int fcgi_files_share_copy(request_t *request, const cJSON *references, cJSON **out)
{
	if (!out || *out || (references && !cJSON_IsArray(references)) ||
	    cJSON_GetArraySize(references) > 16)
		return NB_ERR_INVAL;

	cJSON *files NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!files)
		return NB_ERR_NOMEM;

	size_t total = 0;
	const cJSON *reference;
	cJSON_ArrayForEach(reference, references) {
		struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
		int rc = cJSON_IsObject(reference)
			? file_resolve_reference(request, &file, reference) : NB_ERR_INVAL;
		if (rc)
			return rc == NB_ERR_NOMEM || rc == NB_ERR_INVAL || rc == NB_ERR_RANGE
				? rc : NB_ERR_NOT_FOUND;

		if (!S_ISREG(file.info.st_mode) || file.info.st_nlink != 1)
			return NB_ERR_NOT_PERMITTED;

		if (file.info.st_size < 0 || file.info.st_size > 8 * 1024 * 1024 ||
		    (size_t)file.info.st_size > 16U * 1024U * 1024U - total)
			return NB_ERR_TOO_BIG;

		nb_buf bytes NB_CLEANUP(nb_buf_cleanup) = {0};
		char buffer[BUFSIZ];
		while (nb_buf_len(&bytes) < (size_t)file.info.st_size) {
			if (request->shutdown && nb_atomic_int_load(request->shutdown))
				return NB_ERR_CANCELLED;

			size_t remaining = (size_t)file.info.st_size - nb_buf_len(&bytes);
			size_t count = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
			ssize_t received = read(file.fd, buffer, count);
			if (received < 0 && errno == EINTR)
				continue;

			if (received <= 0)
				return received ? nb_status_from_errno(errno, NULL) : NB_ERR_AGAIN;

			if (!nb_buf_append(&bytes, buffer, (size_t)received))
				return NB_ERR_NOMEM;
		}

		struct stat after;
		if (fstat(file.fd, &after))
			return nb_status_from_errno(errno, NULL);

		if (after.st_nlink != 1)
			return NB_ERR_NOT_PERMITTED;

		if (fcgi_file_snapshot_changed(&file.info, &after))
			return NB_ERR_AGAIN;

		nb_buf encoded NB_CLEANUP(nb_buf_cleanup) = {0};
		rc = nb_base64_encode(nb_buf_cstr(&bytes), nb_buf_len(&bytes), NB_B64_STD,
				      true, &encoded, NULL);
		if (rc)
			return rc;

		const char *name = strrchr(file.path, '/');
		name = name ? name + 1 : file.path;
		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON *source = item ? cJSON_AddObjectToObject(item, "reference") : NULL;
		const char *path = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(reference, "path"));
		const char *root = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(reference, "root"));
		const char *artifact = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(reference, "artifact"));
		if (!source || !cJSON_AddStringToObject(source, "path", path ? path : "") ||
		    (root && !cJSON_AddStringToObject(source, "root", root)) ||
		    (artifact && !cJSON_AddStringToObject(source, "artifact", artifact)) ||
		    !cJSON_AddStringToObject(item, "name", name) ||
		    !cJSON_AddStringToObject(item, "mime", file_mime(file.path)) ||
		    !cJSON_AddNumberToObject(item, "size_bytes", (double)nb_buf_len(&bytes)) ||
		    !cJSON_AddStringToObject(item, "data", nb_buf_cstr(&encoded)))
			return NB_ERR_NOMEM;

		if (!cJSON_AddItemToArray(files, item))
			return NB_ERR_NOMEM;

		item = NULL;
		total += nb_buf_len(&bytes);
	}

	*out = files;
	files = NULL;
	return NB_OK;
}

int fcgi_files_model_input_copy(request_t *request, const cJSON *attachments, const char *display,
				char **out)
{
	if (!display || !out || *out || (attachments && !cJSON_IsArray(attachments)) ||
	    cJSON_GetArraySize(attachments) > 16)
		return NB_ERR_INVAL;

	nb_buf input NB_CLEANUP(nb_buf_cleanup) = {0};
	cJSON *files NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!files || !nb_buf_append_cstr(&input, display))
		return NB_ERR_NOMEM;

	const cJSON *item;
	cJSON_ArrayForEach (item, attachments) {
		if (!cJSON_IsObject(item))
			return NB_ERR_INVAL;

		struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
		int rc = file_resolve_reference(request, &file, item);
		if (rc)
			return rc == NB_ERR_NOMEM || rc == NB_ERR_INVAL || rc == NB_ERR_RANGE
				       ? rc
				       : NB_ERR_NOT_FOUND;

		if (!S_ISREG(file.info.st_mode))
			return NB_ERR_INVAL;

		cJSON *entry = cJSON_CreateObject();
		if (!entry)
			return NB_ERR_NOMEM;

		if (!cJSON_AddItemToArray(files, entry)) {
			cJSON_Delete(entry);
			return NB_ERR_NOMEM;
		}

		if (!cJSON_AddStringToObject(entry, "path", file.native_path) ||
		    !cJSON_AddStringToObject(entry, "root", file.root) ||
		    !cJSON_AddStringToObject(entry, "relative_path", file.path) ||
		    !cJSON_AddStringToObject(entry, "mime", file_mime(file.path)))
			return NB_ERR_NOMEM;
	}

	if (cJSON_GetArraySize(files)) {
		char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(files);
		if (!json ||
		    !nb_buf_append_cstr(&input,
					"\n\nAttached local files for file and media tools:\n") ||
		    !nb_buf_append_cstr(&input, json))
			return NB_ERR_NOMEM;
	}

	*out = strdup(nb_buf_cstr(&input));
	return *out ? NB_OK : NB_ERR_NOMEM;
}

static void file_error(request_t *request, int rc)
{
	if (rc == NB_ERR_INVAL || rc == NB_ERR_RANGE)
		reply_400(request, "invalid file reference");
	else if (rc == NB_ERR_NOMEM)
		reply_500(request, "file operation failed");
	else
		reply_404(request);
}

/* Birth time is optional. POSIX ctime tracks metadata changes, not creation. */
static int64_t file_created_at(int directory, const char *name, const struct stat *info)
{
#if defined(__APPLE__)
	(void)directory;
	(void)name;
	return info->st_birthtimespec.tv_sec > 0 ? (int64_t)info->st_birthtimespec.tv_sec : 0;
#elif defined(__linux__) && defined(STATX_BTIME) && defined(AT_EMPTY_PATH)
	struct statx details = {0};
	int flags = AT_SYMLINK_NOFOLLOW | (name[0] ? 0 : AT_EMPTY_PATH);
	if (!statx(directory, name, flags, STATX_BTIME | STATX_INO, &details) &&
	    (details.stx_mask & STATX_BTIME) && (details.stx_mask & STATX_INO) &&
	    details.stx_ino == (uint64_t)info->st_ino && details.stx_btime.tv_sec > 0)
		return details.stx_btime.tv_sec;

	return 0;
#else
	(void)directory;
	(void)name;
	(void)info;
	return 0;
#endif
}

int fcgi_file_identity(nb_buf *out, const struct stat *info)
{
#if defined(__APPLE__)
	long long birth = (long long)info->st_birthtimespec.tv_sec;
	long fraction = info->st_birthtimespec.tv_nsec;
#else
	long long birth = 0;
	long fraction = 0;
#endif
	if (!nb_buf_printf(out, "%llx-%llx-%llx-%lx", (unsigned long long)info->st_dev,
			   (unsigned long long)info->st_ino, (unsigned long long)birth,
			   (unsigned long)fraction))
		return NB_ERR_NOMEM;

	return NB_OK;
}

cJSON *fcgi_file_metadata(const char *root, const char *path, const struct stat *info,
			    int64_t created_at)
{
	cJSON *json = cJSON_CreateObject();
	if (!json)
		return NULL;

	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	nb_buf version NB_CLEANUP(nb_buf_cleanup) = {0};
#if defined(__APPLE__)
	long nanoseconds = info->st_mtimespec.tv_nsec;
#else
	long nanoseconds = info->st_mtim.tv_nsec;
#endif
	/* A rename preserves identity, while replacement invalidates a pending transfer. */
	nb_buf identity NB_CLEANUP(nb_buf_cleanup) = {0};
	if (fcgi_file_identity(&identity, info) ||
	    !cJSON_AddStringToObject(json, "file_id", nb_buf_cstr(&identity)) ||
	    !nb_buf_printf(&version, "%s:%lld:%lld:%ld", nb_buf_cstr(&identity),
			   (long long)info->st_mtime, (long long)info->st_size, nanoseconds)) {
		cJSON_Delete(json);
		return NULL;
	}

	if (!cJSON_AddStringToObject(json, "root", root) ||
	    !cJSON_AddStringToObject(json, "path", path) ||
	    !cJSON_AddStringToObject(json, "name", name) ||
	    !cJSON_AddStringToObject(json, "type", S_ISDIR(info->st_mode) ? "directory" : "file") ||
	    !cJSON_AddStringToObject(json, "mime", file_mime(path)) ||
	    !cJSON_AddStringToObject(json, "version", nb_buf_cstr(&version)) ||
	    !cJSON_AddNumberToObject(json, "size_bytes", (double)info->st_size) ||
	    !cJSON_AddNumberToObject(json, "modified_at", (double)info->st_mtime) ||
	    !(created_at > 0 ? cJSON_AddNumberToObject(json, "created_at", (double)created_at)
			    : cJSON_AddNullToObject(json, "created_at"))) {
		cJSON_Delete(json);
		return NULL;
	}

	return json;
}

static void file_reply_json(request_t *request, cJSON *json)
{
	char *body NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(json);
	if (!body)
		reply_500(request, "file response failed");
	else
		reply_200_json(request, body);
}

static int file_upload_remove(int directory, const char *name, int flags)
{
	return !unlinkat(directory, name, flags) || errno == ENOENT;
}

static void file_upload_cleanup(struct file_upload *upload)
{
	int removed = 1;
	if (upload->descriptor >= 0)
		close(upload->descriptor);

	if (upload->directory >= 0) {
		if (!upload->committed) {
			removed &= file_upload_remove(upload->directory, ".partial", 0);
			removed &= file_upload_remove(upload->directory, ".clip", 0);
			removed &= file_upload_remove(upload->directory, upload->name, 0);
		}

		close(upload->directory);
		if (!upload->committed)
			removed &= file_upload_remove(upload->parent, upload->id, AT_REMOVEDIR);
	}

	if (upload->parent >= 0)
		close(upload->parent);

	if (!upload->committed && upload->reserved_bytes && removed) {
		int rc = store_quota_release_storage(upload->request->store,
			upload->request->user_id, upload->reserved_bytes);
		if (rc)
			nb_log_write(upload->request->logger, NB_LOG_DEBUG,
				"Upload storage reservation release failed: %d", rc);
	}
}

/* Uploads never accept a destination path. Descriptor-relative creation keeps
 * writes inside a fresh private directory, including when mounts change. */
static int file_upload_open(request_t *request, struct file_upload *upload)
{
	char workspace[PATH_MAX], output[PATH_MAX];
	int rc = fcgi_bridge_file_roots(request->bridge, request->user_id, workspace, output,
					sizeof(workspace));
	if (rc)
		return rc;

	struct managed_file root NB_CLEANUP(file_cleanup) = {.fd = -1};
	root.fd = open(workspace, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (root.fd < 0)
		return nb_status_from_errno(errno, NULL);

	if (mkdirat(root.fd, "uploads", 0700) && errno != EEXIST)
		return nb_status_from_errno(errno, NULL);

	upload->parent = openat(root.fd, "uploads", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (upload->parent < 0)
		return nb_status_from_errno(errno, NULL);

	rc = fcgi_random_id("upload_", upload->id, sizeof(upload->id));
	if (rc)
		return rc;

	if (mkdirat(upload->parent, upload->id, 0700))
		return nb_status_from_errno(errno, NULL);

	upload->directory = openat(upload->parent, upload->id,
				   O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (upload->directory < 0) {
		rc = nb_status_from_errno(errno, NULL);
		unlinkat(upload->parent, upload->id, AT_REMOVEDIR);
		return rc;
	}

	upload->descriptor = openat(upload->directory, ".partial",
				    O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	return upload->descriptor < 0 ? nb_status_from_errno(errno, NULL) : NB_OK;
}

static int file_upload_receive(request_t *request, struct file_upload *upload)
{
	char buffer[BUFSIZ];
	int remaining = request->content_length;
	while (remaining > 0) {
		if (request->shutdown && nb_atomic_int_load(request->shutdown))
			return NB_ERR_CANCELLED;

		int chunk = remaining < (int)sizeof(buffer) ? remaining : (int)sizeof(buffer);
		int received = FCGX_GetStr(buffer, chunk, request->fcgx->in);
		if (received <= 0)
			return NB_ERR_IO;

		size_t offset = 0;
		while (offset < (size_t)received) {
			ssize_t written = write(upload->descriptor, buffer + offset,
						(size_t)received - offset);
			if (written < 0 && errno == EINTR)
				continue;

			if (written < 0)
				return nb_status_from_errno(errno, NULL);

			if (!written)
				return NB_ERR_IO;

			offset += (size_t)written;
		}

		remaining -= received;
	}

	return NB_OK;
}

static int file_clip_number(request_t *request, const char *key, double *value, int *present)
{
	char text[64];
	int rc = fcgi_file_query_string(request, key, text, sizeof(text));
	if (rc || !text[0])
		return rc;

	char *end = NULL;
	errno = 0;
	double number = strtod(text, &end);
	if (errno || end == text || *end || !isfinite(number))
		return NB_ERR_INVAL;

	*value = number;
	*present = 1;
	return NB_OK;
}

static int file_clip_selection(request_t *request, struct fcgi_video_clip *clip)
{
	int start = 0, end = 0, crop = 0;
	int rc = file_clip_number(request, "clip_start", &clip->start, &start);
	if (!rc)
		rc = file_clip_number(request, "clip_end", &clip->end, &end);

	const char *const keys[] = {"crop_x", "crop_y", "crop_width", "crop_height"};
	double *const values[] = {&clip->x, &clip->y, &clip->width, &clip->height};
	for (size_t index = 0; !rc && index < sizeof(keys) / sizeof(keys[0]); index++)
		rc = file_clip_number(request, keys[index], values[index], &crop);

	clip->enabled = start && end;
	if (rc || (start != end) || (crop && !clip->enabled) ||
	    (clip->enabled && (clip->start < 0 || clip->end - clip->start + 1e-9 < 0.05 ||
		clip->end > 86400 || clip->x < 0 || clip->y < 0 || clip->width <= 0 ||
		clip->height <= 0 || clip->x + clip->width > 100 || clip->y + clip->height > 100)))
		return NB_ERR_INVAL;

	return NB_OK;
}

static int file_upload_finish(request_t *request, struct file_upload *upload,
			      const struct fcgi_video_clip *clip)
{
	struct managed_file output NB_CLEANUP(file_cleanup) = {.fd = -1};
	if (clip->enabled) {
		output.fd = openat(upload->directory, ".clip",
			O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
		if (output.fd < 0)
			return nb_status_from_errno(errno, NULL);

		int rc = fcgi_video_clip_write(request, clip, upload->descriptor, output.fd,
			(size_t)(upload->reserved_bytes - request->content_length));
		if (rc)
			return rc;

		close(upload->descriptor);
		upload->descriptor = output.fd;
		output.fd = -1;
		if (unlinkat(upload->directory, ".partial", 0))
			return nb_status_from_errno(errno, NULL);
	}

	if (renameat(upload->directory, clip->enabled ? ".clip" : ".partial",
		     upload->directory, upload->name))
		return nb_status_from_errno(errno, NULL);

	return NB_OK;
}

struct clipboard_file_plan {
	char owner[64], root[16], path[PATH_MAX], name[241];
	struct stat snapshot;
	const char *id;
};

struct clipboard_upload {
	struct file_upload upload;
	nb_vec names;
};

static void clipboard_upload_cleanup(struct clipboard_upload *batch)
{
	if (!batch->upload.committed && batch->upload.directory >= 0) {
		for (size_t index = 0; index < batch->names.len; index++) {
			char directory[32];
			snprintf(directory, sizeof(directory), "%zu", index);
			int descriptor = openat(batch->upload.directory, directory,
				O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
			if (descriptor >= 0) {
				file_upload_remove(descriptor, *(char **)nb_vec_at(&batch->names, index), 0);
				close(descriptor);
			}

			file_upload_remove(batch->upload.directory, directory, AT_REMOVEDIR);
		}
	}

	for (size_t index = 0; index < batch->names.len; index++)
		free(*(char **)nb_vec_at(&batch->names, index));

	nb_vec_cleanup(&batch->names);
	file_upload_cleanup(&batch->upload);
}

static int clipboard_file_open(request_t *request, const struct clipboard_file_plan *plan,
	struct managed_file *file)
{
	char workspace[PATH_MAX], output[PATH_MAX];
	int rc = fcgi_bridge_file_roots(request->bridge, plan->owner, workspace, output,
		sizeof(workspace));
	if (!rc)
		rc = file_open_under(file, !strcmp(plan->root, "output") ? output : workspace,
				     plan->path);

	if (rc != NB_ERR_NOT_FOUND)
		return rc;

	rc = nb_str_copy_to(nb_str_from_cstr(plan->root), file->root, sizeof(file->root));
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(plan->path), file->path, sizeof(file->path));

	return rc ? rc : file_journal_follow(request->bridge, plan->owner, file->root,
					    file->path, &file->fd, &file->info);
}

static int clipboard_file_plan(request_t *request, const struct fcgi_canvas_board *source,
	const char *session, const cJSON *entry, struct clipboard_file_plan *plan)
{
	const cJSON *expected = cJSON_GetObjectItemCaseSensitive(entry, "file");
	const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "id"));
	const char *root = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(expected, "root"));
	const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(expected, "path"));
	if (!id || !*id || strlen(id) > 200 || !root || !path || !*path ||
	    (strcmp(root, "workspace") && strcmp(root, "output")))
		return NB_ERR_INVAL;

	int rc = nb_str_copy_to(nb_str_from_cstr(source->owner), plan->owner, sizeof(plan->owner));
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(root), plan->root, sizeof(plan->root));

	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(path), plan->path, sizeof(plan->path));

	if (rc)
		return rc;

	if (strcmp(source->owner, request->user_id)) {
		const cJSON *source_id = cJSON_GetObjectItemCaseSensitive(entry, "source_id");
		const char *source_item = source_id ? cJSON_GetStringValue(source_id) : id;
		if (!source_item || !*source_item || strlen(source_item) > 200)
			return NB_ERR_INVAL;

		char owner[64], actual_root[16];
		char *actual_path NB_CLEANUP(nb_charp_cleanup) = NULL;
		rc = canvas_board_file(request->store, session, request->user_id, source_item,
			owner, actual_root, &actual_path);
		if (rc || strcmp(owner, source->owner) || strcmp(root, actual_root) ||
		    strcmp(path, actual_path))
			return rc ? rc : NB_ERR_NOT_PERMITTED;
	}

	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	rc = clipboard_file_open(request, plan, &file);
	if (rc)
		return rc;

	if (!S_ISREG(file.info.st_mode) || file.info.st_nlink != 1)
		return NB_ERR_NOT_PERMITTED;

	if (file.info.st_size < 0 || file.info.st_size > FILE_UPLOAD_MAX_BYTES)
		return NB_ERR_TOO_BIG;

	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = fcgi_file_metadata(root, path, &file.info, 0);
	const cJSON *size = cJSON_GetObjectItemCaseSensitive(expected, "size_bytes");
	const cJSON *modified = cJSON_GetObjectItemCaseSensitive(expected, "modified_at");
	const cJSON *version = cJSON_GetObjectItemCaseSensitive(expected, "version");
	const char *actual = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(metadata, "version"));
	if (!metadata)
		return NB_ERR_NOMEM;

	if (!cJSON_IsNumber(size) || size->valuedouble != (double)file.info.st_size ||
	    !cJSON_IsNumber(modified) || modified->valuedouble != (double)file.info.st_mtime ||
	    (version && (!cJSON_IsString(version) || strcmp(version->valuestring, actual))))
		return NB_ERR_AGAIN;

	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	rc = nb_str_copy_to(nb_str_from_cstr(name), plan->name, sizeof(plan->name));
	if (rc || !*plan->name || !strcmp(plan->name, ".") || !strcmp(plan->name, ".."))
		return rc ? rc : NB_ERR_INVAL;

	for (const unsigned char *cursor = (const unsigned char *)plan->name; *cursor; cursor++) {
		if (*cursor < 32 || *cursor == 127)
			return NB_ERR_INVAL;
	}

	plan->snapshot = file.info;
	plan->id = id;
	return NB_OK;
}

static int clipboard_file_copy(request_t *request, struct clipboard_upload *batch,
	const struct clipboard_file_plan *plan, cJSON *results)
{
	struct managed_file source NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = clipboard_file_open(request, plan, &source);
	if (rc || fcgi_file_snapshot_changed(&plan->snapshot, &source.info))
		return rc ? rc : NB_ERR_AGAIN;

	char *name NB_CLEANUP(nb_charp_cleanup) = strdup(plan->name);
	if (!name || !nb_vec_push_copy(&batch->names, &name))
		return NB_ERR_NOMEM;

	name = NULL;
	char directory[32];
	snprintf(directory, sizeof(directory), "%zu", batch->names.len - 1);
	if (mkdirat(batch->upload.directory, directory, 0700))
		return nb_status_from_errno(errno, NULL);

	struct managed_file destination NB_CLEANUP(file_cleanup) = {.fd = -1};
	destination.fd = openat(batch->upload.directory, directory,
		O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (destination.fd < 0)
		return nb_status_from_errno(errno, NULL);

	if (batch->upload.descriptor < 0)
		batch->upload.descriptor = openat(batch->upload.directory, ".partial",
			O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);

	if (batch->upload.descriptor < 0)
		return nb_status_from_errno(errno, NULL);

	char buffer[BUFSIZ];
	off_t remaining = source.info.st_size;
	while (remaining > 0) {
		if (request->shutdown && nb_atomic_int_load(request->shutdown))
			return NB_ERR_CANCELLED;

		size_t count = remaining < (off_t)sizeof(buffer) ? (size_t)remaining : sizeof(buffer);
		ssize_t received = read(source.fd, buffer, count);
		if (received < 0 && errno == EINTR)
			continue;

		if (received <= 0)
			return received ? nb_status_from_errno(errno, NULL) : NB_ERR_AGAIN;

		size_t offset = 0;
		while (offset < (size_t)received) {
			ssize_t written = write(batch->upload.descriptor, buffer + offset,
				(size_t)received - offset);
			if (written < 0 && errno == EINTR)
				continue;

			if (written <= 0)
				return written ? nb_status_from_errno(errno, NULL) : NB_ERR_IO;

			offset += (size_t)written;
		}

		remaining -= received;
	}

	struct stat after = {0}, copied = {0};
	if (fstat(source.fd, &after) || fstat(batch->upload.descriptor, &copied))
		return nb_status_from_errno(errno, NULL);

	if (after.st_nlink != 1 || fcgi_file_snapshot_changed(&plan->snapshot, &after))
		return NB_ERR_AGAIN;

	if (renameat(batch->upload.directory, ".partial", destination.fd, plan->name))
		return nb_status_from_errno(errno, NULL);

	close(batch->upload.descriptor);
	batch->upload.descriptor = -1;
	nb_buf path NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&path, "uploads/%s/%s/%s", batch->upload.id, directory, plan->name))
		return NB_ERR_NOMEM;

	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *metadata = fcgi_file_metadata("workspace", nb_buf_cstr(&path), &copied, 0);
	if (!item || !metadata) {
		cJSON_Delete(metadata);
		return NB_ERR_NOMEM;
	}

	if (!cJSON_AddItemToObject(item, "file", metadata)) {
		cJSON_Delete(metadata);
		return NB_ERR_NOMEM;
	}

	if (!cJSON_AddStringToObject(item, "id", plan->id) || !cJSON_AddItemToArray(results, item))
		return NB_ERR_NOMEM;

	item = NULL;
	return NB_OK;
}

int fcgi_canvas_files_copy(request_t *request, const char *target, const char *session,
	const cJSON *files, char **out)
{
	struct fcgi_canvas_board destination NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	if (!target || canvas_board_get(request->store, target, request->user_id, &destination) ||
	    strcmp(destination.role, "owner")) {
		return NB_ERR_NOT_PERMITTED;
	}

	if (!out || *out || !session || !cJSON_IsArray(files) ||
	    cJSON_GetArraySize(files) > FCGI_CANVAS_ASSET_LIMIT)
		return NB_ERR_INVAL;

	struct fcgi_canvas_board source NB_CLEANUP(fcgi_canvas_board_cleanup) = {0};
	int rc = canvas_board_get(request->store, session, request->user_id, &source);
	nb_vec plans NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_vec_init(&plans, sizeof(struct clipboard_file_plan));
	cJSON *ids NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!ids)
		rc = NB_ERR_NOMEM;

	int64_t total = 0;
	for (const cJSON *entry = files->child; !rc && entry; entry = entry->next) {
		const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "id"));
		if (!id || cJSON_HasObjectItem(ids, id)) {
			rc = NB_ERR_INVAL;
			break;
		}

		if (!cJSON_AddTrueToObject(ids, id)) {
			rc = NB_ERR_NOMEM;
			break;
		}

		struct clipboard_file_plan *plan = nb_vec_push(&plans);
		if (!plan) {
			rc = NB_ERR_NOMEM;
			break;
		}

		memset(plan, 0, sizeof(*plan));
		rc = clipboard_file_plan(request, &source, session, entry, plan);
		if (!rc)
			total += plan->snapshot.st_size;

		if (total > INT64_C(128) * 1024 * 1024)
			rc = NB_ERR_TOO_BIG;
	}

	struct clipboard_upload batch NB_CLEANUP(clipboard_upload_cleanup) = {
		.upload = {.request = request,
			.parent = -1, .directory = -1, .descriptor = -1},
	};
	nb_vec_init(&batch.names, sizeof(char *));
	if (!rc && plans.len)
		rc = store_quota_reserve_storage(request->store, destination.owner, total, total,
			&batch.upload.reserved_bytes);

	if (!rc && plans.len)
		rc = file_upload_open(request, &batch.upload);

	cJSON *results NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!results)
		rc = NB_ERR_NOMEM;

	for (size_t index = 0; !rc && index < plans.len; index++)
		rc = clipboard_file_copy(request, &batch, nb_vec_at(&plans, index), results);

	char *response NB_CLEANUP(nb_charp_cleanup) = rc ? NULL : cJSON_PrintUnformatted(results);
	if (rc || !response)
		return rc ? rc : NB_ERR_NOMEM;

	if (batch.upload.descriptor >= 0) {
		close(batch.upload.descriptor);
		batch.upload.descriptor = -1;
		file_upload_remove(batch.upload.directory, ".partial", 0);
	}

	batch.upload.committed = 1;
	*out = response;
	response = NULL;
	return NB_OK;
}

void handle_copy_canvas_files(request_t *request)
{
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	char *response NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = fcgi_request_object(request, &body);
	const char *session = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "source_session"));
	if (!rc)
		rc = fcgi_canvas_files_copy(request, path_param_borrow(request, "id"), session,
			cJSON_GetObjectItemCaseSensitive(body, "files"), &response);

	if (!rc)
		reply_200_json(request, response);
	else if (rc == NB_ERR_AGAIN)
		reply_json(request, 409, "{\"error\":\"A source file changed. Copy the selection again.\"}");
	else if (rc == NB_ERR_TOO_BIG)
		reply_json(request, 413, "{\"error\":\"Copy supports 64 MiB per file and 128 MiB total.\"}");
	else if (rc == NB_ERR_NO_SPACE)
		reply_json(request, 429, "{\"error\":\"storage_quota_exceeded\"}");
	else if (rc == NB_ERR_NOT_PERMITTED)
		reply_403(request);
	else
		file_error(request, rc);
}

static void file_upload_reply(request_t *request, struct file_upload *upload, int rc)
{
	struct stat info = {0};
	if (!rc && fstat(upload->descriptor, &info))
		rc = nb_status_from_errno(errno, NULL);

	if (!rc && (info.st_size < 0 || info.st_size > upload->reserved_bytes))
		rc = NB_ERR_STATE;

	nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!rc && !nb_buf_printf(&path, "uploads/%s/%s", upload->id, upload->name))
		rc = NB_ERR_NOMEM;

	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) =
		rc ? NULL : fcgi_file_metadata("workspace", nb_buf_cstr(&path), &info,
					 file_created_at(upload->descriptor, "", &info));
	char *body NB_CLEANUP(nb_charp_cleanup) = metadata ? cJSON_PrintUnformatted(metadata) : NULL;
	if (rc || !body) {
		reply_500(request, "file upload failed");
		return;
	}

	if (upload->reserved_bytes > info.st_size) {
		rc = store_quota_release_storage(request->store, request->user_id,
			upload->reserved_bytes - info.st_size);
		if (rc) {
			/* An uncertain commit may already have released these bytes. Keep
			 * conservative accounting rather than releasing another owner's charge. */
			if (rc == MORPH_ERR_DB_OUTCOME_UNKNOWN)
				upload->reserved_bytes = 0;

			reply_500(request, "storage accounting failed");
			return;
		}

		upload->reserved_bytes = info.st_size;
	}

	const struct session_upload record = {
		.root = "workspace", .path = nb_buf_cstr(&path),
		.file_id = file_string(metadata, "file_id"),
	};
	rc = store_session_upload(request->store, request->user_id,
				  path_param_borrow(request, "id"), &record);
	if (rc) {
		reply_500(request, "upload registration failed");
		return;
	}

	upload->committed = 1;
	reply_201_json(request, body);
}

void handle_upload_file(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	if (!session || !store_session_owned_by(request->store, session, request->user_id)) {
		reply_404(request);
		return;
	}

	if (request->content_length > FILE_UPLOAD_MAX_BYTES) {
		reply_json(request, 413, "{\"error\":\"Uploads are limited to 64 MiB per file.\"}");
		return;
	}

	if (!request->content_type || strcmp(request->content_type, "application/octet-stream")) {
		reply_400(request, "upload body must be application/octet-stream");
		return;
	}

	struct file_upload upload NB_CLEANUP(file_upload_cleanup) = {
		.request = request, .parent = -1, .directory = -1, .descriptor = -1,
	};
	struct fcgi_video_clip clip = {.width = 100, .height = 100};
	if (file_clip_selection(request, &clip)) {
		reply_400(request, "invalid clip range or crop "
			  "(minimum 0.05 seconds; maximum end 24 hours)");
		return;
	}

	int rc = fcgi_file_query_string(request, "name", upload.name, sizeof(upload.name));
	if (rc || !upload.name[0] || !strcmp(upload.name, ".") || !strcmp(upload.name, "..")) {
		reply_400(request, "invalid upload filename (maximum 240 UTF-8 bytes)");
		return;
	}

	for (const unsigned char *cursor = (const unsigned char *)upload.name; *cursor; cursor++) {
		if (*cursor < 32 || *cursor == 127 || *cursor == '/' || *cursor == '\\') {
			reply_400(request, "upload filename must not contain paths or control characters");
			return;
		}
	}

	const char *extension = strrchr(upload.name, '.');
	if (clip.enabled && (!extension || strcasecmp(extension, ".mp4"))) {
		reply_400(request, "video clip filename must end in .mp4");
		return;
	}

	int64_t minimum_bytes = request->content_length + (clip.enabled ? INT64_C(1) : 0);
	int64_t maximum_bytes = request->content_length +
		(clip.enabled ? INT64_C(64) * 1024 * 1024 : 0);
	rc = store_quota_reserve_storage(request->store, request->user_id,
		minimum_bytes, maximum_bytes, &upload.reserved_bytes);
	if (rc) {
		if (rc == NB_ERR_NO_SPACE)
			reply_json(request, 429, "{\"error\":\"storage_quota_exceeded\","
				"\"message\":\"Your storage quota has been reached.\"}");
		else
			reply_500(request, "storage quota unavailable");

		return;
	}

	rc = file_upload_open(request, &upload);
	if (!rc)
		rc = file_upload_receive(request, &upload);

	if (!rc)
		rc = file_upload_finish(request, &upload, &clip);

	if (clip.enabled && rc) {
		if (rc == NB_ERR_NOT_FOUND)
			reply_json(request, 501, "{\"error\":\"Video clipping requires ffmpeg and "
				"ffprobe with the fd protocol, libx264 and AAC.\"}");
		else if (rc == NB_ERR_TOO_BIG) {
			if (upload.reserved_bytes - request->content_length < FILE_UPLOAD_MAX_BYTES)
				reply_json(request, 429, "{\"error\":\"storage_quota_exceeded\","
					"\"message\":\"The video clip exceeds your remaining storage.\"}");
			else
				reply_json(request, 413, "{\"error\":\"The video clip exceeds 64 MiB. "
					"Select a shorter range.\"}");
		} else if (rc == NB_ERR_INVAL || rc == NB_ERR_RANGE)
			reply_400(request, "Video clipping failed. Check the selected range and video format.");
		else
			reply_runtime_error(request, rc);

		return;
	}

	file_upload_reply(request, &upload, rc);
}

static int edit_source(request_t *request, const cJSON *input, struct managed_file *file,
		       bool allow_audio)
{
	if (!cJSON_IsObject(input))
		return NB_ERR_INVAL;

	int rc = file_resolve_reference(request, file, input);
	if (rc)
		return rc;

	const char *mime = file_mime(file->path);
	if (!S_ISREG(file->info.st_mode) || file->info.st_nlink != 1 ||
	    (strncmp(mime, "video/", 6) && (!allow_audio || strncmp(mime, "audio/", 6))))
		return NB_ERR_INVAL;

	if (file->info.st_size > FILE_UPLOAD_MAX_BYTES)
		return NB_ERR_TOO_BIG;

	const cJSON *version = cJSON_GetObjectItemCaseSensitive(input, "version");
	if (version) {
		cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) =
			fcgi_file_metadata(file->root, file->path, &file->info, 0);
		const char *actual = cJSON_GetStringValue(cJSON_GetObjectItem(meta, "version"));
		if (!actual || !cJSON_IsString(version) || strcmp(actual, version->valuestring))
			return NB_ERR_AGAIN;
	}

	return NB_OK;
}

static int edit_source_check(const struct managed_file *file)
{
	struct stat latest = {0};
	if (fstat(file->fd, &latest))
		return nb_status_from_errno(errno, NULL);

	return fcgi_file_snapshot_changed(&file->info, &latest) ? NB_ERR_AGAIN : NB_OK;
}

static int edit_media(request_t *request, const cJSON *body, struct file_upload *upload)
{
	const char *op = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "operation"));
	const char *type = canvas_task_modality(op);
	if (!type || !strcmp(type, "text"))
		return NB_ERR_INVAL;

	const cJSON *files = cJSON_GetObjectItemCaseSensitive(body, "files");
	bool pair = !strcmp(op, "replace_audio") || !strcmp(op, "mix_audio") ||
		    !strcmp(op, "add_audio") || !strcmp(op, "merge_video");
	if (!cJSON_IsArray(files) || cJSON_GetArraySize(files) != (pair ? 2 : 1))
		return NB_ERR_INVAL;

	struct fcgi_media_edit edit = {.operation = op};
	bool trim = !strcmp(op, "trim_video");
	if (trim || !strcmp(op, "extract_frame")) {
		edit.start = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(body,
			"start_time"));
		if (!isfinite(edit.start) || edit.start < 0 || edit.start > 86400)
			return NB_ERR_INVAL;
	}

	if (trim) {
		edit.duration = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(body,
			"duration"));
		if (!isfinite(edit.duration) || edit.duration < 1 || edit.duration > 360)
			return NB_ERR_INVAL;
	}

	struct managed_file source NB_CLEANUP(file_cleanup) = {.fd = -1};
	struct managed_file extra NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = edit_source(request, cJSON_GetArrayItem(files, 0), &source,
			     !strcmp(op, "extract_audio"));
	if (!rc && pair)
		rc = edit_source(request, cJSON_GetArrayItem(files, 1), &extra,
				 strcmp(op, "merge_video") != 0);

	if (rc)
		return rc;

	const char *suffix = !strcmp(type, "audio") ? "m4a" :
			     !strcmp(type, "image") ? "png" : "mp4";
	snprintf(upload->name, sizeof(upload->name), "%s.%s", op, suffix);
	rc = store_quota_reserve_storage(request->store, request->user_id,
		1, FILE_UPLOAD_MAX_BYTES, &upload->reserved_bytes);
	if (!rc)
		rc = file_upload_open(request, upload);

	if (!rc)
		rc = fcgi_media_edit_write(request, &edit, source.fd, extra.fd,
			upload->descriptor, (size_t)upload->reserved_bytes);

	if (!rc)
		rc = edit_source_check(&source);

	if (!rc && pair)
		rc = edit_source_check(&extra);

	struct stat info = {0};
	if (!rc && fstat(upload->descriptor, &info))
		return nb_status_from_errno(errno, NULL);

	if (!rc && !info.st_size)
		return NB_ERR_INVAL;

	if (!rc && info.st_size > upload->reserved_bytes)
		return NB_ERR_TOO_BIG;

	if (!rc && renameat(upload->directory, ".partial", upload->directory, upload->name))
		return nb_status_from_errno(errno, NULL);

	return rc;
}

void handle_process_file(request_t *request)
{
	struct file_upload upload NB_CLEANUP(file_upload_cleanup) = {
		.request = request, .parent = -1, .directory = -1, .descriptor = -1,
	};
	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (!rc)
		rc = edit_media(request, body, &upload);

	if (!rc)
		file_upload_reply(request, &upload, rc);
	else if (rc == NB_ERR_NO_SPACE ||
		 (rc == NB_ERR_TOO_BIG && upload.reserved_bytes > 0 &&
		  upload.reserved_bytes < FILE_UPLOAD_MAX_BYTES))
		reply_json(request, 429, "{\"error\":\"storage_quota_exceeded\"}");
	else if (rc == NB_ERR_TOO_BIG)
		reply_json(request, 413, "{\"error\":\"Media is limited to 64 MiB per file.\"}");
	else if (rc == NB_ERR_AGAIN)
		reply_json(request, 409, "{\"error\":\"Source changed. Refresh the file.\"}");
	else if (rc == NB_ERR_NOT_FOUND && upload.descriptor >= 0)
		reply_json(request, 501, "{\"error\":\"FFmpeg with fd support is required.\"}");
	else if (rc == NB_ERR_INVAL)
		reply_400(request, "Check the input formats, audio tracks and time range.");
	else if (rc == NB_ERR_CANCELLED || rc == NB_ERR_TIMEOUT)
		reply_runtime_error(request, rc);
	else
		file_error(request, rc);
}

void handle_file_media(request_t *request)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = file_resolve(request, &file);
	if (rc) {
		file_error(request, rc);
		return;
	}

	const char *mime = file_mime(file.path);
	int video = !strncmp(mime, "video/", 6);
	int audio = !strncmp(mime, "audio/", 6);
	if (!S_ISREG(file.info.st_mode) || (!video && !audio && strncmp(mime, "image/", 6))) {
		reply_400(request, "Media details are unavailable for this file.");
		return;
	}

	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) =
		fcgi_file_metadata(file.root, file.path, &file.info, 0);
	char expected[256] = {0};
	rc = fcgi_file_query_string(request, "version", expected, sizeof(expected));
	const char *version = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(metadata, "version"));
	if (!metadata || rc) {
		file_error(request, rc ? rc : NB_ERR_NOMEM);
		return;
	}

	if (*expected && strcmp(expected, version)) {
		reply_json(request, 409, "{\"error\":\"The media file changed. Refresh its metadata.\"}");
		return;
	}

	cJSON *media NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	enum fcgi_media_kind kind = audio ? FCGI_MEDIA_AUDIO :
		video ? FCGI_MEDIA_VIDEO : FCGI_MEDIA_IMAGE;
	rc = fcgi_media_info_copy(request->shutdown, file.fd, kind, &media);
	if (rc) {
		reply_json(request, rc == NB_ERR_NOT_FOUND ? 503 : 400,
			"{\"error\":\"Could not read media details. ffprobe is required.\"}");
		return;
	}

	struct stat latest;
	if (fstat(file.fd, &latest)) {
		file_error(request, nb_status_from_errno(errno, NULL));
		return;
	}

	cJSON *updated NB_CLEANUP(cJSON_DeleteOwner) =
		fcgi_file_metadata(file.root, file.path, &latest, 0);
	const char *current = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(updated, "version"));
	if (!current || strcmp(version, current)) {
		reply_json(request, 409, "{\"error\":\"The media file changed. Refresh its metadata.\"}");
		return;
	}

	if (!cJSON_AddStringToObject(media, "version", version)) {
		file_error(request, NB_ERR_NOMEM);
		return;
	}

	file_reply_json(request, media);
}

int fcgi_mention_file(request_t *request, const cJSON *reference, cJSON **out)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = file_resolve_reference(request, &file, reference);
	if (rc)
		return rc == NB_ERR_NOMEM ? rc : NB_ERR_NOT_FOUND;

	if (!S_ISREG(file.info.st_mode) || file.info.st_nlink != 1)
		return NB_ERR_NOT_FOUND;

	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = fcgi_file_metadata(
		file.root, file.path, &file.info, file_created_at(file.fd, "", &file.info));
	if (!metadata)
		return NB_ERR_NOMEM;

	const char *expected = file_string(reference, "file_id");
	if (expected && strcmp(expected, file_string(metadata, "file_id")))
		return NB_ERR_NOT_FOUND;

	*out = metadata;
	metadata = NULL;
	return NB_OK;
}

void handle_file_meta(request_t *request)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = file_resolve(request, &file);
	if (rc) {
		file_error(request, rc);
		return;
	}

	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = fcgi_file_metadata(file.root, file.path, &file.info,
		file_created_at(file.fd, "", &file.info));
	if (json && !strcmp(file.root, "output")) {
		nb_buf relative NB_CLEANUP(nb_buf_cleanup) = {0};
		char *generation_json NB_CLEANUP(nb_charp_cleanup) = NULL;
		if (nb_path_relative_under(&relative, file.native_path,
					   fcgi_artifact_output_dir_borrow(request->bridge), false,
					   NULL) == NB_OK &&
		    store_artifact_generation_copy(request->store, request->user_id,
						   nb_buf_cstr(&relative),
						   &generation_json) == NB_OK) {
			cJSON *generation = cJSON_Parse(generation_json);
			if (generation) {
				int restored = fcgi_media_generation_restore(
					request->bridge, request->store, request->user_id,
					file.native_path, generation);
				if (restored == NB_ERR_NOMEM) {
					cJSON_Delete(generation);
					file_error(request, restored);
					return;
				}

				cJSON_AddItemToObject(json, "generation", generation);
			}
		}
	}

	char cookie[512] = {0};
	if (json && S_ISREG(file.info.st_mode)) {
		const char *session = path_param_borrow(request, "id");
		rc = auth_file_cookie_copy(request, session, cookie, sizeof(cookie));
		if (rc != NB_OK) {
			file_error(request, rc);
			return;
		}

		if (cookie[0]) {
			nb_buf encoded NB_CLEANUP(nb_buf_destroy) = {0};
			nb_buf url NB_CLEANUP(nb_buf_destroy) = {0};
			rc = nb_url_encode(nb_str_from_cstr(file.path), false, &encoded, NULL);
			if (rc != NB_OK || !nb_buf_printf(&url,
				"/api/sessions/%s/files/content?root=%s&path=%s", session,
				file.root, nb_buf_cstr(&encoded)) ||
			    !cJSON_AddStringToObject(json, "stream_url", nb_buf_cstr(&url))) {
				file_error(request, rc != NB_OK ? rc : NB_ERR_NOMEM);
				return;
			}
		}
	}

	request->response_cookie = cookie[0] ? cookie : NULL;
	file_reply_json(request, json);
	request->response_cookie = NULL;
}

static int entry_compare(const void *left, const void *right)
{
	const struct file_entry *source = left;
	const struct file_entry *target = right;
	int directories = target->directory - source->directory;
	if (directories)
		return directories;

	if (source->modified != target->modified)
		return source->modified > target->modified ? -1 : 1;

	return strcmp(source->name, target->name);
}

static int file_entry_kind(int descriptor, const struct dirent *entry, int *directory,
			   time_t *modified)
{
#if defined(DT_DIR) && defined(DT_REG) && defined(DT_UNKNOWN)
	if (!modified && (entry->d_type == DT_DIR || entry->d_type == DT_REG)) {
		*directory = entry->d_type == DT_DIR;
		return NB_OK;
	}

	if (entry->d_type != DT_UNKNOWN && entry->d_type != DT_DIR && entry->d_type != DT_REG)
		return NB_ERR_UNSUPPORTED;

#endif
	struct stat info;
	if (fstatat(descriptor, entry->d_name, &info, AT_SYMLINK_NOFOLLOW))
		return nb_status_from_errno(errno, NULL);

	if (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode))
		return NB_ERR_UNSUPPORTED;

	if (modified)
		*modified = info.st_mtime;

	*directory = S_ISDIR(info.st_mode);
	return NB_OK;
}

void handle_list_files(request_t *request)
{
	int64_t offset = 0, limit = 0, newest = 0;
	if (fcgi_query_i64(request, "newest", 0, &newest) || newest > 1 || newest < 0 ||
	    fcgi_query_i64(request, "offset", 0, &offset) ||
	    fcgi_query_i64(request, "limit", 200, &limit) || limit < 1 || limit > 500 ||
	    (uint64_t)offset > SIZE_MAX - (size_t)limit) {
		reply_400(request, "invalid file pagination");
		return;
	}

	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = file_resolve(request, &file);
	if (rc || !S_ISDIR(file.info.st_mode)) {
		file_error(request, rc ? rc : NB_ERR_INVAL);
		return;
	}

	/* nbase has no descriptor-owning directory iterator. Name ordering can
	 * use directory entry types alone; page metadata is rechecked without links. */
	DIR *directory NB_CLEANUP(fcgi_directory_cleanup) = fdopendir(file.fd);
	if (!directory) {
		file_error(request, nb_status_from_errno(errno, NULL));
		return;
	}

	file.fd = -1;
	nb_vec entries NB_CLEANUP(file_entries_cleanup) = {0};
	nb_vec_init(&entries, sizeof(struct file_entry));
	size_t scanned = 0;
	for (;;) {
		struct dirent *entry = NULL;
		rc = fcgi_directory_next(directory, &entry);
		if (rc) {
			file_error(request, rc);
			return;
		}

		if (!entry)
			break;

		const char *name = entry->d_name;
		if (!strcmp(name, ".morph-private") || !strncmp(name, ".morph-stage-", 13))
			continue;

		if (++scanned > FILE_DIRECTORY_MAX) {
			reply_json(request, 413, "{\"error\":\"directory_too_large\"}");
			return;
		}

		int is_directory = 0;
		time_t modified = 0;
		if (file_entry_kind(dirfd(directory), entry, &is_directory,
				    newest ? &modified : NULL))
			continue;

		if (nb_utf8_validate(nb_str_from_cstr(name), NULL) != NB_UTF8_OK)
			continue;

		char *copy NB_CLEANUP(nb_charp_cleanup) = strdup(name);
		struct file_entry *item = copy ? nb_vec_push(&entries) : NULL;
		if (!item) {
			file_error(request, NB_ERR_NOMEM);
			return;
		}

		item->name = nb_charp_steal(&copy);
		item->directory = is_directory;
		item->modified = modified;
	}

	if (nb_vec_len(&entries) > 1)
		qsort(nb_vec_at(&entries, 0), nb_vec_len(&entries), sizeof(struct file_entry),
		      entry_compare);

	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = fcgi_file_metadata(file.root, file.path, &file.info,
		file_created_at(dirfd(directory), "", &file.info));
	cJSON *items = json ? cJSON_AddArrayToObject(json, "items") : NULL;
	if (!items) {
		file_error(request, NB_ERR_NOMEM);
		return;
	}

	size_t end = (size_t)offset + (size_t)limit;
	if (end > nb_vec_len(&entries))
		end = nb_vec_len(&entries);

	for (size_t index = (size_t)offset; index < end; index++) {
		const struct file_entry *item = nb_vec_at(&entries, index);
		struct stat info;
		if (fstatat(dirfd(directory), item->name, &info, AT_SYMLINK_NOFOLLOW) ||
		    (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode)))
			continue;

		nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
		rc = nb_path_concat(&path, file.path, item->name);
		cJSON *metadata = rc ? NULL : fcgi_file_metadata(file.root, nb_buf_cstr(&path), &info,
			file_created_at(dirfd(directory), item->name, &info));
		if (!metadata || !cJSON_AddItemToArray(items, metadata)) {
			cJSON_Delete(metadata);
			file_error(request, NB_ERR_NOMEM);
			return;
		}
	}

	/* Pagination is conditional on the directory version seen by the first page. */
	char expected[256];
	rc = fcgi_file_query_string(request, "snapshot", expected, sizeof(expected));
	const char *version = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "version"));
	struct stat after;
	if (rc || !version || (*expected && strcmp(version, expected)) ||
	    fstat(dirfd(directory), &after) || fcgi_file_snapshot_changed(&file.info, &after)) {
		reply_json(request, 409, "{\"error\":\"file_conflict\"}");
		return;
	}

	cJSON_AddNumberToObject(json, "total", (double)nb_vec_len(&entries));
	cJSON_AddNumberToObject(json, "offset", (double)offset);
	cJSON_AddNumberToObject(json, "limit", (double)limit);
	cJSON_AddBoolToObject(json, "has_more", end < nb_vec_len(&entries));
	file_reply_json(request, json);
}

struct file_byte_range {
	off_t first;
	off_t length;
	int partial;
};

static int file_range_number(const char *text, char **end, unsigned long long *number)
{
	if (*text < '0' || *text > '9')
		return NB_ERR_RANGE;

	errno = 0;
	*number = strtoull(text, end, 10);
	return errno ? NB_ERR_RANGE : NB_OK;
}

static int file_range_parse(const char *header, off_t size, struct file_byte_range *range)
{
	range->first = 0;
	range->length = size;
	range->partial = 0;
	if (!header || strncmp(header, "bytes=", 6) || strchr(header, ','))
		return NB_OK;

	const char *text = header + 6;
	char *end = NULL;
	unsigned long long first = 0, last = 0;
	if (size <= 0)
		return NB_ERR_RANGE;

	if (*text == '-') {
		if (file_range_number(text + 1, &end, &last) != NB_OK || *end || last == 0)
			return NB_ERR_RANGE;

		if (last > (unsigned long long)size)
			last = (unsigned long long)size;

		range->first = size - (off_t)last;
		range->length = (off_t)last;
	} else {
		if (file_range_number(text, &end, &first) != NB_OK || *end != '-' ||
		    first >= (unsigned long long)size)
			return NB_ERR_RANGE;

		text = end + 1;
		last = (unsigned long long)size - 1;
		if (*text && (file_range_number(text, &end, &last) != NB_OK || *end))
			return NB_ERR_RANGE;

		if (last < first)
			return NB_ERR_RANGE;

		if (last >= (unsigned long long)size)
			last = (unsigned long long)size - 1;

		range->first = (off_t)first;
		range->length = (off_t)(last - first + 1);
	}

	range->partial = 1;
	return NB_OK;
}

static void file_stream(request_t *request, struct managed_file *file)
{
	if (!S_ISREG(file->info.st_mode)) {
		reply_404(request);
		return;
	}

	const char *name = strrchr(file->path, '/');
	name = name ? name + 1 : file->path;
	nb_buf encoded NB_CLEANUP(nb_buf_cleanup) = {0};
	if (nb_url_encode(nb_str_from_cstr(name), false, &encoded, NULL)) {
		reply_500(request, "file response failed");
		return;
	}

	const char *header = FCGX_GetParam("HTTP_RANGE", request->fcgx->envp);
	const char *if_range = FCGX_GetParam("HTTP_IF_RANGE", request->fcgx->envp);
	/* Without a known validator, If-Range requires the complete representation. */
	if (!strcmp(request->method, "HEAD") || (if_range && *if_range))
		header = NULL;

	struct file_byte_range range = {0};
	if (file_range_parse(header, file->info.st_size, &range) != NB_OK) {
		fcgi_record_status(request, 416);
		FCGX_FPrintF(request->fcgx->out,
			"Status: 416 Range Not Satisfiable\r\nContent-Range: bytes */%lld\r\n"
			"Accept-Ranges: bytes\r\nContent-Length: 0\r\n"
			"Cache-Control: private, no-store\r\n\r\n", (long long)file->info.st_size);
		return;
	}

	if (lseek(file->fd, range.first, SEEK_SET) < 0) {
		file_error(request, nb_status_from_errno(errno, NULL));
		return;
	}

	nb_buf content_range NB_CLEANUP(nb_buf_destroy) = {0};
	if (range.partial && !nb_buf_printf(&content_range,
		"Content-Range: bytes %lld-%lld/%lld\r\n", (long long)range.first,
		(long long)(range.first + range.length - 1), (long long)file->info.st_size)) {
		file_error(request, NB_ERR_NOMEM);
		return;
	}

	/* Native players stop reading while their playback buffer is full.
	 * Let nginx drain media responses before the FastCGI write timeout. */
	const char *mime = file_mime(file->path);
	int media = !strncmp(mime, "video/", 6) || !strncmp(mime, "audio/", 6);
	fcgi_record_status(request, range.partial ? 206 : 200);
	FCGX_FPrintF(request->fcgx->out,
		     "Status: %s\r\nContent-Type: %s\r\nContent-Length: %lld\r\n"
		     "Accept-Ranges: bytes\r\n%s"
		     "X-Accel-Buffering: %s\r\n"
		     "Cache-Control: private, no-store\r\nX-Content-Type-Options: nosniff\r\n"
		     "Content-Security-Policy: sandbox\r\n"
		     "X-Request-Id: %s\r\n"
		     "Content-Disposition: attachment; filename=\"file\"; filename*=UTF-8''%s\r\n\r\n",
		     range.partial ? "206 Partial Content" : "200 OK", mime,
		     (long long)range.length, nb_buf_cstr(&content_range), media ? "yes" : "no",
		     request->request_id, nb_buf_cstr(&encoded));
	if (!strcmp(request->method, "HEAD"))
		return;

	char buffer[BUFSIZ];
	off_t remaining = range.length;
	while (remaining > 0) {
		size_t chunk = remaining < (off_t)sizeof(buffer) ? (size_t)remaining : sizeof(buffer);
		ssize_t received = read(file->fd, buffer, chunk);
		if (received < 0 && errno == EINTR)
			continue;

		if (received <= 0 || FCGX_PutStr(buffer, (int)received, request->fcgx->out) < 0)
			break;

		remaining -= received;
	}
}

void handle_file_content(request_t *request)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = file_resolve(request, &file);
	int64_t edge = 0;
	if (!rc && fcgi_query_i64(request, "thumbnail", -1, &edge)) {
		reply_400(request, "invalid thumbnail size");
		return;
	}

	if (!rc && edge >= 0) {
		if (edge != 128 && edge != 256 && edge != 512 && edge != 1024)
			reply_400(request, "thumbnail must be 128, 256, 512 or 1024");
		else if (!S_ISREG(file.info.st_mode) || file.info.st_size > FILE_UPLOAD_MAX_BYTES)
			reply_json(request, 413, "{\"error\":\"thumbnail_too_large\"}");
		else
			fcgi_thumbnail(request, file.fd, &file.info, (int)edge);

		return;
	}

	if (rc)
		file_error(request, rc);
	else if (query_i64(request, "preview", 0) && file.info.st_size > 8 * 1024 * 1024)
		reply_json(request, 413, "{\"error\":\"preview_too_large\"}");
	else
		file_stream(request, &file);
}

void fcgi_file_send(request_t *request, const char *user, const char *root, const char *path)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = nb_str_copy_to(nb_str_from_cstr(path), file.path, sizeof(file.path));
	if (!rc)
		rc = file_open_under(&file, root, path);

	if (rc == NB_ERR_NOT_FOUND) {
		char workspace[PATH_MAX], output[PATH_MAX];
		rc = fcgi_bridge_file_roots(request->bridge, user, workspace, output,
					    sizeof(workspace));
		if (!rc && !strcmp(root, fcgi_artifact_output_dir_borrow(request->bridge))) {
			size_t n = strlen(user);
			if (strncmp(path, user, n) || path[n] != '/')
				rc = NB_ERR_NOT_FOUND;
			else
				rc = nb_str_copy_to(nb_str_from_cstr(path + n + 1), file.path,
						    sizeof(file.path));
		}

		if (!rc)
			rc = nb_str_copy_to(nb_str_from_cstr(!strcmp(root, workspace) ?
				"workspace" : "output"), file.root, sizeof(file.root));

		if (!rc)
			rc = file_journal_follow(request->bridge, user, file.root,
						 file.path, &file.fd, &file.info);
	}

	if (rc)
		file_error(request, rc);
	else
		file_stream(request, &file);
}
