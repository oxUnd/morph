#ifndef MORPH_FCGI_CANVAS_ACTIONS_H
#define MORPH_FCGI_CANVAS_ACTIONS_H
#include "cJSON.h"
#include <stdbool.h>
struct session_store;
int canvas_actions_invalidate(cJSON *document, const char *id, bool self);
int canvas_actions_schema_copy(char **out);
int canvas_actions_prepare(struct session_store *store, const char *session, const char *actor,
			   const char *before, const cJSON *operations, char **document,
			   cJSON **changes, int *failed_operation);
#endif
