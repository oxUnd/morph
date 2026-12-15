#define _GNU_SOURCE
#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/services/media_info.h"
#include "persistence/orm/fcgi_sessions.h"
#include "persistence/orm/fcgi_file_tags.h"
#include "persistence/orm/fcgi_quota.h"
#include "sapi/fastcgi/services/file_manager.h"
#include <nb/cleanup.h>
#include <nb/file.h>
#include <nb/random.h>
#include <nb/map.h>
#include <nb/vec.h>
#include <nb/time.h>
#include <nb/utf8.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define TRANSFER_LIMIT 256
#define COPY_BYTES (256LL * 1024 * 1024)
#define COPY_DEPTH 24
#define COPY_NODES 2048

const char *file_string(const cJSON *obj, const char *name)
{
	return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, name));
}

void file_descriptor_cleanup(int *fd)
{
	if (*fd >= 0)
		close(*fd);
}

/* cJSON exposes strings as NUL-terminated buffers. Reject encoded NULs before
 * decoding so a truncated name can never select a different file. */
int file_operation_body(request_t *request, cJSON **out)
{
	char *text NB_CLEANUP(nb_charp_cleanup) = NULL;
	size_t length = 0;
	int rc = fcgi_read_body(request, &text, &length);
	if (rc)
		return rc;

	for (size_t i = 0; i < length; i++) {
		if (text[i] != '\\')
			continue;

		if (!strncmp(text + i, "\\u0000", 6))
			return NB_ERR_INVAL;

		i++;
	}

	const char *end = NULL;
	*out = cJSON_ParseWithLengthOpts(text, length + 1, &end, 1);
	return cJSON_IsObject(*out) && end == text + length ? NB_OK : NB_ERR_INVAL;
}

int file_operation_owner(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	if (session && store_session_owned_by(request->store, session, request->user_id))
		return 1;

	reply_json(request, 403, "{\"error\":\"forbidden\"}");
	return 0;
}

void file_operation_reply(request_t *request, const cJSON *document)
{
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(document);
	if (json)
		reply_200_json(request, json);
	else
		reply_500(request, "File response unavailable");
}

void file_operation_failure(request_t *request, int rc)
{
	if (rc == NB_ERR_AGAIN || rc == NB_ERR_EXISTS)
		reply_json(request, 409, "{\"error\":\"file_conflict\"}");
	else if (rc == NB_ERR_NOT_FOUND)
		reply_json(request, 404, "{\"error\":\"missing\"}");
	else if (rc == NB_ERR_NO_SPACE)
		reply_json(request, 429, "{\"error\":\"quota\"}");
	else if (rc == NB_ERR_TOO_BIG)
		reply_json(request, 413, "{\"error\":\"file_limit\"}");
	else if (rc == NB_ERR_INVAL)
		reply_400(request, "Invalid file operation");
	else if (rc == NB_ERR_NOT_PERMITTED)
		reply_json(request, 403, "{\"error\":\"forbidden\"}");
	else
		reply_500(request, "File operation failed");
}

static int load_tags(request_t *request, cJSON **out, int64_t *revision)
{
	char *text NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = store_file_tags_copy(request->store, request->user_id, revision, &text);
	if (rc)
		return rc;

	*out = cJSON_Parse(text);
	return cJSON_IsArray(*out) ? NB_OK : NB_ERR_IO;
}

static void reply_tags(request_t *request, cJSON **tags, int64_t revision)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!result || !cJSON_AddNumberToObject(result, "revision", (double)revision) ||
	    !cJSON_AddItemToObject(result, "tags", *tags)) {
		file_operation_failure(request, NB_ERR_NOMEM);
		return;
	}

	*tags = NULL;
	file_operation_reply(request, result);
}

void handle_file_tags(request_t *request)
{
	if (!file_operation_owner(request))
		return;

	int64_t revision = 0;
	cJSON *tags NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = load_tags(request, &tags, &revision);
	if (rc)
		file_operation_failure(request, rc);
	else
		reply_tags(request, &tags, revision);
}

int file_tags_valid(const cJSON *tags)
{
	if (!cJSON_IsArray(tags) || cJSON_GetArraySize(tags) > 64)
		return 0;

	const cJSON *tag = NULL;
	cJSON_ArrayForEach (tag, tags) {
		const char *name = file_string(tag, "name");
		const char *color = file_string(tag, "color");
		const cJSON *members = cJSON_GetObjectItemCaseSensitive(tag, "members");
		if (!cJSON_IsObject(tag) || cJSON_GetArraySize(tag) != 3 || !name || !*name ||
		    strlen(name) > 96 ||
		    nb_utf8_validate(nb_str_from_cstr(name), NULL) != NB_UTF8_OK || !color ||
		    color[0] != '#' || strlen(color) != 7 ||
		    strspn(color + 1, "0123456789abcdefABCDEF") != 6 || !cJSON_IsArray(members))
			return 0;

		for (const char *ch = name; *ch; ch++) {
			if ((unsigned char)*ch < 32)
				return 0;
		}

		for (const cJSON *other = tags->child; other != tag; other = other->next) {
			if (!strcmp(name, file_string(other, "name")))
				return 0;
		}

		const cJSON *item = NULL;
		cJSON_ArrayForEach (item, members) {
			const char *id = cJSON_GetStringValue(item);
			if (!id || !*id || strlen(id) > 80 ||
			    strspn(id, "0123456789abcdef-") != strlen(id))
				return 0;
		}
	}

	return 1;
}

void handle_save_file_tags(request_t *request)
{
	if (!file_operation_owner(request))
		return;

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = file_operation_body(request, &body);
	const cJSON *revision = cJSON_GetObjectItemCaseSensitive(body, "revision");
	const cJSON *tags = cJSON_GetObjectItemCaseSensitive(body, "tags");
	if (rc || !cJSON_IsNumber(revision) || revision->valuedouble < 0 ||
	    revision->valuedouble != revision->valueint || !file_tags_valid(tags)) {
		file_operation_failure(request, NB_ERR_INVAL);
		return;
	}

	char *text NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(tags);
	rc = text ? store_file_tags_replace(request->store, request->user_id, revision->valueint,
					    text)
		  : NB_ERR_NOMEM;
	if (rc) {
		file_operation_failure(request, rc);
		return;
	}

	cJSON *saved NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_DetachItemFromObjectCaseSensitive(body, "tags");
	reply_tags(request, &saved, (int64_t)revision->valueint + 1);
}

struct copied_identity {
	char source[81];
	char target[81];
};

struct transfer {
	struct file_progress *progress;
	struct file_state *state;
	cJSON *receipt;
	const cJSON *item;
	const char *action;

	request_t *request;
	char workspace[PATH_MAX], output[PATH_MAX];
	int destination;
	const char *root, *path;
	int move;
	int64_t deadline, bytes, reserved;
	unsigned nodes;
	struct stat target;
	nb_vec *copies;
};

static const char *mount_path(const struct transfer *job, const char *root)
{
	if (root && !strcmp(root, "workspace"))
		return job->workspace;

	return root && !strcmp(root, "output") ? job->output : NULL;
}

static int safe_path(const char *path)
{
	return path && path[0] != '/' && !strstr(path, "//") &&
	       (!*path || path[strlen(path) - 1] != '/') &&
	       nb_utf8_validate(nb_str_from_cstr(path), NULL) == NB_UTF8_OK &&
	       !strchr(path, '\\') && !strstr(path, "/../") && !strstr(path, "/./");
}

static int same_file(const struct stat *a, const struct stat *b)
{
	return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int check_job(const struct transfer *job)
{
	if (job->progress && nb_atomic_int_load(&job->progress->cancel))
		return NB_ERR_CANCELLED;

	if (job->request->shutdown && nb_atomic_int_load(job->request->shutdown))
		return NB_ERR_CANCELLED;

	return nb_time_monotonic_ms() >= job->deadline ? NB_ERR_TIMEOUT : NB_OK;
}

static int copy_bytes(struct transfer *job, int input, int output, off_t remaining)
{
	if (remaining < 0 ||
	    remaining > (job->progress ? 64LL * 1024 * 1024 * 1024 : COPY_BYTES) - job->bytes)
		return NB_ERR_TOO_BIG;

	if (remaining) {
		int64_t charge = 0;
		int rc = store_quota_reserve_storage(job->request->store, job->request->user_id,
						     remaining, remaining, &charge);
		if (rc)
			return rc;

		job->reserved += charge;
		job->bytes += remaining;
	}

	char data[128 * 1024];
	while (remaining) {
		int rc = check_job(job);
		if (rc)
			return rc;

		size_t count = remaining < (off_t)sizeof(data) ? (size_t)remaining : sizeof(data);
		ssize_t n = read(input, data, count);
		if (n < 0 && errno == EINTR)
			continue;

		if (n <= 0)
			return n ? nb_status_from_errno(errno, NULL) : NB_ERR_AGAIN;

		ssize_t offset = 0;
		while (offset < n) {
			ssize_t written = write(output, data + offset, (size_t)(n - offset));
			if (written < 0 && errno == EINTR)
				continue;

			if (written <= 0)
				return written ? nb_status_from_errno(errno, NULL) : NB_ERR_IO;

			offset += written;
		}

		remaining -= n;
		if (job->progress)
			nb_atomic_i64_fetch_add(&job->progress->bytes, n);
	}

	return fsync(output) ? nb_status_from_errno(errno, NULL) : NB_OK;
}

static int unchanged(int fd, const struct stat *before)
{
	struct stat now;
	if (fstat(fd, &now))
		return nb_status_from_errno(errno, NULL);

#if defined(__APPLE__)
	if (before->st_ctimespec.tv_nsec != now.st_ctimespec.tv_nsec)
#else
	if (before->st_ctim.tv_nsec != now.st_ctim.tv_nsec)
#endif
		return NB_ERR_AGAIN;

	return before->st_size == now.st_size && before->st_ctime == now.st_ctime ? NB_OK
										  : NB_ERR_AGAIN;
}

static int track_copy(struct transfer *job, const struct stat *original, int output)
{
	struct stat copied;
	if (fstat(output, &copied))
		return nb_status_from_errno(errno, NULL);

	nb_buf source NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf target NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = fcgi_file_identity(&source, original);
	if (!rc)
		rc = fcgi_file_identity(&target, &copied);

	if (rc)
		return rc;

	struct copied_identity *item = nb_vec_push(job->copies);
	if (!item)
		return NB_ERR_NOMEM;

	rc = nb_str_copy_to(nb_buf_str(&source), item->source, sizeof(item->source));
	return rc ? rc : nb_str_copy_to(nb_buf_str(&target), item->target, sizeof(item->target));
}

/* Merge only successfully published identities, once per batch. Never replace
 * newer edits when another client changes the catalog during a long copy. */
static int inherit_tags(struct transfer *job)
{
	int64_t revision = 0;
	cJSON *tags NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = load_tags(job->request, &tags, &revision);
	if (rc)
		return rc;

	int changed = 0;
	cJSON *tag = NULL;
	cJSON_ArrayForEach (tag, tags) {
		cJSON *members = cJSON_GetObjectItemCaseSensitive(tag, "members");
		nb_map *ids NB_CLEANUP(nb_map_cleanup) = nb_map_new();
		if (!ids)
			return NB_ERR_NOMEM;

		cJSON *member = NULL;
		cJSON_ArrayForEach (member, members) {
			if (!nb_map_put_cstr(ids, member->valuestring, member, NULL))
				return NB_ERR_NOMEM;
		}

		for (size_t i = 0; i < nb_vec_len(job->copies); i++) {
			const struct copied_identity *copy = nb_vec_at(job->copies, i);
			if (!nb_map_get_cstr(ids, copy->source) ||
			    nb_map_get_cstr(ids, copy->target))
				continue;

			cJSON *id = cJSON_CreateString(copy->target);
			if (!id || !cJSON_AddItemToArray(members, id)) {
				cJSON_Delete(id);
				return NB_ERR_NOMEM;
			}

			changed = 1;
		}
	}

	if (!changed)
		return NB_OK;

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(tags);
	return json ? store_file_tags_replace(job->request->store, job->request->user_id, revision,
					      json)
		    : NB_ERR_NOMEM;
}

static int stage_node(struct transfer *job, int source, const struct stat *info, int parent,
		      const char *name, unsigned depth)
{
	if (depth > COPY_DEPTH || ++job->nodes > COPY_NODES)
		return NB_ERR_TOO_BIG;

	int rc = check_job(job);
	if (rc)
		return rc;

	int output NB_CLEANUP(file_descriptor_cleanup) = -1;
	if (S_ISREG(info->st_mode)) {
		output = openat(parent, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
				0600);
		if (output < 0)
			return nb_status_from_errno(errno, NULL);

		rc = track_copy(job, info, output);
		if (!rc)
			rc = copy_bytes(job, source, output, info->st_size);

		return rc ? rc : unchanged(source, info);
	}

	if (!S_ISDIR(info->st_mode) || same_file(info, &job->target))
		return NB_ERR_NOT_PERMITTED;

	if (mkdirat(parent, name, 0700))
		return nb_status_from_errno(errno, NULL);

	output = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (output < 0)
		return nb_status_from_errno(errno, NULL);

	rc = track_copy(job, info, output);
	if (rc)
		return rc;

	int scan NB_CLEANUP(file_descriptor_cleanup) =
		openat(source, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (scan < 0)
		return nb_status_from_errno(errno, NULL);

	DIR *dir NB_CLEANUP(fcgi_directory_cleanup) = fdopendir(scan);
	if (!dir)
		return nb_status_from_errno(errno, NULL);

	scan = -1;
	for (;;) {
		struct dirent *entry = NULL;
		rc = fcgi_directory_next(dir, &entry);
		if (rc || !entry)
			return rc ? rc : unchanged(source, info);

		const char *part = entry->d_name;
		struct stat child;
		if (fstatat(source, part, &child, AT_SYMLINK_NOFOLLOW))
			return nb_status_from_errno(errno, NULL);

		if ((!S_ISDIR(child.st_mode) && !S_ISREG(child.st_mode)) || strchr(part, '\\') ||
		    nb_utf8_validate(nb_str_from_cstr(part), NULL) != NB_UTF8_OK)
			return NB_ERR_NOT_PERMITTED;

		int input NB_CLEANUP(file_descriptor_cleanup) =
			openat(source, part, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
		if (input < 0)
			return nb_status_from_errno(errno, NULL);

		struct stat opened;
		if (fstat(input, &opened) || !same_file(&opened, &child))
			return NB_ERR_AGAIN;

		rc = stage_node(job, input, &opened, output, part, depth + 1);
		if (rc)
			return rc;
	}
}

/* Only the private staging directory is eligible for cleanup. */
static int discard_stage(int parent, const char *name, unsigned depth)
{
	if (depth > COPY_DEPTH + 1)
		return NB_ERR_TOO_BIG;

	struct stat info;
	if (fstatat(parent, name, &info, AT_SYMLINK_NOFOLLOW))
		return nb_status_from_errno(errno, NULL);

	if (!S_ISDIR(info.st_mode))
		return unlinkat(parent, name, 0) ? nb_status_from_errno(errno, NULL) : NB_OK;

	int fd NB_CLEANUP(file_descriptor_cleanup) =
		openat(parent, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return nb_status_from_errno(errno, NULL);

	DIR *dir NB_CLEANUP(fcgi_directory_cleanup) = fdopendir(fd);
	if (!dir)
		return nb_status_from_errno(errno, NULL);

	fd = -1;
	for (;;) {
		struct dirent *entry = NULL;
		int rc = fcgi_directory_next(dir, &entry);
		if (rc)
			return rc;

		if (!entry)
			break;

		rc = discard_stage(dirfd(dir), entry->d_name, depth + 1);
		if (rc)
			return rc;
	}

	return unlinkat(parent, name, AT_REMOVEDIR) ? nb_status_from_errno(errno, NULL) : NB_OK;
}

int file_publish(int parent, const char *source, int destination, const char *name)
{
#if defined(__APPLE__)
	if (renameatx_np(parent, source, destination, name, RENAME_EXCL) == 0)
		return NB_OK;
#elif defined(__linux__)
	if (renameat2(parent, source, destination, name, RENAME_NOREPLACE) == 0)
		return NB_OK;
#else
	return NB_ERR_NOT_PERMITTED;
#endif
	return nb_status_from_errno(errno, NULL);
}

static cJSON *collection(cJSON *parent, const char *name, int array)
{
	cJSON *value = cJSON_GetObjectItemCaseSensitive(parent, name);
	if (value)
		return value;

	return array ? cJSON_AddArrayToObject(parent, name) : cJSON_AddObjectToObject(parent, name);
}

static int record_intent(struct transfer *job, const char *path, const struct stat *info)
{
	const char *root = file_string(job->item, "root"), *from = file_string(job->item, "path");
	cJSON *meta NB_CLEANUP(cJSON_DeleteOwner) = fcgi_file_metadata(job->root, path, info, 0);
	cJSON *intent = cJSON_AddObjectToObject(job->receipt, "pending");
	if (!meta || !intent || !cJSON_AddStringToObject(intent, "action", job->action) ||
	    !cJSON_AddStringToObject(intent, "root", root ? root : job->root) ||
	    !cJSON_AddStringToObject(intent, "from", from ? from : "") ||
	    !cJSON_AddStringToObject(intent, "mount", job->root) ||
	    !cJSON_AddStringToObject(intent, "to", path) ||
	    !cJSON_AddStringToObject(intent, "id", file_string(meta, "file_id")) ||
	    !cJSON_AddStringToObject(intent, "version", file_string(meta, "version")))
		return NB_ERR_NOMEM;

	const char *token = file_string(job->item, "token");
	if (token && !cJSON_AddStringToObject(intent, "token", token))
		return NB_ERR_NOMEM;

	return file_state_save(job->state);
}

static int update_aliases(cJSON *aliases, cJSON *intent)
{
	const char *root = file_string(intent, "root"), *from = file_string(intent, "from");
	const char *mount = file_string(intent, "mount"), *to = file_string(intent, "to");
	if (!from || !*from || (!strcmp(root, mount) && !strcmp(from, to)))
		return NB_OK;

	size_t n = strlen(from);
	cJSON *entry = NULL;
	cJSON_ArrayForEach (entry, aliases) {
		const char *old = file_string(entry, "to");
		if (strcmp(root, file_string(entry, "mount")) || strncmp(old, from, n) ||
		    (old[n] && old[n] != '/'))
			continue;

		nb_buf next NB_CLEANUP(nb_buf_cleanup) = {0};
		if (!nb_buf_printf(&next, "%s%s", to, old + n) ||
		    !cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(entry, "to"),
					  nb_buf_cstr(&next)) ||
		    !cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(entry, "mount"), mount))
			return NB_ERR_NOMEM;
	}

	cJSON *copy = cJSON_Duplicate(intent, 1);
	if (!copy || !cJSON_AddItemToArray(aliases, copy)) {
		cJSON_Delete(copy);
		return NB_ERR_NOMEM;
	}

	return NB_OK;
}

static int apply_intent(struct transfer *job, cJSON *intent)
{
	cJSON *trash = collection(job->state->data, "trash", 0);
	cJSON *aliases = collection(job->state->data, "aliases", 1);
	cJSON *changes = collection(job->receipt, "changes", 1);
	if (!trash || !aliases || !changes)
		return NB_ERR_NOMEM;

	const char *action = file_string(intent, "action");
	if (!strcmp(action, "trash")) {
		cJSON *copy = cJSON_Duplicate(intent, 1);
		if (!copy || !cJSON_AddItemToObject(trash, file_string(intent, "to"), copy)) {
			cJSON_Delete(copy);
			return NB_ERR_NOMEM;
		}
	} else if (!strcmp(action, "restore") || !strcmp(action, "move") ||
		   !strcmp(action, "rename")) {
		int rc = update_aliases(aliases, intent);
		if (rc)
			return rc;

		if (!strcmp(action, "restore"))
			cJSON_DeleteItemFromObjectCaseSensitive(trash,
								file_string(intent, "token"));
	}

	cJSON_DetachItemViaPointer(job->receipt, intent);
	if (!cJSON_AddItemToArray(changes, intent)) {
		cJSON_Delete(intent);
		return NB_ERR_NOMEM;
	}

	return NB_OK;
}

/* Finish a publication interrupted between rename and the receipt update.
 * A different inode at the target is never attributed to this operation. */
static int recover_pending(struct transfer *job)
{
	cJSON *intent = cJSON_GetObjectItemCaseSensitive(job->receipt, "pending");
	if (!intent)
		return NB_OK;

	const char *path = file_string(intent, "to"),
		   *mount = mount_path(job, file_string(intent, "mount"));
	struct stat info;
	int fd NB_CLEANUP(file_descriptor_cleanup) = -1;
	int rc = NB_OK;
	if (!strcmp(file_string(intent, "action"), "trash")) {
		rc = file_private_open(mount, &fd);
		if (!rc && fstatat(fd, path, &info, AT_SYMLINK_NOFOLLOW))
			rc = nb_status_from_errno(errno, NULL);
	} else
		rc = fcgi_open_under(&fd, &info, mount, path);

	nb_buf id NB_CLEANUP(nb_buf_cleanup) = {0};
	if (rc == NB_ERR_NOT_FOUND) {
		cJSON_DeleteItemFromObjectCaseSensitive(job->receipt, "pending");
		return file_state_save(job->state);
	}

	if (rc && rc != NB_ERR_NOT_PERMITTED)
		return rc;

	int conflict = rc || fcgi_file_identity(&id, &info) ||
		       strcmp(nb_buf_cstr(&id), file_string(intent, "id"));

	cJSON *results = collection(job->receipt, "results", 1);
	cJSON *result = cJSON_CreateObject();
	if (!result || !results || !cJSON_AddItemToArray(results, result)) {
		cJSON_Delete(result);
		return NB_ERR_NOMEM;
	}

	if (conflict) {
		cJSON_DeleteItemFromObjectCaseSensitive(job->receipt, "pending");
		if (!cJSON_AddStringToObject(result, "error", "conflict"))
			return NB_ERR_NOMEM;

		return file_state_save(job->state);
	}

	if (!cJSON_AddStringToObject(result, "path", path))
		return NB_ERR_NOMEM;

	rc = apply_intent(job, intent);
	return rc ? rc : file_state_save(job->state);
}

int file_candidate(nb_buf *out, const char *name, int directory, int suffix)
{
	if (!suffix)
		return nb_buf_append_cstr(out, name) ? NB_OK : NB_ERR_NOMEM;

	const char *ext = strrchr(name, '.');
	if (!ext || ext == name || directory)
		ext = name + strlen(name);

	return nb_buf_printf(out, "%.*s_%d%s", (int)(ext - name), name, suffix, ext) ? NB_OK
										     : NB_ERR_NOMEM;
}

static int commit_item(struct transfer *job, int parent, const char *source, const char *name,
		       const struct stat *expected, cJSON *result)
{
	for (int suffix = 0; suffix <= 1024; suffix++) {
		int status = check_job(job);
		if (status)
			return status;

		nb_buf candidate NB_CLEANUP(nb_buf_cleanup) = {0};
		if (file_candidate(&candidate, name, S_ISDIR(expected->st_mode), suffix))
			return NB_ERR_NOMEM;

		struct stat existing;
		if (!fstatat(job->destination, nb_buf_cstr(&candidate), &existing,
			     AT_SYMLINK_NOFOLLOW))
			continue;

		if (errno != ENOENT)
			return nb_status_from_errno(errno, NULL);

		nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
		int rc = nb_path_concat(&path, job->path, nb_buf_cstr(&candidate));
		if (rc || nb_buf_str(&path).len >= PATH_MAX)
			return rc ? rc : NB_ERR_TOO_BIG;

		struct stat latest;
		if (fstatat(parent, source, &latest, AT_SYMLINK_NOFOLLOW) ||
		    !same_file(&latest, expected))
			return NB_ERR_AGAIN;

		if (!cJSON_AddStringToObject(result, "path", nb_buf_cstr(&path)))
			return NB_ERR_NOMEM;

		rc = record_intent(job, nb_buf_cstr(&path), &latest);
		if (rc)
			return rc;
		rc = file_publish(parent, source, job->destination, nb_buf_cstr(&candidate));
		if (rc)
			cJSON_DeleteItemFromObjectCaseSensitive(job->receipt, "pending");
		if (rc != NB_ERR_EXISTS)
			return rc;

		cJSON_DeleteItemFromObjectCaseSensitive(result, "path");
	}

	return NB_ERR_EXISTS;
}

static int transfer_item(struct transfer *job, const cJSON *item, cJSON *result)
{
	const char *root = file_string(item, "root"), *path = file_string(item, "path");
	const char *mount = mount_path(job, root), *version = file_string(item, "version");
	if (!mount || !safe_path(path) || !*path || !version || !*version ||
	    strlen(path) >= PATH_MAX)
		return NB_ERR_INVAL;

	const char *slash = strrchr(path, '/');
	const char *name = slash ? slash + 1 : path;
	if (!strcmp(name, ".") || !strcmp(name, "..") || !strcasecmp(name, FILE_PRIVATE) ||
	    !strncasecmp(name, ".morph-stage-", 13))
		return NB_ERR_INVAL;

	nb_buf folder NB_CLEANUP(nb_buf_cleanup) = {0};
	if (slash && !nb_buf_append(&folder, path, (size_t)(slash - path)))
		return NB_ERR_NOMEM;

	int parent NB_CLEANUP(file_descriptor_cleanup) = -1;
	struct stat directory;
	int rc = fcgi_open_under(&parent, &directory, mount, slash ? nb_buf_cstr(&folder) : "");
	if (rc)
		return rc;

	if (job->move && same_file(&directory, &job->target) && !file_string(item, "restore_name"))
		return NB_ERR_AGAIN;

	struct stat info;
	if (fstatat(parent, name, &info, AT_SYMLINK_NOFOLLOW))
		return nb_status_from_errno(errno, NULL);

	if ((!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) || same_file(&job->target, &info))
		return NB_ERR_NOT_PERMITTED;

	if (S_ISDIR(info.st_mode) && !strcmp(root, job->root) &&
	    !strncmp(job->path, path, strlen(path)) && job->path[strlen(path)] == '/')
		return NB_ERR_INVAL;

	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = fcgi_file_metadata(root, path, &info, 0);
	if (!metadata || strcmp(file_string(metadata, "version"), version))
		return NB_ERR_AGAIN;

	if (!strcmp(job->action, "trash")) {
		nb_buf token NB_CLEANUP(nb_buf_cleanup) = {0};
		rc = nb_random_hex(&token, 16, NULL);
		if (rc)
			return rc;
		return commit_item(job, parent, name, nb_buf_cstr(&token), &info, result);
	}
	if (job->move) {
		const char *restore = file_string(item, "restore_name");
		if (restore && (!file_name_valid(restore) ||
				(!strcmp(name, restore) && same_file(&directory, &job->target))))
			return NB_ERR_INVAL;

		if (restore &&
		    (!safe_path(restore) || !*restore || strchr(restore, '/') ||
		     !strcmp(restore, ".") || !strcmp(restore, "..") ||
		     !strncmp(restore, ".morph-stage-", 13) || strlen(restore) >= PATH_MAX))
			return NB_ERR_INVAL;

		return commit_item(job, parent, name, restore ? restore : name, &info, result);
	}

	int input NB_CLEANUP(file_descriptor_cleanup) =
		openat(parent, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (input < 0)
		return nb_status_from_errno(errno, NULL);

	struct stat opened;
	if (fstat(input, &opened) || !same_file(&opened, &info) || unchanged(input, &info))
		return NB_ERR_AGAIN;

	nb_buf stage NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf random NB_CLEANUP(nb_buf_cleanup) = {0};
	rc = nb_random_hex(&random, 16, NULL);
	if (rc || !nb_buf_printf(&stage, ".morph-stage-%s", nb_buf_cstr(&random)))
		return rc ? rc : NB_ERR_NOMEM;

	const char *temp = nb_buf_cstr(&stage);
	if (mkdirat(job->destination, temp, 0700))
		return nb_status_from_errno(errno, NULL);

	int staging NB_CLEANUP(file_descriptor_cleanup) =
		openat(job->destination, temp, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	job->reserved = 0;
	rc = staging < 0 ? nb_status_from_errno(errno, NULL)
			 : stage_node(job, input, &info, staging, "item", 0);
	struct stat staged;
	if (!rc && fstatat(staging, "item", &staged, AT_SYMLINK_NOFOLLOW))
		rc = nb_status_from_errno(errno, NULL);

	if (!rc)
		rc = commit_item(job, staging, "item", name, &staged, result);

	/* Never recurse from a pathname which may now refer to a replacement. */
	int cleanup = NB_OK;
	if (rc && staging >= 0) {
		struct stat partial;
		if (!fstatat(staging, "item", &partial, AT_SYMLINK_NOFOLLOW))
			cleanup = discard_stage(staging, "item", 0);
	}

	if (unlinkat(job->destination, temp, AT_REMOVEDIR))
		cleanup = nb_status_from_errno(errno, NULL);

	if (rc && job->reserved && !cleanup) {
		int release = store_quota_release_storage(job->request->store,
							  job->request->user_id, job->reserved);
		if (release)
			return release;
	}

	return rc;
}

static const char *item_error(int rc)
{
	switch (rc) {
	case NB_ERR_CANCELLED:
		return "cancelled";
	case NB_ERR_AGAIN:
		return "conflict";
	case NB_ERR_TOO_BIG:
	case NB_ERR_TIMEOUT:
		return "limit";
	case NB_ERR_NO_SPACE:
		return "quota";
	case NB_ERR_NOT_FOUND:
		return "missing";
	case NB_ERR_INVAL:
	case NB_ERR_NOT_PERMITTED:
		return "invalid";
	default:
		return "failed";
	}
}

static int create_directory(struct transfer *job, const char *name, cJSON *result)
{
	if (!file_name_valid(name))
		return NB_ERR_INVAL;

	int hidden NB_CLEANUP(file_descriptor_cleanup) = -1;
	int rc = file_private_open(mount_path(job, job->root), &hidden);
	nb_buf random NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!rc)
		rc = nb_random_hex(&random, 16, NULL);

	if (rc)
		return rc;

	const char *temp = nb_buf_cstr(&random);
	if (mkdirat(hidden, temp, 0700))
		return nb_status_from_errno(errno, NULL);

	struct stat info;
	rc = fstatat(hidden, temp, &info, AT_SYMLINK_NOFOLLOW)
		     ? nb_status_from_errno(errno, NULL)
		     : commit_item(job, hidden, temp, name, &info, result);
	if (rc)
		unlinkat(hidden, temp, AT_REMOVEDIR);

	return rc;
}

static int perform_item(struct transfer *job, const cJSON *item, const cJSON *destination,
			cJSON *result)
{
	job->item = item;
	const char *action = job->action;
	int trash = !strcmp(action, "trash");
	int restore = !strcmp(action, "restore");
	int rename = !strcmp(action, "rename");
	job->move = strcmp(action, "copy") != 0;
	const char *token = file_string(item, "token");
	const cJSON *removed =
		restore && file_id_valid(token)
			? cJSON_GetObjectItemCaseSensitive(
				  cJSON_GetObjectItemCaseSensitive(job->state->data, "trash"),
				  token)
			: NULL;
	if (restore && !removed)
		return NB_ERR_NOT_FOUND;

	if (restore) {
		item = removed;
		job->item = removed;
	}

	const char *path = file_string(item, restore ? "from" : "path");
	const char *name = path ? strrchr(path, '/') : NULL;
	nb_buf folder NB_CLEANUP(nb_buf_cleanup) = {0};
	if (name && !nb_buf_append(&folder, path, (size_t)(name - path)))
		return NB_ERR_NOMEM;

	job->root = file_string(destination, "root");
	job->path = file_string(destination, "path");
	if (trash || rename || restore) {
		job->root = file_string(item, "root");
		job->path = trash || !name ? "" : nb_buf_cstr(&folder);
	}

	const char *mount = mount_path(job, job->root);
	if (!mount || !safe_path(job->path))
		return NB_ERR_INVAL;

	int target NB_CLEANUP(file_descriptor_cleanup) = -1;
	int rc = trash ? file_private_open(mount, &target)
		       : fcgi_open_under(&target, &job->target, mount, job->path);
	if (!rc && trash && fstat(target, &job->target))
		rc = nb_status_from_errno(errno, NULL);

	if (rc || !S_ISDIR(job->target.st_mode))
		return rc ? rc : NB_ERR_INVAL;

	job->destination = target;
	if (!strcmp(action, "mkdir"))
		return create_directory(job, file_string(item, "name"), result);

	if (restore) {
		int hidden NB_CLEANUP(file_descriptor_cleanup) = -1;
		rc = file_private_open(mount, &hidden);
		struct stat info;
		if (rc || fstatat(hidden, token, &info, AT_SYMLINK_NOFOLLOW))
			return NB_ERR_NOT_FOUND;

		nb_buf id NB_CLEANUP(nb_buf_cleanup) = {0};
		if (fcgi_file_identity(&id, &info) ||
		    strcmp(nb_buf_cstr(&id), file_string(item, "id")))
			return NB_ERR_AGAIN;

		cJSON *reference NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!reference || !cJSON_AddStringToObject(reference, "path", path) ||
		    !cJSON_AddStringToObject(reference, "root", job->root) ||
		    !cJSON_AddStringToObject(reference, "token", token))
			return NB_ERR_NOMEM;

		job->item = reference;
		return commit_item(job, hidden, token, name ? name + 1 : path, &info, result);
	}

	if (rename && !file_name_valid(file_string(item, "restore_name")))
		return NB_ERR_INVAL;

	return transfer_item(job, item, result);
}

static int reverse_change(struct transfer *job, const cJSON *change, cJSON *result)
{
	const char *action = file_string(change, "action"), *from = file_string(change, "from"),
		   *to = file_string(change, "to");
	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *destination NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!item || !destination ||
	    !cJSON_AddStringToObject(item, "root", file_string(change, "mount")) ||
	    !cJSON_AddStringToObject(item, "path", to) ||
	    !cJSON_AddStringToObject(item, "version", file_string(change, "version")))
		return NB_ERR_NOMEM;

	if (!strcmp(action, "trash")) {
		job->action = "restore";
		if (!cJSON_AddStringToObject(item, "token", to))
			return NB_ERR_NOMEM;
	} else if (!strcmp(action, "move") || !strcmp(action, "rename")) {
		job->action = action;
		const char *slash = strrchr(from, '/');
		nb_buf parent NB_CLEANUP(nb_buf_cleanup) = {0};
		if (slash && !nb_buf_append(&parent, from, (size_t)(slash - from)))
			return NB_ERR_NOMEM;

		if (!cJSON_AddStringToObject(destination, "root", file_string(change, "root")) ||
		    !cJSON_AddStringToObject(destination, "path",
					     slash ? nb_buf_cstr(&parent) : "") ||
		    !cJSON_AddStringToObject(item, "restore_name", slash ? slash + 1 : from))
			return NB_ERR_NOMEM;
	} else
		job->action = "trash";

	return perform_item(job, item, destination, result);
}

static int execute_entries(struct transfer *job, const cJSON *body, const cJSON *items, int reverse)
{
	cJSON *results = collection(job->receipt, "results", 1);
	if (!results)
		return NB_ERR_NOMEM;

	int skip = cJSON_GetArraySize(results);
	const cJSON *item = NULL;
	cJSON_ArrayForEach (item, items) {
		if (skip-- > 0)
			continue;

		cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!result)
			return NB_ERR_NOMEM;

		size_t published = nb_vec_len(job->copies);
		int rc = check_job(job);
		if (!rc)
			rc = reverse ? reverse_change(job, item, result)
				     : perform_item(job, item,
						    cJSON_GetObjectItemCaseSensitive(body,
										     "destination"),
						    result);

		cJSON *pending = cJSON_GetObjectItemCaseSensitive(job->receipt, "pending");
		if (rc) {
			while (nb_vec_len(job->copies) > published)
				nb_vec_pop(job->copies);

			cJSON_DeleteItemFromObjectCaseSensitive(job->receipt, "pending");
			cJSON_DeleteItemFromObjectCaseSensitive(result, "path");
			if (!cJSON_AddStringToObject(result, "error", item_error(rc)))
				return NB_ERR_NOMEM;
		} else {
			if (!pending)
				return NB_ERR_IO;

			rc = apply_intent(job, pending);
			if (rc)
				return rc;
		}

		if (!cJSON_AddItemToArray(results, result))
			return NB_ERR_NOMEM;

		result = NULL;
		rc = file_state_save(job->state);
		if (rc)
			return rc;

		if (job->progress)
			nb_atomic_int_fetch_add(&job->progress->completed, 1);
	}

	if (nb_vec_len(job->copies) && inherit_tags(job)) {
		cJSON *result = NULL;
		cJSON_ArrayForEach (result, results) {
			if (file_string(result, "path"))
				cJSON_AddBoolToObject(result, "tags_failed", 1);
		}
	}

	return NB_OK;
}

int file_operation_run(request_t *request, const cJSON *body, struct file_progress *progress,
		       cJSON **out)
{
	const char *action = file_string(body, "operation"), *key = file_string(body, "request_id");
	const cJSON *items = cJSON_GetObjectItemCaseSensitive(body, "items");
	const cJSON *destination = cJSON_GetObjectItemCaseSensitive(body, "destination");
	if (!action || !file_id_valid(key))
		return NB_ERR_INVAL;

	int reverse = !strcmp(action, "reverse");
	int target = !strcmp(action, "move") || !strcmp(action, "copy") || !strcmp(action, "mkdir");
	if (!reverse && !target && strcmp(action, "trash") && strcmp(action, "restore") &&
	    strcmp(action, "rename"))
		return NB_ERR_INVAL;

	struct file_state state NB_CLEANUP(file_state_cleanup) = {0};
	struct transfer job = {.request = request,
			       .progress = progress,
			       .state = &state,
			       .action = action,
			       .deadline = nb_time_monotonic_ms() + (progress ? 3600000 : 15000)};
	int rc = fcgi_bridge_file_roots(request->bridge, request->user_id, job.workspace,
					job.output, sizeof(job.workspace));
	if (rc)
		return rc;

	if (target && (!mount_path(&job, file_string(destination, "root")) ||
		       !safe_path(file_string(destination, "path"))))
		return NB_ERR_INVAL;

	int lock NB_CLEANUP(file_descriptor_cleanup) =
		open(job.workspace, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		return NB_ERR_AGAIN;

	rc = file_state_open(&state, request->store, request->user_id, "files");
	if (rc)
		return rc;

	cJSON *commands = collection(state.data, "commands", 0);
	if (!commands)
		return NB_ERR_NOMEM;

	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(body);
	char hash[65];
	if (!json || file_hash(json, strlen(json), hash))
		return NB_ERR_NOMEM;

	cJSON *entry = NULL;
	cJSON_ArrayForEach (entry, commands) {
		job.receipt = entry;
		rc = recover_pending(&job);
		if (rc)
			return rc;
	}

	job.receipt = cJSON_GetObjectItemCaseSensitive(commands, key);
	if (job.receipt) {
		if (strcmp(file_string(job.receipt, "hash"), hash))
			return NB_ERR_EXISTS;

		if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(job.receipt, "done"))) {
			*out = cJSON_Duplicate(
				cJSON_GetObjectItemCaseSensitive(job.receipt, "results"), 1);
			return *out ? NB_OK : NB_ERR_NOMEM;
		}
	}

	if (reverse) {
		const char *original = file_string(body, "original");
		const cJSON *prior =
			original ? cJSON_GetObjectItemCaseSensitive(commands, original) : NULL;
		if (!prior || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(prior, "done")))
			return NB_ERR_NOT_FOUND;

		items = cJSON_GetObjectItemCaseSensitive(prior, "changes");
	}

	if (!cJSON_IsArray(items) || !items->child)
		return NB_ERR_INVAL;

	if (cJSON_GetArraySize(items) > TRANSFER_LIMIT)
		return NB_ERR_TOO_BIG;

	if (target) {
		int fd NB_CLEANUP(file_descriptor_cleanup) = -1;
		struct stat info;
		rc = fcgi_open_under(&fd, &info, mount_path(&job, file_string(destination, "root")),
				     file_string(destination, "path"));
		if (rc || !S_ISDIR(info.st_mode))
			return NB_ERR_INVAL;
	}

	if (!job.receipt) {
		job.receipt = cJSON_AddObjectToObject(commands, key);
		if (!job.receipt || !cJSON_AddStringToObject(job.receipt, "hash", hash) ||
		    !cJSON_AddStringToObject(job.receipt, "action", action))
			return NB_ERR_NOMEM;
	}

	nb_vec copies NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_vec_init(&copies, sizeof(struct copied_identity));
	job.copies = &copies;
	rc = execute_entries(&job, body, items, reverse);
	if (rc)
		return rc;

	if (!cJSON_AddBoolToObject(job.receipt, "done", 1))
		return NB_ERR_NOMEM;

	while (cJSON_GetArraySize(commands) > 32)
		cJSON_Delete(cJSON_DetachItemViaPointer(commands, commands->child == job.receipt
									  ? commands->child->next
									  : commands->child));

	rc = file_state_save(&state);
	if (!rc) {
		*out = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(job.receipt, "results"), 1);
		if (!*out)
			return NB_ERR_NOMEM;
	}

	return rc;
}

void handle_file_transfer(request_t *request)
{
	if (!file_operation_owner(request))
		return;

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *results NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = file_operation_body(request, &body);
	nb_buf random NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!rc && !file_string(body, "request_id")) {
		rc = nb_random_hex(&random, 16, NULL);
		if (!rc && !cJSON_AddStringToObject(body, "request_id", nb_buf_cstr(&random)))
			rc = NB_ERR_NOMEM;
	}

	if (!rc)
		rc = file_operation_run(request, body, NULL, &results);

	if (rc)
		file_operation_failure(request, rc);
	else
		file_operation_reply(request, results);
}
