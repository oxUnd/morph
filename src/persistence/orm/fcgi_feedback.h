#ifndef MORPH_ORM_FCGI_FEEDBACK_H
#define MORPH_ORM_FCGI_FEEDBACK_H

#include <stddef.h>
#include <stdint.h>

struct session_store;

#define FCGI_RESPONSE_FEEDBACK_PAGE_MAX 500
#define FCGI_RESPONSE_FEEDBACK_ID_CAPACITY 96

/* NULL rating removes feedback. A non-NULL rating is "up" or "down". */
int store_response_feedback_set(struct session_store *store, const char *user, const char *session,
				const char *response, int64_t sequence, const char *turn,
				const char *rating);
/* Returns a JSON object mapping the requested response IDs to their ratings. */
int store_response_feedback_list(struct session_store *store, const char *user, const char *session,
				 const char *const *responses, size_t count, char **json);

#endif
