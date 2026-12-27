#include "sapi/cli/components/composer.h"
#include <nb/err.h>
#include "sapi/cli/components/shortcut_hint.h"
#include <nothing/tui/controls/list_view.h>
#include "sapi/cli/models/composer.h"
#include "sapi/cli/presentation/style.h"
#include <nothing/tui/component_state.h>
#include <nothing/tui/controls/text_field.h>
#include <nothing/tui/views/text_view.h>
#include <errno.h>
#include <limits.h>

#define CLI_COMPOSER_PLACEHOLDER "Ask morph anything, or / for commands"

struct cli_composer {
	struct nt_view base;
	struct nt_view *editor;
	struct nt_view *marker;
	struct nt_view *candidates;
	struct nt_view *hint;
	int candidate_rows;
	struct nt_view *input;
	struct cli_composer_model *model;
	int styled;
	int command_hint;
	struct nt_component_state *frame;
};

struct cli_composer_input {
	struct nt_view base;
	struct cli_composer *composer;
};

static int cli_composer_decorate(void *data, const char *text, size_t offset,
				 struct nt_text_style *style)
{
	struct cli_composer_model *model = data;
	if (offset > INT_MAX)
		return 0;

	int start, end;
	if (cli_composer_model_image_span(model, text, (int)offset, 0, &start, &end)) {
		style->foreground = (struct nt_color){NT_COLOR_INDEXED, 153};
		style->background = (struct nt_color){NT_COLOR_INDEXED, 24};
	}

	return 0;
}

static int cli_composer_atomic_range(void *data, const char *text, size_t cursor, int backward,
				     size_t *start, size_t *end)
{
	struct cli_composer_model *model = data;
	if (cursor > INT_MAX)
		return NB_ERR_NOT_FOUND;

	int first, last;
	if (!cli_composer_model_image_span(model, text, (int)cursor, backward, &first, &last))
		return NB_ERR_NOT_FOUND;

	*start = (size_t)first;
	*end = (size_t)last;
	return 0;
}

static int cli_composer_measure(struct nt_view *view, int width, struct nt_view_size *size)
{
	struct cli_composer *composer = (struct cli_composer *)view;
	return nt_view_measure(composer->input, width, size);
}

static int cli_composer_layout(struct nt_view *view)
{
	struct cli_composer *composer = (struct cli_composer *)view;
	return nt_view_arrange(composer->input, nt_view_content_rect(view));
}

static int cli_composer_draw_padding(struct nt_view *view, enum nt_view_edge edge,
				     struct nt_canvas *canvas)
{
	struct cli_composer *composer = ((struct cli_composer_input *)view)->composer;
	if (composer->styled) {
		int rc = nt_canvas_fill_styled(canvas, &canvas->style);
		if (rc)
			return rc;
	}

	int frame = (int)nt_component_state_get_int(composer->frame);
	if (frame < 0 || frame >= 30 || (edge != NT_VIEW_EDGE_TOP && edge != NT_VIEW_EDGE_BOTTOM))
		return 0;

	int center = (int)((int64_t)frame * canvas->width / 30);
	for (int cell = 0; cell < canvas->width; cell++) {
		int distance = cell > center ? cell - center : center - cell;
		if (distance >= 8)
			continue;

		unsigned color = distance < 2	? 141u
				 : distance < 4 ? 98u
				 : distance < 6 ? 54u
						: 17u;
		struct nt_text_style style = {.background = {NT_COLOR_INDEXED, color}};
		for (int row = 0; row < canvas->height; row++) {
			int rc = nt_canvas_text_styled(canvas, cell, row, " ", &style);
			if (rc)
				return rc;
		}
	}

	return 0;
}

static int cli_composer_input_draw(struct nt_view *view, struct nt_canvas *canvas)
{
	struct cli_composer *composer = ((struct cli_composer_input *)view)->composer;
	if (!composer->styled)
		return 0;

	return nt_canvas_fill_styled(canvas, &canvas->style);
}

static int cli_composer_input_measure(struct nt_view *view, int width, struct nt_view_size *size)
{
	struct cli_composer *composer = ((struct cli_composer_input *)view)->composer;
	int rc = nt_view_measure(composer->editor, width > 2 ? width - 2 : 0, size);
	if (!rc)
		size->width += width > 2 ? 2 : width;

	if (!rc)
		size->height += composer->candidate_rows;

	return rc;
}

static int cli_composer_input_layout(struct nt_view *view)
{
	struct cli_composer *composer = ((struct cli_composer_input *)view)->composer;
	struct nt_view_rect slot = nt_view_content_rect(view);
	int marker_width = slot.width > 2 ? 2 : slot.width;
	int rows = composer->candidate_rows;
	if (rows >= slot.height)
		rows = slot.height > 0 ? slot.height - 1 : 0;

	int hint = rows > 1 && slot.width >= 36;
	int rc = nt_view_arrange(composer->candidates, (struct nt_view_rect){
		slot.x, slot.y, slot.width, rows - hint});
	if (!rc)
		rc = nt_view_arrange(composer->hint, (struct nt_view_rect){
			slot.x + marker_width, slot.y + rows - hint, slot.width - marker_width, hint});

	if (rc)
		return rc;

	slot.y += rows;
	slot.height -= rows;
	rc = nt_view_arrange(composer->marker, (struct nt_view_rect){
		.x = slot.x, .y = slot.y, .width = marker_width, .height = 1});
	if (rc)
		return rc;

	slot.x += marker_width;
	slot.width -= marker_width;
	return nt_view_arrange(composer->editor, slot);
}

static const struct nt_view_class cli_composer_input_class = {
	.superclass = &nt_view_base_class,
	.instance_size = sizeof(struct cli_composer_input),
	.kind = "cli_composer_input",
	.measure = cli_composer_input_measure,
	.layout = cli_composer_input_layout,
	.draw = cli_composer_input_draw,
	.draw_padding = cli_composer_draw_padding,
};

static const struct nt_view_class cli_composer_class = {
	.superclass = &nt_view_base_class,
	.instance_size = sizeof(struct cli_composer),
	.kind = "cli_composer",
	.measure = cli_composer_measure,
	.layout = cli_composer_layout,
};

struct nt_view *cli_composer_candidates_borrow(struct nt_view *view)
{
	return view ? ((struct cli_composer *)view)->candidates : NULL;
}

int cli_composer_fit(struct nt_view *view, int width, int height, int preceding_separator)
{
	if (!view || view->type != &cli_composer_class || width < 0 || height < 0)
		return NB_ERR_INVAL;

	struct cli_composer *composer = (struct cli_composer *)view;
	struct nt_view_size editor;
	int rc = nt_view_measure(composer->editor, width > 2 ? width - 2 : 0, &editor);
	if (rc)
		return rc;

	int required = editor.height;
	int spacing = height > required ? height - required : 0;
	size_t count = nt_list_view_count(composer->candidates);
	int rows = count > 6 ? 6 : (int)count;
	if (rows && width >= 36)
		rows++;

	int available = spacing > 2 ? spacing - 2 : spacing;
	if (rows > available)
		rows = available;

	if (rows != composer->candidate_rows) {
		composer->candidate_rows = rows;
		nt_view_invalidate(composer->input, 1);
	}

	spacing -= rows;
	rc = nt_view_set_margin(
		view, (struct nt_view_insets){.top = spacing >= 3 && !preceding_separator ? 1 : 0});
	if (!rc)
		rc = nt_view_set_padding(composer->input,
					 (struct nt_view_insets){.top = spacing >= 2 ? 1 : 0,
								 .bottom = spacing >= 1 ? 1 : 0});

	return rc;
}

int cli_composer_update(struct nt_view *view, int64_t now_ms)
{
	if (!view || view->type != &cli_composer_class)
		return NB_ERR_INVAL;

	if (!nt_view_is_owner_thread(view))
		return NB_ERR_NOT_PERMITTED;

	struct cli_composer *composer = (struct cli_composer *)view;
	int frame = cli_composer_model_animation_frame(composer->model, now_ms);
	if (!composer->styled || frame >= 30)
		frame = -1;

	if (frame == nt_component_state_get_int(composer->frame))
		return 0;

	int rc = nt_component_state_set_int(composer->frame, frame);
	if (!rc)
		nt_view_invalidate(view, 0);

	return rc;
}

struct nt_view *cli_composer_add_borrow(struct nt_builder *builder, struct nt_view *parent,
					struct cli_composer_model *model, int styled,
					struct nt_view **editor_borrow)
{
	if (!model || !editor_borrow) {
		nt_builder_fail(builder, NB_ERR_INVAL);
		return NULL;
	}

	*editor_borrow = NULL;
	struct nt_view_options options = {.padding = {.top = 1, .bottom = 1}};
	if (styled)
		options.style.background =
			(struct nt_color){NT_COLOR_INDEXED, CLI_INPUT_BACKGROUND_INDEX};

	struct cli_composer *composer =
		(struct cli_composer *)nt_view_add(builder, parent, &cli_composer_class,
				&(struct nt_view_options){.margin = {.top = 1}});
	if (!composer)
		return NULL;

	composer->model = model;
	composer->styled = styled;
	struct nt_view *view = &composer->base;
	nt_builder_fail(builder, nt_view_use_state_int(view, -1, &composer->frame));
	composer->input = nt_view_add(builder, view, &cli_composer_input_class, &options);
	if (!composer->input)
		return NULL;

	((struct cli_composer_input *)composer->input)->composer = composer;

	composer->candidates = nt_list_view_add(builder, composer->input, NULL, 0, 0,
		&(struct nt_view_options){.style = options.style});
	composer->hint = cli_shortcut_hint_add(builder, composer->input,
		"Up/Down  Tab/Enter pick  Esc close",
		&(struct nt_view_options){.style = options.style});
	if (!composer->candidates || !composer->hint)
		return NULL;

	nt_builder_fail(builder, nt_view_set_focusable(composer->candidates, 0));
	composer->marker = nt_text_view_add(builder, composer->input, styled ? "› " : "> ",
		&(struct nt_view_options){.width = 2});

	if (composer->marker) {
		nt_builder_fail(builder, nt_text_view_set_fill_lines(composer->marker, 1));
		nt_builder_fail(builder, nt_view_set_focusable(composer->marker, 0));
		nt_builder_fail(builder, nt_view_set_selectable(composer->marker, 0));
	}

	const struct nt_view_options editor_options = {.max_height = 6};
	struct nt_view *editor = nt_text_field_add(
		builder, composer->input, &(struct nt_text_field_options){.limit = 1024u * 1024u,
			.placeholder = CLI_COMPOSER_PLACEHOLDER},
		&editor_options);
	composer->editor = editor;
	composer->command_hint = 1;
	if (editor) {
		nt_builder_fail(builder, nt_text_field_set_multiline(editor, 1));
		if (styled)
			nt_builder_fail(builder, nt_text_field_set_decoration(
							 editor, cli_composer_decorate, model));

		nt_builder_fail(builder, nt_text_field_set_atomic_range_resolver(
						 editor, cli_composer_atomic_range, model));
	}

	*editor_borrow = editor;
	return view;
}

int cli_composer_set_command_hint(struct nt_view *view, int visible)
{
	if (!view || view->type != &cli_composer_class)
		return NB_ERR_INVAL;

	struct cli_composer *composer = (struct cli_composer *)view;
	if (composer->command_hint == visible)
		return 0;

	int rc = nt_text_field_set_placeholder(composer->editor,
		visible ? CLI_COMPOSER_PLACEHOLDER : "Ask morph anything...");
	if (!rc)
		composer->command_hint = visible;

	return rc;
}

int cli_composer_set_marker(struct nt_view *view, const char *text, struct nt_text_style style)
{
	if (!view || view->type != &cli_composer_class)
		return NB_ERR_INVAL;

	struct cli_composer *composer = (struct cli_composer *)view;
	int rc = nt_text_view_set_text(composer->marker, text);
	if (!rc)
		rc = nt_view_set_style(composer->marker, style);

	return rc;
}
