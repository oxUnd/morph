#ifndef MORPH_CLI_COMPONENTS_CATALOG_H
#define MORPH_CLI_COMPONENTS_CATALOG_H

#include <nothing/tui/view.h>
#include "sapi/cli/presentation/catalog.h"

/* The retained report owns a copy of its title and rows and reflows on resize. */
struct nt_view *cli_catalog_add(struct nt_builder *builder, struct nt_view *parent,
	const char *title, const struct cli_catalog_item *items, size_t count,
	int name_width, int styled);
struct nt_view *cli_catalog_field_add(struct nt_builder *builder, struct nt_view *parent,
	const char *label, const char *value, int label_width, int styled);

#endif
