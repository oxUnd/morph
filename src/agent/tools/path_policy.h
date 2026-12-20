#ifndef MORPH_TOOL_PATH_POLICY_H
#define MORPH_TOOL_PATH_POLICY_H

#ifdef __cplusplus
extern "C" {
#endif

struct tool_context;
#define TOOL_TERMINAL_PATH "/dev/tty"
int tool_terminal_available(void);
int tool_path_policy_init(struct tool_context *tctx);

#ifdef __cplusplus
}
#endif
#endif
