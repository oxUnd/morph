#ifndef MORPH_CONFIG_CONCURRENCY_H
#define MORPH_CONFIG_CONCURRENCY_H

#include "config/config.h"
#include <nb/toml.h>

/* The same parser validates and populates the value-copy configuration. */
int config_concurrency_read(const nb_toml_value *table, struct config_concurrency *out,
			    struct config_validation_error *error);

#endif
