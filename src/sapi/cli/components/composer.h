#ifndef MORPH_CLI_COMPONENTS_COMPOSER_H
#define MORPH_CLI_COMPONENTS_COMPOSER_H

#include <nothing/tui/view.h>
#include <stdint.h>

struct cli_composer_model;

/* Both returned views are borrowed for their controller's lifetime. */
struct nt_view *cli_composer_add_borrow(struct nt_builder *, struct nt_view *parent,
					struct cli_composer_model *, int styled,
					struct nt_view **editor_borrow);
struct nt_view *cli_composer_candidates_borrow(struct nt_view *);
int cli_composer_set_marker(struct nt_view *, const char *, struct nt_text_style);
int cli_composer_set_command_hint(struct nt_view *, int visible);
int cli_composer_update(struct nt_view *, int64_t now_ms);
/* Preserve editable rows before shrinking the component's own spacing.
 * A preceding history separator replaces this component's leading margin. */
int cli_composer_fit(struct nt_view *, int width, int height, int preceding_separator);

#endif
