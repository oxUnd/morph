#include "sapi/fastcgi/services/file_manager.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/services/media_info.h"
#include "persistence/orm/fcgi_file_tags.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/hash.h>
#include <nb/utf8.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

int file_state_open(struct file_state *state, struct session_store *store, const char *user,
		    const char *section)
{
	state->store = store;
	int n = snprintf(state->key, sizeof(state->key), "%s:%s", section, user);
	if (n < 0 || (size_t)n >= sizeof(state->key))
		return NB_ERR_INVAL;

	char *text NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = store_file_state_copy(store, state->key, &state->revision, &text);
	if (rc)
		return rc;

	state->data = cJSON_Parse(text);
	return cJSON_IsObject(state->data) ? NB_OK : NB_ERR_IO;
}

void file_state_cleanup(struct file_state *state)
{
	cJSON_Delete(state->data);
}

int file_state_save(struct file_state *state)
{
	char *text NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(state->data);
	if (!text)
		return NB_ERR_NOMEM;

	int rc = store_file_state_replace(state->store, state->key, state->revision, text);
	if (!rc)
		state->revision++;

	return rc;
}

int file_hash(const void *data, size_t length, char hex[65])
{
	unsigned char digest[32];
	nb_sha256(data, length, digest);
	return nb_hex_encode_to(digest, sizeof(digest), false, hex, 65, NULL);
}

int file_id_valid(const char *id)
{
	return id && strlen(id) == 32 && strspn(id, "0123456789abcdef") == 32;
}

int file_name_valid(const char *name)
{
	if (!name || !*name || strlen(name) > 240 || !strcmp(name, ".") || !strcmp(name, "..") ||
	    strchr(name, '/') || strchr(name, '\\') || !strcasecmp(name, FILE_PRIVATE) ||
	    !strncasecmp(name, ".morph-stage-", 13) ||
	    nb_utf8_validate(nb_str_from_cstr(name), NULL) != NB_UTF8_OK)
		return 0;

	for (const unsigned char *c = (const unsigned char *)name; *c; c++) {
		if (*c < 32 || *c == 127)
			return 0;
	}

	return 1;
}

int file_private_open(const char *root, int *out)
{
	int mount NB_CLEANUP(file_descriptor_cleanup) =
		open(root, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY);
	if (mount < 0)
		return nb_status_from_errno(errno, NULL);

	if (mkdirat(mount, FILE_PRIVATE, 0700) && errno != EEXIST)
		return nb_status_from_errno(errno, NULL);

	*out = openat(mount, FILE_PRIVATE, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY);
	return *out < 0 ? nb_status_from_errno(errno, NULL) : NB_OK;
}

/* Resolve historical reads only. Mutations always use the exact caller path.
 * Verify the moved inode before resolving any children of a moved directory. */
int file_journal_follow(struct fcgi_bridge *bridge, const char *user, char root[16],
			char path[PATH_MAX], int *fd, struct stat *info)
{
	struct file_state state NB_CLEANUP(file_state_cleanup) = {0};
	int rc = file_state_open(&state, fcgi_file_store(bridge), user, "files");
	if (rc)
		return rc;

	const cJSON *aliases = cJSON_GetObjectItemCaseSensitive(state.data, "aliases");
	const cJSON *entry = NULL, *best = NULL;
	size_t prefix = 0;
	cJSON_ArrayForEach (entry, aliases) {
		const char *from = file_string(entry, "from");
		size_t n = strlen(from);
		if (n >= prefix && !strcmp(file_string(entry, "root"), root) &&
		    !strncmp(path, from, n) && (!path[n] || path[n] == '/')) {
			best = entry;
			prefix = n;
		}
	}

	if (!best)
		return NB_ERR_NOT_FOUND;

	const char *next = file_string(best, "to"), *location = file_string(best, "mount");
	char workspace[PATH_MAX], output[PATH_MAX];
	rc = fcgi_bridge_file_roots(bridge, user, workspace, output, sizeof(workspace));
	if (rc)
		return rc;

	const char *mount = !strcmp(location, "workspace") ? workspace : output;
	int check NB_CLEANUP(file_descriptor_cleanup) = -1;
	struct stat moved;
	rc = fcgi_open_under(&check, &moved, mount, next);
	nb_buf id NB_CLEANUP(nb_buf_cleanup) = {0};
	if (rc || fcgi_file_identity(&id, &moved) ||
	    strcmp(nb_buf_cstr(&id), file_string(best, "id")))
		return NB_ERR_NOT_FOUND;

	nb_buf resolved NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&resolved, "%s%s", next, path + prefix))
		return NB_ERR_NOMEM;

	rc = nb_str_copy_to(nb_buf_str(&resolved), path, PATH_MAX);
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(location), root, 16);

	if (rc)
		return rc;

	file_descriptor_cleanup(fd);
	*fd = -1;
	return fcgi_open_under(fd, info, mount, path);
}
