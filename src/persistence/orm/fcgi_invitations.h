#ifndef MORPH_ORM_FCGI_INVITATIONS_H
#define MORPH_ORM_FCGI_INVITATIONS_H
#include <stdint.h>
struct session_store;
int store_signup_user(struct session_store *store, const char *username, const char *password,
		      const char *code, char out_user_id[64]);
int store_admin_invites_create(struct session_store *store, const char *actor, int count,
			       int64_t max_uses, int64_t expires_at, const char *label,
			       char **out_json);
int store_admin_invites_list(struct session_store *store, const char *actor, int limit, int offset,
			     char **out_json);
int store_admin_invite_set_enabled(struct session_store *store, const char *actor, const char *id,
				   int enabled);
int store_admin_invite_uses(struct session_store *store, const char *actor, const char *id,
			    int limit, int offset, char **out_json);
#endif
