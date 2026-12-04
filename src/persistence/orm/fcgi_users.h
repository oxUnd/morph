#ifndef MORPH_FCGI_STORAGE_USERS_H
#define MORPH_FCGI_STORAGE_USERS_H

#include <stdint.h>

struct session_store;

struct fcgi_user {
	char user_id[64];
	char username[64];
	char role[24];
};

/* users / setup */
int store_setup_required(struct session_store *s);
int store_install_user(struct session_store *store, const char *username, const char *password,
		       char out_user_id[64]);
int store_create_user(struct session_store *s, const char *username, const char *password,
		      const char *role, char out_user_id[64]);
int store_verify_user(struct session_store *s, const char *username, const char *password,
		      struct fcgi_user *out);

int store_user_get_active(struct session_store *store, const char *user_id, struct fcgi_user *out);
int store_user_is_admin(struct session_store *store, const char *user_id);
int store_admin_users_list(struct session_store *store, const char *actor, int limit, int offset,
			   char **out_json);
int store_admin_user_update(struct session_store *store, const char *actor, const char *target,
			    const char *role, int disabled);
#endif
