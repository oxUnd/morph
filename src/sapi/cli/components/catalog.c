#include "sapi/cli/components/catalog.h"
#include "sapi/cli/components/report.h"
#include "sapi/cli/presentation/catalog.h"
#include "sapi/cli/presentation/style.h"
#include <nb/vec.h>
#include <stdlib.h>
#include <string.h>

struct cli_catalog {
	struct cli_report report;
	nb_vec items;
	char *title;
	int name_width;
	int fields;
};

static int cli_catalog_format(struct cli_report *report, nb_buf *out, int width)
{
	struct cli_catalog *catalog = (struct cli_catalog *)report;
	if (catalog->fields) {
		const struct cli_catalog_item *item = nb_vec_at(&catalog->items, 0);
		return cli_catalog_field(out, item->name, item->description, catalog->name_width,
			width > 0 ? width : 1, report->styled);
	}

	return cli_catalog_render(out, catalog->title, (const void *)catalog->items.data,
		catalog->items.len, catalog->name_width, width > 0 ? width : 1, report->styled);
}

static void cli_catalog_destroy(struct nt_view *view)
{
	struct cli_catalog *catalog = (struct cli_catalog *)view;
	for (size_t index = 0; index < catalog->items.len; index++) {
		struct cli_catalog_item *item = nb_vec_at(&catalog->items, index);
		free((char *)item->name);
		free((char *)item->metadata);
		free((char *)item->description);
	}

	nb_vec_destroy(&catalog->items);
	free(catalog->title);
}

static const struct nt_view_class cli_catalog_class = {
	.superclass = &cli_report_class,
	.instance_size = sizeof(struct cli_catalog),
	.kind = "cli_catalog",
	.deinit = cli_catalog_destroy,
};

struct nt_view *cli_catalog_add(struct nt_builder *builder, struct nt_view *parent,
	const char *title, const struct cli_catalog_item *items, size_t count,
	int name_width, int styled)
{
	if ((!items && count) || name_width < 1) {
		nt_builder_fail(builder, NB_ERR_INVAL);
		return NULL;
	}

	const struct nt_view_options options = {
		.width = NT_FILL,
		.padding = {.right = (int)CLI_CONTENT_RIGHT_PADDING},
	};
	struct cli_catalog *catalog = (struct cli_catalog *)cli_report_add(builder, parent,
		&cli_catalog_class, &options, styled, cli_catalog_format);
	if (!catalog)
		return NULL;

	catalog->name_width = name_width;
	catalog->title = strdup(title ? title : "");
	nb_vec_init(&catalog->items, sizeof(*items));
	int rc = catalog->title ? NB_OK : NB_ERR_NOMEM;
	for (size_t index = 0; !rc && index < count; index++) {
		struct cli_catalog_item *copy = nb_vec_push(&catalog->items);
		if (!copy) {
			rc = NB_ERR_NOMEM;
			break;
		}

		*copy = (struct cli_catalog_item){.status = items[index].status};
		copy->name = strdup(items[index].name ? items[index].name : "");
		copy->metadata = strdup(items[index].metadata ? items[index].metadata : "");
		copy->description = strdup(items[index].description ? items[index].description : "");
		if (!copy->name || !copy->metadata || !copy->description)
			rc = NB_ERR_NOMEM;
	}

	nt_builder_fail(builder, rc);
	return &catalog->report.base;
}

struct nt_view *cli_catalog_field_add(struct nt_builder *builder, struct nt_view *parent,
	const char *label, const char *value, int label_width, int styled)
{
	const struct cli_catalog_item item = {.name = label, .description = value};
	struct nt_view *view = cli_catalog_add(builder, parent, NULL, &item, 1, label_width, styled);
	if (view && !nt_builder_error(builder))
		((struct cli_catalog *)view)->fields = 1;

	return view;
}
