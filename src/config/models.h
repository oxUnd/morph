#ifndef MORPH_CONFIG_MODELS_H
#define MORPH_CONFIG_MODELS_H

#include "config/config.h"
#include <nb/toml.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cJSON cJSON;

enum config_model_kind {
	CONFIG_MODEL_TEXT,
	CONFIG_MODEL_IMAGE,
	CONFIG_MODEL_VIDEO,
	CONFIG_MODEL_AUDIO,
	CONFIG_MODEL_KIND_COUNT
};

int config_model_type_supported(const char *type);
int config_model_type_index(const char *type);
const char *config_model_type_name(size_t index);
int config_model_key_valid(const char *key);
const struct config_model_entry *config_model_default(const struct config *config,
						     const char *type);
void config_model_entry_defaults(const char *type, struct config_model_entry *out);
int config_reference_options(const nb_toml_value *table, const char *type,
			     struct reference_options *out);
int config_model_entry_load(const nb_toml_value *table, struct config_model_entry *out);
int config_model_entry_override(const nb_toml_value *table, struct config_model_entry *out);
int config_model_options_load(const nb_toml_value *models, struct config_models *out);
/* Empty key resolves the original default. Alias lookup is exact and type-scoped. */
int config_model_resolve(const struct config *config, const char *type, const char *key,
			 struct config_model_entry *out);
/* Receives an owned array of keys only; no connection or credential fields. */
int config_model_keys_copy(const struct config *config, const char *type, cJSON **out);

#ifdef __cplusplus
}
#endif
#endif
