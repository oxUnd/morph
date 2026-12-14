#ifndef MORPH_FCGI_CANVAS_OPERATION_H
#define MORPH_FCGI_CANVAS_OPERATION_H

#include "cJSON.h"
#include <stdbool.h>
#include <stdint.h>

struct session_store;

struct canvas_operation_ack {
	char id[40];
	char revision[65];
	int64_t sequence;
	bool replayed;
};

int canvas_operation_commit(struct session_store *store, const char *session, const char *actor,
			    const char *expected, const cJSON *envelope,
			    struct canvas_operation_ack *out);
int canvas_operation_list(struct session_store *store, const char *session, const char *actor,
			  const char *username, int64_t after, char **out);

#endif
