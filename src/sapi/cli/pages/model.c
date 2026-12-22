#include "sapi/cli/pages/model.h"
#include <nb/err.h>
#include "runtime/runtime.h"
#include "sapi/cli/application.h"
#include "sapi/cli/application_internal.h"
#include "sapi/cli/presentation/output.h"
#include "sapi/cli/components/selector.h"
#include "sapi/cli/pages/chat.h"
#include "sapi/cli/models/composer.h"
#include "sapi/cli/services/sessions.h"
#include "sapi/cli/services/event_queue.h"
#include "cJSON.h"
#include "config/models.h"
#include "sapi/cli/presentation/model_options.h"
#include "sapi/cli/services/model_selection.h"
#include <nb/str.h>
#include <nb/cleanup.h>
#include <nothing/tui/terminal/text.h>

static int cli_model_publish_mode(struct cli_application *ctx, void *opaque)
{
	int ultra = *(const int *)opaque;
	cli_composer_model_set_ultra(&ctx->composer, ultra, cli_output_color_enabled(ctx));
	ctx->input_status.updated = 0;
	CMD_OK(ctx, "model mode: %s", ultra ? "ultra" : "normal");
	return 0;
}

int cli_model_set_mode(struct cli_application *ctx, int ultra)
{
	int rc;
	if (ctx->sessions) {
		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		const char *scope = cli_sessions_current_id(ctx) > 0
			? "session_and_defaults" : "defaults";
		if (!params || !cJSON_AddBoolToObject(params, "ultra", ultra) ||
		    !cJSON_AddStringToObject(params, "scope", scope))
			return NB_ERR_NOMEM;

		rc = cli_sessions_request_current(ctx, "model.update", params, NULL);
	} else
		rc = runtime_model_set_ultra(ctx->runtime, ultra);
	if (!rc) {
		return ctx->events ? cli_event_queue_call_owner(ctx, cli_model_publish_mode,
			&ultra) : cli_model_publish_mode(ctx, &ultra);
	} else {
		CMD_ERROR(ctx, "model mode change failed: %s",
			  nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
	}

	return rc;
}

int cli_model_get_mode(struct cli_application *ctx, int *ultra)
{
	if (!ctx || !ultra)
		return NB_ERR_INVAL;

	if (!ctx->sessions)
		return runtime_model_get_ultra(ctx->runtime, ultra);

	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc;
	if (cli_sessions_current_id(ctx) > 0)
		rc = cli_sessions_request_current(ctx, "model.get", NULL, &result);
	else {
		cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!params || !cJSON_AddStringToObject(params, "scope", "defaults"))
			return NB_ERR_NOMEM;

		rc = cli_sessions_request(ctx, "model.get", params, &result);
	}
	if (!rc)
		*ultra = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result, "ultra"));

	return rc;
}

static void cli_model_apply(struct cli_application *ctx, size_t selection)
{
	int rc = cli_chat_command_start(ctx, selection ? "/model ultra" : "/model normal");
	if (rc)
		CMD_ERROR(ctx, "model mode change failed: %s",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
}

static const struct cli_selector_choice cli_model_modes[] = {
	{"Normal", "Delegate only when explicitly requested."},
	{"Ultra", "Proactively collaborate with parallel agents."},
};

static int cli_model_mode_present(struct cli_application *ctx, int current, const char *model)
{
	char *safe NB_CLEANUP(nb_charp_cleanup) =
		nt_sanitize_dup(model, strlen(model), NT_TEXT_SINGLE_LINE, NULL);
	if (!safe)
		return NB_ERR_NOMEM;

	char subtitle[256] = "  ";
	nt_terminal_copy_ellipsized_display_width(subtitle + 2, sizeof(subtitle) - 2, safe, 48, 0);
	return cli_selector_show(ctx, "  Select Model Mode", subtitle, NULL, cli_model_modes,
				 NB_ARRAY_SIZE(cli_model_modes), current, cli_model_apply);
}

int cli_model_show(struct cli_application *ctx)
{
	int current = 0;
	int rc = cli_model_get_mode(ctx, &current);
	if (rc)
		return rc;

	struct session session = {0};
	rc = runtime_session_current(ctx->runtime, &session);
	return rc ? rc : cli_model_mode_present(ctx, current, session.model);
}

int cli_model_mode_show(struct cli_application *ctx, const struct cli_model_snapshot *snapshot)
{
	const char *model = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(snapshot->data, "model"));
	return cli_model_mode_present(ctx,
		cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(snapshot->data, "ultra")),
		model ? model : "");
}

struct cli_model_picker {
	struct cli_model_snapshot snapshot;
	struct cli_selector_tab tabs[CONFIG_MODEL_KIND_COUNT + 1];
};

struct cli_model_pick {
	int64_t session_id;
	const char *type;
	char key[CONFIG_MODEL_KEY_MAX];
};

static const char *cli_model_text(const cJSON *object, const char *key)
{
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
	return text ? text : "";
}

static void cli_model_picker_release(void *data)
{
	struct cli_model_picker *picker = data;
	cli_model_snapshot_cleanup(&picker->snapshot);
	free(picker);
}

static void cli_model_picker_cleanup(struct cli_model_picker **owner)
{
	if (*owner)
		cli_model_picker_release(*owner);

	*owner = NULL;
}

static void cli_model_pick_cleanup(struct cli_model_pick **owner)
{
	free(*owner);
	*owner = NULL;
}

static int cli_model_pick_run(struct cli_application *ctx, const char *input, void *data)
{
	struct cli_model_pick *pick NB_CLEANUP(cli_model_pick_cleanup) = data;
	if (!input)
		return NB_ERR_INVAL;

	struct cli_model_snapshot snapshot NB_CLEANUP(cli_model_snapshot_cleanup) = {0};
	int rc = cli_model_selection_apply(ctx, pick->session_id, pick->type, pick->key,
		NULL, &snapshot);
	if (rc) {
		CMD_ERROR(ctx, "model change failed: %s",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		return rc;
	}

	CMD_OK(ctx, "%s model selected: %s", pick->type,
		pick->key[0] ? pick->key : "Configured default");
	return NB_OK;
}

static int cli_model_pick_start(struct cli_application *ctx, struct cli_model_picker *picker,
				size_t kind, size_t index)
{
	const char *type = config_model_type_name(kind);
	const cJSON *catalog = cJSON_GetObjectItemCaseSensitive(picker->snapshot.data,
		"model_catalog");
	const cJSON *entry = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(catalog, type),
		(int)index);
	if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured"))) {
		CMD_ERROR(ctx, "This model is not configured. Choose another option.");
		return cli_model_picker_show(ctx, &picker->snapshot, type);
	}

	struct cli_model_pick *pick NB_CLEANUP(cli_model_pick_cleanup) = calloc(1, sizeof(*pick));
	if (!pick)
		return NB_ERR_NOMEM;

	pick->session_id = picker->snapshot.session_id;
	pick->type = type;
	int rc = nb_str_copy_to(nb_str_from_cstr(cli_model_text(entry, "key")),
		pick->key, sizeof(pick->key));
	if (!rc)
		rc = cli_chat_command_start_fn(ctx, "/model selection", cli_model_pick_run,
			pick, free);

	if (!rc)
		pick = NULL;

	return rc;
}

static void cli_model_picker_apply(struct cli_application *ctx, size_t selected, void *data)
{
	struct cli_model_picker *picker = data;
	int64_t current = cli_sessions_current_id(ctx);
	if (!ctx->sessions)
		runtime_session_current_id(ctx->runtime, &current);

	if (current != picker->snapshot.session_id) {
		CMD_ERROR(ctx, "The conversation changed. Open /model again.");
		return;
	}

	size_t kind = 0;
	while (kind < CONFIG_MODEL_KIND_COUNT && selected >= picker->tabs[kind + 1].first)
		kind++;

	size_t index = selected - picker->tabs[kind].first;
	if (kind == CONFIG_MODEL_KIND_COUNT) {
		cli_model_apply(ctx, index);
		return;
	}

	int rc = cli_model_pick_start(ctx, picker, kind, index);
	if (rc)
		CMD_ERROR(ctx, "model selection failed: %s",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
}

#define CLI_MODEL_OPTIONS_MAX (CONFIG_MODEL_KIND_COUNT * (CONFIG_MODEL_ALIASES_MAX + 1))

struct cli_model_labels {
	nb_buf text;
	size_t labels[CLI_MODEL_OPTIONS_MAX], descriptions[CLI_MODEL_OPTIONS_MAX];
	size_t count;
};

static void cli_model_labels_cleanup(struct cli_model_labels *labels)
{
	nb_buf_destroy(&labels->text);
}

static int cli_model_tab(struct cli_selector_tab *tab, struct cli_model_labels *labels,
			 const cJSON *data, size_t kind)
{
	static const char *const titles[] = {"Text", "Image", "Video", "Audio"};
	const char *type = config_model_type_name(kind);
	const cJSON *catalog = cJSON_GetObjectItemCaseSensitive(data, "model_catalog");
	const cJSON *entries = cJSON_GetObjectItemCaseSensitive(catalog, type);
	const cJSON *keys = cJSON_GetObjectItemCaseSensitive(data, "model_keys");
	const char *key = cli_model_text(keys, type);
	size_t count = (size_t)cJSON_GetArraySize(entries);
	if (!count || count > CONFIG_MODEL_ALIASES_MAX + 1)
		return NB_ERR_PROTOCOL;

	*tab = (struct cli_selector_tab){.label = titles[kind], .first = labels->count,
		.count = count, .current = -1};
	const cJSON *entry, *selected = NULL;
	cJSON_ArrayForEach (entry, entries) {
		size_t index = labels->count++;
		if (!strcmp(cli_model_text(entry, "key"), key)) {
			selected = entry;
			if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured")))
				tab->current = (int)(index - tab->first);
		}

		labels->labels[index] = labels->text.len;
		int rc = cli_model_option_label(entries, entry, &labels->text);
		if (rc || !nb_buf_append_char(&labels->text, '\0'))
			return rc ? rc : NB_ERR_NOMEM;

		labels->descriptions[index] = labels->text.len;
		rc = cli_model_option_summary(entry, &labels->text);
		if (rc || !nb_buf_append_char(&labels->text, '\0'))
			return rc ? rc : NB_ERR_NOMEM;
	}

	if (!selected)
		tab->subtitle = "  Saved model unavailable. Choose a replacement.";
	else if (kind == CONFIG_MODEL_TEXT && cJSON_HasObjectItem(data, "raw_connection")) {
		tab->current = -1;
		tab->subtitle = "  Using a raw model ID. Select a model to replace it.";
	}

	return NB_OK;
}

int cli_model_picker_show(struct cli_application *ctx, const struct cli_model_snapshot *snapshot,
	const char *type)
{
	int initial = config_model_type_index(type);
	if (initial < 0)
		return initial;

	struct cli_model_picker *picker NB_CLEANUP(cli_model_picker_cleanup) =
		calloc(1, sizeof(*picker));
	if (!picker)
		return NB_ERR_NOMEM;

	picker->snapshot.session_id = snapshot->session_id;
	picker->snapshot.data = cJSON_Duplicate(snapshot->data, true);
	if (!picker->snapshot.data)
		return NB_ERR_NOMEM;

	struct cli_model_labels labels NB_CLEANUP(cli_model_labels_cleanup) = {0};
	for (size_t kind = 0; kind < CONFIG_MODEL_KIND_COUNT; kind++) {
		int rc = cli_model_tab(&picker->tabs[kind], &labels, snapshot->data, kind);
		if (rc)
			return rc;
	}

	struct cli_selector_choice choices[CLI_MODEL_OPTIONS_MAX + NB_ARRAY_SIZE(cli_model_modes)];
	for (size_t i = 0; i < labels.count; i++)
		choices[i] = (struct cli_selector_choice){labels.text.ptr + labels.labels[i],
			labels.text.ptr + labels.descriptions[i]};

	picker->tabs[CONFIG_MODEL_KIND_COUNT] = (struct cli_selector_tab){
		.label = "Mode", .first = labels.count, .count = NB_ARRAY_SIZE(cli_model_modes),
		.current = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(snapshot->data, "ultra")),
	};
	memcpy(choices + labels.count, cli_model_modes, sizeof(cli_model_modes));
	struct cli_selector_options options = {
		.title = "  Models", .tabs = picker->tabs, .tab_count = NB_ARRAY_SIZE(picker->tabs),
		.tab_index = (size_t)initial, .choices = choices,
		.count = labels.count + NB_ARRAY_SIZE(cli_model_modes),
		.apply = cli_model_picker_apply, .data = picker, .release = cli_model_picker_release,
	};
	int rc = cli_selector_show_options(ctx, &options);
	if (!rc)
		picker = NULL;

	return rc;
}
