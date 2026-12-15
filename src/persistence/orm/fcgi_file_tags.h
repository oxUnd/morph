#ifndef MORPH_FCGI_FILE_TAGS_H
#define MORPH_FCGI_FILE_TAGS_H
#include <stdint.h>
struct session_store;
#define FCGI_TAG_BYTES (1024U * 1024U)
int store_file_tags_copy(struct session_store *store, const char *user, int64_t *revision,
			 char **out);
int store_file_tags_replace(struct session_store *store, const char *user, int64_t revision,
			    const char *tags);
#define FCGI_STATE_BYTES (16U * 1024U * 1024U)
int store_file_state_copy(struct session_store *store, const char *key, int64_t *revision,
			  char **out);
int store_file_state_replace(struct session_store *store, const char *key, int64_t revision,
			     const char *document);
#endif
