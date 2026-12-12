#ifndef MORPH_RUNTIME_MODEL_H
#define MORPH_RUNTIME_MODEL_H

#ifdef __cplusplus
extern "C" {
#endif

struct runtime;
struct runtime_context;
struct config;
struct cJSON;
/* Public option metadata only; credentials and endpoints are never included. */
int runtime_model_catalog_copy(const struct config *config, struct cJSON **out);
/* Ultra controls proactive collaboration without changing provider parameters. */
int runtime_model_get_ultra(struct runtime *runtime, int *ultra);
/* Saves the selection before publishing it; requires an idle runtime. */
int runtime_model_set_ultra(struct runtime *runtime, int ultra);
/* Execution owner only; complete type-scoped selection. Empty key restores default. */
int runtime_model_select_key(struct runtime *runtime, const char *type, const char *key);
int runtime_model_restore_keys(struct runtime *runtime);
int runtime_model_restore_context(struct runtime_context *context);

#ifdef __cplusplus
}
#endif
#endif
