#ifndef MORPH_MODEL_GENERATION_CONTROLS_H
#define MORPH_MODEL_GENERATION_CONTROLS_H

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

struct reference_options;
int model_generation_controls_with_options(const char *type, const char *provider,
	const char *adapter, const char *name, const struct reference_options *options, cJSON **out);

/* Public presets for recognized models; unknown models retain defaults only. */
int model_generation_controls_copy(const char *type, const char *provider,
	const char *adapter, const char *model, cJSON **out);

#ifdef __cplusplus
}
#endif
#endif
