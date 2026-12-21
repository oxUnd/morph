#ifndef MORPH_FCGI_STORAGE_SESSIONS_H
#define MORPH_FCGI_STORAGE_SESSIONS_H
#include <stdint.h>
#include <stddef.h>
struct session_store;
#define FCGI_SESSION_LOOKUP_MAX 128
struct fcgi_session_lookup {
	int64_t runtime_id;
	char web_id[64];
};
int store_session_web_ids(struct session_store *store, const char *user_id,
			  struct fcgi_session_lookup *entries, size_t count);
int store_session_attach(struct session_store *store, const char *user_id, const char *session_id,
			 int64_t runtime_id);
int store_session_resolve(struct session_store *store, const char *session_id, const char *user_id,
			  int64_t *runtime_id);
int store_session_web_id(struct session_store *store, const char *user_id, int64_t runtime_id,
			 char *out, size_t capacity);
int store_session_owned_by(struct session_store *store, const char *session_id,
			   const char *user_id);
int store_session_title_copy(struct session_store *store, const char *session_id,
			     const char *user_id, char **title);
int store_session_title_set_once(struct session_store *store, const char *session_id,
				 const char *user_id, const char *title);
int store_session_mappings(struct session_store *store, const char *user_id, int limit, int offset,
			   char **json);
int store_session_forget(struct session_store *store, const char *session_id, const char *user_id);
#endif
