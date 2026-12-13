#include "sapi/cli/presentation/model_options.h"

#include "cJSON.h"
#include <nb/err.h>
#include <string.h>

static const char *cli_model_options_text(const cJSON *entry, const char *key)
{
	const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, key));
	return text ? text : "";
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
	if (cJSON_IsNumber(cost))
		nb_buf_printf(out, " | Estimated unit cost: %.4f", cost->valuedouble);

	return nb_buf_ok(out) ? NB_OK : NB_ERR_NOMEM;
}
