#include "sapi/cli/pages/chat.h"
#include "sapi/cli/presentation/command_output.h"


#include "config/config.h"
#include "credits.h"
#include "runtime/runtime.h"
#include "sapi/cli/adapters/clipboard/clipboard.h"
#include "sapi/cli/adapters/input/cancel.h"
#include "sapi/cli/adapters/input/focus.h"
#include "sapi/cli/application.h"
#include "sapi/cli/application_internal.h"
#include "sapi/cli/commands/media.h"
#include "sapi/cli/commands/registry.h"
#include "sapi/cli/components/banner.h"
#include "sapi/cli/components/catalog.h"
#include "sapi/cli/components/empty_state.h"
#include "sapi/cli/components/disclosure.h"
#include "sapi/cli/components/command.h"
#include "sapi/cli/components/composer.h"
#include "sapi/cli/components/activity.h"
#include "sapi/cli/components/chat_dock.h"
#include "sapi/cli/components/turn_question.h"
#include "sapi/cli/components/status_bar.h"
#include "sapi/cli/components/workspace_sidebar.h"
#include "sapi/cli/components/mcp_report.h"
#include "sapi/cli/pages/mcp_status.h"
#include "sapi/cli/components/media.h"
#include "sapi/cli/components/message.h"
#include "sapi/cli/components/notice.h"
#include "sapi/cli/components/plan.h"
#include "sapi/cli/components/recap.h"
#include "sapi/cli/components/report.h"
#include "sapi/cli/components/rich_document.h"
#include "sapi/cli/components/tool_call.h"
#include "sapi/cli/models/composer.h"
#include "sapi/cli/models/files.h"
#include "sapi/cli/models/jobs.h"
#include "sapi/cli/models/transcript.h"
#include "sapi/cli/pages/resume.h"
#include "sapi/cli/pages/subagents.h"
#include "sapi/cli/pages/model.h"
#include "sapi/cli/pages/turn_details.h"
#include "sapi/cli/presentation/agents.h"
#include "sapi/cli/presentation/agent_tools.h"
#include "sapi/cli/presentation/composer_footer.h"
#include "sapi/cli/presentation/feed.h"
#include "sapi/cli/presentation/feed_block.h"
#include "sapi/cli/presentation/jobs.h"
#include "sapi/cli/presentation/messages.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/presentation/panel.h"
#include "sapi/cli/presentation/presenter.h"
#include "sapi/cli/presentation/presenter_state.h"
#include "sapi/cli/presentation/style.h"
#include "sapi/cli/presentation/shortcuts.h"
#include "sapi/cli/presentation/work_status.h"
#include "sapi/cli/presentation/activity.h"
#include "sapi/cli/services/command_job.h"
#include "sapi/cli/services/composer.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/services/recap.h"
#include "sapi/cli/services/session_restore.h"
#include "sapi/cli/services/sessions.h"
#include "sapi/cli/services/permissions.h"
#include "sapi/cli/services/transcript.h"
#include "sapi/cli/services/turn.h"
#include "terminal/text.h"

#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/utf8.h>
#include <nb/map.h>
#include <nb/str.h>
#include <nb/time.h>
#include <nothing/tui/animation.h>
#include <nothing/tui/choice_prompt.h>
#include <nothing/tui/controls/button.h>
#include <nothing/tui/controls/list_view.h>
#include <nothing/tui/controls/text_field.h>
#include <nothing/tui/key_help.h>
#include <nothing/tui/keymap.h>
#include <nothing/tui/shortcut.h>
#include <nothing/tui/terminal.h>
#include <nothing/tui/view_controller.h>
#include <nothing/tui/views/label.h>
#include <nothing/tui/views/scroll_view.h>
#include <nothing/tui/views/stack_view.h>
#include <nothing/tui/views/split_view.h>
#include <nothing/tui/views/text_view.h>
#include <nothing/tui/window.h>

#include <time.h>
#include <unistd.h>

#define CLI_CHAT_BOTTOM_LABEL "↓ Back to bottom · Esc"
#define CLI_CHAT_FILES_ANIMATION_CHANNEL 1u
#define CLI_CHAT_FILES_ANIMATION_MS 180

struct cli_chat_panel {
	struct nt_stack_view base;
	struct nt_view *focus;
	void *data;
	cli_chat_panel_complete_fn complete;
	int (*refresh)(void *, const struct nt_event *);
	int result, closed;
	enum cli_chat_interaction interaction;
};

struct cli_chat_overlay {
	struct nt_view base;
	struct nt_view *content;
	void *data;
	cli_chat_panel_complete_fn complete;
	int (*refresh)(void *, const struct nt_event *);
};

struct cli_chat_retry {
	int active, waiting, attempt, limit, persistent;
	int64_t deadline;
};

struct cli_chat_page {
	struct nt_view_controller base;
	struct cli_chat_retry retry;
	struct nt_component_state *has_messages;
	struct nt_builder *builder;
	struct nt_view *workspace, *primary, *files_view;
	struct cli_files_model files;
	char files_workdir[PATH_MAX];
	int64_t files_session;
	int files_open, files_focus;
	struct nt_component_state *modal;
	struct nt_view *scroll, *feed, *composer, *editor, *status, *footer;
	struct nt_view *bottom_button, *dock, *activity, *input_slot, *question;
	struct nt_view *panel_host, *output_container, *overlay_host;
	struct cli_chat_panel *panel;
	struct cli_chat_overlay *overlay;
	int overlay_height, tips_open;
	struct nt_view *stream_view, *output_view, *queue, *jobs, *agents;
	struct nt_view *last_assistant, *command_group, *command_tail, *pending_agent_wait;
	char *command_input;
	char *followup_input;
	cli_command_job_fn followup_fn;
	void *followup_data;
	void (*followup_release)(void *);
	int command_running, cancelling, active_agents, mcp_connecting, other_sessions;
	int activity_turn_active;
	size_t queue_total;
	char *last_assistant_text;
	char *footer_text;
	char *activity_text;
	nb_buf stream, output, agent_summary;
	int64_t queue_revision;
	uint64_t jobs_revision, agents_revision;
	int activity_columns, activity_styled, status_ultra;
	int64_t next_jobs_update, next_status_update, working_animation_ms;
	nb_map *tools;
	nb_vec history, questions;
	char *draft;
	size_t history_index;
	const char *completion;
	size_t completion_prefix;
	size_t skill_start;
	struct nt_view *skill_list;
	nb_vec skill_matches;
	size_t skill_width;
	char skill_row[SKILL_NAME_MAX * 2 + SKILL_DESC_MAX + 16];
	int stream_kind, ready, columns, agents_waiting;
	int64_t turn_started;
};

struct cli_chat_session_state {
	struct cli_chat_retry retry;
	struct nt_component_state *has_messages;
	struct nt_view *scroll, *feed, *stream_view, *output_view, *output_container;
	struct nt_view *last_assistant, *command_group, *command_tail, *pending_agent_wait;
	char *last_assistant_text;
	char *input;
	size_t cursor;
	nb_buf stream, output;
	nb_vec questions;
	nb_map *tools;
	int stream_kind, agents_waiting;
	int64_t turn_started;
	struct cli_files_model files;
	char files_workdir[PATH_MAX];
	int64_t files_session;
};

static int cli_chat_page_footer(struct cli_chat_page *page, int columns);
static int cli_chat_update_activity(struct cli_chat_page *, int, int64_t);

static int cli_chat_fill_composer(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	const char *text = nt_view_value_text(event->target);
	if (!text)
		return NB_ERR_INVAL;

	int rc = nt_text_field_set_text(page->editor, text);
	if (!rc)
		rc = nt_view_focus(page->editor);

	if (!rc && page->tips_open)
		rc = cli_chat_overlay_close(cli_application_from_controller(&page->base));

	return rc < 0 ? rc : NT_VIEW_EVENT_STOP;
}

static int cli_chat_empty_hidden(void *data, struct nt_value *value)
{
	return nt_value_set_bool(value, nt_component_state_get_bool(data));
}

static struct nt_view *cli_chat_feed_add(struct cli_chat_page *page)
{
	return nt_column_add(page->builder, page->scroll, 0,
		&(struct nt_view_options){.width = NT_FILL, .min_height = NT_PERCENT(100)});
}

static int cli_chat_add_empty(struct cli_chat_page *page)
{
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	struct nt_view *view = cli_empty_state_add(page->builder, page->feed,
		cli_output_color_enabled(ctx),
		&(struct nt_view_options){.width = NT_FILL, .max_width = 76,
			.margin = {.top = 1},
			.padding = {.left = 2}});
	if (!view)
		return nt_builder_error(page->builder);

	if (!nt_view_on(view, NT_VIEW_EVENT_ACTIVATE, cli_chat_fill_composer, page))
		return NB_ERR_NOMEM;

	/* Keep spare rows between startup help and the first command, above the dock. */
	struct nt_view *gap = nt_view_add(page->builder, page->feed, &nt_view_base_class,
		&(struct nt_view_options){.height = NT_CELLS(0), .grow = 1,
			.margin = {.bottom = 1}});
	if (!gap)
		return nt_builder_error(page->builder);

	int rc = nt_view_use_state_bool(view, false, &page->has_messages);
	if (!rc)
		rc = nt_view_bind_compute(view, NT_PROP_HIDDEN,
			cli_chat_empty_hidden, page->has_messages);

	if (!rc)
		rc = nt_view_bind_compute(gap, NT_PROP_HIDDEN,
			cli_chat_empty_hidden, page->has_messages);

	return rc;
}

static int64_t cli_chat_now(void)
{
	int64_t now = nb_time_monotonic_ns();

	return now > 0 ? now / 1000000 : 0;
}

static void cli_chat_files_session(struct cli_chat_page *page)
{
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	int64_t session = 0;
	(void)runtime_session_current_id(ctx->runtime, &session);
	if (page->files_session == session)
		return;

	cli_files_cleanup(&page->files);
	cli_files_init(&page->files);
	page->files_session = session;
	struct session current = {0};
	const char *workdir = !runtime_session_current(ctx->runtime, &current) && current.workdir[0]
		? current.workdir : ctx->workdir;
	(void)nb_str_copy_to(nb_str_from_cstr(workdir), page->files_workdir,
		sizeof(page->files_workdir));
	if (page->files_view)
		cli_workspace_sidebar_reset(page->files_view);
}

static int cli_chat_files_markdown(struct cli_application *ctx, const char *text)
{
	cli_chat_files_session(ctx->chat);
	return cli_files_markdown(&ctx->chat->files, ctx->chat->files_workdir, text);
}

static int cli_chat_files_animate_ratio(struct nt_view *view, double value, void *data)
{
	(void)data;
	return nt_split_view_set_ratio(view, (int)(value + 0.5));
}

static int cli_chat_files_reveal(struct cli_chat_page *page)
{
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	struct nt_terminal_environment environment = {0};
	(void)nt_application_environment(&ctx->base, &environment);
	if (cli_application_native_console(ctx) || environment.columns < 100 ||
	    !cli_output_color_enabled(ctx))
		return NB_OK;

	int ratio = nt_split_view_ratio(page->workspace);
	if (ratio == 99)
		return NB_OK;

	int rc = nt_split_view_set_ratio(page->workspace, 99);
	if (!rc)
		rc = nt_view_animate(page->workspace, CLI_CHAT_FILES_ANIMATION_CHANNEL,
			&(struct nt_animation_options){.from = 99, .to = ratio,
				.duration_ms = CLI_CHAT_FILES_ANIMATION_MS,
				.easing = NT_EASE_OUT, .update = cli_chat_files_animate_ratio});

	if (rc)
		(void)nt_split_view_set_ratio(page->workspace, ratio);

	return rc;
}

static int cli_chat_files_pointer(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	if (!event->input || event->input->mouse.action != NT_MOUSE_PRESS ||
	    event->input->mouse.button != NT_MOUSE_LEFT ||
	    !nt_view_animation_running(page->workspace, CLI_CHAT_FILES_ANIMATION_CHANNEL))
		return 0;

	const struct nt_view_class *methods = nt_view_class_methods(page->workspace);
	if (methods->pointer_shape(page->workspace, event->input->mouse.x,
		event->input->mouse.y) != NT_POINTER_DEFAULT)
		return nt_view_cancel_animation(page->workspace,
			CLI_CHAT_FILES_ANIMATION_CHANNEL, 0);

	return 0;
}

static int cli_chat_files_close(struct cli_chat_page *page)
{
	int rc = nt_view_cancel_animation(page->workspace, CLI_CHAT_FILES_ANIMATION_CHANNEL, 1);
	if (rc)
		return rc;

	page->files_open = page->files_focus = 0;
	rc = nt_view_set_keymap(page->workspace, NULL);
	if (!rc)
		rc = nt_view_set_hidden(page->files_view, 1);

	if (!rc)
		rc = nt_view_set_hidden(page->primary, 0);

	return rc ? rc : nt_view_focus(page->editor);
}

static int cli_chat_files_action(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	if (event->target != page->files_view)
		return 0;

	if (event->type == NT_VIEW_EVENT_CANCEL) {
		int rc = cli_chat_files_close(page);
		return rc ? rc : NT_VIEW_EVENT_HANDLED;
	}

	if (event->type == NT_VIEW_EVENT_OPEN) {
		if (event->index == SIZE_MAX) {
			int rc = cli_chat_files_show(cli_application_from_controller(&page->base),
				event->text);
			return rc ? rc : NT_VIEW_EVENT_HANDLED;
		}

		const struct cli_files_entry *entry = nb_vec_at(&page->files.entries, event->index);
		int line = entry ? entry->line : 0;
		int rc = event->text ? cli_workspace_sidebar_open(page->files_view, event->text, line) : 0;
		if (!rc)
			rc = cli_workspace_sidebar_focus(page->files_view);

		return rc ? rc : NT_VIEW_EVENT_HANDLED;
	}

	return 0;
}

static int cli_chat_files_link(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	if (!event->text || strcmp(nt_view_kind(event->target), "cli_rich_document"))
		return 0;

	struct cli_application *ctx = cli_application_from_controller(&page->base);
	nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_files_resolve(page->files_workdir, event->text, &path, NULL);
	if (rc)
		return 0;

	rc = cli_chat_files_show(ctx, event->text);
	return rc ? rc : NT_VIEW_EVENT_HANDLED;
}

int cli_chat_files_show(struct cli_application *ctx, const char *url)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_UNSUPPORTED;

	struct cli_chat_page *page = ctx->chat;
	cli_chat_files_session(page);
	int opening = !page->files_open;
	page->files_open = page->files_focus = 1;
	static const struct nt_key_binding bindings[] = {
		{.key = 'o', .modifiers = NT_MOD_CTRL,
		 .description = "Switch focus between chat and files"},
	};
	static const struct nt_keymap map = {bindings, NT_ARRAY_SIZE(bindings)};
	int rc = nt_view_set_keymap(page->workspace, &map);
	if (!rc)
		rc = cli_workspace_sidebar_sync(page->files_view);

	if (!rc)
		rc = nt_view_set_hidden(page->files_view, 0);

	if (!rc && url) {
		nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
		int line = 0;
		rc = cli_files_resolve(page->files_workdir, url, &path, &line);
		if (!rc)
			rc = cli_files_add(&page->files, page->files_workdir,
				url, CLI_FILES_REFERENCED);

		if (!rc)
			rc = cli_workspace_sidebar_open(page->files_view, nb_buf_cstr(&path), line);
	}

	if (!rc)
		rc = cli_workspace_sidebar_sync(page->files_view);

	if (!rc)
		rc = url ? cli_workspace_sidebar_focus(page->files_view)
			: cli_workspace_sidebar_list(page->files_view);

	if (!rc && opening)
		rc = cli_chat_files_reveal(page);

	return rc;
}

int cli_chat_files_event(struct cli_application *ctx, const struct morph_event *event)
{
	if (!cli_chat_active(ctx) || !event->name || strcmp(event->name, "output.created"))
		return NB_OK;

	const char *path = cJSON_GetStringValue(
		cJSON_GetObjectItemCaseSensitive(event->data, "path"));
	const cJSON *session = cJSON_GetObjectItemCaseSensitive(event->data, "session_id");
	cli_chat_files_session(ctx->chat);
	if (!path || (cJSON_IsNumber(session) &&
		(int64_t)session->valuedouble != ctx->chat->files_session))
		return NB_OK;

	return cli_files_add(&ctx->chat->files, ctx->chat->files_workdir,
		path, CLI_FILES_GENERATED);
}

int cli_chat_active(const struct cli_application *ctx)
{
	return ctx && ctx->chat && ctx->chat->ready;
}

int cli_chat_yield_input(struct cli_application *ctx)
{
	return cli_chat_active(ctx) ? nt_text_field_reset_input(ctx->chat->editor) : 0;
}

int cli_chat_panel_active(const struct cli_application *ctx)
{
	return cli_chat_active(ctx) && ctx->chat->panel && ctx->chat->panel->complete;
}

static int cli_chat_switch_input(struct cli_chat_page *page, struct nt_view *focus)
{
	page->next_status_update = 0;
	int rc = nt_component_state_set_bool(page->modal, page->panel);
	if (!rc)
		rc = nt_view_flush_state(nt_view_controller_root_view(&page->base));

	return rc || !focus ? rc : nt_view_focus(focus);
}

static int cli_chat_sync_bottom_button(struct cli_chat_page *page)
{
	const struct nt_scroll_state *scroll = nt_scroll_view_state(page->scroll);
	int hidden = !scroll->viewport || scroll->offset == nt_scroll_max(scroll) || page->panel;
	return nt_view_set_hidden(page->bottom_button, hidden);
}

static int cli_chat_sync_turn_question(struct cli_chat_page *page)
{
	return page->scroll ? cli_turn_question_sync(page->question,
		(struct nt_view *const *)page->questions.data, page->questions.len, page->scroll) : 0;
}

static int cli_chat_feed_scrolled(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	if (event->target != page->scroll)
		return 0;

	int rc = cli_chat_sync_bottom_button(page);
	return rc ? rc : cli_chat_sync_turn_question(page);
}

static int cli_chat_bottom_activate(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	(void)event;
	int rc = nt_scroll_view_handle_key(page->scroll, NT_KEY_END);
	if (rc < 0)
		return rc;

	rc = nt_view_focus(page->editor);
	return rc ? rc : NT_VIEW_EVENT_HANDLED;
}

static int cli_chat_bottom_pointer(void *data, const struct nt_view_event *event)
{
	(void)data;
	/* Let the button receive the synthesized click while the editor keeps focus. */
	return event->input->mouse.button == NT_MOUSE_LEFT;
}

static void cli_chat_panel_deinit(struct nt_view *view)
{
	struct cli_chat_panel *panel = (struct cli_chat_panel *)view;
	if (!panel->complete)
		return;

	struct cli_application *ctx = cli_application_from_view(view);
	panel->complete(ctx, panel->data, panel->closed ? panel->result : NB_ERR_CANCELLED);
	if (panel->closed)
		cli_application_panel_finished(ctx, panel->result);
}

int cli_chat_panel_mount(struct cli_application *ctx, cli_chat_panel_build_fn build, void *data,
			 cli_chat_panel_complete_fn complete)
{
	if (!cli_chat_active(ctx) || !build || !complete)
		return NB_ERR_INVAL;

	if (!ctx->running)
		return NB_ERR_CANCELLED;

	struct cli_chat_page *page = ctx->chat;
	int overlay_rc = cli_chat_overlay_close(ctx);
	if (overlay_rc < 0)
		return overlay_rc;

	if (nt_view_child_count(page->panel_host))
		return NB_ERR_BUSY;

	static const struct nt_view_class type = {
		.superclass = &nt_stack_view_class,
		.instance_size = sizeof(struct cli_chat_panel),
		.deinit = cli_chat_panel_deinit,
		.kind = "cli_chat_panel",
	};
	struct nt_view *container = nt_view_add(page->builder, page->panel_host, &type, NULL);
	if (!container)
		return nt_builder_error(page->builder);

	struct cli_chat_panel *panel = (struct cli_chat_panel *)container;
	panel->focus = build(page->builder, container, data);
	int rc = nt_builder_error(page->builder);
	if (!rc && !panel->focus)
		rc = NB_ERR_NOMEM;
	if (!rc && !ctx->turn_active && page->command_running)
		rc = cli_activity_set_header(page->activity, "");

	if (!rc) {
		page->panel = panel;
		rc = cli_chat_switch_input(page, panel->focus);
	}

	if (rc) {
		page->panel = NULL;
		(void)nt_view_clear_children(page->panel_host);
		(void)cli_chat_switch_input(page, page->editor);
		return rc;
	}

	panel->data = data;
	panel->complete = complete;
	page->next_status_update = 0;

	return 0;
}

void cli_chat_panel_set_refresh(struct cli_application *ctx,
				int (*refresh)(void *, const struct nt_event *))
{
	if (cli_chat_panel_active(ctx))
		ctx->chat->panel->refresh = refresh;
}

void cli_chat_panel_set_interaction(struct cli_application *ctx, enum cli_chat_interaction interaction)
{
	if (cli_chat_panel_active(ctx)) {
		ctx->chat->panel->interaction = interaction;
		ctx->chat->next_status_update = 0;
	}
}

int cli_chat_panel_close(struct cli_application *ctx, int result)
{
	if (!cli_chat_panel_active(ctx))
		return 0;

	struct cli_chat_page *page = ctx->chat;
	struct cli_chat_panel *panel = page->panel;
	page->panel = NULL;
	int rc = cli_chat_switch_input(page, page->editor);
	panel->closed = 1;
	panel->result = result ? result : rc;
	int clear_rc = nt_view_clear_children(page->panel_host);
	cli_event_queue_notify(ctx);
	if (rc || clear_rc)
		return rc ? rc : clear_rc;

	return 1;
}

static void cli_chat_overlay_deinit(struct nt_view *view)
{
	struct cli_chat_overlay *overlay = (struct cli_chat_overlay *)view;
	if (overlay->complete)
		overlay->complete(cli_application_from_view(view), overlay->data, 0);
}

int cli_chat_overlay_mount(struct cli_application *ctx, cli_chat_panel_build_fn build,
	void *data, cli_chat_panel_complete_fn complete)
{
	if (!cli_chat_active(ctx) || !build || !complete)
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	if (page->overlay || page->panel || !ctx->running)
		return NB_ERR_BUSY;

	static const struct nt_view_class type = {
		.superclass = &nt_view_base_class,
		.instance_size = sizeof(struct cli_chat_overlay),
		.deinit = cli_chat_overlay_deinit,
		.kind = "cli_chat_overlay",
	};
	struct nt_view *container = nt_view_add(page->builder, page->overlay_host, &type,
		&(struct nt_view_options){.width = NT_FILL, .height = NT_FILL});
	if (!container)
		return nt_builder_error(page->builder);

	struct cli_chat_overlay *overlay = (struct cli_chat_overlay *)container;
	overlay->content = build(page->builder, container, data);
	int rc = nt_builder_error(page->builder);
	if (!rc && !overlay->content)
		rc = NB_ERR_NOMEM;

	if (!rc)
		rc = nt_view_set_hidden(page->overlay_host, 0);

	if (rc) {
		(void)nt_view_clear_children(page->overlay_host);
		return rc;
	}

	overlay->data = data;
	overlay->complete = complete;
	page->overlay = overlay;
	return 0;
}

int cli_chat_overlay_close(struct cli_application *ctx)
{
	if (!cli_chat_active(ctx) || !ctx->chat->overlay)
		return 0;

	struct cli_chat_page *page = ctx->chat;
	page->overlay = NULL;
	int rc = nt_view_set_hidden(page->overlay_host, 1);
	int clear_rc = nt_view_clear_children(page->overlay_host);
	return rc ? rc : clear_rc ? clear_rc : 1;
}

void cli_chat_overlay_set_refresh(struct cli_application *ctx,
	int (*refresh)(void *, const struct nt_event *))
{
	if (cli_chat_active(ctx) && ctx->chat->overlay)
		ctx->chat->overlay->refresh = refresh;
}

int cli_chat_reset(struct cli_application *ctx)
{
	if (!cli_chat_active(ctx))
		return 0;

	struct cli_chat_page *page = ctx->chat;
	page->stream_view = NULL;
	page->output_view = NULL;
	page->output_container = NULL;
	page->stream_kind = 0;
	page->last_assistant = NULL;
	page->command_group = NULL;
	page->command_tail = NULL;
	free(page->last_assistant_text);
	page->last_assistant_text = NULL;
	nb_buf_clear(&page->stream);
	nb_buf_clear(&page->output);
	nb_map_clear(page->tools);
	page->has_messages = NULL;
	page->retry = (struct cli_chat_retry){0};
	page->pending_agent_wait = NULL;
	nb_vec_clear(&page->questions);
	int rc = nt_view_clear_children(page->feed);
	if (!rc)
		rc = cli_chat_add_empty(page);

	if (!rc)
		rc = nt_scroll_view_follow(page->scroll, 1);

	if (!rc)
		rc = cli_chat_sync_turn_question(page);

	return rc;
}

void cli_chat_session_state_destroy(struct cli_chat_session_state *state)
{
	if (!state)
		return;

	nb_map_free(state->tools);
	nb_buf_cleanup(&state->stream);
	nb_buf_cleanup(&state->output);
	nb_vec_cleanup(&state->questions);
	cli_files_cleanup(&state->files);
	free(state->input);
	free(state->last_assistant_text);
	free(state);
}

int cli_chat_session_save(struct cli_application *ctx, struct cli_chat_session_state **out)
{
	if (!out || *out)
		return NB_ERR_INVAL;

	if (!cli_chat_active(ctx))
		return 0;

	struct cli_chat_page *page = ctx->chat;
	struct cli_chat_session_state *state = calloc(1, sizeof(*state));
	if (!state)
		return NB_ERR_NOMEM;

	cli_files_init(&state->files);
	nb_vec_init(&state->questions, sizeof(struct nt_view *));
	state->input = strdup(nt_text_field_text(page->editor));
	if (!state->input) {
		cli_chat_session_state_destroy(state);
		return NB_ERR_NOMEM;
	}

	int rc = nt_view_set_hidden(page->scroll, 1);
	if (rc) {
		cli_chat_session_state_destroy(state);
		return rc;
	}

	state->retry = page->retry;
	page->retry = (struct cli_chat_retry){0};
	state->cursor = nt_text_field_cursor(page->editor);
	page->completion = NULL;
	state->scroll = page->scroll;
	state->feed = page->feed;
	state->has_messages = page->has_messages;
	page->has_messages = NULL;
	state->stream_view = page->stream_view;
	state->output_view = page->output_view;
	state->output_container = page->output_container;
	state->last_assistant = page->last_assistant;
	state->command_group = NULL;
	state->command_tail = page->command_tail;
	state->pending_agent_wait = page->pending_agent_wait;
	page->pending_agent_wait = NULL;
	state->last_assistant_text = page->last_assistant_text;
	page->last_assistant_text = NULL;
	state->tools = page->tools;
	page->tools = NULL;
	nb_buf_move(&state->stream, &page->stream);
	nb_buf_move(&state->output, &page->output);
	nb_vec_move(&state->questions, &page->questions);
	state->stream_kind = page->stream_kind;
	state->agents_waiting = page->agents_waiting;
	state->turn_started = page->turn_started;
	cli_files_move(&state->files, &page->files);
	state->files_session = page->files_session;
	memcpy(state->files_workdir, page->files_workdir, sizeof(state->files_workdir));
	page->files_session = 0;
	cli_workspace_sidebar_reset(page->files_view);
	page->scroll = NULL;
	page->feed = NULL;
	page->stream_view = NULL;
	page->output_view = NULL;
	page->output_container = NULL;
	page->last_assistant = NULL;
	page->command_group = NULL;
	page->command_tail = NULL;
	page->stream_kind = 0;
	page->agents_waiting = 0;
	page->turn_started = 0;
	*out = state;
	return 0;
}

static void cli_chat_session_invalidate(struct cli_chat_page *page)
{
	free(page->footer_text);
	page->footer_text = NULL;
	free(page->activity_text);
	page->activity_text = NULL;
	page->next_status_update = 0;
	page->next_jobs_update = 0;
	page->jobs_revision = 0;
	page->agents_revision = 0;
	page->queue_revision = -1;
	page->queue_total = 0;
	page->cancelling = 0;
}

int cli_chat_session_restore(struct cli_application *ctx, struct cli_chat_session_state **owner)
{
	if (!cli_chat_active(ctx))
		return 0;

	if (!owner || !*owner)
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	struct cli_chat_session_state *state = *owner;
	page->retry = state->retry;
	page->scroll = state->scroll;
	page->feed = state->feed;
	page->has_messages = state->has_messages;
	page->stream_view = state->stream_view;
	page->output_view = state->output_view;
	page->output_container = state->output_container;
	page->last_assistant = state->last_assistant;
	page->command_group = state->command_group;
	page->command_tail = state->command_tail;
	page->pending_agent_wait = state->pending_agent_wait;
	page->last_assistant_text = state->last_assistant_text;
	state->last_assistant_text = NULL;
	page->tools = state->tools;
	state->tools = NULL;
	nb_buf_move(&page->stream, &state->stream);
	nb_buf_move(&page->output, &state->output);
	nb_vec_move(&page->questions, &state->questions);
	page->stream_kind = state->stream_kind;
	page->agents_waiting = state->agents_waiting;
	page->turn_started = state->turn_started;
	cli_files_move(&page->files, &state->files);
	page->files_session = state->files_session;
	memcpy(page->files_workdir, state->files_workdir, sizeof(page->files_workdir));
	cli_workspace_sidebar_reset(page->files_view);
	int rc = nt_view_set_hidden(page->scroll, 0);
	if (!rc)
		rc = nt_text_field_set_text(page->editor, state->input);

	if (!rc)
		rc = nt_text_field_set_cursor(page->editor, state->cursor);

	cli_chat_session_invalidate(page);
	cli_chat_session_state_destroy(state);
	*owner = NULL;
	return rc;
}

int cli_chat_session_empty(struct cli_application *ctx)
{
	if (!cli_chat_active(ctx))
		return 0;

	struct cli_chat_page *page = ctx->chat;
	if (page->scroll)
		return cli_chat_reset(ctx);

	page->tools = nb_map_new_with_cap(16);
	if (!page->tools)
		return NB_ERR_NOMEM;

	page->scroll = nt_scroll_view_add(page->builder, page->primary, NULL);
	if (!page->scroll)
		return nt_builder_error(page->builder);

	int rc = nt_view_set_focusable(page->scroll, 0);
	if (!rc)
		rc = nt_scroll_view_set_scrollbars(page->scroll, 0);

	if (!rc)
		rc = nt_scroll_view_follow(page->scroll, 1);

	page->feed = cli_chat_feed_add(page);
	if (!rc)
		rc = cli_chat_add_empty(page);

	if (!nt_view_on(page->scroll, NT_VIEW_EVENT_SCROLLED, cli_chat_feed_scrolled, page))
		return NB_ERR_NOMEM;

	if (!rc)
		rc = nt_text_field_set_text(page->editor, "");

	cli_chat_session_invalidate(page);
	return rc ? rc : nt_builder_error(page->builder);
}

int cli_chat_session_refresh(struct cli_application *ctx)
{
	if (!cli_chat_active(ctx))
		return 0;

	cli_chat_session_invalidate(ctx->chat);
	return cli_chat_page_footer(ctx->chat, ctx->chat->columns);
}

int cli_chat_session_command_copy(struct cli_application *ctx, char **out)
{
	if (!out)
		return NB_ERR_INVAL;

	if (*out)
		return NB_ERR_EXISTS;

	if (!cli_chat_active(ctx) || !ctx->chat->command_input)
		return 0;

	*out = strdup(ctx->chat->command_input);
	return *out ? 0 : NB_ERR_NOMEM;
}

static int cli_chat_page_error(struct cli_chat_page *page)
{
	return nt_builder_error(page->builder);
}

static void cli_chat_page_boundary(struct cli_chat_page *page)
{
	page->stream_view = NULL;
	page->output_view = NULL;
	page->output_container = NULL;
	page->stream_kind = 0;
	nb_buf_clear(&page->stream);
	nb_buf_clear(&page->output);
}

void cli_chat_transcript_reset(struct cli_application *ctx)
{
	if (!cli_chat_active(ctx))
		return;

	cli_chat_page_boundary(ctx->chat);
	nb_map_clear(ctx->chat->tools);
	ctx->chat->last_assistant = NULL;
	free(ctx->chat->last_assistant_text);
	ctx->chat->last_assistant_text = NULL;
}

int cli_chat_agent_messages(struct cli_application *ctx, const char *text, int waited)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_UNSUPPORTED;

	struct cli_chat_page *page = ctx->chat;
	cli_chat_page_boundary(page);
	if (page->has_messages) {
		int rc = nt_component_state_set_bool(page->has_messages, true);
		if (rc)
			return rc;
	}

	if (page->pending_agent_wait) {
		int rc = cli_tool_call_set_grouped(page->pending_agent_wait, 1);
		if (rc)
			return rc;

		page->pending_agent_wait = NULL;
		waited = 1;
	}

	nb_buf paths NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf preview NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf heading NB_CLEANUP(nb_buf_cleanup) = {0};
	int all_final = 0;
	int count = cli_agent_mail_preview(text, &paths, &preview, page->columns, &all_final);
	if (count < 0)
		return count;

	const char *title = waited && all_final && count ? "Finished waiting"
		: all_final && count ? "Agent reports" : "Sub-agent messages";
	if (!nb_buf_printf(&heading, "%s%s%s", title, paths.len ? " " : "", nb_buf_cstr(&paths)))
		return nb_buf_status(&heading);

	char clipped[BUFSIZ];
	int width = page->columns > 20 ? page->columns - 20 : 1;
	morph_terminal_copy_ellipsized_display_width(clipped, sizeof(clipped),
		nb_buf_cstr(&heading), (size_t)width, 0);
	cli_disclosure_add_preview(page->builder, page->feed, clipped,
		nb_buf_cstr(&preview), text ? text : "", cli_output_color_enabled(ctx));
	return cli_chat_page_error(page);
}

static int cli_chat_message_add(struct cli_application *ctx, int kind, const char *text,
	int new_turn)
{
	if (!cli_chat_active(ctx))
		return 0;

	struct cli_chat_page *page = ctx->chat;
	if (page->has_messages) {
		int rc = nt_component_state_set_bool(page->has_messages, true);
		if (rc)
			return rc;
	}

	if (kind != CLI_MESSAGE_REASONING) {
		int rc = cli_chat_files_markdown(ctx, text);
		if (rc)
			return rc;
	}

	cli_chat_page_boundary(page);
	page->last_assistant = NULL;
	struct nt_view *view = cli_message_add_borrow(
		page->builder, page->feed, (enum cli_message_kind)kind,
		text ? text : "", cli_output_color_enabled(ctx), page->files_workdir);
	if (view && kind == CLI_MESSAGE_USER) {
		if (new_turn && !nb_vec_push_copy(&page->questions, &view))
			nt_builder_fail(page->builder, NB_ERR_NOMEM);

		nt_builder_fail(page->builder,
			cli_message_set_ultra(view, ctx->composer.ultra));
		nt_builder_fail(page->builder, nt_scroll_view_follow(page->scroll, 1));
	}

	return cli_chat_page_error(page);
}

int cli_chat_message(struct cli_application *ctx, int kind, const char *text)
{
	return cli_chat_message_add(ctx, kind, text, 1);
}

int cli_chat_user_input(struct cli_application *ctx, const char *text, int new_turn)
{
	return cli_chat_message_add(ctx, CLI_MESSAGE_USER, text, new_turn);
}

struct cli_chat_media_delivery {
	const char *type;
	const char *path;
};

static int cli_chat_media_deliver(struct cli_application *ctx, void *opaque)
{
	const struct cli_chat_media_delivery *delivery = opaque;
	return cli_chat_media(ctx, delivery->type, delivery->path);
}

int cli_chat_media(struct cli_application *ctx, const char *type, const char *path)
{
	if (!cli_chat_active(ctx) || !type || !path)
		return NB_ERR_INVAL;

	if (!cli_event_queue_is_owner(ctx)) {
		struct cli_chat_media_delivery delivery = {type, path};
		return cli_event_queue_call_owner(ctx, cli_chat_media_deliver, &delivery);
	}

	struct cli_chat_page *page = ctx->chat;
	cli_chat_files_session(page);
	int rc = cli_files_add(&page->files, page->files_workdir, path, CLI_FILES_GENERATED);
	if (rc)
		return rc;

	cli_chat_page_boundary(page);
	const struct nt_view_options options = {
		.margin = {.top = page->command_group ? 0 : 1}};
	struct nt_view *parent = page->command_group
		? cli_command_results(page->builder, page->command_group) : page->feed;
	cli_media_add(page->builder, parent,
		      cli_output_color_enabled(ctx), type, path, &options);
	return cli_chat_page_error(page);
}

static struct nt_view *cli_chat_page_report_parent(struct cli_chat_page *page)
{
	cli_chat_page_boundary(page);
	if (page->command_group)
		return cli_command_results(page->builder, page->command_group);

	return nt_stack_view_add(page->builder, page->feed, NT_STACK_VIEW_VERTICAL, 0,
				 &(struct nt_view_options){.margin = {.top = 1}});
}

int cli_chat_catalog(struct cli_application *ctx, const char *title,
	const struct cli_catalog_item *items, size_t count, int name_width)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	struct nt_view *parent = cli_chat_page_report_parent(page);
	cli_catalog_add(page->builder, parent, title, items, count, name_width,
		cli_output_color_enabled(ctx));
	return cli_chat_page_error(page);
}

int cli_chat_field(struct cli_application *ctx, const char *label, const char *value, int label_width)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	if (page->output_view)
		cli_chat_page_boundary(page);

	if (!page->output_container) {
		struct nt_view *parent = cli_chat_page_report_parent(page);
		page->output_container = nt_column_add(page->builder, parent, 0,
			&(struct nt_view_options){.width = NT_FILL});
	}

	cli_catalog_field_add(page->builder, page->output_container, label, value, label_width,
		cli_output_color_enabled(ctx));
	return cli_chat_page_error(page);
}

int cli_chat_mcp_servers(struct cli_application *ctx, const struct runtime_mcp_status *servers,
	size_t count)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	struct nt_view *parent = cli_chat_page_report_parent(page);
	cli_mcp_report_servers_add_borrow(page->builder, parent, servers, count,
		cli_output_color_enabled(ctx), 0);
	return cli_chat_page_error(page);
}

int cli_chat_mcp_info(struct cli_application *ctx, const struct runtime_mcp_status *server)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	struct nt_view *parent = cli_chat_page_report_parent(page);
	cli_mcp_report_servers_add_borrow(page->builder, parent, server, 1,
		cli_output_color_enabled(ctx), 1);
	return cli_chat_page_error(page);
}

int cli_chat_mcp_items(struct cli_application *ctx, const char *kind, const char *server,
	const struct cli_mcp_tree_item *items, size_t count)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	struct nt_view *parent = cli_chat_page_report_parent(page);
	cli_mcp_report_items_add_borrow(page->builder, parent, kind, server, items, count,
		cli_output_color_enabled(ctx));
	return cli_chat_page_error(page);
}

int cli_chat_command_input(struct cli_application *ctx, const char *text)
{
	if (!cli_chat_active(ctx) || !text)
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	char *copy NB_CLEANUP(nb_charp_cleanup) = strdup(text);
	if (!copy)
		return NB_ERR_NOMEM;

	if (!ctx->turn_active)
		cli_chat_page_boundary(page);
	page->command_group = cli_command_add(page->builder, page->feed, text,
					    cli_output_color_enabled(ctx));
	page->command_tail = page->command_group;
	int rc = cli_chat_page_error(page);
	if (!rc) {
		free(page->command_input);
		page->command_input = nb_charp_steal(&copy);
	}

	return rc;
}

int cli_chat_command_start(struct cli_application *ctx, const char *input)
{
	return cli_chat_command_start_fn(ctx, input, NULL, NULL, NULL);
}

int cli_chat_command_start_fn(struct cli_application *ctx, const char *input,
	cli_command_job_fn fn, void *data, void (*release)(void *))
{
	if (!cli_chat_active(ctx) || !ctx->input_job || !input || (data && (!fn || !release)) ||
	    !cli_event_queue_is_owner(ctx))
		return NB_ERR_INVAL;

	struct cli_chat_page *page = ctx->chat;
	if (ctx->input_job->active) {
		if (!page->command_running || page->followup_input)
			return NB_ERR_BUSY;

		char *copy = strdup(input);
		if (!copy)
			return NB_ERR_NOMEM;

		page->followup_input = copy;
		page->followup_fn = fn;
		page->followup_data = data;
		page->followup_release = release;
		return NB_OK;
	}

	int rc = fn ? cli_command_job_start_fn(ctx->input_job, ctx, input, fn, data)
		: cli_command_job_start(ctx->input_job, ctx, input);
	if (!rc) {
		ctx->chat->command_running = 1;
		ctx->application_command = 0;
	}

	return rc;
}

static void cli_chat_followup_clear(struct cli_chat_page *page)
{
	free(page->followup_input);
	page->followup_input = NULL;
	if (page->followup_release)
		page->followup_release(page->followup_data);

	page->followup_data = NULL;
	page->followup_fn = NULL;
	page->followup_release = NULL;
}

void cli_chat_command_end(struct cli_application *ctx)
{
	if (!cli_chat_active(ctx))
		return;

	ctx->chat->command_group = NULL;
	free(ctx->chat->command_input);
	ctx->chat->command_input = NULL;
	if (!ctx->turn_active)
		cli_chat_page_boundary(ctx->chat);
	else {
		ctx->chat->output_view = NULL;
		ctx->chat->output_container = NULL;
		nb_buf_clear(&ctx->chat->output);
	}
}

int cli_chat_output(struct cli_application *ctx, const char *text)
{
	if (!cli_chat_active(ctx) || !text || !*text)
		return 0;

	struct cli_chat_page *page = ctx->chat;
	if (!page->output_view) {
		const struct nt_view_options options = {
			.margin = {.top = page->command_group ? 0 : 1}};
		struct nt_view *parent = page->command_group
			? cli_command_results(page->builder, page->command_group) : page->feed;
		struct nt_view *container = nt_stack_view_add(
			page->builder, parent,
			NT_STACK_VIEW_VERTICAL, 0, &options);
		page->output_container = container;
		page->output_view = cli_rich_document_add_borrow(page->builder, container);
		if (!page->output_view)
			return cli_chat_page_error(page);
	}

	int rc = (nb_buf_append_cstr(&page->output, text) ? 0 : NB_ERR_NOMEM);
	if (!rc)
		rc = cli_rich_document_set_rendered_copy(page->output_view,
							 nb_buf_cstr(&page->output),
							 cli_output_color_enabled(ctx));

	return rc == NB_ERR_AGAIN ? 0 : rc;
}

void cli_chat_activity(struct cli_application *ctx, const char *text)
{
	if (cli_chat_active(ctx)) {
		struct cli_chat_page *page = ctx->chat;
		if (text && *text && page->activity_text && !strcmp(text, page->activity_text))
			return;

		if ((!text || !*text) && !page->activity_text &&
		    (ctx->turn_active || !*nt_text_view_text(page->status)))
			return;

		page->next_status_update = 0;
		char *copy = text && *text ? strdup(text) : NULL;
		if (text && *text && !copy) {
			nt_builder_fail(page->builder, NB_ERR_NOMEM);
			return;
		}

		int rc = cli_activity_set_header(page->activity, text ? text : "");
		if (rc) {
			free(copy);
			nt_builder_fail(page->builder, rc);
			return;
		}

		free(page->activity_text);
		page->activity_text = copy;
	}
}

void cli_chat_turn_begin(struct cli_application *ctx)
{
	if (!cli_chat_active(ctx))
		return;

	cli_chat_page_boundary(ctx->chat);
	ctx->chat->agents_waiting = 0;
	ctx->chat->cancelling = 0;
	ctx->chat->retry = (struct cli_chat_retry){0};
	ctx->chat->pending_agent_wait = NULL;
	ctx->chat->turn_started = cli_chat_now();
	ctx->chat->next_status_update = 0;
	cli_chat_activity(ctx, "");
}

void cli_chat_turn_end(struct cli_application *ctx, int result)
{
	if (!cli_chat_active(ctx))
		return;

	struct cli_chat_page *page = ctx->chat;
	page->retry = (struct cli_chat_retry){0};
	page->cancelling = 0;
	page->agents_waiting = 0;
	cli_chat_page_boundary(page);
	nb_buf receipt NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_work_status_completed(&receipt, page->columns,
		cli_output_color_enabled(ctx), result, cli_chat_now() - page->turn_started,
		time(NULL));
	nt_builder_fail(page->builder, rc);
	const struct nt_view_options options = {.margin = {.top = 1, .bottom = 1},
						       .padding = {.left = 2}};
	if (!rc) {
		struct nt_view *row = cli_report_text_add(page->builder, page->feed, &options);
		if (row) {
			nt_builder_fail(
				page->builder,
				cli_messages_set_rendered_view(row, nb_buf_cstr(&receipt),
							       cli_output_color_enabled(ctx)));
		}
	}

	cli_chat_activity(ctx, "");
}

int cli_chat_tool_group(struct cli_application *ctx, const char *id)
{
	if (!cli_chat_active(ctx))
		return NB_ERR_UNSUPPORTED;

	struct nt_view *view = nb_map_get_cstr(ctx->chat->tools, id);
	return view ? cli_tool_call_set_grouped(view, 1) : NB_ERR_NOT_FOUND;
}

int cli_chat_tool_changed(struct cli_application *ctx, const struct cli_transcript_tool *tool)
{
	if (!cli_chat_active(ctx))
		return 0;

	struct cli_chat_page *page = ctx->chat;
	cli_chat_files_session(page);
	int files_rc = cli_files_tool(&page->files, page->files_workdir, tool);
	if (files_rc)
		return files_rc;

	struct nt_view *view = nb_map_get_cstr(page->tools, tool->id);
	int rc;
	if (!view) {
		cli_chat_page_boundary(page);
		page->last_assistant = NULL;
		view = cli_tool_call_add_borrow(page->builder, page->feed, tool,
						cli_output_color_enabled(ctx), ctx->tool_details);
		if (!view || cli_chat_page_error(page))
			return cli_chat_page_error(page);

		rc = nb_map_put_cstr(page->tools, tool->id, view, NULL) ? 0 : NB_ERR_NOMEM;
	} else
		rc = cli_tool_call_update(view, tool, cli_output_color_enabled(ctx),
					  ctx->tool_details);

	if (!rc && cli_agent_tools_wait_mailbox(tool))
		page->pending_agent_wait = view;

	return rc;
}

int cli_chat_block(struct cli_application *ctx, const struct cli_feed_block *block)
{
	if (!cli_chat_active(ctx) || !block)
		return 0;

	if (block->kind == CLI_FEED_BLOCK_TOOL)
		return cli_chat_tool_changed(ctx, block->content.tool);

	if (block->kind == CLI_FEED_BLOCK_REASONING)
		return cli_chat_message(ctx, CLI_MESSAGE_REASONING, block->content.reasoning);

	struct cli_chat_page *page = ctx->chat;
	cli_chat_page_boundary(page);
	if (block->kind == CLI_FEED_BLOCK_NOTICE) {
		cli_notice_add_borrow(page->builder, page->feed, block->content.notice,
				      cli_output_color_enabled(ctx));
		return cli_chat_page_error(page);
	}

	if (block->kind == CLI_FEED_BLOCK_RECAP) {
		cli_recap_add_borrow(page->builder, page->feed, block->content.recap.summary,
			block->content.recap.next, cli_output_color_enabled(ctx));
		return cli_chat_page_error(page);
	}

	if (block->kind == CLI_FEED_BLOCK_PLAN) {
		cli_plan_add_borrow(page->builder, page->feed, block->content.plan,
				    cli_output_color_enabled(ctx));
		return cli_chat_page_error(page);
	}

	if (block->kind == CLI_FEED_BLOCK_AGENT_RECEIPT) {
		nb_buf text NB_CLEANUP(nb_buf_cleanup) = {0};
		int rc = cli_agents_receipt_append(&text, block->content.agent.id,
			block->content.agent.status, page->columns, cli_output_color_enabled(ctx));
		if (!rc)
			rc = cli_chat_output(ctx, nb_buf_cstr(&text));

		cli_chat_page_boundary(page);
		return rc;
	}

	return 0;
}

static int cli_chat_page_stream(struct cli_application *ctx, int kind, const char *text, int delta)
{
	struct cli_chat_page *page = ctx->chat;
	if (page->has_messages) {
		int rc = nt_component_state_set_bool(page->has_messages, true);
		if (rc)
			return rc;
	}

	if (!page->stream_view || page->stream_kind != kind) {
		cli_chat_page_boundary(page);
		page->stream_kind = kind;
		page->stream_view = cli_message_add_borrow(page->builder, page->feed,
							   (enum cli_message_kind)kind, "",
							   cli_output_color_enabled(ctx),
							   page->files_workdir);
		if (!page->stream_view)
			return cli_chat_page_error(page);
	}

	if (!delta)
		nb_buf_clear(&page->stream);

	int rc = (nb_buf_append_cstr(&page->stream, text ? text : "") ? 0 : NB_ERR_NOMEM);
	if (!rc)
		rc = cli_message_set_text_copy(page->stream_view, nb_buf_cstr(&page->stream));

	if (!rc && kind == CLI_MESSAGE_ASSISTANT) {
		char *copy NB_CLEANUP(nb_charp_cleanup) = strdup(nb_buf_cstr(&page->stream));
		if (!copy)
			return NB_ERR_NOMEM;

		free(page->last_assistant_text);
		page->last_assistant_text = nb_charp_steal(&copy);
		page->last_assistant = page->stream_view;
	}

	return rc;
}

static int cli_chat_retry_number(const cJSON *data, const char *key, int maximum)
{
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(data, key);
	return cJSON_IsNumber(value) && value->valuedouble >= 0 && value->valuedouble <= maximum
		? (int)value->valuedouble : 0;
}

int cli_chat_react_event(struct cli_application *ctx, const struct morph_event *event)
{
	if (!cli_chat_active(ctx) || event->type != MORPH_EVENT_REACT || !event->name)
		return 0;

	struct cli_chat_page *page = ctx->chat;
	const char *name = event->name;
	const char *text =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(event->data, "text"));
	int rc = 0;
	if (!strcmp(name, "react.model.retry")) {
		const char *phase = event->phase ? event->phase : "";
		page->retry.active = strcmp(phase, "end") != 0;
		page->retry.waiting = !strcmp(phase, "waiting");
		page->retry.attempt = cli_chat_retry_number(event->data, "attempt", INT_MAX);
		page->retry.limit = cli_chat_retry_number(event->data, "limit", 10);
		page->retry.persistent = cJSON_IsTrue(
			cJSON_GetObjectItemCaseSensitive(event->data, "persistent"));
		if (page->retry.waiting)
			page->retry.deadline = cli_chat_now() +
				cli_chat_retry_number(event->data, "delay_ms", INT_MAX);

		page->next_status_update = 0;
	} else if (!strcmp(name, "react.reasoning.delta")) {
		int begin = !page->stream_view || page->stream_kind != CLI_MESSAGE_REASONING;
		rc = cli_transcript_reasoning_append(ctx, text ? text : "", text ? strlen(text) : 0,
						     begin);
		if (!rc)
			rc = cli_chat_page_stream(ctx, CLI_MESSAGE_REASONING, text, 1);
	} else if (!strcmp(name, "cli.content.snapshot")) {
		/* Client recovery replaces the preview without closing its stream. */
		rc = cli_chat_page_stream(ctx, CLI_MESSAGE_ASSISTANT, text, 0);
	} else if (!strcmp(name, "react.content.delta") || !strcmp(name, "react.thought.delta") ||
		   !strcmp(name, "react.final.delta")) {
		cli_chat_activity(ctx, "");
		rc = cli_chat_page_stream(ctx, CLI_MESSAGE_ASSISTANT, text, 1);
	} else if (!strcmp(name, "react.content.end") || !strcmp(name, "react.thought.end")) {
		rc = cli_chat_files_markdown(ctx, text);
		if (text && *text)
			rc = cli_chat_page_stream(ctx, CLI_MESSAGE_ASSISTANT, text, 0);

		cli_chat_page_boundary(page);
	} else if (!strcmp(name, "react.final")) {
		rc = cli_chat_files_markdown(ctx, text);
		if (text && *text &&
		    !(page->last_assistant && page->last_assistant_text &&
		      !strcmp(page->last_assistant_text, text)))
			rc = cli_chat_page_stream(ctx, CLI_MESSAGE_ASSISTANT, text, 0);

		ctx->presenter->final_rendered = 1;
		cli_chat_page_boundary(page);
		cli_chat_activity(ctx, "");
	} else if (!strcmp(name, "react.thinking")) {
		cli_chat_page_boundary(page);
		cli_chat_activity(ctx, "");
	} else if (!strcmp(name, "react.context.usage")) {
		ctx->input_status.updated = 0;
	} else if (!strcmp(name, "react.user.steer")) {
		const char *display = cJSON_GetStringValue(
			cJSON_GetObjectItemCaseSensitive(event->data, "display_text"));
		rc = cli_chat_user_input(ctx, display ? display : text, 0);
	} else if (!strcmp(name, "react.agents.wait.begin") ||
		   !strcmp(name, "react.agents.wait.end")) {
		page->agents_waiting = !strcmp(name, "react.agents.wait.begin");
		page->next_status_update = 0;
	} else if (!strcmp(name, "react.turn.begin") || !strcmp(name, "react.turn.end")) {
		/* The turn service owns lifecycle and the completion receipt. */
	} else
		return 0;

	return rc ? rc : 1;
}

static int cli_chat_page_submit(struct cli_chat_page *page, const char *text)
{
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	struct nt_application *app = &ctx->base;
	if (!text || !*text)
		return 0;

	if (nb_str_is_empty(nb_str_trim(nb_str_from_cstr(text))))
		return nt_text_field_set_text(page->editor, "");

	if (page->command_running) {
		CMD_ERROR(ctx, "command is still running; press Esc to cancel or retry later");
		return 0;
	}

	char *input NB_CLEANUP(nb_charp_cleanup) = strdup(text);
	if (!input)
		return NB_ERR_NOMEM;

	char **remembered = nb_vec_push(&page->history);
	if (!remembered)
		return NB_ERR_NOMEM;

	*remembered = strdup(text);
	if (!*remembered) {
		nb_vec_pop(&page->history);
		return NB_ERR_NOMEM;
	}

	page->history_index = page->history.len;
	free(page->draft);
	page->draft = NULL;
	int rc = nt_text_field_set_text(page->editor, "");
	if (rc)
		return rc;

	if (!ctx->turn_active)
		cli_chat_page_boundary(page);
	if (input[0] == '/') {
		cli_presentation_command_input(ctx, input);
		const struct cli_command *command = cli_command_find_input_borrow(input);
		int on_owner = command ? cli_command_runs_on_owner(command, input) : 0;
		if (on_owner < 0)
			return on_owner;

		int busy = ctx->input_job->active || cli_sessions_active(ctx);
		int read_only = command && !ctx->input_job->active &&
			cli_command_allows_during_turn(command, input) > 0;
		int navigation = !strcmp(input, "/new") || !strncmp(input, "/new ", 5) ||
			!strcmp(input, "/n") || !strncmp(input, "/n ", 3) ||
			!strcmp(input, "/sessions") || !strncmp(input, "/s ", 3) ||
			!strncmp(input, "/switch ", 8) || !strcmp(input, "/resume") ||
			!strncmp(input, "/resume ", 8) || !strncmp(input, "/r ", 3);
		if (busy && !read_only && !navigation && strcmp(input, "/recap") && strcmp(input, "/jobs") &&
		    strcmp(input, "/side") && strncmp(input, "/side ", 6) &&
		    strncmp(input, "/jobs ", 6) && strcmp(input, "/agents") &&
		    strncmp(input, "/agents ", 8) && strcmp(input, "/subagents") &&
		    strncmp(input, "/subagents ", 11)) {
			if (!command)
				CMD_ERROR(ctx, "unknown command: %s. Try /help", input);
			else {
				CMD_ERROR(ctx,
					  "wait for the active turn before running this command");
				nt_text_field_set_text(page->editor, input);
			}
		} else if (ctx->input_job->active && !strcmp(input, "/recap"))
			(void)cli_recap_start(ctx, 0);
		else if (!ctx->input_job->active && !on_owner) {
			rc = cli_chat_command_start(ctx, input);
			if (rc)
				CMD_ERROR(ctx, "could not start command: %s", nb_status_str(rc));
		} else
			(void)ctx->input_execute(ctx, input);

		(void)cli_event_queue_drain(ctx);
		if (!page->command_running &&
		    (page->panel || nt_application_transition_pending(app)))
			ctx->application_command = 1;
		else if (!page->command_running)
			cli_presentation_command_end(ctx);
	} else {
		char *converted NB_CLEANUP(nb_charp_cleanup) = NULL;
		int converted_count = cli_composer_service_convert_paths_copy(
			&ctx->composer, ctx->workdir, input, &converted);
		if (converted_count < 0)
			return converted_count;

		if (converted_count > 0) {
			free(input);
			input = nb_charp_steal(&converted);
		}

		char *expanded NB_CLEANUP(nb_charp_cleanup) =
			cli_composer_model_expand_copy(&ctx->composer, input);
		if (!expanded)
			return NB_ERR_NOMEM;

		cli_turn_record_input_images(ctx, input);
		if (ctx->sessions && cli_chat_active(ctx)) {
			int handled = 0;
			if (!cli_sessions_active(ctx))
				rc = cli_media_handle_path(ctx, expanded, &handled);

			if (!handled && !rc)
				rc = cli_sessions_submit(ctx, expanded, input);
		} else if (ctx->input_job->active)
			rc = cli_command_job_prompt(ctx->input_job, expanded, input);
		else {
			int handled = 0;
			rc = cli_media_handle_path(ctx, expanded, &handled);
			if (!handled && !rc) {
				cli_presentation_user_input(ctx, input);
				cli_turn_begin(ctx);
				rc = cli_command_job_start(ctx->input_job, ctx, expanded);
				if (rc)
					cli_turn_finish(ctx, rc);
			}
		}
	}

	if (!ctx->turn_active)
		cli_chat_page_boundary(page);
	nt_scroll_view_follow(page->scroll, 1);
	if (!ctx->running)
		nt_application_stop(app, 0);

	return rc;
}

static int cli_chat_skill_compare(const void *left, const void *right)
{
	const struct skill_frontmatter *const *a = left;
	const struct skill_frontmatter *const *b = right;
	return strcmp((*a)->name, (*b)->name);
}

static const struct skill_frontmatter *cli_chat_skill_at(struct cli_chat_page *page, size_t i)
{
	if (i >= nb_vec_len(&page->skill_matches))
		return NULL;

	const struct skill_frontmatter **slot = nb_vec_at(&page->skill_matches, i);
	return slot ? *slot : NULL;
}

static const char *cli_chat_skill_row(void *data, size_t index)
{
	struct cli_chat_page *page = data;
	const struct skill_frontmatter *skill = cli_chat_skill_at(page, index);
	if (!skill)
		return "";

	const char *marker = nt_list_view_selected(page->skill_list) == index ? ">" : " ";
	int width = nt_view_frame(page->skill_list).width;
	size_t cells = width > 3 ? (size_t)(width - 3) : 0;
	size_t column = page->skill_width < cells ? page->skill_width : cells;
	char name[SKILL_NAME_MAX + 4];
	size_t used = morph_terminal_copy_ellipsized_display_width(name, sizeof(name),
		skill->name, column, 0);
	char description[SKILL_DESC_MAX + 4] = {0};
	if (cells > column + 2)
		morph_terminal_copy_ellipsized_display_width(description, sizeof(description),
			skill->description, cells - column - 2, 0);

	int padding = used < column ? (int)(column - used) : 0;
	snprintf(page->skill_row, sizeof(page->skill_row), "%s $%s%*s  %s", marker,
		 name, padding, "", description);
	return page->skill_row;
}

static int cli_chat_skill_close(struct cli_chat_page *page)
{
	nb_vec_clear(&page->skill_matches);
	return nt_list_view_set_source(page->skill_list, 0, NULL, NULL);
}

static int cli_chat_skill_update(struct cli_chat_page *page)
{
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	if (!page->editor || !page->skill_list || page->panel ||
	    page->overlay || !cli_chat_active(ctx))
		return NB_OK;

	const char *input = nt_text_field_text(page->editor);
	size_t cursor = nt_text_field_cursor(page->editor);
	if (!input || cursor > strlen(input))
		return NB_OK;

	size_t pos = cursor;
	while (pos && input[pos - 1] != '$' && !strchr(" \t\r\n", input[pos - 1]))
		pos--;

	nb_vec_clear(&page->skill_matches);
	page->skill_width = 0;
	if (pos && input[0] != '/' && input[pos - 1] == '$' &&
	    (pos == 1 || strchr(" \t\r\n(", input[pos - 2]))) {
		nb_str prefix = nb_str_from_parts(input + pos, cursor - pos);
		int count = runtime_skill_count(ctx->runtime);
		for (int i = 0; i < count; i++) {
			const struct skill_frontmatter *skill =
				runtime_skill_metadata_borrow(ctx->runtime, i);
			if (!skill || !nb_str_starts_with(nb_str_from_cstr(skill->name), prefix))
				continue;

			size_t width = nb_utf8_width_cstr(skill->name);
			if (width > page->skill_width && width < SKILL_NAME_MAX)
				page->skill_width = width;

			if (!nb_vec_push_copy(&page->skill_matches, &skill))
				return NB_ERR_NOMEM;
		}
	}

	size_t count = nb_vec_len(&page->skill_matches);
	if (!count)
		return nt_list_view_count(page->skill_list) ? cli_chat_skill_close(page) : NB_OK;

	page->skill_start = pos;
	qsort(nb_vec_at(&page->skill_matches, 0), count, sizeof(const struct skill_frontmatter *),
	      cli_chat_skill_compare);
	int rc = nt_list_view_set_source(page->skill_list, count, cli_chat_skill_row, page);
	if (!rc)
		rc = nt_list_view_select(page->skill_list, 0);

	return rc;
}

static int cli_chat_skill_complete(struct cli_chat_page *page)
{
	const struct skill_frontmatter *skill =
		cli_chat_skill_at(page, nt_list_view_selected(page->skill_list));
	if (!skill)
		return NB_OK;

	nb_buf replacement NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&replacement, "%s ", skill->name))
		return NB_ERR_NOMEM;

	size_t cursor = nt_text_field_cursor(page->editor);
	return nt_text_field_replace_range(page->editor, page->skill_start, cursor,
					   nb_buf_cstr(&replacement));
}

static int cli_chat_page_complete(struct cli_chat_page *page,
				  const struct nt_view_event *action)
{
	const char *input = action->text;
	if (nt_list_view_count(page->skill_list))
		return cli_chat_skill_complete(page);

	if (!input || input[0] != '/' || action->index != strlen(input))
		return NB_OK;

	/* Only registry names survive an edit. Keep the original prefix across Tabs. */
	const char *previous = page->completion;
	nb_str prefix = previous ? nb_str_from_parts(previous, page->completion_prefix)
				 : nb_str_from_cstr(input);
	const char *next = cli_command_completion_next_borrow(prefix, previous);
	if (!next && previous)
		next = cli_command_completion_next_borrow(prefix, NULL);

	if (!next || next == previous)
		return NB_OK;

	nb_buf suffix NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&suffix, "%s ", next + prefix.len))
		return NB_ERR_NOMEM;

	int rc = nt_text_field_replace_range(page->editor, prefix.len, action->index,
					     nb_buf_cstr(&suffix));
	if (!rc) {
		page->completion = next;
		page->completion_prefix = prefix.len;
	}

	return rc;
}

static int cli_chat_page_action(void *data,
				const struct nt_view_event *action)
{
	struct cli_chat_page *page = data;
	if (action->type == NT_VIEW_EVENT_SUBMIT)
		return cli_chat_page_submit(page, action->text);

	if (action->type == NT_VIEW_EVENT_COMPLETE)
		return cli_chat_page_complete(page, action);

	if (action->type == NT_VIEW_EVENT_CHANGED || action->type == NT_VIEW_EVENT_CURSOR_CHANGED ||
	    action->type == NT_VIEW_EVENT_SELECTION_CHANGED) {
		page->completion = NULL;
		int rc = cli_chat_skill_update(page);
		if (rc)
			return rc;
	}

	if (action->type == NT_VIEW_EVENT_CHANGED && action->text &&
	    (strchr(action->text, '/') || strchr(action->text, '~')) &&
	    !(action->text[0] == '/' && cli_command_find_input_borrow(action->text))) {
		if (action->text[0] == '/') {
			const char *slash = strchr(action->text + 1, '/');
			if (!slash || slash >= action->text + strcspn(action->text, " \t\r\n"))
				return 0;
		}

		struct cli_application *ctx = cli_application_from_controller(&page->base);
		char *converted NB_CLEANUP(nb_charp_cleanup) = NULL;
		int rc = cli_composer_service_convert_paths_copy(&ctx->composer, ctx->workdir,
								 action->text, &converted);
		if (rc < 0)
			return rc;

		if (rc > 0)
			return nt_text_field_replace_range(page->editor,
				0, strlen(action->text), converted);
	}

	return 0;
}

static int cli_chat_page_key(struct nt_view_controller *controller,
			     const struct nt_event *event)
{
	struct cli_chat_page *page = (struct cli_chat_page *)controller;
	struct cli_application *ctx = cli_application_from_controller(controller);
	if (event->type != NT_EVENT_KEY || event->pasting || event->action == NT_KEY_ACTION_RELEASE ||
	    (event->flags & NT_EVENT_TEXT_FOLLOWS))
		return 0;

	int key = event->key;
	unsigned mods = event->modifiers & ~(unsigned)(NT_MOD_CAPS_LOCK | NT_MOD_NUM_LOCK);
	if (page->panel)
		return key == 27 || key == NT_KEY_ESCAPE || key == 3 || key == 4
			       ? cli_chat_panel_close(ctx, NB_ERR_CANCELLED)
			       : 1;

	if (page->files_open && (key == 15 ||
	    ((key == 'o' || key == 'O') && mods == NT_MOD_CTRL))) {
		page->files_focus = !cli_workspace_sidebar_focused(page->files_view);
		(void)nt_view_set_hidden(page->primary, 0);
		int rc = page->files_focus ? cli_workspace_sidebar_focus(page->files_view)
			: nt_view_focus(page->editor);
		return rc ? rc : 1;
	}

	if (key == NT_KEY_FOCUS_IN || key == NT_KEY_FOCUS_OUT) {
		cli_recap_focus(ctx, key == NT_KEY_FOCUS_IN, cli_recap_now());
		return 1;
	}

	if (page->files_open && cli_workspace_sidebar_focused(page->files_view))
		return 0;

	if ((key == NT_KEY_PAGE_UP || key == NT_KEY_PAGE_DOWN) && mods == NT_MOD_CTRL) {
		if (page->command_running)
			return 1;

		int rc = cli_sessions_cycle(ctx, key == NT_KEY_PAGE_UP ? -1 : 1);
		return rc ? rc : 1;
	}

	if ((key == 27 || key == NT_KEY_ESCAPE) && !nt_view_is_hidden(page->bottom_button))
		return nt_button_activate(page->bottom_button);

	int paste_letter = key == 22 || key == 'v' || key == 'V';
#if defined(_WIN32) || defined(__CYGWIN__)
	/* Windows terminals consume Ctrl+V themselves; Ctrl+Alt+V still reaches
	 * the application, so it can read an image the terminal cannot paste. */
	int image = paste_letter && (mods == (NT_MOD_CTRL | NT_MOD_ALT) ||
				     mods == (NT_MOD_CTRL | NT_MOD_SUPER) ||
				     (key == 22 && mods == NT_MOD_ALT));
#else
	int image = paste_letter && mods == (NT_MOD_CTRL | NT_MOD_SUPER);
#endif
	if (image || key == 22 || nt_shortcut_resolve(event) == NT_SHORTCUT_PASTE ||
	    (paste_letter && (mods == NT_MOD_SUPER || mods == (NT_MOD_SHIFT | NT_MOD_CTRL))) ||
	    (key == NT_KEY_INSERT && mods == NT_MOD_SHIFT)) {
		int focus_rc = nt_view_focus(page->editor);
		if (focus_rc)
			return focus_rc;

		if (!image) {
			nb_buf text NB_CLEANUP(nb_buf_cleanup) = {0};
			int rc = cli_clipboard_read_text(&text);
			if (!rc) {
				rc = nt_text_field_insert_text(
					page->editor, nb_buf_cstr(&text));
				if (!rc) {
					struct nt_view_event action = {
						.type = NT_VIEW_EVENT_CHANGED,
						.text = nt_text_field_text(
							page->editor)};
					rc = cli_chat_page_action(page, &action);
				}

				if (rc)
					CMD_ERROR(ctx, "Paste failed: %s", nb_err_str(
						morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

				return 1;
			}

			if (rc == NB_ERR_TOO_BIG || rc == NB_ERR_FORMAT || rc == NB_ERR_TIMEOUT) {
				CMD_ERROR(ctx, "Paste failed: %s", nb_err_str(
					morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
				return 1;
			}
		}

		char *path NB_CLEANUP(nb_charp_cleanup) = NULL;
		const char *label = NULL;
		int rc = cli_clipboard_save_image(ctx, &path);
		if (!rc)
			rc = cli_composer_service_add_image(&ctx->composer, path, &label);

		if (!rc)
			rc = nt_text_field_insert_text(page->editor, label);

		if (rc) {
			if (path)
				(void)unlink(path);

			CMD_ERROR(ctx, "%s", image
				? "clipboard does not contain a supported image"
				: "clipboard does not contain supported text or an image");
		}

		return 1;
	}

	if (key == NT_KEY_PAGE_UP || key == NT_KEY_PAGE_DOWN || key == NT_KEY_WHEEL_UP ||
	    key == NT_KEY_WHEEL_DOWN) {
		int rc = nt_scroll_view_handle_key(page->scroll, key);
		return rc < 0 ? rc : 1;
	}

	if (key == NT_KEY_UP || key == NT_KEY_DOWN) {
		if (!page->history.len)
			return 1;

		if (page->history_index == page->history.len) {
			char *draft NB_CLEANUP(nb_charp_cleanup) =
				strdup(nt_text_field_text(page->editor));
			if (!draft)
				return NB_ERR_NOMEM;

			free(page->draft);
			page->draft = nb_charp_steal(&draft);
		}

		if (key == NT_KEY_UP && page->history_index)
			page->history_index--;

		if (key == NT_KEY_DOWN && page->history_index < page->history.len)
			page->history_index++;

		const char *value = page->draft ? page->draft : "";
		if (page->history_index < page->history.len)
			value = *(char **)nb_vec_at(&page->history, page->history_index);

		int rc = nt_text_field_set_text(page->editor, value);
		return rc ? rc : 1;
	}

	if (key == 20) {
		if (event->action == NT_KEY_ACTION_PRESS)
			cli_turn_details_toggle(ctx);

		return 1;
	}

	if (key == 3 || key == 27) {
		if (key == 27 && cli_sessions_active(ctx)) {
			int expedited = cli_sessions_expedite(ctx);
			if (expedited)
				return expedited < 0 ? expedited : 1;
		}

		if (!(key == 27 && cli_jobs_model_waiting(ctx->jobs))) {
			page->cancelling = ctx->turn_active || page->command_running;
			page->next_status_update = 0;
		}

		if (cli_sessions_active(ctx))
			(void)cli_sessions_interrupt(ctx,
				key == 27 && cli_jobs_model_waiting(ctx->jobs));
		else if (ctx->input_job->active) {
			if (page->command_running)
				cli_command_job_cancel(ctx->input_job);

			if (key == 27 && cli_command_job_expedite_prompts(ctx->input_job))
				return 1;

			if (key == 27 && cli_jobs_model_waiting(ctx->jobs))
				runtime_interrupt_background_wait(ctx->runtime);
			else
				runtime_cancel_turn(ctx->runtime);
		}

		if (key == 3) {
			int rc = nt_text_field_set_text(page->editor, "");
			if (rc)
				return rc;
		}

		return 1;
	}

	if (key == 4) {
		ctx->running = 0;
		nt_application_stop(&ctx->base, 0);
		return 1;
	}

	return 0;
}

static int cli_chat_update_queue(struct cli_application *ctx, int columns, int styled, int resized)
{
	struct cli_chat_page *page = ctx->chat;
	char *prompts[3] = {0};
	int64_t revision = resized ? -1 : page->queue_revision;
	size_t total = 0;
	int rc = ctx->sessions
		? cli_sessions_prompts_copy_since(ctx, prompts, 3, &total, &revision)
		: cli_command_job_prompts_copy_since(ctx->input_job, prompts, 3, &total, &revision);
	if (rc == NB_ERR_AGAIN)
		return 0;

	if (rc)
		return rc;

	size_t shown = total < 3 ? total : 3;
	nb_buf rows NB_CLEANUP(nb_buf_cleanup) = {0};
	rc = cli_work_status_queue(&rows, (const char *const *)prompts, shown, total, columns, styled);
	for (size_t i = 0; i < shown; i++)
		free(prompts[i]);

	nb_buf label NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf summary NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!rc && total && !nb_buf_printf(&label, "Messages queued · %zu", total))
		rc = nb_buf_status(&label);

	if (!rc && total)
		rc = cli_work_status_detail(&summary, nb_buf_cstr(&label), columns, styled);

	if (!rc)
		rc = cli_activity_set_group(page->activity, CLI_ACTIVITY_QUEUE,
			nb_buf_cstr(&summary), nb_buf_cstr(&rows));

	if (!rc) {
		page->queue_total = total;
		page->queue_revision = revision;
		page->next_status_update = 0;
	}

	return rc;
}

static int cli_chat_agent_pointer(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	if (!event->input || event->input->mouse.action != NT_MOUSE_PRESS ||
	    event->input->mouse.button != NT_MOUSE_LEFT)
		return 0;

	struct nt_view_rect frame = nt_view_frame(page->agents);
	int row = event->input->mouse.y - frame.y;
	int column = event->input->mouse.x - frame.x;
	if (nt_view_is_hidden(page->agents) || row < 0 || row >= frame.height)
		return 0;

	struct cli_application *ctx = cli_application_from_controller(&page->base);
	int shown = 0;
	for (int i = 0; i < ctx->agents.count && shown < 3; i++) {
		const struct agent_info *agent = &ctx->agents.items[i];
		if (agent->status != AGENT_RUNNING && agent->status != AGENT_PENDING)
			continue;

		int width = page->activity_columns / 2;
		if (width > 28)
			width = 28;

		int actual = (int)nb_utf8_width_cstr(agent->id);
		if (width > actual)
			width = actual;

		if (shown == row && column >= 4 && column < 4 + width) {
			int rc = cli_subagents_show(ctx, agent->id);
			return rc ? rc : NT_VIEW_EVENT_STOP;
		}

		shown++;
	}

	return 0;
}

static int cli_chat_update_agents(struct cli_application *ctx, int columns, int styled, int resized)
{
	struct cli_chat_page *page = ctx->chat;
	const struct cli_agents_model *model = &ctx->agents;
	if (!resized && page->agents_revision == model->activity_revision &&
	    page->status_ultra == ctx->composer.ultra && page->activity_turn_active == ctx->turn_active)
		return 0;

	nb_buf summary NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf rows NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_agents_summary(&summary, model->items, model->count, columns);
	if (!rc) {
		int count = cli_agents_rows(&rows, model->items, model->count, columns, 3, styled);
		if (count < 0)
			return count;
	}

	page->active_agents = 0;
	for (int index = 0; index < model->count; index++)
		page->active_agents += model->items[index].status == AGENT_RUNNING ||
			model->items[index].status == AGENT_PENDING;

	nb_buf heading NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!rc && (model->count || ctx->composer.ultra) &&
	    (ctx->turn_active || page->active_agents))
		rc = cli_work_status_detail(&heading, nb_buf_cstr(&summary), columns, styled);

	if (!rc)
		rc = cli_activity_set_group(page->activity, CLI_ACTIVITY_AGENTS,
			nb_buf_cstr(&heading), nb_buf_cstr(&rows));

	if (!rc) {
		nb_buf_move(&page->agent_summary, &summary);
		page->agents_revision = model->activity_revision;
	}

	return rc;
}

static int cli_chat_update_jobs(struct cli_application *ctx, int columns, int styled, int resized,
				int64_t now)
{
	struct cli_chat_page *page = ctx->chat;
	const struct cli_jobs *model = ctx->jobs;
	uint64_t revision = model ? model->revision : 0;
	if (!resized && revision == page->jobs_revision && now < page->next_jobs_update)
		return 0;

	nb_buf rows NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf summary NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_jobs_activity_render(model, &summary, &rows, columns, styled);
	if (!rc)
		rc = cli_activity_set_group(page->activity, CLI_ACTIVITY_JOBS,
			nb_buf_cstr(&summary), nb_buf_cstr(&rows));

	if (rc)
		return rc;

	page->jobs_revision = revision;
	page->next_status_update = 0;
	page->next_jobs_update = INT64_MAX;
	if (summary.len && styled)
		page->next_jobs_update = now + cli_style_running_interval_ms(now);

	if (summary.len && cli_jobs_model_waiting(model)) {
		int64_t elapsed = cli_jobs_model_wait_elapsed(model, now);
		int64_t next_second = now + 1000 - elapsed % 1000;
		if (next_second < page->next_jobs_update)
			page->next_jobs_update = next_second;
	}

	return 0;
}

static int cli_chat_update_activity(struct cli_chat_page *, int, int64_t);

static int cli_chat_working_animate(struct nt_view *view, double value, void *data)
{
	struct cli_chat_page *page = data;
	(void)view;
	page->working_animation_ms = 600 + (int64_t)(value * 4000.0);
	page->next_status_update = 0;
	return cli_chat_update_activity(page, page->activity_columns, cli_chat_now());
}

static const char *cli_chat_escape_action(const struct cli_chat_page *page)
{
	if (page->panel)
		return "";

	if (!nt_view_is_hidden(page->bottom_button))
		return "Esc to return to bottom";

	return page->queue_total ? "Esc to apply now" : "Esc to interrupt";
}

static int cli_chat_update_auxiliary(struct cli_application *ctx, int columns, int styled)
{
	struct cli_chat_page *page = ctx->chat;

	page->mcp_connecting = 0;
	int total = runtime_mcp_count(ctx->runtime);
	for (int index = 0; index < total; index++) {
		struct runtime_mcp_status status = {0};
		if (!runtime_mcp_info(ctx->runtime, index, &status))
			page->mcp_connecting += status.state == RUNTIME_MCP_CONNECTING ||
				status.state == RUNTIME_MCP_DISCOVERING || status.state == RUNTIME_MCP_REGISTERING;
	}

	page->other_sessions = cli_sessions_running_count(ctx) - cli_sessions_active(ctx);
	int foreground = ctx->turn_active || page->command_running || page->panel ||
		page->activity_text || page->active_agents || cli_jobs_model_count(ctx->jobs) ||
		ctx->input_status.tasks.running;
	const struct cli_activity_snapshot snapshot = {
		.agents = page->active_agents, .jobs = cli_jobs_model_count(ctx->jobs),
		.mcp_connecting = page->mcp_connecting, .other_sessions = page->other_sessions,
		.session_titles_pending = foreground || ctx->recap.pending
			? ctx->input_status.session_titles_pending : 0,
		.recap_pending = foreground && ctx->recap.pending,
		.tasks_running = ctx->input_status.tasks.running,
		.tasks_pending = ctx->input_status.tasks.pending, .queued = page->queue_total,
	};
	nb_buf tasks NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf auxiliary NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf compact NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_activity_auxiliary_render(&snapshot, columns, styled, &tasks, &auxiliary, &compact);
	if (!rc)
		rc = cli_activity_set_group(page->activity, CLI_ACTIVITY_TASKS, nb_buf_cstr(&tasks), "");

	if (!rc)
		rc = cli_activity_set_group(page->activity, CLI_ACTIVITY_AUXILIARY, "",
			nb_buf_cstr(&auxiliary));

	return rc ? rc : cli_activity_set_compact(page->activity, nb_buf_cstr(&compact));
}

static int cli_chat_update_status(struct cli_application *ctx, int columns, int styled, int changed,
				  int64_t now)
{
	struct cli_chat_page *page = ctx->chat;
	int animate = ctx->turn_active && styled && !page->retry.active && !page->activity_text &&
		!page->agents_waiting && !cli_jobs_model_waiting(ctx->jobs) && !page->panel && !page->cancelling;
	int running = nt_view_animation_running(page->status, 1);
	if (animate && !running) {
		page->working_animation_ms = 0;
		int rc = nt_view_animate(page->status, 1,
			&(struct nt_animation_options){.from = 0, .to = 1,
				.duration_ms = 4000, .delay_ms = 600, .interval_ms = 32,
				.repeat_count = NT_ANIMATION_REPEAT_FOREVER,
				.update = cli_chat_working_animate, .data = page});
		if (rc)
			return rc;
	} else if (!animate && running) {
		int rc = nt_view_cancel_animation(page->status, 1, 0);
		if (rc)
			return rc;
	}

	if (changed)
		page->next_status_update = 0;

	nb_buf text NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf label NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *title = NULL;
	enum cli_work_status_kind kind = CLI_WORK_STATUS_RUNNING;
	int rc = 0;
	if (page->panel && page->panel->interaction) {
		kind = CLI_WORK_STATUS_QUESTION;
		title = page->panel->interaction == CLI_CHAT_INTERACTION_APPROVAL
			? "Waiting for approval" : page->panel->interaction == CLI_CHAT_INTERACTION_QUESTION
			? "Waiting for your answer" : "Waiting for confirmation";
	} else if (page->cancelling && (ctx->turn_active || page->command_running)) {
		title = "Cancelling...";
	} else if (page->retry.active) {
		rc = cli_work_status_retry_action(&text, columns, styled, page->retry.attempt,
			page->retry.limit, page->retry.persistent, page->retry.waiting,
			page->retry.deadline - now, now, cli_chat_escape_action(page));
	} else if (page->activity_text && *page->activity_text) {
		char *plain NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
			page->activity_text, strlen(page->activity_text), MORPH_TERMINAL_TEXT_SINGLE_LINE, NULL);
		if (!plain)
			return NB_ERR_NOMEM;

		const char *start = plain;
		const char *const markers[] = {CLI_FEED_RUNNING, CLI_FEED_PENDING, CLI_FEED_QUESTION,
			CLI_FEED_SYSTEM, CLI_FEED_DONE, CLI_FEED_CANCELLED};
		for (size_t index = 0; index < sizeof(markers) / sizeof(markers[0]); index++) {
			size_t length = strlen(markers[index]);
			if (!strncmp(start, markers[index], length) && start[length] == ' ') {
				start += length + 1;
				break;
			}
		}

		rc = cli_work_status_header(&text, start, columns, styled, CLI_WORK_STATUS_RUNNING, now);
	} else if (cli_jobs_model_waiting(ctx->jobs)) {
		int64_t seconds = cli_jobs_model_wait_elapsed(ctx->jobs, now) / 1000;
		const char *hint = cli_chat_escape_action(page);
		if (!nb_buf_printf(&label, "Waiting for background job · %llds%s%s",
		    (long long)seconds, *hint ? " · " : "",
		    !strcmp(hint, "Esc to interrupt") ? "Esc to interrupt wait" : hint))
			return nb_buf_status(&label);

		title = nb_buf_cstr(&label);
	} else if (page->agents_waiting) {
		title = "Waiting for agents";
	} else if (ctx->turn_active) {
		rc = cli_work_status_running_frame(&text, columns, styled, now - page->turn_started,
			now, page->working_animation_ms, NULL, cli_chat_escape_action(page));
	} else if (page->command_running && !page->panel) {
		title = "Running command...";
	} else if (page->active_agents) {
		title = "Agents running";
	} else if (cli_jobs_model_count(ctx->jobs)) {
		title = "Background jobs running";
	} else if (ctx->input_status.tasks.running) {
		title = "Running tasks";
	} else if (ctx->recap.pending) {
		title = "Generating recap...";
	} else if (ctx->input_status.session_titles_pending) {
		title = "Naming session...";
	} else if (page->mcp_connecting) {
		title = "Connecting MCP...";
	} else if (page->other_sessions > 0) {
		title = "Other sessions running";
	} else if (page->queue_total) {
		title = "Messages queued";
		kind = CLI_WORK_STATUS_PENDING;
	} else if (ctx->input_status.tasks.pending) {
		title = "Tasks pending";
		kind = CLI_WORK_STATUS_PENDING;
	}

	if (!rc && title)
		rc = cli_work_status_header(&text, title, columns, styled, kind, now);

	if (!rc)
		rc = cli_activity_set_header(page->activity, nb_buf_cstr(&text));

	if (!rc)
		page->next_status_update = now + (styled ? cli_style_running_interval_ms(now) : 1000);

	return rc;
}

static int cli_chat_update_activity(struct cli_chat_page *page, int columns, int64_t now)
{
	if (columns <= 0)
		return 0;

	struct cli_application *ctx = cli_application_from_controller(&page->base);
	int styled = cli_output_color_enabled(ctx);
	int resized = columns != page->activity_columns || styled != page->activity_styled;
	int status_changed = resized || page->agents_revision != ctx->agents.activity_revision ||
			     page->status_ultra != ctx->composer.ultra;
	int rc = cli_chat_update_agents(ctx, columns, styled, resized);
	if (!rc)
		rc = cli_chat_update_queue(ctx, columns, styled, resized);

	if (!rc)
		rc = cli_chat_update_jobs(ctx, columns, styled, resized, now);

	if (!rc)
		rc = cli_chat_update_auxiliary(ctx, columns, styled);

	if (!rc)
		rc = cli_chat_update_status(ctx, columns, styled, status_changed, now);

	if (!rc) {
		page->status_ultra = ctx->composer.ultra;
		page->activity_turn_active = ctx->turn_active;
		page->activity_columns = columns;
		page->activity_styled = styled;
	}

	return rc;
}

static int cli_chat_page_footer(struct cli_chat_page *page, int columns)
{
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	nb_buf text NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf session NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf snapshot NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = cli_status_bar_fit(page->footer, columns, &columns);
	if (!rc)
		rc = cli_composer_footer_render(ctx, columns, &text, &session);

	if (!rc && !nb_buf_printf(&snapshot, "%s\n%s", nb_buf_cstr(&session), nb_buf_cstr(&text)))
		rc = nb_buf_status(&snapshot);

	if (rc || (page->footer_text && !strcmp(page->footer_text, nb_buf_cstr(&snapshot))))
		return rc;

	char *copy NB_CLEANUP(nb_charp_cleanup) = strdup(nb_buf_cstr(&snapshot));
	if (!copy)
		return NB_ERR_NOMEM;

	rc = cli_status_bar_set_text(page->footer, nb_buf_cstr(&text), nb_buf_cstr(&session));
	if (!rc) {
		free(page->footer_text);
		page->footer_text = nb_charp_steal(&copy);
	}

	return rc;
}

static struct nt_view *cli_chat_tips_build(struct nt_builder *builder, struct nt_view *parent,
	void *data)
{
	struct cli_application *ctx = cli_application_from_view(parent);
	struct nt_view *card = cli_status_bar_tips_add(builder, parent,
		cli_output_color_enabled(ctx));
	if (card && !nt_view_on(card, NT_VIEW_EVENT_ACTIVATE, cli_chat_fill_composer, data))
		nt_builder_fail(builder, NB_ERR_NOMEM);

	return card;
}

static void cli_chat_tips_complete(struct cli_application *ctx, void *data, int result)
{
	struct cli_chat_page *page = data;
	(void)ctx;
	(void)result;
	page->tips_open = 0;
}

static int cli_chat_footer_action(void *data, const struct nt_view_event *event)
{
	struct cli_chat_page *page = data;
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	if (event->tag == CLI_STATUS_BAR_SHORTCUTS) {
		int rc = nt_window_key_help_open(nt_application_window(&ctx->base));
		return rc < 0 ? rc : NT_VIEW_EVENT_STOP;
	}

	if (page->panel)
		return NT_VIEW_EVENT_STOP;

	int tips = event->tag == CLI_STATUS_BAR_TIPS;
	int toggle = page->overlay && tips == page->tips_open;
	int rc = cli_chat_overlay_close(ctx);
	if (rc < 0)
		return rc;

	if (!toggle && tips) {
		rc = cli_chat_overlay_mount(ctx, cli_chat_tips_build, page, cli_chat_tips_complete);
		page->tips_open = !rc;
	} else if (!toggle)
		rc = cli_mcp_status_page_show(ctx);

	if (rc >= 0)
		rc = nt_view_focus(page->editor);

	return rc < 0 ? rc : NT_VIEW_EVENT_STOP;
}

static int cli_chat_page_layout(struct nt_view *view)
{
	struct cli_chat_page *page = (struct cli_chat_page *)nt_view_controller(view);
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	struct nt_view_rect content = nt_view_content_rect(view);
	if (page->columns != content.width) {
		int rc = cli_chat_page_footer(page, content.width);
		if (!rc)
			rc = cli_chat_update_activity(page, content.width, cli_chat_now());

		if (rc)
			return rc;

		page->columns = content.width;
	}

	size_t count = nt_view_child_count(page->feed);
	int separated = count && page->command_tail == nt_view_child(page->feed, count - 1);
	int rc = cli_composer_set_command_hint(page->composer,
		nt_component_state_get_bool(page->has_messages));
	if (!rc)
		rc = cli_chat_dock_fit(page->dock, content.width, content.height, separated);

	struct nt_view_size dock = {0};
	if (!rc)
		rc = nt_view_measure(page->dock, content.width, &dock);

	if (rc)
		return rc;

	int question_rows = cli_turn_question_is_pinned(page->question) &&
		content.height > dock.height ? 1 : 0;
	int rows = content.height > dock.height ? content.height - dock.height - question_rows : 0;
	int feed_top = 0;
	int align_bottom = page->panel ? !page->panel->interaction
		: !ctx->turn_active && !page->command_running && separated;
	if (align_bottom && nt_component_state_get_bool(page->has_messages)) {
		struct nt_view_size history = {0};
		rc = nt_view_measure(page->feed, content.width, &history);
		if (rc)
			return rc;

		if (history.height < rows) {
			feed_top = rows - history.height;
			rows = history.height;
		}
	}

	const struct nt_scroll_state *scroll = nt_scroll_view_state(page->scroll);
	if (!scroll->follow && scroll->offset == nt_scroll_max(scroll)) {
		rc = nt_scroll_view_follow(page->scroll, 1);
		if (rc)
			return rc;
	}

	struct nt_view_rect feed_slot = {content.x, content.y + question_rows + feed_top,
		content.width, rows};
	rc = nt_view_arrange(page->question, (struct nt_view_rect){content.x, content.y,
		content.width, question_rows});
	if (!rc)
		rc = nt_view_arrange(page->scroll, feed_slot);

	if (!rc)
		rc = cli_chat_sync_turn_question(page);

	if (!rc)
		rc = nt_view_arrange(page->dock, (struct nt_view_rect){content.x,
			content.y + question_rows + feed_top + rows, content.width, dock.height});

	int overlay_height = rows ? rows : NT_CELLS(0);
	if (!rc && page->overlay_height != overlay_height) {
		rc = nt_view_set_size(page->overlay_host, NT_FILL, overlay_height);
		if (!rc)
			page->overlay_height = overlay_height;
	}

	if (!rc)
		rc = nt_view_arrange(page->overlay_host, feed_slot);

	if (!rc)
		rc = cli_chat_sync_bottom_button(page);

	return rc;
}

static int cli_chat_panel_cursor(struct nt_view *view, struct nt_canvas *canvas)
{
	struct cli_chat_page *page = (struct cli_chat_page *)nt_view_controller(view);
	if (page->panel && !page->panel->interaction && nt_view_is_focused(page->panel->focus)) {
		struct nt_view_rect panel = nt_view_content_rect(page->panel_host);
		struct nt_view_rect root = nt_view_content_rect(view);
		nt_canvas_cursor(canvas, panel.x - root.x, panel.y - root.y);
	}

	return 0;
}

static int cli_chat_editor_key(void *data, const struct nt_view_event *event)
{
	return cli_chat_page_key(data, event->input);
}

static const struct nt_keymap *cli_chat_keymap(const struct nt_view *view)
{
	const struct cli_chat_page *page =
		(const struct cli_chat_page *)nt_view_controller(view);
	static const struct nt_key_binding bindings[] = {
		{.key = '\r', .help = "Enter",
		 .description = "Send message or queue follow-up, or select skill"},
		{.key = 'j', .modifiers = NT_MOD_CTRL, .description = "Insert new line"},
		{.key = '\t', .description = "Complete slash command or $skill"},
		{.key = 't', .modifiers = NT_MOD_CTRL, .description = "Toggle turn details"},
		{.key = 'v', .modifiers = NT_MOD_CTRL, .description = "Paste text or image"},
#if defined(_WIN32) || defined(__CYGWIN__)
		{.key = 'v', .modifiers = NT_MOD_CTRL | NT_MOD_ALT,
		 .help = "Ctrl+Alt+V", .description = "Paste image"},
#else
		{.key = 'v', .modifiers = NT_MOD_CTRL | NT_MOD_SUPER,
		 .help = "Ctrl+Cmd+V", .description = "Paste image"},
#endif
		{.key = NT_KEY_PAGE_UP, .description = "Scroll conversation up"},
		{.key = NT_KEY_PAGE_DOWN, .description = "Scroll conversation down"},
		{.key = NT_KEY_PAGE_UP, .modifiers = NT_MOD_CTRL,
		 .description = "Previous session"},
		{.key = NT_KEY_PAGE_DOWN, .modifiers = NT_MOD_CTRL,
		 .description = "Next session"},
		{.key = NT_KEY_UP, .description = "Previous input in history or previous skill"},
		{.key = NT_KEY_DOWN, .description = "Next input in history or next skill"},
		{.key = 27, .description = "Close list, return to bottom, apply queue or cancel work"},
		{.key = 'c', .modifiers = NT_MOD_CTRL,
		 .description = "Cancel work and clear input"},
		{.key = 'd', .modifiers = NT_MOD_CTRL, .description = "Exit morph"},
	};
	static const struct nt_keymap map = {bindings, NT_ARRAY_SIZE(bindings)};
	static const struct nt_keymap navigation = {bindings + 3, NT_ARRAY_SIZE(bindings) - 3};
	return page->panel ? NULL : view == page->editor ? &map : &navigation;
}

static int cli_chat_capture_input(struct nt_view *view, const struct nt_event *event)
{
	struct cli_chat_page *page = (struct cli_chat_page *)nt_view_controller(view);
	if (event->type == NT_EVENT_SCROLL) {
		struct nt_view_rect question = nt_view_frame(page->question);
		if (question.height && event->mouse.x >= question.x &&
		    event->mouse.x < question.x + question.width && event->mouse.y >= question.y &&
		    event->mouse.y < question.y + question.height) {
			const struct nt_view_class *methods = nt_view_class_methods(page->scroll);
			return methods && methods->handle_event
				? methods->handle_event(page->scroll, event) : 0;
		}
	}

	if (nt_list_view_count(page->skill_list) && nt_view_is_focused(page->editor) &&
	    event->type == NT_EVENT_KEY && event->action != NT_KEY_ACTION_RELEASE &&
	    !event->pasting && !(event->modifiers & (NT_MOD_CTRL | NT_MOD_ALT | NT_MOD_SHIFT)) &&
	    (event->key == NT_KEY_UP || event->key == NT_KEY_DOWN ||
	     event->key == NT_KEY_ENTER || event->key == '\r' ||
	     event->key == NT_KEY_ESCAPE || event->key == 27)) {
		if (event->key == NT_KEY_ESCAPE || event->key == 27) {
			int rc = cli_chat_skill_close(page);
			return rc < 0 ? rc : 1;
		}

		if (event->key == NT_KEY_ENTER || event->key == '\r') {
			int rc = cli_chat_skill_complete(page);
			return rc < 0 ? rc : 1;
		}

		size_t count = nt_list_view_count(page->skill_list);
		if (!count)
			return NB_OK;

		size_t selected = nt_list_view_selected(page->skill_list);
		size_t step = event->key == NT_KEY_UP ? count - 1 : 1;
		int rc = nt_list_view_select(page->skill_list, (selected + step) % count);
		return rc < 0 ? rc : 1;
	}

	if (page->overlay && event->type == NT_EVENT_KEY &&
	    event->action != NT_KEY_ACTION_RELEASE && !event->pasting &&
	    (event->key == NT_KEY_ESCAPE || event->key == 27)) {
		int rc = cli_chat_overlay_close(cli_application_from_controller(&page->base));
		return rc < 0 ? rc : 1;
	}

	if (page->overlay && event->type == NT_EVENT_MOUSE &&
	    event->mouse.action == NT_MOUSE_PRESS && event->mouse.button == NT_MOUSE_LEFT) {
		struct nt_view_rect card = nt_view_frame(page->overlay->content);
		struct nt_view_rect footer = nt_view_frame(page->footer);
		int inside_card = event->mouse.x >= card.x && event->mouse.y >= card.y &&
			event->mouse.x < card.x + card.width && event->mouse.y < card.y + card.height;
		int inside_footer = event->mouse.x >= footer.x && event->mouse.y >= footer.y &&
			event->mouse.x < footer.x + footer.width &&
			event->mouse.y < footer.y + footer.height;
		if (!inside_card && !inside_footer) {
			int rc = cli_chat_overlay_close(
				cli_application_from_controller(&page->base));
			if (rc < 0)
				return rc;
		}
	}

	if (page->panel || nt_view_is_focused(page->editor) ||
	    event->type == NT_EVENT_TEXT || event->type == NT_EVENT_PASTE)
		return 0;

	struct nt_event input = *event;
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	if (event->type == NT_EVENT_KEY && (event->flags & NT_EVENT_TEXT_FOLLOWS) &&
	    event->text_length) {
		/* An IME commit may name Space or an arrow as its physical key.
		 * Forward the committed text once when moving focus to the composer. */
		input.type = NT_EVENT_TEXT;
		return cli_input_focus_forward(&ctx->base, &input);
	}

	unsigned shortcuts = NT_MOD_CTRL | NT_MOD_ALT | NT_MOD_SUPER | NT_MOD_HYPER | NT_MOD_META;
	if (event->type != NT_EVENT_KEY || event->pasting ||
	    event->action == NT_KEY_ACTION_RELEASE || (event->modifiers & shortcuts))
		return 0;

	switch (event->key) {
	case ' ':
	case 8:
	case 0x7F:
	case NT_KEY_BACKSPACE:
	case NT_KEY_DELETE:
	case NT_KEY_LEFT:
	case NT_KEY_RIGHT:
	case NT_KEY_HOME:
	case NT_KEY_END:
		break;
	default:
		return 0;
	}

	struct nt_view *focused = nt_window_focused_view(nt_application_window(&ctx->base));
	const struct nt_view_class *methods = focused ? nt_view_class_methods(focused) : NULL;
	if (methods && methods->consumes_key &&
	    methods->consumes_key(focused, event->key, event->modifiers))
		return 0;

	/* Space edits before a chat button can consume its KEY. */
	input.flags &= ~(unsigned)NT_EVENT_TEXT_FOLLOWS;
	return cli_input_focus_forward(&ctx->base, &input);
}

static struct nt_text_style cli_chat_bottom_style(int hovered)
{
	return (struct nt_text_style){
		.foreground = {NT_COLOR_INDEXED, hovered ? 153u : 111u},
		.background = {hovered ? NT_COLOR_INDEXED : NT_COLOR_DEFAULT, hovered ? 24u : 0u},
	};
}

static int cli_chat_bottom_hover(void *data, const struct nt_view_event *event)
{
	(void)data;
	return nt_view_set_style(event->current,
				 cli_chat_bottom_style(event->type == NT_VIEW_EVENT_MOUSE_ENTER));
}

static void cli_chat_build_bottom_button(struct cli_chat_page *page, struct nt_builder *builder,
					struct nt_view *root, int styled)
{
	/* Reserve a separate normal-background row above the composer. */
	page->bottom_button = nt_button_add(builder, root, CLI_CHAT_BOTTOM_LABEL, 0, NULL);
	struct nt_view_options options = {.width = NT_FILL, .height = 1};
	if (styled)
		options.style = cli_chat_bottom_style(0);

	struct nt_view *caption = nt_text_view_add(builder, page->bottom_button, "", &options);
	if (nt_builder_error(builder))
		return;

	struct nt_text_span span = {.text = " " CLI_CHAT_BOTTOM_LABEL " "};
	if (styled)
		span.style.foreground = (struct nt_color){NT_COLOR_INDEXED, 252};

	nt_builder_fail(builder, cli_shortcuts_set_spans(caption, &span, 1, styled));
	nt_builder_fail(builder, nt_text_view_set_fill_lines(caption, 1));
	nt_builder_fail(builder, nt_text_view_set_wrap_mode(caption, NT_TEXT_WRAP_NONE));
	nt_builder_fail(builder, nt_view_set_selectable(caption, 0));
	if (styled && (!nt_view_on(caption, NT_VIEW_EVENT_MOUSE_ENTER, cli_chat_bottom_hover, NULL) ||
		       !nt_view_on(caption, NT_VIEW_EVENT_MOUSE_LEAVE, cli_chat_bottom_hover, NULL)))
		nt_builder_fail(builder, NB_ERR_NOMEM);

	nt_builder_fail(builder, nt_view_set_hidden(page->bottom_button, 1));
	if (!nt_view_on(page->scroll, NT_VIEW_EVENT_SCROLLED, cli_chat_feed_scrolled, page) ||
	    !nt_view_on(page->bottom_button, NT_VIEW_EVENT_ACTIVATE, cli_chat_bottom_activate,
			page) ||
	    !nt_view_on_full(page->bottom_button, NT_VIEW_EVENT_MOUSE,
			     &(struct nt_view_listener_options){.flags = NT_VIEW_LISTEN_CAPTURE,
				NT_VIEW_LISTENER(cli_chat_bottom_pointer, page)}))
		nt_builder_fail(builder, NB_ERR_NOMEM);
}

static void cli_chat_page_build(struct nt_view_controller *controller, struct nt_builder *builder)
{
	struct cli_chat_page *page = (struct cli_chat_page *)controller;
	struct cli_application *ctx = cli_application_from_controller(controller);
	if (!ctx) {
		nt_builder_fail(builder, NB_ERR_STATE);
		return;
	}

	page->builder = builder;
	static const struct nt_view_class cli_chat_layout_class = {
		.superclass = &nt_view_base_class,
		.instance_size = sizeof(struct nt_view),
		.layout = cli_chat_page_layout,
		.capture_event = cli_chat_capture_input,
		.keymap = cli_chat_keymap,
		.draw_overlay = cli_chat_panel_cursor};
	page->workspace = nt_split_view_add(builder, NULL, NT_SPLIT_VIEW_HORIZONTAL, 64, NULL);
	nt_builder_fail(builder, nt_view_set_help_label(page->workspace, "Workspace"));
	if (page->workspace &&
	    (!nt_view_on(page->workspace, NT_VIEW_EVENT_OPEN, cli_chat_files_link, page) ||
	     !nt_view_on_full(page->workspace, NT_VIEW_EVENT_MOUSE,
		&(struct nt_view_listener_options){.flags = NT_VIEW_LISTEN_CAPTURE,
			NT_VIEW_LISTENER(cli_chat_files_pointer, page)}) ||
	     !nt_view_on_full(page->workspace, NT_VIEW_EVENT_MOUSE,
		&(struct nt_view_listener_options){.flags = NT_VIEW_LISTEN_CAPTURE,
			NT_VIEW_LISTENER(cli_chat_agent_pointer, page)})))
		nt_builder_fail(builder, NB_ERR_NOMEM);

	struct nt_view *root = nt_view_add(builder, page->workspace, &cli_chat_layout_class, NULL);
	if (!root)
		return;

	page->primary = root;
	nt_builder_fail(builder, nt_view_set_help_label(root, "Chat"));
	(void)nb_str_copy_to(nb_str_from_cstr(ctx->workdir), page->files_workdir,
		sizeof(page->files_workdir));
	page->files_view = cli_workspace_sidebar_add(builder, page->workspace, &page->files,
		page->files_workdir, cli_output_color_enabled(ctx));
	if (page->files_view) {
		nt_builder_fail(builder, nt_view_set_hidden(page->files_view, 1));
		if (!nt_view_on(page->files_view, NT_VIEW_EVENT_ACTION, cli_chat_files_action, page))
			nt_builder_fail(builder, NB_ERR_NOMEM);
	}

	page->question = cli_turn_question_add(builder, root, cli_output_color_enabled(ctx));
	page->scroll = nt_scroll_view_add(builder, root, NULL);
	nt_builder_fail(builder, nt_view_set_focusable(page->scroll, 0));
	nt_builder_fail(builder, nt_scroll_view_set_scrollbars(page->scroll, 0));
	nt_builder_fail(builder, nt_scroll_view_follow(page->scroll, 1));
	page->feed = cli_chat_feed_add(page);
	cli_banner_add(builder, page->feed);
	nt_builder_fail(builder, cli_chat_add_empty(page));
	page->dock = cli_chat_dock_add(builder, root);
	cli_chat_build_bottom_button(page, builder, page->dock, cli_output_color_enabled(ctx));
	page->activity = cli_activity_add(builder, page->dock, cli_output_color_enabled(ctx));
	page->status = cli_activity_header_borrow(page->activity);
	page->agents = cli_activity_details_borrow(page->activity, CLI_ACTIVITY_AGENTS);
	page->jobs = cli_activity_details_borrow(page->activity, CLI_ACTIVITY_JOBS);
	page->queue = cli_activity_details_borrow(page->activity, CLI_ACTIVITY_QUEUE);
	page->input_slot = cli_chat_dock_input_add(builder, page->dock);
	page->panel_host = cli_chat_dock_input_add(builder, page->input_slot);
	page->composer = cli_composer_add_borrow(builder, page->input_slot, &ctx->composer,
		cli_output_color_enabled(ctx), &page->editor);
	page->skill_list = cli_composer_candidates_borrow(page->composer);
	page->footer = cli_status_bar_add(builder, page->dock, cli_output_color_enabled(ctx));
	if (page->footer && !nt_view_on(page->footer, NT_VIEW_EVENT_ACTIVATE,
	    cli_chat_footer_action, page))
		nt_builder_fail(builder, NB_ERR_NOMEM);

	nt_builder_fail(builder, cli_chat_dock_set_content(page->dock,
		&(struct cli_chat_dock_content){.back = page->bottom_button,
			.activity = page->activity, .input = page->input_slot, .footer = page->footer,
			.composer = page->composer, .editor = page->editor, .panel = page->panel_host}));
	page->overlay_host = nt_view_add(builder, root, &nt_view_base_class,
		&(struct nt_view_options){.position = NT_VIEW_POSITION_ABSOLUTE,
			.width = NT_FILL, .height = NT_FILL, .z_index = 1});
	nt_builder_fail(builder, nt_view_set_hidden(page->overlay_host, 1));

	if (nt_builder_error(builder))
		return;

	nt_builder_fail(builder, nt_view_use_state_bool(root, false, &page->modal));
	cli_panel_show_when(builder, page->panel_host, page->modal);
	cli_panel_hide_when(builder, page->composer, page->modal);

	if (!nt_builder_error(builder)) {
		nt_builder_fail(builder, nt_view_set_keymap(page->editor,
			cli_chat_keymap(page->editor)));
		nt_builder_fail(builder, nt_view_set_help_label(page->editor, "Chat"));
		nt_builder_fail(builder, nt_text_field_set_completion(page->editor, 1));
		struct nt_text_style prompt = {0};
		if (cli_output_color_enabled(ctx))
			prompt.foreground = (struct nt_color){NT_COLOR_INDEXED,
				CLI_INPUT_MARKER_INDEX};

		nt_builder_fail(builder, cli_composer_set_marker(page->composer,
			cli_output_color_enabled(ctx) ? "› " : "> ", prompt));
		if (!nt_view_on(page->editor, NT_VIEW_EVENT_ACTION, cli_chat_page_action, page) ||
		    !nt_view_on_full(page->editor, NT_VIEW_EVENT_KEY,
				     &(struct nt_view_listener_options){
					     .flags = NT_VIEW_LISTEN_CAPTURE,
					     NT_VIEW_LISTENER(cli_chat_editor_key, controller)})) {
			nt_builder_fail(builder, NB_ERR_NOMEM);
			return;
		}

		page->ready = 1;
		nt_view_focus(page->editor);
	}
}

static int cli_chat_page_refresh(struct cli_chat_page *page);

static int cli_chat_page_resume(struct nt_view_controller *controller)
{
	struct cli_chat_page *page = (struct cli_chat_page *)controller;
	struct cli_application *ctx = cli_application_from_controller(controller);
	int delivery_rc = cli_event_queue_set_events_enabled(ctx, 1);
	if (delivery_rc)
		return delivery_rc;

	if (ctx->session_history_pending) {
		ctx->session_history_pending = 0;
		int rc = cli_session_history_restore(ctx);
		if (rc)
			return rc;
	}

	int rc = cli_chat_page_refresh(page);
	return rc ? rc : nt_view_focus(page->panel ? page->panel->focus : page->editor);
}

static void cli_chat_page_appear(struct nt_view_controller *controller)
{
	int rc = cli_chat_page_resume(controller);
	if (rc)
		nt_application_stop(nt_view_controller_application(controller), rc);
}

static void cli_chat_page_prepare_deinit(struct nt_view_controller *controller)
{
	struct cli_chat_page *page = (struct cli_chat_page *)controller;
	struct cli_application *ctx = cli_application_from_controller(controller);
	page->ready = 0;
	if (ctx && ctx->chat == page)
		ctx->chat = NULL;
}

static void cli_chat_page_finish_job(struct cli_application *ctx)
{
	int cancelled = nb_cancel_requested(&ctx->input_job->cancel) ||
		nb_atomic_int_load(&ctx->interrupted);
	int result = cli_command_job_finish(ctx->input_job);
	(void)cli_event_queue_drain(ctx);
	if (ctx->chat->command_running) {
		ctx->chat->command_running = 0;
		ctx->chat->cancelling = 0;
		ctx->chat->next_status_update = 0;
		if (result == NB_ERR_CANCELLED || result == NB_ERR_INTERRUPTED)
			cli_command_print_cancelled(ctx);
		else if (result < 0 && (!ctx->chat->command_group ||
		    nt_view_child_count(ctx->chat->command_group) <= 1))
			CMD_ERROR(ctx, "command failed: %s", nb_err_str(
				morph_error_descriptions(), MORPH_ERROR_COUNT, result));

		cli_presentation_command_end(ctx);
		if (result < 0 || cancelled || !ctx->running)
			cli_chat_followup_clear(ctx->chat);

		if (ctx->chat->followup_input) {
			struct cli_chat_page *page = ctx->chat;
			int rc = ctx->running ? cli_chat_command_start_fn(ctx, page->followup_input,
				page->followup_fn, page->followup_data, page->followup_release)
				: NB_ERR_CANCELLED;
			if (!rc)
				page->followup_release = NULL;

			cli_chat_followup_clear(page);
			if (rc)
				CMD_ERROR(ctx, "Could not start selection: %s", nb_err_str(
					morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		}

		return;
	}

	cli_turn_finish(ctx, result);
	char *display NB_CLEANUP(nb_charp_cleanup) = NULL;
	char *pending NB_CLEANUP(nb_charp_cleanup) =
		cli_command_job_take_prompt(ctx->input_job, &display);
	if (pending) {
		cli_presentation_user_input(ctx, display ? display : pending);
		cli_turn_begin(ctx);
		result = cli_command_job_start(ctx->input_job, ctx, pending);
		if (result)
			cli_turn_finish(ctx, result);
	}
}

static int cli_chat_page_refresh(struct cli_chat_page *page)
{
	struct cli_application *ctx = cli_application_from_controller(&page->base);
	if (!page->ready)
		return 0;

	int64_t now = cli_chat_now();
	cli_chat_files_session(page);
	int files_rc = cli_workspace_sidebar_sync(page->files_view);
	if (files_rc)
		return files_rc;

	struct nt_terminal_environment environment = {0};
	(void)nt_application_environment(&ctx->base, &environment);
	int showing = page->files_open && !page->panel;
	int narrow = environment.columns < 100;
	if (narrow) {
		int rc = nt_view_cancel_animation(page->workspace,
			CLI_CHAT_FILES_ANIMATION_CHANNEL, 1);
		if (rc)
			return rc;
	}

	if (cli_workspace_sidebar_focused(page->files_view))
		page->files_focus = 1;
	else if (nt_view_is_focused(page->editor))
		page->files_focus = 0;

	(void)nt_view_set_hidden(page->files_view, !showing || (narrow && !page->files_focus));
	(void)nt_view_set_hidden(page->primary, showing && narrow && page->files_focus);

	if (ctx->jobs) {
		int64_t session = 0;

		if (!runtime_session_current_id(ctx->runtime, &session))
			cli_jobs_model_set_session(ctx->jobs, session);
	}

	int rc = cli_chat_update_activity(page, page->columns, now);
	if (rc)
		return rc;

	if (now / 1000 != ctx->input_status.updated && !(page->panel && page->panel->interaction)) {
		struct permission_policy policy;
		if (!ctx->turn_active && !cli_sessions_running_count(ctx) &&
		    !cli_permissions_policy_get(ctx, &policy)) {
			ctx->input_status.permissions = policy;
			ctx->input_status.permissions_ready = 1;
		}

		int tasks_rc = runtime_task_count_active(ctx->runtime, &ctx->input_status.tasks);
		if (tasks_rc)
			return tasks_rc;

		page->next_status_update = 0;
		(void)runtime_session_model_context_stats(ctx->runtime, NULL,
							  &ctx->input_status.tokens, NULL, NULL,
							  &ctx->input_status.limit);
		const cJSON *model_snapshot = cli_sessions_model_snapshot_borrow(ctx);
		const cJSON *model_limit = cJSON_GetObjectItemCaseSensitive(model_snapshot, "context_limit");
		if (cJSON_IsNumber(model_limit) && model_limit->valuedouble > 0)
			ctx->input_status.limit = model_limit->valueint;

		if (ctx->input_status.limit <= 0)
			ctx->input_status.limit =
				runtime_config_borrow(ctx->runtime)->models.text.context_limit;

		struct credit_summary credits = {0};
		if (!runtime_credit_summary_current_get(ctx->runtime, &credits))
			ctx->input_status.credits = credits.credits;

		ctx->input_status.updated = now / 1000;
		int ultra = 0;
		if (!cli_model_get_mode(ctx, &ultra)) {
			cli_composer_model_set_ultra(&ctx->composer, ultra,
				cli_output_color_enabled(ctx));
			struct nt_text_style prompt = {0};
			if (cli_output_color_enabled(ctx)) {
				prompt.foreground = (struct nt_color){
					NT_COLOR_INDEXED,
					ultra ? CLI_INPUT_ULTRA_INDEX : CLI_INPUT_MARKER_INDEX};
				prompt.attributes = ultra ? NT_STYLE_BOLD : 0;
			}

			cli_composer_set_marker(page->composer,
				ultra ? "» " : cli_output_color_enabled(ctx) ? "› " : "> ", prompt);
		}

		rc = cli_chat_page_footer(page, page->columns);
		if (rc)
			return rc;
	}

	int animation_rc = cli_composer_update(page->composer, now);
	if (animation_rc)
		return animation_rc;

	int timeout = ctx->composer.mode_transition ? 33 : 100;
	int64_t next = page->next_jobs_update;
	if (ctx->turn_active && page->next_status_update > now && page->next_status_update < next)
		next = page->next_status_update;

	if (next > now && next - now < timeout)
		timeout = (int)(next - now);

	nt_application_schedule(&ctx->base, timeout);
	return cli_chat_page_error(page);
}

static int cli_chat_page_event(void *data, struct nt_application *app,
			       const struct nt_event *event)
{
	(void)data;
	struct cli_application *ctx = (struct cli_application *)app;
	if (!cli_chat_active(ctx))
		return 0;

	struct cli_chat_page *page = ctx->chat;
	cli_recap_tick(ctx, cli_recap_now());
	if (nb_atomic_int_load(&ctx->terminate_requested)) {
		ctx->running = 0;
		nt_application_stop(app, 0);
		return 1;
	}

	int modal = page->panel || nt_application_depth(app) > 1;
	if (cli_application_prompt_deferred(ctx) && cli_event_queue_owner_call_pending(ctx) &&
	    !(page->panel && page->panel->interaction)) {
		if (page->panel)
			(void)cli_chat_panel_close(ctx, NB_ERR_CANCELLED);
		else if (!nt_application_transition_pending(app))
			(void)nt_view_controller_dismiss(
				nt_view_controller(nt_window_root_view(nt_application_window(app))),
				0);

		(void)nt_application_wake(app);
		return 0;
	}

	if (event->type == NT_EVENT_WAKE || event->type == NT_EVENT_TICK) {
		int rc = cli_event_queue_drain_batch(ctx);
		if (rc)
			return rc;
	}

	if ((!modal || page->command_running) && cli_command_job_done(ctx->input_job))
		cli_chat_page_finish_job(ctx);

	if (!modal && ctx->resume_requested && !nt_application_transition_pending(app)) {
		ctx->resume_requested = 0;
		(void)cli_resume_show(ctx);
	}

	if (nb_atomic_int_exchange(&ctx->interrupted, 0)) {
		cli_chat_followup_clear(page);
		if (page->panel)
			(void)cli_chat_panel_close(ctx, NB_ERR_CANCELLED);
		else if (modal)
			(void)nt_view_controller_dismiss(
				nt_view_controller(nt_window_root_view(nt_application_window(app))), 0);
		else if (cli_sessions_active(ctx))
			(void)cli_sessions_interrupt(ctx, 0);
		else if (ctx->input_job->active) {
			cli_command_job_cancel(ctx->input_job);
			runtime_cancel_turn(ctx->runtime);
		}
	}

	if (nb_atomic_int_exchange(&ctx->resized, 0))
		nt_application_invalidate(app, NT_INVALIDATE_LAYOUT);

	if (!ctx->running)
		nt_application_stop(app, 0);

	if (page->panel && page->panel->refresh &&
	    (event->type == NT_EVENT_TICK || event->type == NT_EVENT_WAKE ||
	     event->type == NT_EVENT_RESIZE)) {
		int rc = page->panel->refresh(page->panel->data, event);
		if (rc < 0)
			return rc;
	}

	if (page->overlay && page->overlay->refresh &&
	    (event->type == NT_EVENT_TICK || event->type == NT_EVENT_WAKE ||
	     event->type == NT_EVENT_RESIZE)) {
		int rc = page->overlay->refresh(page->overlay->data, event);
		if (rc < 0)
			return rc;
	}

	return cli_chat_page_refresh(page);
}

static int cli_chat_page_init(struct nt_view_controller *controller)
{
	struct cli_chat_page *page = (struct cli_chat_page *)controller;
	char *entry = NULL;
	cli_files_init(&page->files);
	nb_vec_init(&page->history, sizeof(entry));
	nb_vec_init(&page->skill_matches, sizeof(const struct skill_frontmatter *));
	nb_vec_init(&page->questions, sizeof(struct nt_view *));
	page->tools = nb_map_new_with_cap(16);
	return page->tools ? 0 : NB_ERR_NOMEM;
}

static void cli_chat_page_deinit(struct nt_view_controller *controller)
{
	struct cli_chat_page *page = (struct cli_chat_page *)controller;
	cli_files_cleanup(&page->files);
	for (size_t i = 0; i < page->history.len; i++)
		free(*(char **)nb_vec_at(&page->history, i));

	nb_vec_cleanup(&page->history);
	nb_vec_cleanup(&page->skill_matches);
	nb_vec_cleanup(&page->questions);
	nb_map_free(page->tools);
	nb_buf_cleanup(&page->stream);
	nb_buf_cleanup(&page->output);
	nb_buf_cleanup(&page->agent_summary);
	free(page->draft);
	free(page->last_assistant_text);
	free(page->footer_text);
	free(page->activity_text);
	free(page->command_input);
	cli_chat_followup_clear(page);
}

struct nt_application_options cli_chat_options(void)
{
	return (struct nt_application_options){
		.external_signals = 1,
		.terminal_flags = NT_TERMINAL_MOUSE | NT_TERMINAL_PASTE | NT_TERMINAL_FOCUS,
		.input = stdin,
		.output = stdout,
		.event = cli_chat_page_event,
	};
}

int cli_chat_present(struct cli_application *ctx)
{
	if (!ctx || !ctx->input_job || ctx->chat)
		return NB_ERR_INVAL;

	static const struct nt_view_controller_class type = {
		.superclass = &nt_view_controller_base_class,
		.instance_size = sizeof(struct cli_chat_page),
		.init = cli_chat_page_init,
		.prepare_deinit = cli_chat_page_prepare_deinit,
		.deinit = cli_chat_page_deinit,
		.load_view = cli_chat_page_build,
		.handle_event = cli_chat_page_key,
		.view_will_appear = cli_chat_page_appear,
	};
	struct nt_view_controller *controller NB_CLEANUP(cli_application_controller_cleanup) = NULL;
	int rc = nt_view_controller_create(&type, &controller);
	if (rc)
		return rc;

	struct cli_chat_page *page = (struct cli_chat_page *)controller;
	rc = nt_view_controller_set_tick_interval(controller, 100);
	if (!rc)
		rc = nt_application_present_view_controller(&ctx->base, &controller);

	if (!rc) {
		ctx->chat = page;
		cli_feed_set_hidden(ctx, 1);
	}

	return rc;
}
