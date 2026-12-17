#ifndef MORPH_CLI_SERVICES_MODEL_SELECTION_H
#define MORPH_CLI_SERVICES_MODEL_SELECTION_H

#include <stdint.h>
struct cli_application;
struct cJSON;

struct cli_model_snapshot {
	int64_t session_id;
	struct cJSON *data;
	/* Set only on an explicit text selection. */
	const char *raw;
	int reset_text;
};

void cli_model_snapshot_cleanup(struct cli_model_snapshot *snapshot);
int cli_model_selection_read(struct cli_application *, struct cli_model_snapshot *out);
int cli_model_selection_apply(struct cli_application *, int64_t session_id,
	const char *type, const char *key, const char *raw, struct cli_model_snapshot *out);
const struct cJSON *cli_model_selection_entry(const struct cJSON *snapshot,
	const char *type, const char *key);
#endif
