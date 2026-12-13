#ifndef MORPH_CLI_COMMANDS_MODEL_H
#define MORPH_CLI_COMMANDS_MODEL_H
struct cli_application;
int cli_model_command(struct cli_application *, int argc, char **argv);
int cli_model_command_policy(int argc, char **argv);
#endif
