#ifndef MORPH_CLI_PRESENTATION_CATALOG_H
#define MORPH_CLI_PRESENTATION_CATALOG_H

#include "sapi/cli/presentation/command_output.h"

struct cli_catalog_item {
	enum cli_output_status status;
	const char *name;
	const char *metadata;
	const char *description;
};

/* Lists keep full names and compact descriptions. Fields preserve full values. */
int cli_catalog_render(nb_buf *out, const char *title, const struct cli_catalog_item *items,
		       size_t count, int name_width, int columns, int styled);
int cli_catalog_text(nb_buf *out, const char *text, const char *prefix,
		     const char *continuation, const char *style, int columns);
int cli_catalog_field(nb_buf *out, const char *label, const char *value,
		      int label_width, int columns, int styled);
int cli_catalog_write(struct cli_application *ctx, const char *title,
		      const struct cli_catalog_item *items, size_t count, int name_width);
int cli_catalog_field_write(struct cli_application *ctx, const char *label, const char *value,
	int label_width, int columns);

#endif
