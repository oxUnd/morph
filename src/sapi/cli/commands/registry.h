#ifndef MORPH_CLI_COMMANDS_REGISTRY_H
#define MORPH_CLI_COMMANDS_REGISTRY_H

#include <nb/err.h>
#include <nb/str.h>

struct cli_application;

enum cli_command_policy {
	CLI_COMMAND_ON_OWNER = 1,
	CLI_COMMAND_DURING_TURN = 2,
};

struct cli_command {
	const char *name;
	int (*handler)(struct cli_application *ctx, int argc, char **argv);
	const char *desc;
	const char *usage;
	/* NULL runs on the worker. Returns cli_command_policy flags otherwise. */
	int (*on_owner)(int argc, char **argv);
};

struct cli_command_group {
	const struct cli_command *entries;
	int count;
	const char *category;
};

const struct cli_command *cli_command_find_borrow(const char *name);
const struct cli_command *cli_command_find_input_borrow(const char *input);
const char *cli_cmd_arg_borrow(int argc, char **argv, int idx);
/* Mutates input; reports NB_ERR_TOO_BIG if argv cannot hold every argument plus NUL. */
int cli_argv_split(const char *input, char **argv, int max_args);
int cli_command_dispatch(struct cli_application *ctx, const char *input);
int cli_command_runs_on_owner(const struct cli_command *command, const char *input);
int cli_command_allows_during_turn(const struct cli_command *command, const char *input);
int cli_command_owner_always(int argc, char **argv);
int cli_command_owner_without_arguments(int argc, char **argv);
void cli_print_help(struct cli_application *ctx);
/* Alphabetical matches from the immutable registry. Pass NULL to start. */
const char *cli_command_completion_next_borrow(nb_str prefix, const char *after);

#endif
