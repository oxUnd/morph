#include "sapi/cli/commands/model.h"

#include "sapi/cli/application.h"
#include "sapi/cli/commands/registry.h"
#include "sapi/cli/services/model_selection.h"
#include "sapi/cli/services/sessions.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/pages/model.h"
#include "sapi/cli/pages/chat.h"
#include "sapi/cli/presentation/command_output.h"
#include "sapi/cli/presentation/model_options.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/presentation/status.h"
#include "runtime/runtime.h"
#include "config/models.h"
#include "errors.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/buf.h>
#include <string.h>

struct cli_model_command_presentation {
	struct cli_model_snapshot *snapshot;
	const char *type;
	int mode;
};

static const char *cli_model_command_text(const cJSON *object, const char *name)
{
	const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, name));
	return value ? value : "";
}

static int cli_model_command_line(struct cli_application *ctx, const char *label, const char *value)
{
	char *safe_label NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		label, strlen(label), MORPH_TERMINAL_TEXT_SINGLE_LINE, NULL);
	char *safe_value NB_CLEANUP(nb_charp_cleanup) = morph_terminal_sanitize_dup(
		value, strlen(value), MORPH_TERMINAL_TEXT_SINGLE_LINE, NULL);
	if (!safe_label || !safe_value)
		return NB_ERR_NOMEM;

	if (cli_chat_active(ctx)) {
		const struct cli_output_segment parts[] = {
			{.text = safe_label}, {.text = ": "}, {.text = safe_value},
		};
		return cli_command_output_segments(ctx, parts, NB_ARRAY_SIZE(parts), 0, 1);
	}

	const struct cli_output_field field = {
		.label = safe_label, .text = safe_value, .separator = ":", .indent = 2,
	};
	return cli_command_output_fields(ctx, &field, 1);
}

static int cli_model_command_status(struct cli_application *ctx, const cJSON *snapshot)
{
	nb_buf summary NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_printf(&summary, "%s | mode: %s", cli_model_command_text(snapshot, "model"),
		cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(snapshot, "ultra")) ? "ultra" : "normal"))
		return NB_ERR_NOMEM;

	int rc = cli_model_command_line(ctx, "current model", nb_buf_cstr(&summary));
	const cJSON *keys = cJSON_GetObjectItemCaseSensitive(snapshot, "model_keys");
	const cJSON *media = cJSON_GetObjectItemCaseSensitive(snapshot, "media");
	for (size_t index = 0; index < CONFIG_MODEL_KIND_COUNT && !rc; index++) {
		const char *type = config_model_type_name(index);
		const char *key = cli_model_command_text(keys, type);
		const cJSON *entry = cli_model_selection_entry(snapshot, type, key);
		const cJSON *bound = cJSON_GetArrayItem(media, (int)index);
		const char *model = index ? cli_model_command_text(bound, "model")
			: cli_model_command_text(snapshot, "model");
		const char *state = !entry ? "unavailable - choose another key or --default"
			: cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured"))
				? "selected" : "not configured";
		int raw = !index && !key[0] && entry &&
			strcmp(model, cli_model_command_text(entry, "model"));
		nb_buf value NB_CLEANUP(nb_buf_destroy) = {0};
		if (!nb_buf_printf(&value, "%s | %s | %s | %s", key[0] ? key
			: raw ? "Raw model override" : "Configured default",
			entry ? model : "", cli_model_command_text(bound, "provider"), state))
			return NB_ERR_NOMEM;

		rc = cli_model_command_line(ctx, type, nb_buf_cstr(&value));
	}

	return rc;
}

static int cli_model_command_list(struct cli_application *ctx, const cJSON *snapshot,
	const char *requested_type)
{
	const cJSON *catalog = cJSON_GetObjectItemCaseSensitive(snapshot, "model_catalog");
	for (size_t index = 0; index < CONFIG_MODEL_KIND_COUNT; index++) {
		const char *type = config_model_type_name(index);
		if (requested_type && strcmp(type, requested_type))
			continue;

		const cJSON *entries = cJSON_GetObjectItemCaseSensitive(catalog, type);
		for (const cJSON *entry = entries ? entries->child : NULL; entry; entry = entry->next) {
			nb_buf label NB_CLEANUP(nb_buf_destroy) = {0};
			nb_buf description NB_CLEANUP(nb_buf_destroy) = {0};
			const char *key = cli_model_command_text(entry, "key");
			if (!nb_buf_printf(&label, "%s/%s", type, key[0] ? key : "Configured default") ||
			    !nb_buf_printf(&description, "%s%s | ", cli_model_command_text(entry, "model"),
				cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured"))
					? "" : " (not configured)"))
				return NB_ERR_NOMEM;

			int rc = cli_model_option_description(entry, &description);
			if (!rc)
				rc = cli_model_command_line(ctx, nb_buf_cstr(&label), nb_buf_cstr(&description));

			if (rc)
				return rc;
		}
	}

	return NB_OK;
}

static int cli_model_command_present(struct cli_application *ctx, void *data)
{
	struct cli_model_command_presentation *view = data;
	int64_t selected = 0;
	int rc = ctx->sessions ? (selected = cli_sessions_current_id(ctx), NB_OK)
		: runtime_session_current_id(ctx->runtime, &selected);
	if (rc || selected != view->snapshot->session_id)
		return rc ? rc : NB_ERR_CANCELLED;

	return view->mode ? cli_model_mode_show(ctx, view->snapshot)
		: cli_model_picker_show(ctx, view->snapshot, view->type);
}

int cli_model_command_policy(int argc, char **argv)
{
	return argc >= 2 && (!strcmp(argv[1], "status") || !strcmp(argv[1], "list"))
		? CLI_COMMAND_DURING_TURN : 0;
}

int cli_model_command(struct cli_application *ctx, int argc, char **argv)
{
	const char *argument = cli_cmd_arg_borrow(argc, argv, 1);
	const char *selection = cli_cmd_arg_borrow(argc, argv, 2);
	const char *type = argument && config_model_type_supported(argument) ? argument : "text";
	int typed = argument && config_model_type_supported(argument);
	int mode = argument && !strcmp(argument, "mode");
	int status = argument && !strcmp(argument, "status");
	int list = argument && !strcmp(argument, "list");
	int raw_command = argument && !strcmp(argument, "raw");
	if (argc > 3 || (selection && !(typed || list || raw_command)) ||
	    (list && selection && !config_model_type_supported(selection)) ||
	    (raw_command && !selection) || (argument && !strcmp(argument, "vision"))) {
		CMD_ERROR(ctx, "usage: /model [text|image|video|audio [key|--default]|status|list [type]|mode|normal|ultra|raw id]");
		return NB_ERR_INVAL;
	}

	if (argument && (!strcmp(argument, "normal") || !strcmp(argument, "ultra")))
		return cli_model_set_mode(ctx, !strcmp(argument, "ultra"));

	struct cli_model_snapshot snapshot NB_CLEANUP(cli_model_snapshot_cleanup) = {0};
	int rc = cli_model_selection_read(ctx, &snapshot);
	if (rc) {
		CMD_ERROR(ctx, "Could not load model choices: %s",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		return rc;
	}

	const char *raw = raw_command ? selection
		: argument && !typed && !status && !list && !mode ? argument : NULL;
	if (raw || (typed && selection)) {
		struct cli_model_snapshot changed NB_CLEANUP(cli_model_snapshot_cleanup) = {0};
		const char *key = selection && !strcmp(selection, "--default") ? "" : selection;
		rc = cli_model_selection_apply(ctx, snapshot.session_id, type, raw ? NULL : key,
			raw, &changed);
		if (rc) {
			CMD_ERROR(ctx, "model change failed: %s",
				nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
			return rc;
		}

		CMD_OK(ctx, "model switched to: %s", raw ? raw : key[0] ? key : "Configured default");
		if (raw)
			cli_model_command_line(ctx, "selection", "Temporary raw model ID on the current connection");

		return cli_model_command_status(ctx, changed.data);
	}

	if (list)
		return cli_model_command_list(ctx, snapshot.data, selection);

	if (status || ctx->presentation_mode != CLI_PRESENT_INTERACTIVE ||
	    !cli_application_tui_borrow(ctx))
		return cli_model_command_status(ctx, snapshot.data);

	struct cli_model_command_presentation view = {.snapshot = &snapshot, .type = type, .mode = mode};
	return ctx->events ? cli_event_queue_call_owner(ctx, cli_model_command_present, &view)
		: cli_model_command_present(ctx, &view);
}
