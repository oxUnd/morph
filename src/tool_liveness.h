#ifndef MORPH_TOOL_LIVENESS_H
#define MORPH_TOOL_LIVENESS_H

#include <stdint.h>

/* Monotonic milliseconds. Only a validated provider state may renew idle. */
struct tool_liveness {
	int64_t idle_ms;
	int64_t expires;
	int64_t limit;
};

static inline struct tool_liveness tool_liveness_start(int64_t now, int idle, int max)
{
	struct tool_liveness timer = {
		.idle_ms = (int64_t)idle * 1000,
		.limit = max > 0 ? now + (int64_t)max * 1000 : INT64_MAX,
	};
	timer.expires = now + timer.idle_ms;
	return timer;
}

static inline int64_t tool_liveness_remaining(const struct tool_liveness *timer, int64_t now)
{
	return (timer->expires < timer->limit ? timer->expires : timer->limit) - now;
}

static inline void tool_liveness_renew(struct tool_liveness *timer, int64_t now)
{
	if (tool_liveness_remaining(timer, now) > 0)
		timer->expires = now + timer->idle_ms;
}

#endif
