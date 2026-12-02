#ifndef MORPH_CLI_ADAPTERS_SYSTEM_OPEN_H
#define MORPH_CLI_ADAPTERS_SYSTEM_OPEN_H

#include <nb/cancel.h>

/* Opens path with the platform's default application. POSIX launches stay in
 * their own session so they outlive the terminal; failure to hand the request
 * to the launcher is reported. cancel may be NULL. */
int cli_system_open_path(const char *path, const struct nb_cancel *cancel);

#endif
