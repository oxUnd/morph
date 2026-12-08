#ifndef MORPH_CLI_SERVICES_MEMORY_H
#define MORPH_CLI_SERVICES_MEMORY_H

#include "cJSON.h"

struct cli_application;
struct cli_memory_query;

/* A query owns an independent response channel. Polling never waits; closing
 * discards late read-only results without borrowing a page or its views. */
int cli_memory_query_start(struct cli_application *ctx, const char *query,
	struct cli_memory_query **out);
int cli_memory_query_poll(struct cli_memory_query *query, cJSON **out);
void cli_memory_query_cleanup(struct cli_memory_query **query);

int cli_memory_request(struct cli_application *ctx, const char *method,
	const cJSON *params, cJSON **out);
char *cli_memory_text_copy(struct cli_application *ctx, const char *method,
	const cJSON *params);

#endif
