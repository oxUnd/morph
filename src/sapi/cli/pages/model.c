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

static int cli_model_mode_present(struct cli_application *ctx, int current, const char *model)
{
	static const struct cli_selector_choice choices[] = {
		{"Normal", "Delegate only when explicitly requested."},
		{"Ultra", "Proactively collaborate with parallel agents."},
	};
	char *safe NB_CLEANUP(nb_charp_cleanup) =
		nt_sanitize_dup(model, strlen(model), NT_TEXT_SINGLE_LINE, NULL);
	if (!safe)
		return NB_ERR_NOMEM;

	char subtitle[256] = "  ";
	nt_terminal_copy_ellipsized_display_width(subtitle + 2, sizeof(subtitle) - 2, safe, 48, 0);
	return cli_selector_show(ctx, "  Select Model Mode", subtitle, NULL, choices, 2, current,
				 cli_model_apply);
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
	char type[8];
	int types;
};

struct cli_model_pick {
	int64_t session_id;
	char type[8];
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

static int cli_model_picker_present(struct cli_application *ctx,
	const struct cli_model_snapshot *snapshot, const char *type, int types);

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

	int rc;
	if (picker->types) {
		rc = cli_model_picker_present(ctx, &picker->snapshot,
			config_model_type_name(selected), 0);
	} else if (!selected) {
		rc = cli_model_picker_present(ctx, &picker->snapshot, picker->type, 1);
	} else {
		const cJSON *options = cJSON_GetObjectItemCaseSensitive(
			cJSON_GetObjectItemCaseSensitive(picker->snapshot.data, "model_catalog"),
			picker->type);
		if (selected > (size_t)cJSON_GetArraySize(options)) {
			rc = cli_chat_command_start(ctx, "/model mode");
		} else {
			const cJSON *entry = cJSON_GetArrayItem(options, (int)selected - 1);
			if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured"))) {
				CMD_ERROR(ctx, "This model is not configured. Choose another option.");
				rc = cli_model_picker_present(ctx, &picker->snapshot, picker->type, 0);
			} else {
				struct cli_model_pick *pick NB_CLEANUP(cli_model_pick_cleanup) =
					calloc(1, sizeof(*pick));
				if (!pick) {
					CMD_ERROR(ctx, "Could not allocate model selection.");
					return;
				}

				pick->session_id = picker->snapshot.session_id;
				rc = nb_str_copy_to(nb_str_from_cstr(picker->type),
					pick->type, sizeof(pick->type));
				if (!rc)
					rc = nb_str_copy_to(nb_str_from_cstr(cli_model_text(entry, "key")),
						pick->key, sizeof(pick->key));

				if (!rc)
					rc = cli_chat_command_start_fn(ctx, "/model selection",
						cli_model_pick_run, pick, free);

				if (!rc)
					pick = NULL;
			}
		}
	}

	if (rc)
		CMD_ERROR(ctx, "model selection failed: %s",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
}

static int cli_model_picker_present(struct cli_application *ctx,
	const struct cli_model_snapshot *snapshot, const char *type, int types)
{
	struct cli_model_picker *picker NB_CLEANUP(cli_model_picker_cleanup) =
		calloc(1, sizeof(*picker));
	if (!picker)
		return NB_ERR_NOMEM;

	picker->snapshot.session_id = snapshot->session_id;
	picker->snapshot.data = cJSON_Duplicate(snapshot->data, true);
	picker->types = types;
	int rc = nb_str_copy_to(nb_str_from_cstr(type), picker->type, sizeof(picker->type));
	if (!picker->snapshot.data || rc)
		return rc ? rc : NB_ERR_NOMEM;

	const cJSON *catalog = cJSON_GetObjectItemCaseSensitive(snapshot->data, "model_catalog");
	const cJSON *entries = cJSON_GetObjectItemCaseSensitive(catalog, type);
	const char *selected_key = cli_model_text(
		cJSON_GetObjectItemCaseSensitive(snapshot->data, "model_keys"), type);
	struct cli_selector_choice choices[CONFIG_MODEL_ALIASES_MAX + 3] = {0};
	size_t label_offsets[CONFIG_MODEL_ALIASES_MAX + 3] = {0};
	size_t description_offsets[CONFIG_MODEL_ALIASES_MAX + 3] = {0};
	nb_buf labels NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf descriptions NB_CLEANUP(nb_buf_destroy) = {0};
	int current = -1;
	size_t count = types ? CONFIG_MODEL_KIND_COUNT : (size_t)cJSON_GetArraySize(entries) + 2;
	if (!count || count > NB_ARRAY_SIZE(choices))
		return NB_ERR_TOO_BIG;

	char title[64];
	if (types)
		snprintf(title, sizeof(title), "  Select Model Type");
	else
		snprintf(title, sizeof(title), "  Select %s Model", !strcmp(type, "text") ? "Text"
			: !strcmp(type, "image") ? "Image" : !strcmp(type, "video") ? "Video" : "Audio");

	if (types) {
		for (size_t index = 0; index < count; index++) {
			const char *kind = config_model_type_name(index);
			choices[index] = (struct cli_selector_choice){kind,
				"Choose a configured model for this conversation."};
			if (!strcmp(kind, type))
				current = (int)index;
		}
	} else {
		choices[0] = (struct cli_selector_choice){"Change model type...",
			"Select Text, Image, Video or Audio."};
		choices[count - 1] = (struct cli_selector_choice){"Collaboration mode...",
			"Normal and Ultra control agent collaboration, separately from the model."};
		for (int index = 0; index < cJSON_GetArraySize(entries); index++) {
			const cJSON *entry = cJSON_GetArrayItem(entries, index);
			const char *key = cli_model_text(entry, "key");
			size_t label_offset = labels.len;
			size_t description_offset = descriptions.len;
			bool configured = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured"));
			if (!nb_buf_printf(&labels, "%s%s  -  %s%c",
				key[0] ? key : "Configured default", configured ? "" : " (not configured)",
				cli_model_text(entry, "model"), '\0') ||
			    (cli_model_option_description(entry, &descriptions) != NB_OK ||
				!nb_buf_append_char(&descriptions, '\0')))
				return NB_ERR_NOMEM;

			label_offsets[(size_t)index + 1] = label_offset;
			description_offsets[(size_t)index + 1] = description_offset;
			if (!strcmp(selected_key, key))
				current = index + 1;
		}

		for (size_t index = 1; index + 1 < count; index++)
			choices[index] = (struct cli_selector_choice){labels.ptr + label_offsets[index],
				descriptions.ptr + description_offsets[index]};

		const cJSON *selected = cli_model_selection_entry(snapshot->data, type, selected_key);
		if (!strcmp(type, "text") && !selected_key[0] && selected &&
		    strcmp(cli_model_text(selected, "model"), cli_model_text(snapshot->data, "model")))
			current = -1;
	}

	const char *entry_state = !types && !cli_model_selection_entry(snapshot->data, type, selected_key)
		? "Saved model unavailable. Select a configured option to recover."
		: "Changes apply to this conversation. Esc keeps the current selection.";
	struct cli_selector_options options = {
		.title = title, .subtitle = entry_state,
		.detail = "Configured choices only. /model status shows all current selections.",
		.choices = choices, .count = count, .current = current,
		.apply = cli_model_picker_apply, .data = picker, .release = cli_model_picker_release,
	};
	rc = cli_selector_show_options(ctx, &options);
	if (!rc)
		picker = NULL;

	return rc;
}

int cli_model_picker_show(struct cli_application *ctx, const struct cli_model_snapshot *snapshot,
	const char *type)
{
	return cli_model_picker_present(ctx, snapshot, type, 0);
}
