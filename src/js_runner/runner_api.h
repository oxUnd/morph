#ifndef RUNNER_API_H
#define RUNNER_API_H

#include "quickjs.h"
#include <nb/time.h>

#define RUNNER_DEFAULT_MAX_CAPTURE (1024u * 1024u)

struct runner_state {
	int64_t deadline_ns;
	size_t max_capture_bytes;
	JSClassID sharp_class_id;
	JSClassID canvas_class_id;
	JSClassID image_data_class_id;
	JSClassID wasm_module_class_id;
	JSClassID wasm_instance_class_id;
};

size_t runner_capture_limit(JSContext *ctx);
/* Resolves against the work/output root; OS sandbox enforces access.
 * Caller releases the independent path with free(). */
char *runner_resolve_path_copy(JSContext *ctx, const char *path, int write);

int runner_thumbnail(const char *edge);
int js_media_init(void);
void js_media_shutdown(void);
void install_media_api(JSContext *ctx);

#endif
