#ifndef MORPH_MODELS_CONFIGURED_H
#define MORPH_MODELS_CONFIGURED_H

struct config_model_entry;
struct model;
struct nb_log;

#ifdef __cplusplus
extern "C" {
#endif

/* Independent client with complete connection/options; no request callbacks. */
int model_configured_create(struct nb_log *logger, const char *type,
			    const struct config_model_entry *entry, struct model **out);
void model_owner_cleanup(struct model **owner);

#ifdef __cplusplus
}
#endif
#endif
