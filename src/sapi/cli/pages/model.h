#ifndef MORPH_CLI_PAGES_MODEL_H
#define MORPH_CLI_PAGES_MODEL_H

struct cli_application;
struct cli_model_snapshot;
int cli_model_set_mode(struct cli_application *application, int ultra);
int cli_model_get_mode(struct cli_application *application, int *ultra);
int cli_model_show(struct cli_application *application);

int cli_model_mode_show(struct cli_application *, const struct cli_model_snapshot *);
int cli_model_picker_show(struct cli_application *, const struct cli_model_snapshot *,
	const char *type);

#endif
