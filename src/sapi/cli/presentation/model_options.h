#ifndef MORPH_CLI_PRESENTATION_MODEL_OPTIONS_H
#define MORPH_CLI_PRESENTATION_MODEL_OPTIONS_H
#include <nb/buf.h>
struct cJSON;
int cli_model_option_label(const struct cJSON *entries, const struct cJSON *entry, nb_buf *out);
int cli_model_option_summary(const struct cJSON *entry, nb_buf *out);
int cli_model_option_description(const struct cJSON *entry, nb_buf *out);
#endif
