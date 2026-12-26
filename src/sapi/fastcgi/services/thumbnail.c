#define _GNU_SOURCE
#include "thumbnail.h"
#include "runtime/resources.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sync/content_hash.h"
#include "blake3.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/process.h>
#include <nb/time.h>
#include <nb/vec.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define THUMB_MAX (5U * 1024 * 1024)
#define THUMB_BUDGET (1024LL * 1024 * 1024)

struct thumb_entry {
	char name[96];
	off_t bytes;
	time_t used;
};

static int thumb_oldest(const void *left, const void *right)
{
	const struct thumb_entry *a = left, *b = right;
	return (a->used > b->used) - (a->used < b->used);
}

static void thumb_prune(const char *root)
{
	nb_dir_listing names NB_CLEANUP(nb_dir_listing_destroy) = {0};
	if (nb_dir_scan(root, NB_DIR_SCAN_ALL, &names, NULL))
		return;

	nb_vec entries NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_vec_init(&entries, sizeof(struct thumb_entry));
	nb_buf path NB_CLEANUP(nb_buf_destroy) = {0};
	off_t total = 0;
	for (size_t i = 0; i < names.names.len; i++) {
		const char *name = nb_dir_listing_name(&names, i);
		nb_buf_clear(&path);
		size_t len = strlen(name);
		struct stat info;
		if (len < 6 || len >= sizeof(((struct thumb_entry *)0)->name) ||
		    strcmp(name + len - 5, ".webp") ||
		    nb_path_concat(&path, root, name) || lstat(nb_buf_cstr(&path), &info) ||
		    !S_ISREG(info.st_mode))
			continue;

		struct thumb_entry *entry = nb_vec_push(&entries);
		if (!entry)
			return;

		memcpy(entry->name, name, len + 1);
		entry->used = info.st_mtime;
		entry->bytes = info.st_size;
		total += info.st_size;
	}

	if (total <= THUMB_BUDGET)
		return;

	qsort(nb_vec_at(&entries, 0), nb_vec_len(&entries), sizeof(struct thumb_entry),
	      thumb_oldest);
	for (size_t i = 0; i < nb_vec_len(&entries) && total > THUMB_BUDGET; i++) {
		struct thumb_entry *entry = nb_vec_at(&entries, i);
		nb_buf_clear(&path);
		if (!nb_path_concat(&path, root, entry->name) && !unlink(nb_buf_cstr(&path)))
			total -= entry->bytes;
	}
}

static int thumb_cancelled(void *context)
{
	request_t *request = context;
	return request->shutdown && nb_atomic_int_load(request->shutdown);
}

static int thumb_generate(request_t *request, int fd, int edge, nb_buf *output)
{
	char runner[PATH_MAX], size[16];
	int rc = morph_executable_find(runner, sizeof(runner), "morph-js-runner");
	if (rc)
		return rc;

	snprintf(size, sizeof(size), "%d", edge);
	const char *const argv[] = {runner, "--thumbnail", size, NULL};
	const char *const env[] = {"VIPS_CONCURRENCY=1", NULL};
	const nb_process_options options = {.argv = argv, .env = env, .close_fds = true,
		.new_group = true, .stdin_mode = NB_PROCESS_FD, .stdin_fd = fd,
		.stdout_mode = NB_PROCESS_PIPE, .stderr_mode = NB_PROCESS_NULL};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	rc = nb_process_spawn(&options, &child, NULL);
	if (rc)
		return rc;

	bool truncated = false;
	const nb_process_exchange_options exchange = {.timeout_ms = 10000,
		.max_output = THUMB_MAX, .stdout_truncated = &truncated,
		.cancelled = thumb_cancelled, .cancel_ctx = request};
	int code = 0;
	nb_buf errors NB_CLEANUP(nb_buf_destroy) = {0};
	rc = nb_process_exchange(child, NULL, 0, &exchange, output, &errors, &code, NULL);
	return rc ? rc : code || truncated || nb_buf_len(output) < 12 ? NB_ERR_FORMAT : NB_OK;
}

static int thumb_hash(int fd, off_t length, const char *user, char digest[MORPH_SYNC_HASH_LEN])
{
	blake3_hasher hash;
	blake3_hasher_init(&hash);
	blake3_hasher_update(&hash, user, strlen(user) + 1);
	char block[65536];
	off_t offset = 0;
	while (offset < length) {
		ssize_t n = pread(fd, block, sizeof(block), offset);
		if (n < 0 && errno == EINTR)
			continue;

		if (n <= 0)
			return NB_ERR_IO;

		blake3_hasher_update(&hash, block, (size_t)n);
		offset += n;
	}

	unsigned char bytes[BLAKE3_OUT_LEN];
	blake3_hasher_finalize(&hash, bytes, sizeof(bytes));
	return nb_hex_encode_to(bytes, sizeof(bytes), false, digest, MORPH_SYNC_HASH_LEN, NULL);
}

static void thumb_unlock(int *fd)
{
	if (*fd >= 0)
		close(*fd);
}

static bool thumb_hit(const char *path, nb_buf *image)
{
	if (!nb_file_read_all(path, image, THUMB_MAX, NULL) && nb_buf_len(image) >= 12 &&
	    !memcmp(nb_buf_cstr(image), "RIFF", 4) &&
	    !memcmp(nb_buf_cstr(image) + 8, "WEBP", 4)) {
		utimensat(AT_FDCWD, path, NULL, 0);
		return true;
	}

	nb_buf_clear(image);
	return false;
}

static int thumb_load(request_t *request, int fd, const struct stat *info, int edge,
		      nb_buf *image, nb_buf *tag)
{
	const char *state = fcgi_bridge_state_dir_borrow(request->bridge);
	nb_buf root NB_CLEANUP(nb_buf_destroy) = {0};
	if (nb_path_concat(&root, state, "thumbnails"))
		return NB_ERR_INVAL;

	const char *dir = nb_buf_cstr(&root);
	if (mkdir(dir, 0700) && errno != EEXIST)
		return nb_status_from_errno(errno, NULL);

	/* A bounded, direct-mapped version index. Collisions only cost a rehash. */
	char version[MORPH_SYNC_HASH_LEN], digest[MORPH_SYNC_HASH_LEN] = {0};
	nb_buf identity NB_CLEANUP(nb_buf_destroy) = {0};
#ifdef __APPLE__
	struct timespec changed = info->st_ctimespec;
#else
	struct timespec changed = info->st_ctim;
#endif
	if (fcgi_file_identity(&identity, info) ||
	    !nb_buf_printf(&identity, ":%s:%lld:%lld:%ld", request->user_id,
			   (long long)info->st_size, (long long)changed.tv_sec, changed.tv_nsec))
		return NB_ERR_NOMEM;

	sync_hash_bytes(nb_buf_cstr(&identity), nb_buf_len(&identity), version);
	nb_buf slot NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf record NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&slot, "%s/index-%.3s", dir, version))
		return NB_ERR_NOMEM;

	const nb_file_write_options mode = {.mode = 0600, .new_file_mode = 0600};
	if (!nb_file_read_all(nb_buf_cstr(&slot), &record, 128, NULL) &&
	    nb_buf_len(&record) == 128 && !memcmp(nb_buf_cstr(&record), version, 64) &&
	    strspn(nb_buf_cstr(&record), "0123456789abcdef") == 128) {
		memcpy(digest, nb_buf_cstr(&record) + 64, 64);
	} else {
		int rc = thumb_hash(fd, info->st_size, request->user_id, digest);
		if (rc)
			return rc;

		nb_buf_clear(&record);
		if (nb_buf_printf(&record, "%s%s", version, digest))
			nb_file_write_all_atomic(nb_buf_cstr(&slot), nb_buf_cstr(&record),
						 128, &mode, NULL);
	}

	nb_buf path NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(tag, "%s-%d-q80-v1", digest, edge) ||
	    !nb_buf_printf(&path, "%s/%s.webp", dir, nb_buf_cstr(tag)))
		return NB_ERR_NOMEM;

	if (thumb_hit(nb_buf_cstr(&path), image))
		return NB_OK;

	/* Two generation lanes. Identical keys always share a lane. */
	nb_buf lock NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&lock, "%s/lane-%d", dir, digest[0] & 1))
		return NB_ERR_NOMEM;

	int lane NB_CLEANUP(thumb_unlock) = open(nb_buf_cstr(&lock),
		O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (lane < 0)
		return nb_status_from_errno(errno, NULL);

	int64_t deadline = nb_time_monotonic_ms() + 10000;
	while (flock(lane, LOCK_EX | LOCK_NB)) {
		if (errno != EWOULDBLOCK || thumb_cancelled(request) ||
		    nb_time_monotonic_ms() >= deadline)
			return NB_ERR_AGAIN;

		nb_time_sleep_ms(20);
	}

	if (thumb_hit(nb_buf_cstr(&path), image))
		return NB_OK;

	int rc = thumb_generate(request, fd, edge, image);
	if (rc)
		return rc;

	struct stat latest;
	if (fstat(fd, &latest) || fcgi_file_snapshot_changed(info, &latest))
		return NB_ERR_AGAIN;

	if (!nb_file_write_all_atomic(nb_buf_cstr(&path), nb_buf_cstr(image),
				      nb_buf_len(image), &mode, NULL))
		thumb_prune(dir);

	return NB_OK;
}

void fcgi_thumbnail(request_t *request, int fd, const struct stat *info, int edge)
{
	nb_buf image NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf tag NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = thumb_load(request, fd, info, edge, &image, &tag);
	struct stat latest;
	if (rc || fstat(fd, &latest) || fcgi_file_snapshot_changed(info, &latest)) {
		reply_json(request, 422, "{\"error\":\"thumbnail_unavailable\"}");
		return;
	}

	const char *validator = FCGX_GetParam("HTTP_IF_NONE_MATCH", request->fcgx->envp);
	bool hit = validator && strlen(validator) == nb_buf_len(&tag) + 2 &&
		validator[0] == '"' && validator[strlen(validator) - 1] == '"' &&
		!memcmp(validator + 1, nb_buf_cstr(&tag), nb_buf_len(&tag));
	fcgi_record_status(request, hit ? 304 : 200);
	FCGX_FPrintF(request->fcgx->out,
		"Status: %s\r\nContent-Type: image/webp\r\nContent-Length: %d\r\n"
		"Cache-Control: private, no-cache\r\nETag: \"%s\"\r\n"
		"X-Content-Type-Options: nosniff\r\n\r\n",
		hit ? "304 Not Modified" : "200 OK", (int)nb_buf_len(&image), nb_buf_cstr(&tag));
	if (!hit && strcmp(request->method, "HEAD"))
		FCGX_PutStr(nb_buf_cstr(&image), (int)nb_buf_len(&image), request->fcgx->out);
}
