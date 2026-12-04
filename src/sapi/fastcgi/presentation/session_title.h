#ifndef MORPH_FCGI_SESSION_TITLE_H
#define MORPH_FCGI_SESSION_TITLE_H

struct fcgi_bridge;
struct session_store;
struct cJSON;

int fcgi_session_title_capture(struct session_store *store, const char *user, const char *session,
			       const char *prompt);
int fcgi_session_title_restore_copy(struct fcgi_bridge *bridge, struct session_store *store,
				    const char *user, const char *session, char **title);
int fcgi_session_title_add(struct fcgi_bridge *bridge, struct session_store *store,
			   const char *user, const char *session, struct cJSON *metadata);
#endif
