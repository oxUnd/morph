#include "sapi/cli/components/selector.h"

#include "sapi/cli/components/shortcut_hint.h"
#include "sapi/cli/presentation/panel.h"

#include "sapi/cli/application.h"
#include "sapi/cli/pages/chat.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/presentation/style.h"
#include <nb/err.h>
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/vec.h>
#include <limits.h>
#include <nothing/tui/terminal/text.h>
#include <nothing/tui/controls/list_view.h>
#include <nothing/tui/controls/tab_bar.h>
#include <nothing/tui/input.h>
#include <nothing/tui/keymap.h>
#include <nothing/tui/theme.h>
#include <nothing/tui/views/label.h>
#include <nothing/tui/views/stack_view.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLI_SELECTOR_TAB_ROWS 9

struct cli_selector {
	struct cli_selector_choice *choices;
	char *title;
	char *subtitle, *detail;
	size_t count, submitted;
	struct cli_selector_tab active;
	const struct cli_selector_tab *tabs;
	size_t tab_count, tab_index;
	void (*apply)(struct cli_application *, size_t, void *);
	void *data;
	void (*release)(void *);
};

struct cli_selector_view {
	struct nt_view base;
	struct cli_selector *selector;
	struct nt_view *heading, *subtitle_view, *detail_view, *list, *description, *hint;
	struct nt_view *tabs, *counter;
	struct nt_component_state *first;
	struct nt_text_style normal, accent;
	size_t label_width;
};

struct cli_selector_rows {
	int subtitle, detail, options, description, footer;
};

static struct cli_selector_rows cli_selector_rows(const struct cli_selector_view *view, int width)
{
	struct nt_terminal_environment env = {0};
	struct cli_selector *selector = view->selector;
	nt_application_environment(nt_view_controller_application(nt_view_controller(&view->base)),
				   &env);
	int budget = env.rows > 4 ? env.rows - 4 : 1;
	struct cli_selector_rows rows = {
		.subtitle = budget >= 7,
		.detail = selector->detail && budget >= 8,
		.description = budget >= 10,
		.footer = budget >= 4,
	};
	int available = budget - 1 - rows.subtitle - rows.detail - rows.footer;
	if (rows.description) {
		struct nt_view_size size = {0};
		if (!nt_view_measure(view->description, width, &size) && size.height > 1) {
			/* Leave space for the list and one row of separation. */
			rows.description =
				size.height < available - 4 ? size.height : available - 4;
		}

		available--;
	}

	rows.options = available - rows.description;
	if (rows.options < 0)
		rows.options = 0;

	if ((size_t)rows.options > selector->active.count)
		rows.options = (int)selector->active.count;

	if (view->tabs && rows.options > CLI_SELECTOR_TAB_ROWS)
		rows.options = CLI_SELECTOR_TAB_ROWS;

	return rows;
}

static int cli_selector_measure(struct nt_view *view, int width, struct nt_view_size *size)
{
	struct cli_selector_rows rows = cli_selector_rows((struct cli_selector_view *)view, width);
	*size = (struct nt_view_size){width, 1 + rows.subtitle + rows.detail + rows.options +
						     rows.description + (rows.description > 0) +
						     rows.footer};
	return 0;
}

static int cli_selector_place(struct nt_view *view, struct nt_view_rect *slot, int rows)
{
	slot->height = rows;
	int rc = nt_view_arrange(view, *slot);
	slot->y += rows;
	return rc;
}

static int cli_selector_layout(struct nt_view *view)
{
	struct cli_selector_view *s = (struct cli_selector_view *)view;
	struct nt_view_rect slot = nt_view_content_rect(view);
	struct cli_selector_rows rows = cli_selector_rows(s, slot.width);
	int rc = cli_selector_place(s->heading, &slot, 1);
	if (!rc)
		rc = cli_selector_place(s->subtitle_view, &slot, rows.subtitle);

	if (!rc)
		rc = cli_selector_place(s->detail_view, &slot, rows.detail);

	if (!rc)
		rc = cli_selector_place(s->list, &slot, rows.options);

	slot.y += rows.description > 0;
	if (!rc)
		rc = cli_selector_place(s->description, &slot, rows.description);

	if (!rc)
		rc = cli_selector_place(s->hint, &slot, rows.footer);

	return rc;
}

static int cli_selector_draw(struct nt_view *view, struct nt_canvas *canvas)
{
	struct cli_selector_view *selector = (struct cli_selector_view *)view;
	nt_canvas_cursor(canvas, 0, 0);
	return nt_canvas_fill_styled(canvas, &selector->normal);
}

static int cli_selector_tab_row(struct cli_selector_view *view, struct nt_canvas *canvas,
				size_t item, int selected)
{
	const struct cli_selector *s = view->selector;
	const char *label = s->choices[s->active.first + item].label;
	const struct nt_text_style *style = selected ? &view->accent : &view->normal;
	int current = s->active.current == (int)item;
	int rc = nt_canvas_fill_styled(canvas, &view->normal);
	if (!rc && selected)
		rc = nt_canvas_text_styled(canvas, 0, 0, ">", style);

	if (rc || canvas->width <= 2)
		return rc;

	static const char marker[] = "Current";
	const size_t reserve = sizeof(marker) - 1 + 2;
	size_t available = (size_t)canvas->width - 2;
	size_t width = available > reserve + 3 ? available - reserve : available;
	if (width > view->label_width)
		width = view->label_width;

	nb_buf clipped NB_CLEANUP(nb_buf_cleanup) = {0};
	if (nt_terminal_display_width_ansi(label) > width) {
		if (!nb_buf_reserve(&clipped, strlen(label) + 4))
			return NB_ERR_NOMEM;

		nt_terminal_copy_ellipsized_display_width(clipped.ptr, clipped.cap, label,
			width, 0);
		label = clipped.ptr;
	}

	rc = nt_canvas_text_styled(canvas, 2, 0, label, style);
	if (!rc && current && available >= width + reserve)
		rc = nt_canvas_text_styled(canvas, (int)width + 4, 0, marker, &view->accent);

	return rc;
}

static int cli_selector_row(void *data, struct nt_canvas *canvas, size_t item, size_t group,
			    int selected)
{
	struct cli_selector_view *view = data;
	struct cli_selector *s = view->selector;
	(void)group;
	if (view->tabs)
		return cli_selector_tab_row(view, canvas, item, selected);

	struct nt_text_style style = view->normal;
	if (selected && cli_output_color_enabled(cli_application_from_view(&view->base))) {
		style.foreground = (struct nt_color){NT_COLOR_INDEXED, 15};
		style.background = (struct nt_color){NT_COLOR_INDEXED, 4};
	}

	const char *label = s->choices[item].label;
	nb_buf row NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&row, "%c %zu. %s%s", selected ? '>' : ' ', item + 1, label,
			   s->active.current == (int)item ? " (current)" : ""))
		return NB_ERR_NOMEM;

	int rc = nt_canvas_fill_styled(canvas, &style);
	return rc ? rc : nt_canvas_text_styled(canvas, 0, 0, nb_buf_cstr(&row), &style);
}

static int cli_selector_description(void *data, struct nt_value *value)
{
	struct cli_selector_view *view = data;
	size_t row = nt_list_view_selected(view->list);
	if (view->first)
		row += (size_t)nt_component_state_get_int(view->first);

	if (row >= view->selector->count)
		return NB_ERR_RANGE;

	return nt_value_set_string(value, view->selector->choices[row].description);
}

static int cli_selector_position(void *data, struct nt_value *value)
{
	struct cli_selector_view *view = data;
	size_t count = nt_list_view_count(view->list);
	char position[48] = "";
	if (count > CLI_SELECTOR_TAB_ROWS)
		snprintf(position, sizeof(position), "%zu/%zu",
			nt_list_view_selected(view->list) + 1, count);

	return nt_value_set_string(value, position);
}

static int cli_selector_activate(void *data, const struct nt_view_event *event)
{
	struct cli_selector_view *view = data;
	if (event->index >= view->selector->active.count)
		return NB_ERR_RANGE;

	view->selector->submitted = view->selector->active.first + event->index;
	return cli_chat_panel_close(cli_application_from_view(&view->base), 0);
}

static int cli_selector_load(struct cli_selector_view *view)
{
	struct cli_selector *s = view->selector;
	const struct cli_selector_tab *tab = &s->active;
	int rc = nt_list_view_set_source(view->list, tab->count, NULL, NULL);
	if (!rc)
		rc = nt_list_view_select(view->list, tab->current >= 0 ? (size_t)tab->current : 0);

	if (rc || !view->tabs)
		return rc;

	view->label_width = 0;
	for (size_t i = 0; i < tab->count; i++) {
		size_t width = nt_terminal_display_width_ansi(s->choices[tab->first + i].label);
		if (view->label_width < width)
			view->label_width = width;
	}

	rc = nt_component_state_set_int(view->first, (int)tab->first);
	if (!rc)
		rc = nt_label_set_text(view->subtitle_view, tab->subtitle ? tab->subtitle : "");

	return rc;
}

static int cli_selector_changed(void *data, const struct nt_view_event *event)
{
	struct cli_selector_view *view = data;
	struct cli_selector *s = view->selector;
	if (event->index >= s->tab_count)
		return NB_ERR_RANGE;

	s->active = s->tabs[event->index];
	return cli_selector_load(view);
}

static int cli_selector_capture(struct nt_view *root, const struct nt_event *event)
{
	struct cli_selector_view *view = (struct cli_selector_view *)root;
	if (!view->tabs || event->type != NT_EVENT_KEY || event->pasting ||
	    event->action == NT_KEY_ACTION_RELEASE ||
	    (event->modifiers & ~(unsigned)(NT_MOD_CAPS_LOCK | NT_MOD_NUM_LOCK)) ||
	    (event->key != NT_KEY_LEFT && event->key != NT_KEY_RIGHT))
		return 0;

	size_t count = view->selector->tab_count;
	size_t next = nt_tab_bar_selected(view->tabs) + (event->key == NT_KEY_LEFT ? count - 1 : 1);
	int rc = nt_tab_bar_select(view->tabs, next % count);
	return rc < 0 ? rc : NT_VIEW_EVENT_STOP;
}

static int cli_selector_tabs(struct nt_builder *builder, struct cli_selector_view *view,
			     struct nt_view_options title, int styled)
{
	static const struct nt_key_binding keys[] = {
		{.key = NT_KEY_LEFT, .description = "Previous tab"},
		{.key = NT_KEY_RIGHT, .description = "Next tab"},
	};
	static const struct nt_keymap map = {keys, NT_ARRAY_SIZE(keys)};
	struct cli_selector *s = view->selector;
	nb_vec labels NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_vec_init(&labels, sizeof(const char *));
	for (size_t i = 0; i < s->tab_count; i++) {
		const char **slot = nb_vec_push(&labels);
		if (!slot)
			return NB_ERR_NOMEM;

		*slot = s->tabs[i].label;
	}

	struct nt_view *root = &view->base;
	view->heading = nt_row_add(builder, root, 4, NULL);
	nt_label_add(builder, view->heading, s->title, &title);
	view->tabs = nt_tab_bar_add(builder, view->heading, (const char *const *)labels.data,
		s->tab_count, s->tab_index, 0, &(struct nt_view_options){.width = NT_FILL,
			.style = view->normal});
	if (nt_builder_error(builder))
		return nt_builder_error(builder);

	struct nt_view_options counter = {.style = view->normal};
	if (styled) {
		counter.style.attributes = NT_STYLE_DIM;
		view->accent = nt_theme_style(nt_view_theme(root), NT_THEME_ACCENT,
			NT_VISUAL_NORMAL);
		view->accent.attributes |= NT_STYLE_BOLD;
		view->accent.background = view->normal.background;
	}

	view->counter = nt_label_add(builder, view->heading, "", &counter);
	int rc = nt_view_set_focusable(view->tabs, 0);
	if (!rc)
		rc = nt_tab_bar_set_appearance(view->tabs, 3, !styled, view->accent);

	if (!rc)
		rc = nt_view_use_state_int(root, 0, &view->first);

	if (!rc)
		rc = nt_view_set_help_label(root, s->title + strspn(s->title, " "));

	if (!rc)
		rc = nt_view_set_keymap(root, &map);

	if (!rc && !nt_view_on(view->tabs, NT_VIEW_EVENT_CHANGED, cli_selector_changed, view))
		rc = NB_ERR_NOMEM;

	return rc;
}

static struct nt_view *cli_selector_build(struct nt_builder *builder, struct nt_view *parent,
					  void *data)
{
	static const struct nt_view_class type = {.superclass = &nt_view_base_class,
						  .instance_size = sizeof(struct cli_selector_view),
						  .capture_event = cli_selector_capture,
						  .measure = cli_selector_measure,
						  .layout = cli_selector_layout,
						  .draw = cli_selector_draw};
	struct cli_selector *s = data;
	struct cli_selector_view *layout = (struct cli_selector_view *)nt_view_add(
		builder, parent, &type, &(struct nt_view_options){.margin = {.right = 1}});
	if (!layout)
		return NULL;

	layout->selector = s;
	struct nt_view *root = &layout->base;
	struct nt_view_options title = {0}, dim = {0};
	int styled = cli_output_color_enabled(cli_application_from_view(root));
	if (styled) {
		layout->normal.background =
			(struct nt_color){NT_COLOR_INDEXED, CLI_INPUT_BACKGROUND_INDEX};
		title = cli_panel_heading(NT_AUTO);
		dim = cli_panel_hint(NT_AUTO);
		title.style.background = dim.style.background = layout->normal.background;
	}

	if (s->tab_count)
		nt_builder_fail(builder, cli_selector_tabs(builder, layout, title, styled));
	else
		layout->heading = nt_label_add(builder, root, s->title, &title);

	layout->subtitle_view = nt_label_add(builder, root, s->subtitle, &dim);
	layout->detail_view = nt_label_add(builder, root, s->detail ? s->detail : "", &dim);
	layout->list = nt_list_view_add(builder, root, NULL, 0, 0, NULL);
	struct nt_view_options description = dim;
	if (s->tab_count)
		description.padding.left = 2;

	layout->description = nt_label_add(builder, root, "", &description);
	layout->hint = cli_shortcut_hint_add(builder, root, s->tab_count
		? "  ←/→ Switch   ↑/↓ Select   Enter Apply   Esc Cancel"
		: "  Up/Down Select  Enter Apply  Esc Cancel", &dim);
	if (nt_builder_error(builder))
		return NULL;

	struct nt_view *labels[] = {layout->heading, layout->subtitle_view, layout->detail_view,
				    layout->description};
	for (size_t i = s->tab_count ? 1 : 0; i < NT_ARRAY_SIZE(labels); i++)
		nt_builder_fail(builder, nt_label_set_opaque(labels[i], 1));

	int rc = cli_selector_load(layout);
	if (!rc)
		rc = nt_list_view_set_row_renderer(layout->list, cli_selector_row, layout);

	if (!rc)
		rc = nt_list_view_set_navigation(layout->list,
						 NT_LIST_VIEW_WRAP | NT_LIST_VIEW_DIGITS);

	if (!rc)
		rc = nt_view_bind_compute(layout->description, NT_PROP_TEXT,
					  cli_selector_description, layout);

	if (!rc && layout->counter)
		rc = nt_view_bind_compute(layout->counter, NT_PROP_TEXT,
			cli_selector_position, layout);

	if (!rc && !nt_view_on(layout->list, NT_VIEW_EVENT_ACTIVATE, cli_selector_activate, layout))
		rc = NB_ERR_NOMEM;

	nt_builder_fail(builder, rc);
	return layout->list;
}

static void cli_selector_cleanup(struct cli_selector **owner)
{
	struct cli_selector *s = *owner;
	if (!s)
		return;

	for (size_t index = 0; s->choices && index < s->count; index++) {
		free((char *)s->choices[index].label);
		free((char *)s->choices[index].description);
	}

	free(s->choices);
	free(s->title);
	free(s->detail);
	free(s->subtitle);
	free(s);
	*owner = NULL;
}

static void cli_selector_complete(struct cli_application *ctx, void *data, int result)
{
	struct cli_selector *s NB_CLEANUP(cli_selector_cleanup) = data;
	if (!result && s->submitted < s->count)
		s->apply(ctx, s->submitted, s->data);

	if (s->release)
		s->release(s->data);
}

int cli_selector_show_options(struct cli_application *ctx,
	const struct cli_selector_options *options)
{
	if (!ctx || !options || !options->title || !options->choices || !options->count ||
	    options->count > INT_MAX || !options->apply || options->current >= (int)options->count)
		return NB_ERR_INVAL;

	if (options->tab_count && (!options->tabs || options->tab_index >= options->tab_count))
		return NB_ERR_INVAL;

	for (size_t i = 0; i < options->tab_count; i++) {
		const struct cli_selector_tab *tab = &options->tabs[i];
		if (!tab->label || !tab->count || tab->first >= options->count ||
		    tab->count > options->count - tab->first || tab->current >= (int)tab->count)
			return NB_ERR_INVAL;
	}

	struct cli_selector *s NB_CLEANUP(cli_selector_cleanup) = calloc(1, sizeof(*s));
	if (!s)
		return NB_ERR_NOMEM;

	s->count = options->count;
	s->choices = calloc(s->count, sizeof(*s->choices));
	s->title = strdup(options->title);
	s->subtitle = strdup(options->subtitle ? options->subtitle : "");
	s->detail = options->detail ? strdup(options->detail) : NULL;
	s->tabs = options->tabs;
	s->tab_count = options->tab_count;
	s->tab_index = options->tab_index;
	s->active = s->tab_count ? s->tabs[s->tab_index]
		: (struct cli_selector_tab){.count = s->count, .current = options->current};
	s->submitted = SIZE_MAX;
	s->apply = options->apply;
	s->data = options->data;
	s->release = options->release;
	if (!s->choices || !s->title || !s->subtitle || (options->detail && !s->detail))
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < s->count; index++) {
		if (!options->choices[index].label || !options->choices[index].description)
			return NB_ERR_INVAL;

		s->choices[index].label = nt_sanitize_dup(options->choices[index].label,
			strlen(options->choices[index].label), NT_TEXT_SINGLE_LINE, NULL);
		s->choices[index].description = nt_sanitize_dup(options->choices[index].description,
			strlen(options->choices[index].description), NT_TEXT_SINGLE_LINE, NULL);
		if (!s->choices[index].label || !s->choices[index].description)
			return NB_ERR_NOMEM;
	}

	int rc = cli_chat_panel_mount(ctx, cli_selector_build, s, cli_selector_complete);
	if (!rc)
		s = NULL;

	return rc;
}

struct cli_selector_legacy {
	void (*apply)(struct cli_application *, size_t);
};

static void cli_selector_legacy_cleanup(struct cli_selector_legacy **owner)
{
	free(*owner);
	*owner = NULL;
}

static void cli_selector_legacy_apply(struct cli_application *ctx, size_t selection, void *data)
{
	struct cli_selector_legacy *legacy = data;
	legacy->apply(ctx, selection);
}

int cli_selector_show(struct cli_application *ctx, const char *title, const char *subtitle,
		      const char *detail, const struct cli_selector_choice *choices, size_t count,
		      int current, void (*apply)(struct cli_application *, size_t))
{
	if (!apply)
		return NB_ERR_INVAL;

	struct cli_selector_legacy *legacy NB_CLEANUP(cli_selector_legacy_cleanup) =
		calloc(1, sizeof(*legacy));
	if (!legacy)
		return NB_ERR_NOMEM;

	legacy->apply = apply;
	struct cli_selector_options options = {
		.title = title, .subtitle = subtitle, .detail = detail,
		.choices = choices, .count = count, .current = current,
		.apply = cli_selector_legacy_apply, .data = legacy, .release = free,
	};
	int rc = cli_selector_show_options(ctx, &options);
	if (!rc)
		legacy = NULL;

	return rc;
}
