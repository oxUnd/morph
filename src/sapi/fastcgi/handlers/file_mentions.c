#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/services/file_manager.h"
#include "persistence/orm/fcgi_uploads.h"
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <math.h>
#include <string.h>

/* Only single-request uploads have this exact layout. Canvas clipboard copies
 * have an additional child directory and are deliberately excluded. */
static bool original_upload(const char *root, const char *path)
{
	static const char prefix[] = "uploads/upload_";
	if (strcmp(root, "workspace") || strncmp(path, prefix, sizeof(prefix) - 1))
		return false;

	const char *id = path + sizeof(prefix) - 1;
	return strspn(id, "0123456789abcdef") == 32 && id[32] == '/' && file_name_valid(id + 33);
}

static const char *receipt_identity(const cJSON *receipts, const char *root, const char *path)
{
	const char *name = strrchr(path, '/');
	size_t length = name ? (size_t)(name - path) : 0;
	const cJSON *entry;
	cJSON_ArrayForEach (entry, receipts) {
		if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "done")) ||
		    cJSON_HasObjectItem(entry, "session_id"))
			continue;

		const char *mount = file_string(entry, "root");
		const char *parent = file_string(entry, "path");
		const char *final = file_string(entry, "final_name");
		if (mount && !strcmp(mount, root) && parent && strlen(parent) == length &&
		    !strncmp(parent, path, length) && final &&
		    !strcmp(final, name ? name + 1 : path))
			return file_string(entry, "identity");
	}

	return NULL;
}

static int import_attachment(request_t *request, const cJSON *receipts, const cJSON *file,
			     int64_t created)
{
	const char *root = file_string(file, "root");
	const char *path = file_string(file, "relative_path");
	if (!root || !path || !*path || *path == '/')
		return NB_OK;

	const char *identity = receipt_identity(receipts, root, path);
	if (!identity && !original_upload(root, path))
		return NB_OK;

	cJSON *reference NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!reference || !cJSON_AddStringToObject(reference, "root", root) ||
	    !cJSON_AddStringToObject(reference, "path", path) ||
	    (identity && !cJSON_AddStringToObject(reference, "file_id", identity)))
		return NB_ERR_NOMEM;

	cJSON *metadata NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_mention_file(request, reference, &metadata);
	if (rc)
		return rc == NB_ERR_NOT_FOUND ? NB_OK : rc;

	const struct session_upload upload = {
		.root = file_string(metadata, "root"),
		.path = file_string(metadata, "path"),
		.file_id = file_string(metadata, "file_id"),
		.created_at = created,
	};
	return store_session_upload(request->store, request->user_id,
				    path_param_borrow(request, "id"), &upload);
}

/* Legacy user messages contain both an explicit attachment list and a
 * server-resolved JSON trailer. Do not turn inline mentions into uploads. */
static int import_message(request_t *request, const cJSON *receipts, const cJSON *message)
{
	static const char heading[] = "\n\nAttached files:\n";
	static const char trailer[] = "\n\nAttached local files for file and media tools:\n";
	const char *role = file_string(message, "role");
	const char *content = file_string(message, "content");
	if (!role || strcmp(role, "user") || !content)
		return NB_OK;

	const char *attachments = strstr(content, heading);
	const char *tail = attachments ? strstr(attachments, trailer) : NULL;
	if (!tail)
		return NB_OK;

	cJSON *files NB_CLEANUP(cJSON_DeleteOwner) =
		cJSON_ParseWithOpts(tail + sizeof(trailer) - 1, NULL, 1);
	if (!cJSON_IsArray(files) || cJSON_GetArraySize(files) > 16)
		return NB_OK;

	double created =
		cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(message, "created_at"));
	if (!isfinite(created) || created <= 0 || created >= (double)INT64_MAX)
		return NB_OK;

	const char *line = attachments + sizeof(heading) - 1;
	while (line < tail && !strncmp(line, "- [", 3)) {
		const char *end = strchr(line, '\n');
		const char *uri = strstr(line, "](morph-file://");
		if (!end || !uri || uri >= end || end[-1] != ')')
			break;

		uri += strlen("](morph-file://");
		if (uri >= end - 1)
			break;

		nb_buf address NB_CLEANUP(nb_buf_cleanup) = {0};
		nb_str encoded = nb_str_from_parts(uri, (size_t)(end - 1 - uri));
		int rc = nb_url_decode(encoded, false, &address, NULL);
		if (rc == NB_ERR_NOMEM)
			return rc;

		const cJSON *file;
		cJSON_ArrayForEach (file, files) {
			const char *root = file_string(file, "root");
			const char *path = file_string(file, "relative_path");
			if (rc || !root || !path ||
			    nb_buf_len(&address) != strlen(root) + 1 + strlen(path) ||
			    strncmp(nb_buf_cstr(&address), root, strlen(root)) ||
			    nb_buf_cstr(&address)[strlen(root)] != '/' ||
			    strcmp(nb_buf_cstr(&address) + strlen(root) + 1, path))
				continue;

			rc = import_attachment(request, receipts, file, (int64_t)created);
			if (rc)
				return rc;

			break;
		}

		line = end + 1;
	}

	return NB_OK;
}

/* New sessions start at zero. Old sessions advance by at most one bounded
 * history page per request. Replaying a page after a crash is idempotent. */
static int import_uploads(request_t *request, const char *session, bool *more)
{
	int64_t before = 0;
	int rc = store_upload_cursor(request->store, request->user_id, session, &before);
	if (rc || !before)
		return rc;

	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!params || !cJSON_AddNumberToObject(params, "limit", 100) ||
	    (before > 0 && !cJSON_AddNumberToObject(params, "before_sequence", (double)before)))
		return NB_ERR_NOMEM;

	cJSON *history NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	rc = fcgi_bridge_session_request(request->bridge, request->user_id, session, "history.list",
					 params, &history);
	if (rc)
		return rc;

	struct file_state receipts NB_CLEANUP(file_state_cleanup) = {0};
	rc = file_state_open(&receipts, request->store, request->user_id, "uploads");
	if (rc)
		return rc;

	const cJSON *message;
	cJSON_ArrayForEach (message, cJSON_GetObjectItemCaseSensitive(history, "items")) {
		rc = import_message(request, receipts.data, message);
		if (rc)
			return rc;
	}

	*more = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(history, "has_more"));
	double next = *more ? cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(
				      history, "next_before_sequence"))
			    : 0;
	if (!isfinite(next) || next >= (double)INT64_MAX || (*more && next < 1) ||
	    (before > 0 && next >= (double)before))
		return NB_ERR_STATE;

	return store_upload_advance(request->store, request->user_id, session, before,
				    (int64_t)next);
}

static int mention_list(request_t *request, struct mention_page *page, cJSON *response)
{
	const char *session = path_param_borrow(request, "id");
	bool importing = false;
	int rc = import_uploads(request, session, &importing);
	if (rc)
		return rc;

	cJSON *references NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	cJSON *items = cJSON_AddArrayToObject(response, "items");
	if (!references || !items)
		return NB_ERR_NOMEM;

	rc = store_mention_page(request->store, request->user_id, session, page, references);
	if (rc)
		return rc;

	const cJSON *reference;
	cJSON_ArrayForEach (reference, references) {
		cJSON *file NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		rc = fcgi_mention_file(request, reference, &file);
		if (rc == NB_ERR_NOT_FOUND)
			continue;

		if (rc || !cJSON_AddItemToArray(items, file))
			return rc ? rc : NB_ERR_NOMEM;

		file = NULL;
	}

	if (!cJSON_AddNumberToObject(response, "uploads", (double)page->uploads) ||
	    !cJSON_AddNumberToObject(response, "artifacts", (double)page->artifacts) ||
	    !cJSON_AddBoolToObject(response, "has_more", page->more || importing))
		return NB_ERR_NOMEM;

	return NB_OK;
}

void handle_file_mentions(request_t *request)
{
	if (!file_operation_owner(request))
		return;

	struct mention_page page = {0};
	int64_t limit = 0;
	if (fcgi_query_i64(request, "limit", 20, &limit) || limit < 1 || limit > 50 ||
	    fcgi_query_i64(request, "uploads", 0, &page.uploads) ||
	    fcgi_query_i64(request, "artifacts", 0, &page.artifacts) ||
	    page.uploads > INT64_MAX - limit || page.artifacts > INT64_MAX - limit) {
		reply_400(request, "invalid mention pagination");
		return;
	}

	page.limit = (int)limit;
	cJSON *response NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	int rc = response ? mention_list(request, &page, response) : NB_ERR_NOMEM;
	if (rc)
		file_operation_failure(request, rc);
	else
		file_operation_reply(request, response);
}
