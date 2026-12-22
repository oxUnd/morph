#ifndef MORPH_CLI_COMPONENTS_STATUS_BAR_H
#define MORPH_CLI_COMPONENTS_STATUS_BAR_H

#include <nothing/tui/view.h>

enum cli_status_bar_action {
	CLI_STATUS_BAR_MCP,
	CLI_STATUS_BAR_TIPS,
	CLI_STATUS_BAR_SHORTCUTS,
};

struct nt_view *cli_status_bar_add(struct nt_builder *, struct nt_view *parent, int styled);
int cli_status_bar_fit(struct nt_view *, int columns, int *content_columns);
int cli_status_bar_set_text(struct nt_view *, const char *text, const char *session);
struct nt_view *cli_status_bar_tips_add(struct nt_builder *, struct nt_view *parent, int styled);

#endif
