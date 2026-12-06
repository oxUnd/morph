#ifndef MORPH_CLI_COMPONENTS_MCP_REPORT_H
#define MORPH_CLI_COMPONENTS_MCP_REPORT_H

#include <nothing/tui/view.h>
#include "sapi/cli/presentation/mcp_tree.h"

/* Controller-owned components copy the report snapshot and reflow on resize. */
struct nt_view *cli_mcp_report_servers_add_borrow(struct nt_builder *, struct nt_view *parent,
						const struct runtime_mcp_status *, size_t count,
						int styled, int details);
struct nt_view *cli_mcp_report_items_add_borrow(struct nt_builder *, struct nt_view *parent,
					      const char *kind, const char *server,
					      const struct cli_mcp_tree_item *, size_t count,
					      int styled);

#endif
