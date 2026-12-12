#ifndef MORPH_FCGI_SESSION_TITLE_H
#define MORPH_FCGI_SESSION_TITLE_H

#include "cJSON.h"
#include <stdbool.h>

struct session_store;

bool fcgi_session_title_is_automatic(const cJSON *metadata);
int fcgi_session_title_add(struct session_store *store, const char *user,
			   const char *session, cJSON *metadata);
#endif
