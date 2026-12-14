#include "runtime/tool_concurrency_host.h"
#include "tool_concurrency_spec.h"

#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/hash.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#if !defined(_WIN32) || defined(__CYGWIN__)
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/* Lock files are permanent. Never unlink them: another process may still
 * have the old inode open. Only a successful claim retains a descriptor. */
static void close_owned(int *fd)
{
	if (*fd >= 0)
		close(*fd);

	*fd = -1;
}

void concurrency_host_release(struct concurrency_host_slot *slot)
{
	close_owned(&slot->tool_fd);
	close_owned(&slot->group_fd);
}

static int open_directory(int parent, const char *name, bool private, int *out)
{
	if (mkdirat(parent, name, 0700) != 0 && errno != EEXIST)
		return nb_status_from_errno(errno, NULL);

	*out = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (*out < 0)
		return nb_status_from_errno(errno, NULL);

	struct stat info;
	if (fstat(*out, &info) != 0)
		return nb_status_from_errno(errno, NULL);

	if (info.st_uid != geteuid() || (info.st_mode & (private ? 0077 : 0022)))
		return NB_ERR_PERMISSION;

	return NB_OK;
}

static int open_group(const char *group, int *out)
{
	nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = nb_path_expand(&path, "~/.morph", NULL);
	if (rc != NB_OK)
		return rc;

	if (!nb_path_is_absolute(nb_buf_cstr(&path)))
		return NB_ERR_INVAL;

	int morph NB_CLEANUP(close_owned) = -1;
	int run NB_CLEANUP(close_owned) = -1;
	int pools NB_CLEANUP(close_owned) = -1;
	rc = open_directory(AT_FDCWD, nb_buf_cstr(&path), false, &morph);
	if (rc == NB_OK)
		rc = open_directory(morph, "run", false, &run);

	if (rc == NB_OK)
		rc = open_directory(run, "concurrency", true, &pools);

	if (rc == NB_OK)
		rc = open_directory(pools, group, true, out);

	return rc;
}

static int lock_file(int dir, const char *name, int *out)
{
	/* On APFS concurrent openat(O_CREAT | O_NOFOLLOW) on a fresh lock
	 * may lose the creation race with ENOENT. Use an exclusive create,
	 * then reopen the winner without O_CREAT. Never follow a symlink. */
	int flags = O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
	*out = openat(dir, name, flags | O_CREAT | O_EXCL, 0600);
	if (*out < 0) {
		int error = errno;
		if (error != EEXIST && error != ENOENT)
			return nb_status_from_errno(error, NULL);

		*out = openat(dir, name, flags);
		if (*out < 0)
			return nb_status_from_errno(errno, NULL);
	}

	struct stat info;
	if (fstat(*out, &info) != 0)
		return nb_status_from_errno(errno, NULL);

	if (!S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_uid != geteuid() ||
	    (info.st_mode & 0077))
		return NB_ERR_PERMISSION;

	if (flock(*out, LOCK_EX | LOCK_NB) == 0)
		return NB_OK;

	int error = errno;
	return error == EWOULDBLOCK ? NB_ERR_AGAIN : nb_status_from_errno(error, NULL);
}

static int read_record(int fd, int64_t *value)
{
	ssize_t count = pread(fd, value, sizeof(*value), 0);
	if (count < 0)
		return nb_status_from_errno(errno, NULL);

	if (count == 0)
		*value = 0;
	else if ((size_t)count != sizeof(*value))
		return NB_ERR_FORMAT;

	return NB_OK;
}

static int write_record(int fd, int64_t value)
{
	ssize_t count = pwrite(fd, &value, sizeof(value), 0);
	if (count < 0)
		return nb_status_from_errno(errno, NULL);

	return (size_t)count == sizeof(value) ? NB_OK : NB_ERR_IO;
}

/* The parent holds the lock for the whole tool call. Its death drops the
 * lock, but an exec extension may still be processing the request. Its PID
 * and process group must both have exited before the slot can be reused. */
static int try_slot(int dir, int index, int *out)
{
	char name[64];
	int length = snprintf(name, sizeof(name), "slot-%d.lock", index);
	if (length < 0 || (size_t)length >= sizeof(name))
		return NB_ERR_RANGE;

	int fd NB_CLEANUP(close_owned) = -1;
	int rc = lock_file(dir, name, &fd);
	if (rc != NB_OK)
		return rc;

	int64_t child = 0;
	rc = read_record(fd, &child);
	if (rc != NB_OK)
		return rc;

	if (child != 0) {
		if (child <= 1 || child > INT_MAX)
			return NB_ERR_FORMAT;

		if (kill((pid_t)child, 0) == 0 || errno != ESRCH || kill(-(pid_t)child, 0) == 0 ||
		    errno != ESRCH)
			return NB_ERR_AGAIN;

		rc = write_record(fd, 0);
		if (rc != NB_OK)
			return rc;
	}

	*out = fd;
	fd = -1;
	return NB_OK;
}

/* Serialize configuration changes with claims. A new limit may be installed
 * only after the old pool (including any orphaned children) has drained. */
static int claim_pool(int dir, int capacity, int *out)
{
	int metadata NB_CLEANUP(close_owned) = -1;
	int rc = lock_file(dir, "capacity", &metadata);
	if (rc != NB_OK)
		return rc;

	int64_t previous = 0;
	rc = read_record(metadata, &previous);
	if (rc != NB_OK)
		return rc;

	if (previous < 0 || previous > TOOL_CONCURRENCY_LIMIT)
		return NB_ERR_FORMAT;

	if (previous != capacity) {
		for (int i = 0; i < previous; i++) {
			int check NB_CLEANUP(close_owned) = -1;
			rc = try_slot(dir, i, &check);
			if (rc != NB_OK)
				return rc == NB_ERR_AGAIN ? NB_ERR_STATE : rc;
		}

		rc = write_record(metadata, capacity);
		if (rc != NB_OK)
			return rc;
	}

	for (int i = 0; i < capacity; i++) {
		rc = try_slot(dir, i, out);
		if (rc != NB_ERR_AGAIN)
			return rc;
	}

	return NB_ERR_AGAIN;
}

int concurrency_host_claim(struct concurrency_host_slot *slot, const char *group, int capacity,
			   const char *tool, int limit)
{
	int dir NB_CLEANUP(close_owned) = -1;
	int rc = open_group(group, &dir);
	if (rc != NB_OK)
		return rc;

	if (limit > 0) {
		unsigned char digest[NB_SHA256_DIGEST_SIZE];
		char key[2 * sizeof(digest) + 1];
		nb_sha256(tool, strlen(tool), digest);
		rc = nb_hex_encode_to(digest, sizeof(digest), false, key, sizeof(key), NULL);
		if (rc != NB_OK)
			return rc;

		int subdir NB_CLEANUP(close_owned) = -1;
		rc = open_directory(dir, key, true, &subdir);
		if (rc == NB_OK)
			rc = claim_pool(subdir, limit, &slot->tool_fd);

		if (rc != NB_OK)
			return rc;
	}

	rc = claim_pool(dir, capacity, &slot->group_fd);
	if (rc != NB_OK)
		concurrency_host_release(slot);

	return rc;
}

int concurrency_host_track(const struct concurrency_host_slot *slot, int64_t pid)
{
	if (pid <= 1 || pid > INT_MAX)
		return NB_ERR_RANGE;

	int rc = write_record(slot->group_fd, pid);
	if (rc == NB_OK && slot->tool_fd >= 0)
		rc = write_record(slot->tool_fd, pid);

	return rc;
}
#else
void concurrency_host_release(struct concurrency_host_slot *slot)
{
	*slot = (struct concurrency_host_slot)CONCURRENCY_HOST_SLOT_INIT;
}

int concurrency_host_claim(struct concurrency_host_slot *slot, const char *group, int capacity,
			   const char *tool, int limit)
{
	return NB_ERR_UNSUPPORTED;
}

int concurrency_host_track(const struct concurrency_host_slot *slot, int64_t pid)
{
	return NB_ERR_UNSUPPORTED;
}
#endif
