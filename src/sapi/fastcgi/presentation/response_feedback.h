#ifndef MORPH_FCGI_RESPONSE_FEEDBACK_H
#define MORPH_FCGI_RESPONSE_FEEDBACK_H

#include "persistence/orm/fcgi_feedback.h"

struct cJSON;

/* IDs bind a persisted sequence to its turn and original answer content. */
int fcgi_response_feedback_id(const struct cJSON *message,
			      char out[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY]);
int fcgi_response_feedback_sequence(const char *response, int64_t *sequence);
int fcgi_response_feedback_enrich(struct session_store *store, const char *user,
				  const char *session, struct cJSON *history);

#endif
