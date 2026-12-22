#ifndef MORPH_CLI_COMPONENTS_EMPTY_STATE_H
#define MORPH_CLI_COMPONENTS_EMPTY_STATE_H

#include <nothing/tui/view.h>

/* Example buttons bubble ACTIVATE with their editable text on the target. */
struct nt_view *cli_empty_state_add(struct nt_builder *, struct nt_view *parent,
	int styled, const struct nt_view_options *options);

#endif
