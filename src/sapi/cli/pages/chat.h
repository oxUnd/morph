#ifndef MORPH_CLI_PAGES_CHAT_H
#define MORPH_CLI_PAGES_CHAT_H

#include <nothing/tui/application.h>
#include "sapi/cli/services/command_job.h"

struct cli_application;
struct cli_transcript_tool;
struct morph_event;
struct cli_feed_block;
struct runtime_mcp_status;
struct cli_mcp_tree_item;
struct cli_catalog_item;
struct nt_view;
struct nt_builder;
struct cli_chat_session_state;

struct nt_application_options cli_chat_options(void);
int cli_chat_present(struct cli_application *);
int cli_chat_active(const struct cli_application *);
int cli_chat_output(struct cli_application *, const char *text);
int cli_chat_media(struct cli_application *, const char *type, const char *path);
int cli_chat_catalog(struct cli_application *, const char *title,
	const struct cli_catalog_item *, size_t count, int name_width);
int cli_chat_field(struct cli_application *, const char *label, const char *value, int label_width);
int cli_chat_mcp_servers(struct cli_application *, const struct runtime_mcp_status *, size_t count);
int cli_chat_mcp_info(struct cli_application *, const struct runtime_mcp_status *);
int cli_chat_mcp_items(struct cli_application *, const char *kind, const char *server,
	const struct cli_mcp_tree_item *, size_t count);
int cli_chat_command_input(struct cli_application *, const char *text);
/* Starts the current command group's worker from the UI owner. */
int cli_chat_command_start(struct cli_application *, const char *input);
/* On success the worker owns data, or release runs if a queued start is cancelled.
 * A panel selection can hand off after its query worker has finished. */
int cli_chat_command_start_fn(struct cli_application *, const char *input,
	cli_command_job_fn fn, void *data, void (*release)(void *));
void cli_chat_command_end(struct cli_application *);
int cli_chat_agent_messages(struct cli_application *, const char *text, int waited);
int cli_chat_message(struct cli_application *, int kind, const char *text);
int cli_chat_user_input(struct cli_application *, const char *text, int new_turn);
int cli_chat_react_event(struct cli_application *, const struct morph_event *);
int cli_chat_tool_group(struct cli_application *, const char *id);
int cli_chat_tool_changed(struct cli_application *, const struct cli_transcript_tool *);
int cli_chat_block(struct cli_application *, const struct cli_feed_block *);
void cli_chat_activity(struct cli_application *, const char *text);
void cli_chat_turn_begin(struct cli_application *);
void cli_chat_turn_end(struct cli_application *, int result);
int cli_chat_reset(struct cli_application *);
int cli_chat_yield_input(struct cli_application *);
int cli_chat_panel_active(const struct cli_application *);
typedef struct nt_view *(*cli_chat_panel_build_fn)(struct nt_builder *, struct nt_view *, void *);
typedef void (*cli_chat_panel_complete_fn)(struct cli_application *, void *, int);
/* Successful mounting transfers data to complete, called once after the panel's native views
 * and active listeners retire. */
int cli_chat_panel_mount(struct cli_application *, cli_chat_panel_build_fn, void *data,
			 cli_chat_panel_complete_fn complete);
int cli_chat_panel_close(struct cli_application *, int result);
void cli_chat_panel_set_refresh(struct cli_application *,
				int (*refresh)(void *, const struct nt_event *));
enum cli_chat_interaction {
	CLI_CHAT_INTERACTION_NONE,
	CLI_CHAT_INTERACTION_CONFIRMATION,
	CLI_CHAT_INTERACTION_APPROVAL,
	CLI_CHAT_INTERACTION_QUESTION,
};
void cli_chat_panel_set_interaction(struct cli_application *, enum cli_chat_interaction);
int cli_chat_overlay_mount(struct cli_application *, cli_chat_panel_build_fn, void *data,
	cli_chat_panel_complete_fn complete);
int cli_chat_overlay_close(struct cli_application *);
void cli_chat_overlay_set_refresh(struct cli_application *,
	int (*refresh)(void *, const struct nt_event *));
void cli_chat_transcript_reset(struct cli_application *);
int cli_chat_files_show(struct cli_application *, const char *url);
int cli_chat_files_event(struct cli_application *, const struct morph_event *);
int cli_chat_session_save(struct cli_application *, struct cli_chat_session_state **out);
int cli_chat_session_restore(struct cli_application *, struct cli_chat_session_state **state);
int cli_chat_session_empty(struct cli_application *);
int cli_chat_session_refresh(struct cli_application *);
int cli_chat_session_command_copy(struct cli_application *, char **out);
void cli_chat_session_state_destroy(struct cli_chat_session_state *state);

#endif
