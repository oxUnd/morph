#include "sapi/cli/presentation/catalog.h"
#include "sapi/cli/application.h"
#include "sapi/cli/presentation/command_output.h"
#include "sapi/cli/pages/chat.h"
#include "sapi/cli/presentation/list.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/presentation/style.h"
#include "sapi/cli/presentation/terminal_text.h"
#include "sapi/cli/services/event_queue.h"
#include <nb/cleanup.h>
#include <nb/utf8.h>
#include <string.h>

#define CLI_CATALOG_MIN_DETAILS_COLUMNS 24

int cli_catalog_text(nb_buf *out, const char *text, const char *prefix,
		     const char *continuation, const char *style, int columns)
{
	if (!out || columns < 1)
		return NB_ERR_INVAL;

	char *safe NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		text ? text : "", text ? strlen(text) : 0, MORPH_TERMINAL_TEXT_MULTILINE, NULL);
	if (!safe)
		return NB_ERR_NOMEM;

	for (char *cursor = safe; *cursor; cursor++) {
		if (*cursor == '\t')
			*cursor = ' ';
	}

	const char *cursor = safe;
	int first = 1;
	do {
		const char *padding = first ? prefix : continuation;
		int available = columns - (int)cli_terminal_text_width(padding);
		if (available < 1)
			return nb_buf_append_cstr(out, "…\n") ? NB_OK : NB_ERR_NOMEM;

		const char *end = cli_terminal_text_advance(cursor, (size_t)available);
		const char *newline = strchr(cursor, '\n');
		if (newline && newline < end)
			end = newline;

		if (*end && *end != '\n') {
			const char *space = NULL;
			for (const char *candidate = cursor; candidate < end; candidate++) {
				if (*candidate == ' ')
					space = candidate;
			}

			if (space && space > cursor)
				end = space + 1;
		}

		if (!nb_buf_append_cstr(out, padding) || !nb_buf_append_cstr(out, style))
			return NB_ERR_NOMEM;

		if (end == cursor && *cursor && *cursor != '\n') {
			if (!nb_buf_append_cstr(out, "…"))
				return NB_ERR_NOMEM;

			end = nb_utf8_advance(cursor, 1);
		} else if (!nb_buf_append(out, cursor, (size_t)(end - cursor))) {
			return NB_ERR_NOMEM;
		}

		if ((*style && !nb_buf_append_cstr(out, ANSI_RESET)) ||
		    !nb_buf_append_char(out, '\n'))
			return NB_ERR_NOMEM;

		cursor = *end == '\n' ? end + 1 : end;
		first = 0;
	} while (*cursor);

	return NB_OK;
}

static int cli_catalog_compact(nb_buf *out, const char *text, int width, const char *style)
{
	char *safe NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		text ? text : "", text ? strlen(text) : 0, MORPH_TERMINAL_TEXT_SINGLE_LINE, NULL);
	if (!safe)
		return NB_ERR_NOMEM;

	nb_buf clipped NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_reserve(&clipped, strlen(safe) + 4))
		return NB_ERR_NOMEM;

	morph_terminal_copy_ellipsized_display_width(clipped.ptr, clipped.cap, safe,
		(size_t)(width > 0 ? width : 1), 0);
	if (!nb_buf_append_cstr(out, style) || !nb_buf_append_cstr(out, clipped.ptr) ||
	    (*style && !nb_buf_append_cstr(out, ANSI_RESET)))
		return NB_ERR_NOMEM;

	return NB_OK;
}

static int cli_catalog_row(nb_buf *out, const struct cli_catalog_item *item, int name_width,
			  int columns, int styled)
{
	char *name NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		item->name ? item->name : "", item->name ? strlen(item->name) : 0,
		MORPH_TERMINAL_TEXT_SINGLE_LINE, NULL);
	if (!name)
		return NB_ERR_NOMEM;

	const char *marker = cli_command_output_status_marker_for(item->status, styled);
	int prefix_width = *marker ? 2 : 0;
	const char *metadata = item->metadata ? item->metadata : "";
	const char *description = item->description ? item->description : "";
	size_t width = nb_utf8_width_cstr(name);
	int inline_row = columns - prefix_width - name_width - 2 >= CLI_CATALOG_MIN_DETAILS_COLUMNS &&
		width <= (size_t)name_width;
	nb_buf prefix NB_CLEANUP(nb_buf_cleanup) = {0};
	if (*marker && !nb_buf_printf(&prefix, "%s ", marker))
		return NB_ERR_NOMEM;

	if (inline_row) {
		if (!nb_buf_printf(out, "%s%s%s%s%*s", nb_buf_cstr(&prefix),
			styled ? ANSI_BOLD : "", name, styled ? ANSI_RESET : "",
			name_width - (int)width, ""))
			return NB_ERR_NOMEM;

		nb_buf details NB_CLEANUP(nb_buf_cleanup) = {0};
		if (*metadata && !nb_buf_append_cstr(&details, metadata))
			return NB_ERR_NOMEM;

		if (*metadata && *description && !nb_buf_append_cstr(&details, " · "))
			return NB_ERR_NOMEM;

		if (!nb_buf_append_cstr(&details, description) || !nb_buf_append_cstr(out, "  "))
			return NB_ERR_NOMEM;

		int rc = cli_catalog_compact(out, nb_buf_cstr(&details),
			columns - prefix_width - name_width - 2, styled ? ANSI_DIM : "");
		return rc ? rc : (nb_buf_append_char(out, '\n') ? NB_OK : NB_ERR_NOMEM);
	}

	int rc = cli_catalog_text(out, name, nb_buf_cstr(&prefix), *marker ? "  " : "",
		styled ? ANSI_BOLD : "", columns);
	if (rc || (!*metadata && !*description))
		return rc;

	nb_buf details NB_CLEANUP(nb_buf_cleanup) = {0};
	int indent = columns > 2 ? 2 : 0;
	if ((*metadata && !nb_buf_append_cstr(&details, metadata)) ||
	    (*metadata && *description && !nb_buf_append_cstr(&details, " · ")) ||
	    !nb_buf_append_cstr(&details, description) ||
	    (indent && !nb_buf_append_cstr(out, "  ")))
		return NB_ERR_NOMEM;

	rc = cli_catalog_compact(out, nb_buf_cstr(&details), columns - indent,
		styled ? ANSI_DIM : "");
	return rc ? rc : (nb_buf_append_char(out, '\n') ? NB_OK : NB_ERR_NOMEM);
}

int cli_catalog_render(nb_buf *out, const char *title, const struct cli_catalog_item *items,
		       size_t count, int name_width, int columns, int styled)
{
	if (!out || (!items && count) || name_width < 1 || columns < 1)
		return NB_ERR_INVAL;

	/* Reserve the marker, column gap and a useful description. */
	int maximum_name_width = columns - 4 - CLI_CATALOG_MIN_DETAILS_COLUMNS;
	for (size_t index = 0; maximum_name_width > name_width && index < count; index++) {
		const char *name = items[index].name ? items[index].name : "";
		char *safe NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
			name, strlen(name), MORPH_TERMINAL_TEXT_SINGLE_LINE, NULL);
		if (!safe)
			return NB_ERR_NOMEM;

		size_t width = nb_utf8_width_cstr(safe);
		if (width > (size_t)name_width && width <= (size_t)maximum_name_width)
			name_width = (int)width;
	}

	int rc = NB_OK;
	if (title && *title)
		rc = cli_catalog_text(out, title, "", "", styled ? ANSI_BOLD : "", columns);

	if (!rc && !count)
		rc = cli_catalog_text(out, "(none)", "", "", styled ? ANSI_DIM : "", columns);

	for (size_t index = 0; !rc && index < count; index++)
		rc = cli_catalog_row(out, &items[index], name_width, columns, styled);

	return rc;
}

int cli_catalog_field(nb_buf *out, const char *label, const char *value,
		      int label_width, int columns, int styled)
{
	if (!out || columns < 1 || label_width < 1)
		return NB_ERR_INVAL;

	char *safe NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		label ? label : "", label ? strlen(label) : 0,
		MORPH_TERMINAL_TEXT_SINGLE_LINE, NULL);
	if (!safe)
		return NB_ERR_NOMEM;

	size_t width = nb_utf8_width_cstr(safe);
	nb_buf prefix NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = NB_OK;
	if (width > (size_t)label_width || columns - label_width < 24) {
		rc = cli_catalog_text(out, safe, "", "", styled ? ANSI_DIM : "", columns);
		if (!rc && !nb_buf_append_cstr(&prefix, columns > 2 ? "  " : ""))
			rc = NB_ERR_NOMEM;
	} else if (!nb_buf_printf(&prefix, "%s%s%s%*s  ", styled ? ANSI_DIM : "", safe,
		styled ? ANSI_RESET : "", label_width - (int)width, "")) {
		rc = NB_ERR_NOMEM;
	}

	nb_buf continuation NB_CLEANUP(nb_buf_cleanup) = {0};
	for (size_t index = 0; !rc && index < cli_terminal_text_width(nb_buf_cstr(&prefix)); index++) {
		if (!nb_buf_append_char(&continuation, ' '))
			rc = NB_ERR_NOMEM;
	}

	return rc ? rc : cli_catalog_text(out, value, nb_buf_cstr(&prefix),
		nb_buf_cstr(&continuation), "", columns);
}

struct cli_catalog_delivery {
	const char *title;
	const struct cli_catalog_item *items;
	size_t count;
	int name_width;
};

static int cli_catalog_deliver(struct cli_application *ctx, void *opaque)
{
	const struct cli_catalog_delivery *delivery = opaque;
	return cli_chat_catalog(ctx, delivery->title, delivery->items, delivery->count,
		delivery->name_width);
}

int cli_catalog_write(struct cli_application *ctx, const char *title,
		      const struct cli_catalog_item *items, size_t count, int name_width)
{
	if (cli_chat_active(ctx)) {
		struct cli_catalog_delivery delivery = {title, items, count, name_width};
		return cli_event_queue_call_owner(ctx, cli_catalog_deliver, &delivery);
	}

	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_catalog_render(&output, title, items, count, name_width, cli_list_columns(),
		cli_output_color_enabled(ctx));
	if (!rc && cli_output_fputs(ctx, nb_buf_cstr(&output), stdout) == EOF)
		rc = NB_ERR_IO;

	return rc;
}

struct cli_catalog_field_delivery {
	const char *label, *value;
	int label_width;
};

static int cli_catalog_field_deliver(struct cli_application *ctx, void *opaque)
{
	const struct cli_catalog_field_delivery *delivery = opaque;
	return cli_chat_field(ctx, delivery->label, delivery->value, delivery->label_width);
}

int cli_catalog_field_write(struct cli_application *ctx, const char *label, const char *value,
	int label_width, int columns)
{
	if (cli_chat_active(ctx)) {
		struct cli_catalog_field_delivery delivery = {label, value, label_width};
		return cli_event_queue_call_owner(ctx, cli_catalog_field_deliver, &delivery);
	}

	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_catalog_field(&output, label, value, label_width, columns,
		cli_output_color_enabled(ctx));
	if (!rc && cli_output_fputs(ctx, nb_buf_cstr(&output), stdout) == EOF)
		rc = NB_ERR_IO;

	return rc;
}
