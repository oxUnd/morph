#ifndef MORPH_CLI_COMPONENTS_SELECTOR_H
#define MORPH_CLI_COMPONENTS_SELECTOR_H

#include <stddef.h>

struct cli_application;
struct cli_selector_choice {
	const char *label;
	const char *description;
};

/* Optional slices of the flat choices array. Current is relative to the tab.
 * Tabs and their strings are borrowed from data until release. */
struct cli_selector_tab {
	const char *label, *subtitle;
	size_t first, count;
	int current;
};

struct cli_selector_options {
	const char *title, *subtitle, *detail;
	const struct cli_selector_choice *choices;
	size_t count;
	int current;
	const struct cli_selector_tab *tabs;
	size_t tab_count, tab_index;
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
