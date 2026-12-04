#include "sapi/fastcgi/presentation/session_title.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/utf8.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define FCGI_SESSION_TITLE_CHARS 60

static int title_copy(const char *prompt, char **out)
{
	nb_str input = nb_utf8_trim(nb_str_from_cstr(prompt));
	nb_buf text NB_CLEANUP(nb_buf_cleanup) = {0};
	if (nb_utf8_validate(input, NULL) != NB_UTF8_OK)
		return NB_ERR_INVAL;

	if (!input.len)
		return NB_OK;

	nb_buf_init(&text);
	size_t offset = 0;
	size_t characters = 0;
	bool space = false;
	while (offset < input.len && characters < FCGI_SESSION_TITLE_CHARS) {
		unsigned cp = 0;
		size_t bytes = 0;
		if (!nb_utf8_read(input.ptr + offset, input.len - offset, &cp, &bytes))
			return NB_ERR_INVAL;

		if (nb_utf8_is_space(cp) || cp < 32 || cp == 127) {
			space = text.len > 0;
		} else {
			if (space) {
				if (characters + 1 >= FCGI_SESSION_TITLE_CHARS)
					break;

				if (!nb_buf_append_char(&text, ' '))
					return NB_ERR_NOMEM;

				characters++;
				space = false;
			}

			if (!nb_buf_append(&text, input.ptr + offset, bytes))
				return NB_ERR_NOMEM;

			characters++;
		}

		offset += bytes;
	}

	if (!text.len)
		return NB_OK;

	*out = strdup(nb_buf_cstr(&text));
	return *out ? NB_OK : NB_ERR_NOMEM;
}

int fcgi_session_title_capture(struct session_store *store, const char *user, const char *session,
			       const char *prompt)
{
	char *title NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = title_copy(prompt, &title);
	return rc || !title ? rc : store_session_title_set_once(store, session, user, title);
}

int fcgi_session_title_restore_copy(struct fcgi_bridge *bridge, struct session_store *store,
				    const char *user, const char *session, char **title)
{
	int rc = store_session_title_copy(store, session, user, title);
	if (rc || *title)
		return rc;

	char *first NB_CLEANUP(nb_charp_cleanup) = NULL;
	int64_t before = 0;
	bool more = true;
	while (more) {
		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		cJSON *page NB_CLEANUP(cJSON_DeleteOwner) = NULL;
		if (!params || !cJSON_AddNumberToObject(params, "limit", 1000) ||
		    !cJSON_AddNumberToObject(params, "before_sequence", (double)before))
			return NB_ERR_NOMEM;

		rc = fcgi_bridge_session_request(bridge, user, session, "history.list", params,
						 &page);
		if (rc)
			return rc;

		const cJSON *item;
		cJSON_ArrayForEach (item, cJSON_GetObjectItemCaseSensitive(page, "items")) {
			const char *role = cJSON_GetStringValue(
				cJSON_GetObjectItemCaseSensitive(item, "role"));
			const char *content = cJSON_GetStringValue(
				cJSON_GetObjectItemCaseSensitive(item, "content"));
			if (role && !strcmp(role, "user") && content && *content) {
				char *candidate NB_CLEANUP(nb_charp_cleanup) = NULL;
				rc = title_copy(content, &candidate);
				if (rc)
					return rc;

				if (candidate) {
					free(first);
					first = candidate;
					candidate = NULL;
				}
			}
		}

		more = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(page, "has_more"));
		int64_t next = (int64_t)cJSON_GetNumberValue(
			cJSON_GetObjectItemCaseSensitive(page, "next_before_sequence"));
		if (more && (next <= 0 || (before && next >= before)))
			return NB_ERR_STATE;

		before = next;
	}

	if (!first)
		return NB_OK;

	rc = store_session_title_set_once(store, session, user, first);
	return rc ? rc : store_session_title_copy(store, session, user, title);
}

static bool generated_name(const char *name)
{
	if (name && !strcmp(name, "New chat"))
		return true;

	if (!name || strlen(name) != 24 || strncmp(name, "session_", 8))
		return false;

	return strspn(name + 8, "0123456789abcdef") == 16;
}

int fcgi_session_title_add(struct fcgi_bridge *bridge, struct session_store *store,
			   const char *user, const char *session, cJSON *metadata)
{
	const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(metadata, "name"));
	char *title NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = generated_name(name)
			 ? fcgi_session_title_restore_copy(bridge, store, user, session, &title)
			 : NB_OK;
	if (rc)
		return rc;

	return cJSON_AddStringToObject(metadata, "title",
				       title		      ? title
				       : generated_name(name) ? ""
				       : name		      ? name
							      : "")
		       ? NB_OK
		       : NB_ERR_NOMEM;
}
