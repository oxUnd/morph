#ifndef MORPH_TOOL_FAILURE_H
#define MORPH_TOOL_FAILURE_H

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
};

struct tool_failure {
	enum tool_failure_kind kind;
	char provider_code[128];
	char stage[16];
	int input_index; /* Positive one-based reference index, zero if unknown. */
	char task[128];
};

#endif
