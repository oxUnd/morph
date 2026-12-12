#ifndef MORPH_FCGI_CANVAS_RUN_DOCUMENT_H
#define MORPH_FCGI_CANVAS_RUN_DOCUMENT_H

#include "cJSON.h"

struct fcgi_bridge;
struct session_store;

int canvas_run_plan(const cJSON *document, const cJSON *request, cJSON **out);
int canvas_run_definition(const cJSON *document, const char *node_id, char out[65]);
int canvas_run_fingerprint(const cJSON *document, const char *node_id, char out[65]);
int canvas_run_input(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
		     const cJSON *node, const cJSON *request, char **out);
int canvas_run_record(struct session_store *store, const char *session, const char *actor,
		      const char *node_id, const char *turn_id, const char *final_text,
		      const char *fingerprint, const char *preferred_asset, const cJSON *requested);

#endif
