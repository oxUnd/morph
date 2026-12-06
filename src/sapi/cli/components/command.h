#ifndef MORPH_CLI_COMPONENTS_COMMAND_H
#define MORPH_CLI_COMPONENTS_COMMAND_H

struct nt_builder;
struct nt_view;

/* The group owns the command heading and a lazily created result column. */
struct nt_view *cli_command_add(struct nt_builder *builder, struct nt_view *parent,
				const char *text, int styled);
struct nt_view *cli_command_results(struct nt_builder *builder, struct nt_view *group);

#endif
