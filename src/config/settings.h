#ifndef MORPH_CONFIG_SETTINGS_H
#define MORPH_CONFIG_SETTINGS_H

#include <nb/buf.h>
#include <nb/toml.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Append a TOML value, recursively merging tables. Other override values,
 * including arrays, replace defaults. Inputs remain borrowed. */
int config_settings_append(nb_buf *out, const nb_toml_value *defaults,
			   const nb_toml_value *overrides);
/* JSON preserves integer tokens; datetimes become ISO strings. Nonfinite
 * floats cannot be represented and return NB_ERR_UNSUPPORTED. */
int config_settings_json_append(nb_buf *out, const nb_toml_value *settings);

#ifdef __cplusplus
}
#endif

#endif
