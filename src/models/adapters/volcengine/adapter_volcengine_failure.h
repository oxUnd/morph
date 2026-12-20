#ifndef MORPH_MODELS_ADAPTER_VOLCENGINE_FAILURE_H
#define MORPH_MODELS_ADAPTER_VOLCENGINE_FAILURE_H

#include "models/media_failure.h"

#ifdef __cplusplus
extern "C" {
#endif

void volcengine_classify_failure(const struct media_error *error, struct tool_failure *failure);
void volcengine_failure(struct model *model, int status, const cJSON *error);
void volcengine_failure_body(struct model *model, int status, const char *body);

#ifdef __cplusplus
}
#endif
#endif
