#ifndef MORPH_RUNTIME_TOOL_CONCURRENCY_HOST_H
#define MORPH_RUNTIME_TOOL_CONCURRENCY_HOST_H

#include <stdint.h>

struct concurrency_host_slot {
	int group_fd;
	int tool_fd;
};

#define CONCURRENCY_HOST_SLOT_INIT {.group_fd = -1, .tool_fd = -1}

/* Nonblocking. NB_ERR_AGAIN means that another permit is in use. */
int concurrency_host_claim(struct concurrency_host_slot *slot, const char *group, int capacity,
			   const char *tool, int limit);
int concurrency_host_track(const struct concurrency_host_slot *slot, int64_t pid);
void concurrency_host_release(struct concurrency_host_slot *slot);

#endif
