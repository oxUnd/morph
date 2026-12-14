#ifndef MORPH_TOOL_CONCURRENCY_SPEC_H
#define MORPH_TOOL_CONCURRENCY_SPEC_H

#include <nb/str.h>

#define TOOL_CONCURRENCY_GROUP_MAX 64
#define TOOL_CONCURRENCY_LIMIT 1024
#define TOOL_CONCURRENCY_DEFAULT_QUEUE_SIZE 32
#define TOOL_CONCURRENCY_DEFAULT_TIMEOUT_SECONDS 300

/* Value type shared by manifest, registry and retained execution handles.
 * An empty group and zero per-tool limit leave execution unrestricted. */
struct tool_concurrency_spec {
	char group[TOOL_CONCURRENCY_GROUP_MAX];
	int max_concurrency;
};

static inline bool tool_concurrency_group_valid(nb_str group)
{
	return group.len < TOOL_CONCURRENCY_GROUP_MAX && nb_str_is_alnum(group, "_-");
}

#endif
