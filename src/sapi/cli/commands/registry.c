#include "sapi/cli/commands/registry.h"
#include <nb/err.h>
#include "runtime/runtime.h"
#include "sapi/cli/application.h"
#include "sapi/cli/commands/ext.h"
#include "sapi/cli/commands/files.h"
#include "sapi/cli/commands/hooks.h"
#include "sapi/cli/commands/jobs.h"
#include "sapi/cli/commands/agents.h"
#include "sapi/cli/commands/mcp.h"
#include "sapi/cli/commands/media.h"
#include "sapi/cli/commands/memory.h"
#include "sapi/cli/commands/permissions.h"
#include "sapi/cli/commands/runtime.h"
#include "sapi/cli/commands/rewind.h"
#include "sapi/cli/commands/session.h"
#include "sapi/cli/commands/share.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/commands/skill.h"
#include "sapi/cli/commands/sync.h"
#include "sapi/cli/commands/tasks.h"
#include "sapi/cli/application_internal.h"
#include "cJSON.h"
#include "sapi/cli/presentation/command_output.h"
#include "sapi/cli/presentation/output.h"
#include <nb/str.h>
#include <nb/vec.h>
#include <nb/cleanup.h>

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* Built-in command groups are immutable; lookup requires no registration. */
static struct cli_command_group (*const command_groups[])(void) = {
	cli_runtime_commands, cli_session_commands,    cli_rewind_commands, cli_memory_commands,
	cli_task_commands,    cli_media_commands,      cli_ext_commands,    cli_skill_commands,
	cli_sync_commands,    cli_permission_commands, cli_hook_commands,   cli_share_commands,
	cli_mcp_commands,     cli_job_commands, cli_agent_commands, cli_files_commands,
};

static const struct cli_command *cli_registry_command_at(int index, const char **category)
{
	for (size_t i = 0; i < sizeof(command_groups) / sizeof(command_groups[0]); i++) {
		struct cli_command_group group = command_groups[i]();

		if (index < group.count) {
			if (category)
				*category = group.category;

			return &group.entries[index];
		}

		index -= group.count;
	}

	return NULL;
}

static int cli_registry_command_event_emit(struct cli_application *ctx, const char *name,
					   const char *phase, const char *input, int argc,
					   char **argv, const char *output, int command_rc)
{
	cJSON *data;
	cJSON *args;
	struct morph_event event;
	int rc;

	if (!ctx || !name || !phase || argc < 1 || !argv || !argv[0])
		return NB_ERR_INVAL;

	data = cJSON_CreateObject();
	args = cJSON_CreateArray();
	if (!data || !args) {
		cJSON_Delete(data);
		cJSON_Delete(args);
		return NB_ERR_NOMEM;
	}

	if (!cJSON_AddStringToObject(data, "command", argv[0]) ||
	    !cJSON_AddStringToObject(data, "input", input ? input : "")) {
		cJSON_Delete(args);
		cJSON_Delete(data);
		return NB_ERR_NOMEM;
	}

	for (int i = 1; i < argc; i++) {
		cJSON *arg = cJSON_CreateString(argv[i]);

		if (!arg) {
			cJSON_Delete(args);
			cJSON_Delete(data);
			return NB_ERR_NOMEM;
		}

		cJSON_AddItemToArray(args, arg);
	}

	cJSON_AddItemToObject(data, "args", args);
	if (output && !cJSON_AddStringToObject(data, "output", output)) {
		cJSON_Delete(data);
		return NB_ERR_NOMEM;
	}

	if (command_rc < 0 &&
	    (!cJSON_AddNumberToObject(data, "error_code", command_rc) ||
	     !cJSON_AddStringToObject(
		     data, "error",
		     nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, command_rc)))) {
		cJSON_Delete(data);
		return NB_ERR_NOMEM;
	}

	event = (struct morph_event){
		.type = MORPH_EVENT_COMMAND,
		.name = name,
		.phase = phase,
		.message = command_rc < 0 ? nb_err_str(morph_error_descriptions(),
						       MORPH_ERROR_COUNT, command_rc)
					  : NULL,
		.data = data,
		.turn_id = NULL,
	};
	rc = morph_event_emit(ctx->event_cb, ctx->event_user_data, &event);
	cJSON_Delete(data);
	return rc;
}

const struct cli_command *cli_command_find_borrow(const char *name)
{
	const struct cli_command *command;

	if (!name)
		return NULL;

	for (int i = 0; (command = cli_registry_command_at(i, NULL)); i++) {
		if (strcmp(command->name, name) == 0)
			return command;
	}

	return NULL;
}

const struct cli_command *cli_command_find_input_borrow(const char *input)
{
	const struct cli_command *command;

	if (!input)
		return NULL;

	while (isspace((unsigned char)*input))
		input++;

	for (int i = 0; (command = cli_registry_command_at(i, NULL)); i++) {
		size_t length = strlen(command->name);

		if (strncmp(input, command->name, length) == 0 &&
		    (!input[length] || isspace((unsigned char)input[length])))
			return command;
	}

	return NULL;
}

static char *cli_registry_argv_next(char **cursor)
{
	char *position = *cursor;
	char *argument;

	while (*position && isspace((unsigned char)*position))
		position++;

	if (!*position) {
		*cursor = position;
		return NULL;
	}

	if (*position == '"' || *position == '\'') {
		char quote = *position++;
		argument = position;
		while (*position && *position != quote)
			position++;
	} else {
		argument = position;
		while (*position && !isspace((unsigned char)*position))
			position++;
	}

	if (*position)
		*position++ = '\0';

	*cursor = position;
	return argument;
}

int cli_argv_split(const char *input, char **argv, int max_args)
{
	char *cursor = (char *)input;
	char *argument;
	int count = 0;

	if (!input || !argv || max_args < 1)
		return NB_ERR_INVAL;

	while ((argument = cli_registry_argv_next(&cursor))) {
		if (count >= max_args - 1) {
			argv[count] = NULL;
			return NB_ERR_TOO_BIG;
		}

		argv[count++] = argument;
	}

	argv[count] = NULL;
	return count;
}

static int cli_registry_arguments_create(char *input, nb_vec *arguments)
{
	char *cursor = input;
	char *argument;
	int rc = (nb_vec_init(arguments, sizeof(argument)),
		  nb_vec_reserve(arguments, 16) ? 0 : NB_ERR_NOMEM);

	if (rc != 0)
		return rc;

	while ((argument = cli_registry_argv_next(&cursor))) {
		if (arguments->len >= INT_MAX)
			return NB_ERR_TOO_BIG;

		char **slot = nb_vec_push(arguments);
		if (!slot)
			return NB_ERR_NOMEM;

		*slot = argument;
	}

	char **last = nb_vec_push(arguments);
	if (!last)
		return NB_ERR_NOMEM;

	*last = NULL;
	return 0;
}

int cli_command_owner_always(int argc, char **argv)
{
	return argc > 0 && argv;
}

int cli_command_owner_without_arguments(int argc, char **argv)
{
	return argc == 1 && argv;
}

static int cli_registry_policy(const struct cli_command *command, const char *input)
{
	if (!command || !input)
		return NB_ERR_INVAL;

	if (!command->on_owner)
		return 0;

	char *copy NB_CLEANUP(nb_charp_cleanup) = strdup(input);
	nb_vec arguments NB_CLEANUP(nb_vec_cleanup) = {0};
	if (!copy)
		return NB_ERR_NOMEM;

	int rc = cli_registry_arguments_create(copy, &arguments);
	return rc ? rc : command->on_owner((int)(arguments.len - 1), (char **)arguments.data);
}

int cli_command_runs_on_owner(const struct cli_command *command, const char *input)
{
	int policy = cli_registry_policy(command, input);
	return policy < 0 ? policy : (policy & CLI_COMMAND_ON_OWNER) != 0;
}

int cli_command_allows_during_turn(const struct cli_command *command, const char *input)
{
	int policy = cli_registry_policy(command, input);
	return policy < 0 ? policy : (policy & CLI_COMMAND_DURING_TURN) != 0;
}

const char *cli_cmd_arg_borrow(int argc, char **argv, int idx)
{
	return (idx >= 0 && idx < argc) ? argv[idx] : NULL;
}

int cli_command_dispatch(struct cli_application *ctx, const char *input)
{
	char *buf NB_CLEANUP(nb_charp_cleanup) = NULL;
	nb_vec arguments NB_CLEANUP(nb_vec_cleanup) = {0};
	char **argv;
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	int argc;
	int capture_active = 0;
	int event_rc;
	int rc;
	const struct cli_command *e;

	if (!input)
		return NB_ERR_INVAL;

	buf = strdup(input);
	if (!buf)
		return NB_ERR_NOMEM;

	rc = cli_registry_arguments_create(buf, &arguments);
	if (rc != 0)
		return rc;

	argv = ((void *)arguments.data);
	argc = (int)(arguments.len - 1);
	if (argc < 1)
		return NB_ERR_INVAL;

	if (ctx && ctx->presentation_mode == CLI_PRESENT_EVENTS_JSON) {
		event_rc = cli_registry_command_event_emit(ctx, "command.started", "begin", input,
							   argc, argv, NULL, 0);
		if (event_rc != 0)
			return event_rc;

		rc = (nb_buf_init(&output), nb_buf_reserve(&output, BUFSIZ) ? 0 : NB_ERR_NOMEM);
		if (rc != 0)
			return rc;

		rc = cli_output_capture_begin(ctx, &output);
		if (rc != 0) {
			nb_buf_cleanup(&output);
			return rc;
		}

		capture_active = 1;
	}

	e = cli_command_find_borrow(argv[0]);
	if (!e) {
		CMD_ERROR(ctx, "unknown command: %s. Try /help", argv[0]);
		rc = NB_ERR_NOT_FOUND;
	} else {
		int owner = ctx && ctx->presentation_mode == CLI_PRESENT_INTERACTIVE &&
			cli_application_tui_borrow(ctx) && cli_event_queue_is_owner(ctx);
		if (owner && (!e->on_owner ||
		    !(e->on_owner(argc, argv) & CLI_COMMAND_ON_OWNER))) {
			CMD_ERROR(ctx, "this command requires background execution");
			rc = NB_ERR_NOT_PERMITTED;
		} else
			rc = e->handler(ctx, argc, argv);
	}

	if (!capture_active)
		return rc;

	cli_output_capture_end(ctx);
	event_rc = cli_registry_command_event_emit(
		ctx, rc < 0 ? "command.failed" : "command.completed", rc < 0 ? "failed" : "end",
		input, argc, argv, nb_buf_cstr(&output), rc);
	nb_buf_cleanup(&output);
	if (event_rc != 0)
		return event_rc;

	return rc;
}

static void cli_registry_help_items_cleanup(nb_vec *items)
{
	for (size_t index = 0; index < items->len; index++) {
		struct cli_help_item *item = nb_vec_at(items, index);
		free((char *)item->alias);
	}

	nb_vec_destroy(items);
}

static int cli_registry_help_item_add(nb_vec *items, int index, int count)
{
	const struct cli_command *command = cli_registry_command_at(index, NULL);
	const struct cli_command *primary = command;
	for (int candidate = 0; candidate < count; candidate++) {
		const struct cli_command *entry = cli_registry_command_at(candidate, NULL);
		if (entry->handler == command->handler && strncmp(entry->desc, "Alias for", 9)) {
			primary = entry;
			break;
		}
	}

	nb_buf aliases NB_CLEANUP(nb_buf_cleanup) = {0};
	for (int candidate = 0; candidate < count; candidate++) {
		const struct cli_command *entry = cli_registry_command_at(candidate, NULL);
		if (entry == primary || entry->handler != primary->handler)
			continue;

		if ((aliases.len && !nb_buf_append_cstr(&aliases, ", ")) ||
		    !nb_buf_append_cstr(&aliases, entry->name))
			return NB_ERR_NOMEM;
	}

	char *alias NB_CLEANUP(nb_charp_cleanup) = aliases.len ? strdup(nb_buf_cstr(&aliases)) : NULL;
	if (aliases.len && !alias)
		return NB_ERR_NOMEM;

	const struct cli_help_item item = {
		.name = primary->name, .alias = alias, .description = primary->desc,
	};
	if (!nb_vec_push_copy(items, &item))
		return NB_ERR_NOMEM;

	nb_charp_steal(&alias);
	return NB_OK;
}

static int cli_registry_help_item_compare(const void *left, const void *right)
{
	const struct cli_help_item *left_item = left;
	const struct cli_help_item *right_item = right;
	return strcmp(left_item->name, right_item->name);
}

static int cli_registry_help_catalog(struct cli_application *ctx, int count)
{
	nb_vec items NB_CLEANUP(cli_registry_help_items_cleanup) = {0};
	nb_vec_init(&items, sizeof(struct cli_help_item));
	for (int index = 0; index < count; index++) {
		const struct cli_command *command = cli_registry_command_at(index, NULL);
		int duplicate = 0;
		for (int previous = 0; !duplicate && previous < index; previous++) {
			const struct cli_command *entry = cli_registry_command_at(previous, NULL);
			duplicate = command->handler == entry->handler;
		}

		if (duplicate)
			continue;

		int rc = cli_registry_help_item_add(&items, index, count);
		if (rc)
			return rc;
	}

	qsort(items.data, items.len, sizeof(struct cli_help_item), cli_registry_help_item_compare);
	cli_help_group(ctx, NULL, (const void *)items.data, (int)items.len, 1);
	return NB_OK;
}

void cli_print_help(struct cli_application *ctx)
{
	int group_start = 0;
	int num_commands = 0;

	while (cli_registry_command_at(num_commands, NULL))
		num_commands++;

	cli_help_begin(ctx);
	if (ctx && ctx->presentation_mode == CLI_PRESENT_INTERACTIVE) {
		int rc = cli_registry_help_catalog(ctx, num_commands);
		if (rc)
			CMD_ERROR(ctx, "Unable to render command list: %s", nb_err_str(
				morph_error_descriptions(), MORPH_ERROR_COUNT, rc));

		cli_help_end(ctx);
		return;
	}

	while (group_start < num_commands) {
		const char *category = NULL;
		int group_end = group_start;
		nb_vec items NB_CLEANUP(nb_vec_cleanup) = {0};
		int rc;

		(void)cli_registry_command_at(group_start, &category);
		while (group_end < num_commands) {
			const char *next_category = NULL;

			(void)cli_registry_command_at(group_end, &next_category);
			if ((category == NULL) != (next_category == NULL) ||
			    (category && strcmp(category, next_category) != 0))
				break;

			group_end++;
		}

		rc = (nb_vec_init(&items, sizeof(struct cli_help_item)),
		      nb_vec_reserve(&items, (size_t)(group_end - group_start)) ? 0 : NB_ERR_NOMEM);
		if (rc != 0) {
			cli_help_end(ctx);
			return;
		}

		for (int i = group_start; i < group_end;) {
			const char *desc = cli_registry_command_at(i, NULL)->desc;
			const char *alias = NULL;
			int alias_end = i;
			struct cli_help_item *item;

			while (alias_end + 1 < group_end &&
			       cli_registry_command_at(alias_end + 1, NULL)->handler ==
				       cli_registry_command_at(i, NULL)->handler)
				alias_end++;

			if (alias_end > i && strncmp(desc, "Alias for", 9) == 0)
				desc = cli_registry_command_at(alias_end, NULL)->desc;

			if (alias_end > i)
				alias = cli_registry_command_at(i + 1, NULL)->name;

			item = nb_vec_push(&items);
			if (!item) {
				cli_help_end(ctx);
				return;
			}

			item->name = cli_registry_command_at(i, NULL)->name;
			item->alias = alias;
			item->description = desc;
			i = alias_end + 1;
		}

		cli_help_group(ctx, category ? category : "Other", ((void *)items.data),
			       (int)items.len, group_end == num_commands);
		group_start = group_end;
	}

	cli_help_end(ctx);
}

const char *cli_command_completion_next_borrow(nb_str prefix, const char *after)
{
	const struct cli_command *command;
	const char *next = NULL;
	for (int i = 0; (command = cli_registry_command_at(i, NULL)); i++) {
		const char *name = command->name;
		if (!nb_str_starts_with(nb_str_from_cstr(name), prefix) ||
		    (after && strcmp(name, after) <= 0))
			continue;

		if (!next || strcmp(name, next) < 0)
			next = name;
	}

	return next;
}
