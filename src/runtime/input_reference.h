#ifndef MORPH_INPUT_REFERENCE_H
#define MORPH_INPUT_REFERENCE_H

#include <limits.h>

#ifdef __cplusplus
extern "C" {
#endif

enum input_reference_kind {
	INPUT_REFERENCE_FILE,
	INPUT_REFERENCE_CANVAS
};

/* Frontends share URI identity; resource owners perform authorization and
 * resolution. A parsed reference never grants filesystem or execution access. */
struct input_reference {
	enum input_reference_kind kind;
	char root[16];
	char path[PATH_MAX];
	char session[201];
	char item[201];
	char template_id[201];
	char version[201];
};

int input_reference_parse(const char *uri, const char *session, struct input_reference *out);

#ifdef __cplusplus
}
#endif

#endif
