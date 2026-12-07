#ifndef MORPH_FCGI_STORAGE_QUOTA_H
#define MORPH_FCGI_STORAGE_QUOTA_H

#include <stdint.h>

struct session_store;

int store_user_quota_json(struct session_store *s, const char *user_id, char **out_json);
/* Atomically charge between minimum and maximum bytes, including in-flight
 * uploads. Failure leaves reserved_bytes unchanged. Release unused bytes after
 * encoding or all bytes after failure; successful uploads retain their charge. */
int store_quota_reserve_storage(struct session_store *store, const char *user_id,
				int64_t minimum_bytes, int64_t maximum_bytes,
				int64_t *reserved_bytes);
int store_quota_release_storage(struct session_store *store, const char *user_id,
				int64_t bytes);
int store_quota_begin_turn(struct session_store *s, const char *user_id, const char *session_id,
			   char out_turn_id[64]);
int store_quota_abort_turn(struct session_store *store, const char *turn_id);
void store_quota_end_turn(struct session_store *s, const char *turn_id);
void store_turn_heartbeat(struct session_store *s, const char *turn_id);

#endif
