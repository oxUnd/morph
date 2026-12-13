#ifndef MORPH_FCGI_INPUT_RESOURCES_H
#define MORPH_FCGI_INPUT_RESOURCES_H
#include "sapi/fastcgi/fcgi_io.h"
int fcgi_input_resources_copy(request_t *request, const cJSON *attachments,
	const cJSON *references, const char *display, char **out);
void handle_resolve_input_resource(request_t *request);
void fcgi_input_resources_error(request_t *request, int rc);
#endif
