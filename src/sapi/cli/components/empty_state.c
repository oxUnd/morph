#include "sapi/cli/components/empty_state.h"

#include <nb/err.h>
#include <nothing/tui/controls/button.h>
#include <nothing/tui/theme.h>
#include <nothing/tui/views/label.h>
#include <nothing/tui/views/stack_view.h>

static struct nt_view *cli_empty_state_button(struct nt_builder *builder, struct nt_view *row,
	const char *text, const struct nt_view_options *options)
{
	struct nt_view *button = nt_button_add(builder, row, text, 0, options);
	if (button)
		nt_builder_fail(builder, nt_view_set_focusable(button, 0));

	return button;
}

static int cli_empty_state_marker_click(void *data, const struct nt_view_event *event)
{
	if (!event->input || event->input->mouse.button != NT_MOUSE_LEFT)
		return 0;

	return nt_button_activate(data);
}

struct nt_view *cli_empty_state_add(struct nt_builder *builder, struct nt_view *parent,
	int styled, const struct nt_view_options *options)
{
	static const char *const examples[] = {
		"How does this project start up?",
		"Review my changes for bugs.",
		"Run the tests and fix any failures.",
	};

	struct nt_view *view = nt_column_add(builder, parent, 0, options);
	if (!view)
		return NULL;

	struct nt_text_style muted = styled
		? nt_theme_style(nt_view_theme(view), NT_THEME_MUTED, NT_VISUAL_NORMAL)
		: (struct nt_text_style){0};
	nt_label_add(builder, view, "Try asking",
		&(struct nt_view_options){.margin = {.bottom = 1},
			.style = {.attributes = NT_STYLE_BOLD}});

	for (size_t i = 0; i < sizeof(examples) / sizeof(examples[0]); i++) {
		struct nt_view *row = nt_row_add(builder, view, 0, NULL);
		struct nt_view *marker = nt_label_add(builder, row, "·",
			&(struct nt_view_options){.style = muted});
		struct nt_view *button = cli_empty_state_button(builder, row, examples[i], NULL);
		if (!marker || !button)
			return NULL;

		nt_builder_fail(builder, nt_view_set_selectable(marker, 0));
		if (!nt_view_on(marker, NT_VIEW_EVENT_CLICK, cli_empty_state_marker_click, button))
			nt_builder_fail(builder, NB_ERR_NOMEM);
	}

	return view;
}
