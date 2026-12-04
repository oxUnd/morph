#ifndef MORPH_ORM_FCGI_TOKENS_H
#define MORPH_ORM_FCGI_TOKENS_H
#include <stdint.h>
struct session_store;
/* Only token hashes are persisted in the independent Web database. */
int login_token_create(struct session_store *store, const char *user_id, const char *username,
		       const char *role, int ttl_hours, char out_token[64]);
int login_token_verify(struct session_store *store, const char *token, char out_user_id[64],
		       char out_username[64], char out_role[24], int64_t *expires_out);
int login_token_revoke(struct session_store *store, const char *token);
int login_token_prune(struct session_store *store);
#endif
