#include "sapi/cli/presentation/model_options.h"

#include "cJSON.h"
#include <nb/err.h>
#include <string.h>

static const char *cli_model_options_text(const cJSON *entry, const char *key)
{
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, key));
	return text ? text : "";
}

static int cli_model_options_limit(const cJSON *controls, const char *name)
{
	const cJSON *number = cJSON_GetObjectItemCaseSensitive(controls, name);
	return cJSON_IsNumber(number) ? number->valueint : 0;
}

static void cli_model_options_clip_limits(nb_buf *out, const char *label, int minimum, int maximum,
					  int total)
{
	if (!minimum && !maximum && !total)
		return;

	nb_buf_printf(out, " | %s references", label);
	if (minimum)
		nb_buf_printf(out, " min %ds", minimum);

	if (maximum)
		nb_buf_printf(out, " max %ds", maximum);

	if (total)
		nb_buf_printf(out, " total %ds", total);
}

static void cli_model_options_references(const cJSON *controls, nb_buf *out)
{
	if (!cJSON_HasObjectItem(controls, "max_total_references"))
		return;

	nb_buf_printf(out, " | Reference limits: images %d, videos %d, audio %d, total %d",
		      cli_model_options_limit(controls, "max_reference_images"),
		      cli_model_options_limit(controls, "max_reference_videos"),
		      cli_model_options_limit(controls, "max_reference_audios"),
		      cli_model_options_limit(controls, "max_total_references"));
	cli_model_options_clip_limits(
		out, "Video", cli_model_options_limit(controls, "reference_video_min_seconds"),
		cli_model_options_limit(controls, "reference_video_max_seconds"),
		cli_model_options_limit(controls, "reference_video_total_seconds"));
	int edit = cli_model_options_limit(controls, "reference_video_edit_min_seconds");
	if (edit)
		nb_buf_printf(out, " | Video edit min %ds", edit);

	cli_model_options_clip_limits(
		out, "Audio", cli_model_options_limit(controls, "reference_audio_min_seconds"),
		cli_model_options_limit(controls, "reference_audio_max_seconds"),
		cli_model_options_limit(controls, "reference_audio_total_seconds"));
	static const char *const features[] = {"supports_edit", "supports_mask",
					       "supports_background"};
	for (size_t i = 0; i < sizeof(features) / sizeof(features[0]); i++) {
		const cJSON *feature = cJSON_GetObjectItemCaseSensitive(controls, features[i]);
		if (cJSON_IsBool(feature))
			nb_buf_printf(out, " | %s: %s", features[i] + strlen("supports_"),
				      cJSON_IsTrue(feature) ? "yes" : "no");
	}
}

int cli_model_option_label(const cJSON *entries, const cJSON *entry, nb_buf *out)
{
	const char *model = cli_model_options_text(entry, "model");
	const char *key = cli_model_options_text(entry, "key");
	if (!*model) {
		nb_buf_printf(out, "%s  (not configured)", *key ? key : "Default");
		return nb_buf_status(out);
	}

	nb_buf_append_cstr(out, model);
	if (!*key)
		nb_buf_append_cstr(out, "  (default)");
	else {
		const cJSON *other;
		cJSON_ArrayForEach (other, entries) {
			const char *name = cli_model_options_text(other, "model");
			if (other != entry && !strcmp(model, name)) {
				nb_buf_printf(out, "  [%s]", key);
				break;
			}
		}
	}

	return nb_buf_status(out);
}

int cli_model_option_summary(const cJSON *entry, nb_buf *out)
{
	const char *key = cli_model_options_text(entry, "key");
	const char *provider = cli_model_options_text(entry, "provider");
	const char *adapter = cli_model_options_text(entry, "adapter");
	if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "configured")))
		return nb_buf_append_cstr(out, "Set a model in config.toml to enable this option.")
			? NB_OK : NB_ERR_NOMEM;

	if (*key)
		nb_buf_printf(out, "Alias: %s  ·  ", key);

	nb_buf_printf(out, "Provider: %s", *provider ? provider : "default");

	if (*adapter && strcmp(adapter, provider))
		nb_buf_printf(out, "  ·  Adapter: %s", adapter);

	const cJSON *controls = cJSON_GetObjectItemCaseSensitive(entry, "controls");
	if (cJSON_HasObjectItem(controls, "max_total_references")) {
		int total = cli_model_options_limit(controls, "max_total_references");
		nb_buf_printf(out, "  ·  Reference limits: %d", total);
		if (cli_model_options_limit(controls, "max_reference_videos") ||
		    cli_model_options_limit(controls, "max_reference_audios"))
			nb_buf_printf(out, " (%d images, %d videos, %d audio)",
				cli_model_options_limit(controls, "max_reference_images"),
				cli_model_options_limit(controls, "max_reference_videos"),
				cli_model_options_limit(controls, "max_reference_audios"));

		const cJSON *mask = cJSON_GetObjectItemCaseSensitive(controls, "supports_mask");
		if (cJSON_IsBool(mask))
			nb_buf_printf(out, "  ·  mask: %s", cJSON_IsTrue(mask) ? "yes" : "no");
	}

	return nb_buf_status(out);
}

int cli_model_option_description(const cJSON *entry, nb_buf *out)
{
	if (!entry || !out)
		return NB_ERR_INVAL;

	nb_buf_printf(out, "Provider: %s", cli_model_options_text(entry, "provider"));
	const char *adapter = cli_model_options_text(entry, "adapter");
	if (adapter[0])
		nb_buf_printf(out, " | Adapter: %s", adapter);

	const cJSON *controls = cJSON_GetObjectItemCaseSensitive(entry, "controls");
	cli_model_options_references(controls, out);
	const cJSON *ratios = cJSON_GetObjectItemCaseSensitive(controls, "ratios");
	const cJSON *ratio;
	cJSON_ArrayForEach (ratio, ratios) {
		if (cJSON_IsString(ratio))
			nb_buf_printf(out, "%s%s", ratio == ratios->child ? " | Ratios: " : ", ",
				      ratio->valuestring);
	}

	const char *default_size = cli_model_options_text(controls, "default_size");
	if (default_size[0])
		nb_buf_printf(out, " | Default size: %s", default_size);

	int duration_default = cli_model_options_limit(controls, "default_duration");
	if (duration_default)
		nb_buf_printf(out, " | Default duration: %ds", duration_default);

	if (cli_model_options_limit(controls, "max_duration"))
		nb_buf_printf(out, " | Duration: %d-%ds",
			      cli_model_options_limit(controls, "min_duration"),
			      cli_model_options_limit(controls, "max_duration"));

	const cJSON *sizes = cJSON_GetObjectItemCaseSensitive(controls, "sizes");
	if (cJSON_GetArraySize(sizes))
		nb_buf_append_cstr(out, " | Formats: ");

	for (const cJSON *size = sizes ? sizes->child : NULL; size; size = size->next)
		nb_buf_printf(out, "%s%s", size == sizes->child ? "" : ", ",
			cli_model_options_text(size, "label"));

	const cJSON *durations = cJSON_GetObjectItemCaseSensitive(controls, "durations");
	if (cJSON_GetArraySize(durations))
		nb_buf_printf(out, " | %s: ",
			!strcmp(cli_model_options_text(controls, "duration_mode"), "target")
				? "Target seconds" : "Seconds");

	for (const cJSON *duration = durations ? durations->child : NULL;
	     duration; duration = duration->next)
		nb_buf_printf(out, "%s%.0f", duration == durations->child ? "" : ", ",
			duration->valuedouble);

	if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "seed")))
		nb_buf_append_cstr(out, " | Seed supported");

	const cJSON *cost = cJSON_GetObjectItemCaseSensitive(entry, "estimated_cost");
	if (cJSON_IsNumber(cost)) {
		const char *unit =
			cJSON_HasObjectItem(controls, "supports_edit") ? "megapixel" : "second";
		nb_buf_printf(out, " | Estimated unit cost: %.4f per %s", cost->valuedouble, unit);
		const cJSON *credits = cJSON_GetObjectItemCaseSensitive(entry, "estimated_credits");
		if (cJSON_IsNumber(credits))
			nb_buf_printf(out, " (%.0f credits)", credits->valuedouble);
	}

	return nb_buf_ok(out) ? NB_OK : NB_ERR_NOMEM;
}
