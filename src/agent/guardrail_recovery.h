#ifndef MORPH_GUARDRAIL_RECOVERY_H
#define MORPH_GUARDRAIL_RECOVERY_H

#include "agent/tool_runtime.h"
#include "agent/tool_result.h"

#ifdef __cplusplus
extern "C" {
#endif

struct guardrail_recovery *guardrail_recovery_create(void);
void guardrail_recovery_free(struct guardrail_recovery *state);
int guardrail_recovery_objective(struct guardrail_recovery *state, const char *objective);
void guardrail_recovery_reset(struct guardrail_recovery *state);
int guardrail_fingerprint(const char *domain, const char *value, char out[65]);
const char *guardrail_media_phase(enum media_phase phase);
const char *guardrail_media_guidance(const struct tool_failure *failure);
const char *guardrail_failure_code(enum tool_failure_kind kind);
const char *guardrail_failure_message(enum tool_failure_kind kind);
bool guardrail_submission_refused(struct guardrail_recovery *state, const char *workflow,
				 const char *node, const char *call_id);
int guardrail_video_accepted(struct tool_result *result, const cJSON *input,
			     const char *scope, const char *id);
int guardrail_video_finished(struct tool_result *result, const char *scope, const char *id);
int guardrail_check_reference(struct tool_result *result, const char *authorized_path);
int guardrail_schema_rejection(struct tool_result *result);
int guardrail_plan_media(const cJSON *outputs, struct tool_result *result);
int guardrail_reserve_media(struct guardrail_recovery *state, const char *name,
			    const char *prompt);
int guardrail_probe_begin(const char *name, const char *args,
			  const struct tool_runtime_context *runtime, struct tool_target *target);
void guardrail_probe_end(struct tool_target *target);
int guardrail_before_tool(const char *name, const char *args, struct tool_result *result,
			  struct tool_target *target);
int guardrail_after_tool(const char *name, const char *args, struct tool_result *result,
			 const struct tool_target *target, int rc, unsigned retries);
int guardrail_retry_delay(const struct tool_runtime_context *runtime, unsigned retries);

#ifdef __cplusplus
}
#endif
#endif
