#ifndef MORPH_CLI_PRESENTATION_SKILL_TREE_H
#define MORPH_CLI_PRESENTATION_SKILL_TREE_H
#include <nb/buf.h>

struct cli_skill_list_row;
int cli_skill_tree_render(nb_buf *out, int width, const struct cli_skill_list_row *, size_t count);

#endif
