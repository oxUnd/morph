#ifndef MORPH_MEDIA_FAILURE_H
#define MORPH_MEDIA_FAILURE_H

#include "tool_failure.h"
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

struct model;

/* Strings are non-null and borrowed for the duration of classification. */
struct media_error {
	int status;
	const char *code;
	const char *message;
	const char *param;
};

/* Leave kind unset to use the shared HTTP fallback. */
typedef void (*media_failure_classifier)(const struct media_error *error,
					 struct tool_failure *failure);

/* Map known wire parameters to public argument names only. */
void media_failure_field(struct tool_failure *failure, const char *param,
			 const char *wire, const char *field);
bool media_error_contains(const char *text, const char *term);
void media_failure_parse(struct model *model, int status, const cJSON *error,
			 media_failure_classifier classify);
void media_failure_parse_body(struct model *model, int status, const char *body,
			      media_failure_classifier classify);

#ifdef __cplusplus
}
#endif
#endif
