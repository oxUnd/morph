#define _GNU_SOURCE
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/utf8.h>
#include <nb/vec.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define FILE_DIRECTORY_MAX 10000U

struct managed_file {
	int fd;
	char root[16];
	char path[PATH_MAX];
	char native_path[PATH_MAX];
	struct stat info;
};

struct file_entry {
	char name[PATH_MAX];
	struct stat info;
};

static void file_cleanup(struct managed_file *file)
{
	if (file->fd >= 0)
		close(file->fd);
}

static void directory_cleanup(DIR **directory)
{
	if (*directory)
		closedir(*directory);
}

static int query_string(request_t *request, const char *name, char *out, size_t capacity)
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
		{".html", "text/html; charset=utf-8"}, {".htm", "text/html; charset=utf-8"},
		{".md", "text/markdown; charset=utf-8"}, {".txt", "text/plain; charset=utf-8"},
		{".json", "application/json"}, {".css", "text/css; charset=utf-8"},
		{".js", "text/javascript; charset=utf-8"}, {".svg", "image/svg+xml"},
		{".png", "image/png"}, {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"},
		{".gif", "image/gif"}, {".webp", "image/webp"}, {".avif", "image/avif"},
		{".mp4", "video/mp4"}, {".webm", "video/webm"}, {".mov", "video/quicktime"},
		{".mp3", "audio/mpeg"}, {".wav", "audio/wav"}, {".ogg", "audio/ogg"},
		{".pdf", "application/pdf"}, {".woff2", "font/woff2"},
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
	file->fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (file->fd < 0)
		return nb_status_from_errno(errno, NULL);

	char relative[PATH_MAX];
	int rc = nb_str_copy_to(nb_str_from_cstr(path), relative, sizeof(relative));
	if (rc)
		return rc;

	char *save = NULL;
	char *part = strtok_r(relative, "/", &save);
	while (part) {
		if (!strcmp(part, "..") || !strcmp(part, ".") || strchr(part, '\\'))
			return NB_ERR_NOT_PERMITTED;

		char *next = strtok_r(NULL, "/", &save);
		int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
		if (next)
			flags |= O_DIRECTORY;

		int descriptor = openat(file->fd, part, flags);
		if (descriptor < 0)
			return nb_status_from_errno(errno, NULL);

		close(file->fd);
		file->fd = descriptor;
		part = next;
	}

	if (fstat(file->fd, &file->info))
		return nb_status_from_errno(errno, NULL);

	return S_ISREG(file->info.st_mode) || S_ISDIR(file->info.st_mode)
		       ? NB_OK : NB_ERR_NOT_PERMITTED;
}

static int reference_part(request_t *request, const cJSON *reference, const char *key, char *out,
			  size_t capacity)
{
	if (!reference)
		return query_string(request, key, out, capacity);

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

static cJSON *file_metadata(const char *root, const char *path, const struct stat *info)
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
	if (!nb_buf_printf(&version, "%lld:%lld:%ld", (long long)info->st_mtime,
			   (long long)info->st_size, nanoseconds)) {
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
	    !cJSON_AddNumberToObject(json, "modified_at", (double)info->st_mtime)) {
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

void handle_file_meta(request_t *request)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = file_resolve(request, &file);
	if (rc) {
		file_error(request, rc);
		return;
	}

	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = file_metadata(file.root, file.path, &file.info);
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

	file_reply_json(request, json);
}

static int entry_compare(const void *left, const void *right)
{
	const struct file_entry *source = left;
	const struct file_entry *target = right;
	int directories = (int)S_ISDIR(target->info.st_mode) - (int)S_ISDIR(source->info.st_mode);
	return directories ? directories : strcmp(source->name, target->name);
}

void handle_list_files(request_t *request)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = file_resolve(request, &file);
	if (rc || !S_ISDIR(file.info.st_mode)) {
		file_error(request, rc ? rc : NB_ERR_INVAL);
		return;
	}

	/* nbase has no descriptor-owning directory iterator. fdopendir preserves
	 * the no-follow walk; fstatat checks each entry against that descriptor. */
	DIR *directory NB_CLEANUP(directory_cleanup) = fdopendir(file.fd);
	if (!directory) {
		file_error(request, nb_status_from_errno(errno, NULL));
		return;
	}

	file.fd = -1;
	nb_vec entries NB_CLEANUP(nb_vec_destroy) = {0};
	nb_vec_init(&entries, sizeof(struct file_entry));
	size_t scanned = 0;
	for (;;) {
		errno = 0;
		struct dirent *entry = readdir(directory);
		if (!entry) {
			if (errno) {
				file_error(request, nb_status_from_errno(errno, NULL));
				return;
			}

			break;
		}

		const char *name = entry->d_name;
		if (!strcmp(name, ".") || !strcmp(name, ".."))
			continue;

		if (++scanned > FILE_DIRECTORY_MAX) {
			reply_json(request, 413, "{\"error\":\"directory_too_large\"}");
			return;
		}

		struct file_entry item = {0};
		if (fstatat(dirfd(directory), name, &item.info, AT_SYMLINK_NOFOLLOW) ||
		    (!S_ISDIR(item.info.st_mode) && !S_ISREG(item.info.st_mode)))
			continue;

		if (nb_utf8_validate(nb_str_from_cstr(name), NULL) != NB_UTF8_OK)
			continue;

		rc = nb_str_copy_to(nb_str_from_cstr(name), item.name, sizeof(item.name));
		if (rc || !nb_vec_push_copy(&entries, &item)) {
			file_error(request, rc ? rc : NB_ERR_NOMEM);
			return;
		}
	}

	if (nb_vec_len(&entries) > 1)
		qsort(nb_vec_at(&entries, 0), nb_vec_len(&entries), sizeof(struct file_entry),
		      entry_compare);

	int64_t offset = query_i64(request, "offset", 0);
	int64_t limit = query_i64(request, "limit", 200);
	if (offset < 0 || limit < 1 || limit > 500) {
		reply_400(request, "invalid file pagination");
		return;
	}

	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = file_metadata(file.root, file.path, &file.info);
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
		nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
		rc = nb_path_concat(&path, file.path, item->name);
		cJSON *metadata = rc ? NULL : file_metadata(file.root, nb_buf_cstr(&path), &item->info);
		if (!metadata || !cJSON_AddItemToArray(items, metadata)) {
			cJSON_Delete(metadata);
			file_error(request, NB_ERR_NOMEM);
			return;
		}
	}

	cJSON_AddNumberToObject(json, "offset", (double)offset);
	cJSON_AddNumberToObject(json, "limit", (double)limit);
	cJSON_AddBoolToObject(json, "has_more", end < nb_vec_len(&entries));
	file_reply_json(request, json);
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

	fcgi_record_status(request, 200);
	FCGX_FPrintF(request->fcgx->out,
		     "Status: 200 OK\r\nContent-Type: %s\r\nContent-Length: %lld\r\n"
		     "Cache-Control: private, no-store\r\nX-Content-Type-Options: nosniff\r\n"
		     "Content-Security-Policy: sandbox\r\n"
		     "X-Request-Id: %s\r\n"
		     "Content-Disposition: attachment; filename=\"file\"; filename*=UTF-8''%s\r\n\r\n",
		     file_mime(file->path), (long long)file->info.st_size, request->request_id,
		     nb_buf_cstr(&encoded));
	char buffer[BUFSIZ];
	off_t remaining = file->info.st_size;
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
	if (rc)
		file_error(request, rc);
	else if (query_i64(request, "preview", 0) && file.info.st_size > 8 * 1024 * 1024)
		reply_json(request, 413, "{\"error\":\"preview_too_large\"}");
	else
		file_stream(request, &file);
}

void fcgi_file_send(request_t *request, const char *root, const char *path)
{
	struct managed_file file NB_CLEANUP(file_cleanup) = {.fd = -1};
	int rc = nb_str_copy_to(nb_str_from_cstr(path), file.path, sizeof(file.path));
	if (!rc)
		rc = file_open_under(&file, root, path);

	if (rc)
		file_error(request, rc);
	else
		file_stream(request, &file);
}
