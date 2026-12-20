#ifndef MORPH_TOOL_FAILURE_H
#define MORPH_TOOL_FAILURE_H

#include <stdbool.h>

/* Trusted, owned-by-value evidence. Never infer this from a tool's display text. */
enum tool_failure_kind {
	TOOL_FAILURE_NONE,
	TOOL_FAILURE_TRANSIENT,
	TOOL_FAILURE_CORRECTABLE,
	TOOL_FAILURE_PENDING,
	TOOL_FAILURE_NEEDS_USER,
	TOOL_FAILURE_FATAL,
	TOOL_FAILURE_EXHAUSTED,
	TOOL_FAILURE_PRIVACY,
	TOOL_FAILURE_COPYRIGHT,
	TOOL_FAILURE_POLICY,
	/* Append only. Pending and review values are persisted across releases. */
	TOOL_FAILURE_CONCURRENCY_LIMIT,
	TOOL_FAILURE_RATE_LIMIT,
	TOOL_FAILURE_LIMIT_EXHAUSTED,
	TOOL_FAILURE_ENDPOINT_CLOSED,
	TOOL_FAILURE_PREPARATION,
};

enum media_phase {
	MEDIA_PHASE_NONE,
	MEDIA_PHASE_PREPARE,
	MEDIA_PHASE_SUBMIT,
	MEDIA_PHASE_QUERY,
	MEDIA_PHASE_DOWNLOAD,
};

static inline bool tool_failure_is_review(enum tool_failure_kind kind)
{
	return kind == TOOL_FAILURE_PRIVACY || kind == TOOL_FAILURE_COPYRIGHT ||
	       kind == TOOL_FAILURE_POLICY;
}

static inline bool tool_failure_stops_generation(enum tool_failure_kind kind)
{
	return kind == TOOL_FAILURE_ENDPOINT_CLOSED ||
	       kind == TOOL_FAILURE_PENDING || kind == TOOL_FAILURE_NEEDS_USER ||
	       kind == TOOL_FAILURE_FATAL || kind == TOOL_FAILURE_EXHAUSTED ||
	       tool_failure_is_review(kind);
}

static inline bool tool_failure_is_limit(enum tool_failure_kind kind)
{
	return kind == TOOL_FAILURE_CONCURRENCY_LIMIT || kind == TOOL_FAILURE_RATE_LIMIT;
}

struct tool_failure {
	enum tool_failure_kind kind;
	enum media_phase phase;
	char field[40]; /* Public tool argument from an adapter allowlist. */
	char provider_code[128];
	char stage[16];
	int input_index; /* Positive one-based reference index, zero if unknown. */
	char task[128];
};

#endif
