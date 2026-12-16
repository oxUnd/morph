#ifndef MORPH_FCGI_CANVAS_RUN_DOCUMENT_H
#define MORPH_FCGI_CANVAS_RUN_DOCUMENT_H

#include "cJSON.h"
#include <stdbool.h>

struct fcgi_bridge;
struct session_store;
struct fcgi_canvas_board;

struct canvas_reference_error;
int canvas_run_follow(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
	cJSON *node, const cJSON *controls, const cJSON *request, bool preview,
	struct canvas_reference_error *error);
int canvas_run_check_inputs(struct fcgi_bridge *bridge, const char *actor,
			    const cJSON *document, const cJSON *steps, const cJSON *step);

int canvas_run_questions(const cJSON *document, cJSON *plan, bool historical);
int canvas_run_plan(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
		    const cJSON *request, cJSON **out);
int canvas_run_fixed_inputs(const cJSON *document, const char *node_id, char out[65]);
int canvas_run_definition(const cJSON *document, const char *node_id, char out[65]);
int canvas_run_fingerprint(const cJSON *document, const char *node_id, char out[65]);
int canvas_run_input(struct fcgi_bridge *bridge, const char *actor, const cJSON *document,
		     const cJSON *node, const cJSON *request, char **out, cJSON **contract);
int canvas_run_contract_validate(const cJSON *contract, const char *tool,
				 const cJSON *parameters);
int canvas_run_prepare(struct session_store *store, const char *session, const char *actor,
	const char *node_id, const char *turn_id, const char *final_text, const char *fingerprint,
	const char *preferred_asset, const cJSON *requested, struct fcgi_canvas_board *board,
	char **document);
int canvas_run_record(struct session_store *store, const char *session, const char *actor,
		      const char *node_id, const char *turn_id, const char *final_text,
		      const char *fingerprint, const char *preferred_asset, const cJSON *requested);

#endif
