#ifndef MORPH_CLI_COMPONENTS_SELECTOR_H
#define MORPH_CLI_COMPONENTS_SELECTOR_H

#include <stddef.h>

struct cli_application;
struct cli_selector_choice {
	const char *label;
	const char *description;
};

struct cli_selector_options {
	const char *title, *subtitle, *detail;
	const struct cli_selector_choice *choices;
	size_t count;
	int current;
	void (*apply)(struct cli_application *, size_t, void *data);
	void *data;
	void (*release)(void *data);
};

/* Copies labels. On success owns data until completion, including cancellation. */
int cli_selector_show_options(struct cli_application *, const struct cli_selector_options *);

/* Title, choices, subtitle and detail are copied. */
int cli_selector_show(struct cli_application *, const char *title, const char *subtitle,
		      const char *detail, const struct cli_selector_choice *choices, size_t count,
		      int current, void (*apply)(struct cli_application *, size_t));

#endif
