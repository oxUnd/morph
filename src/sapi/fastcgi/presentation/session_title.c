#include "sapi/fastcgi/presentation/session_title.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <string.h>

bool fcgi_session_title_is_automatic(const cJSON *metadata)
{
	const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(metadata, "name"));
	if (name && !strcmp(name, "New chat"))
		return true;

	if (!name || strlen(name) != 24 || strncmp(name, "session_", 8))
		return false;

	return strspn(name + 8, "0123456789abcdef") == 16;
}

int fcgi_session_title_add(struct session_store *store, const char *user,
			   const char *session, cJSON *metadata)
{
	const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(metadata, "name"));
	bool automatic = fcgi_session_title_is_automatic(metadata);
	char *legacy NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = automatic ? store_session_title_copy(store, session, user, &legacy) : NB_OK;
	if (rc)
		return rc;

	/* Old Web titles remain readable until runtime supplies a real session name. */
	return cJSON_AddStringToObject(metadata, "title", automatic ? legacy ? legacy : ""
								  : name ? name : "")
		? NB_OK : NB_ERR_NOMEM;
}
