#include "tool_execution.h"
#include "tool_arguments.h"
#include "guardrail_recovery.h"

#include "permission/context.h"
#include "agent/agent_control.h"
#include "tool_runtime.h"
#include "errors.h"
#include <nb/time.h>
#include <nb/cancel.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

/** \brief Map a structured business failure to the existing error domain. */
static int tool_error_code(const cJSON *envelope)
{
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(envelope, "error");
	const char *code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(error, "code"));

	if (code != NULL) {
		if (strcmp(code, "invalid_arguments") == 0) {
			return NB_ERR_INVAL;
		}
		if (strcmp(code, "not_found") == 0) {
			return NB_ERR_NOT_FOUND;
		}
		if (strcmp(code, "permission_denied") == 0) {
			return NB_ERR_PERMISSION;
		}
		if (strcmp(code, "cancelled") == 0) {
			return NB_ERR_CANCELLED;
		}
		if (strcmp(code, "timeout") == 0) {
			return NB_ERR_TIMEOUT;
		}
	}
	return MORPH_ERR_PROCESSING;
}

static void permit_cleanup(struct tool_concurrency_permit *permit)
{
	if (permit->lease && permit->release)
		permit->release(permit->lease);
}

static int tool_execute_admitted(const struct tool_handle *handle, const char *name,
				 const char *args_json, struct tool_result *result,
				 struct tool_image_source *source, struct tool_target *target,
				 unsigned *retries)
{
	const struct tool_runtime_context *saved = result->runtime;
	struct tool_runtime_context execution = {0};
	struct tool_concurrency_permit permit NB_CLEANUP(permit_cleanup) = {0};

	if (saved)
		execution = *saved;

	execution.image_source = source;
	if (tool_media_operation_for_name(name) == TOOL_MEDIA_GENERATION)
		execution.target = target;

	if (handle->permission_context)
		execution.permission_context = handle->permission_context;

	if (execution.acquire) {
		int64_t start = nb_time_monotonic_ms();
		int rc = execution.acquire(&execution, name, handle->concurrency.group,
					   handle->concurrency.max_concurrency, &permit);
		if (rc != NB_OK) {
			const char *code = rc == NB_ERR_BUSY ? "queue_full" :
				rc == NB_ERR_TIMEOUT ? "queue_timeout" :
				rc == NB_ERR_CANCELLED ? "cancelled" : "admission_failed";
			int error = tool_result_error_format(result, code,
				"Cannot start %s (%s). No tool process was started.", name, code);
			return error == NB_OK ? rc : error;
		}

		if (permit.lease && execution.worker_deadline_ms > 0) {
			int64_t elapsed = nb_time_monotonic_ms() - start;
			if (elapsed > INT64_MAX - execution.worker_deadline_ms)
				return NB_ERR_RANGE;

			execution.worker_deadline_ms += elapsed;
		}

		execution.concurrency_permit = &permit;
		if (execution.http.cancel_token && nb_cancel_requested(execution.http.cancel_token))
			return NB_ERR_CANCELLED;
	}

	if (execution.worker_deadline_ms > 0 &&
	    (!execution.deadline_ms || execution.worker_deadline_ms < execution.deadline_ms))
		execution.deadline_ms = execution.worker_deadline_ms;

	execution.worker_deadline_ms = 0;
	if (execution.deadline_ms > 0 && nb_time_monotonic_ms() >= execution.deadline_ms)
		return NB_ERR_TIMEOUT;

	if (saved || handle->permission_context)
		result->runtime = &execution;

	int rc;
	for (;;) {
		rc = handle->exec(args_json, result, handle->user_data);
		/* Only the executing adapter can assert that replay is safe. */
		bool replay = result->failure.kind == TOOL_FAILURE_TRANSIENT ||
			      (result->failure.kind == TOOL_FAILURE_RATE_LIMIT &&
			       !target->limit_retries);
		if (!rc || !replay || *retries >= 2)
			break;

		int wait = guardrail_retry_delay(&execution, *retries);
		if (wait) {
			rc = wait;
			break;
		}

		(*retries)++;
		tool_result_clear(result);
	}

	result->runtime = saved;
	return rc;
}

/**
 * \brief Execute a tool and normalize its business outcome.
 * \param[in] reg: Borrowed registry; execution retains data across concurrent mutation.
 * \param[in] name: Borrowed tool name.
 * \param[in] args_json: Borrowed arguments until return.
 * \param[in,out] result: Initialized caller-owned result, cleared before execution.
 * \return Zero only for business success, otherwise a negative error.
 */
int tool_exec(struct tool_registry *reg, const char *name, const char *args_json,
	      struct tool_result *result)
{
	struct tool_handle handle = {0};
	const cJSON *ok;
	int rc;
	int result_rc;

	if (result == NULL) {
		return NB_ERR_INVAL;
	}
	tool_result_clear(result);
	if (reg == NULL || name == NULL) {
		return NB_ERR_INVAL;
	}
	rc = tool_registry_acquire(reg, name, &handle);
	if (rc == NB_ERR_NOT_FOUND) {
		const char *replacement =
			!strcmp(name, "process") && tool_borrow(reg, "background")
				? " The process tool is deprecated. Use background to manage "
				  "jobs started by exec."
			: !strcmp(name, "read") && tool_borrow(reg, "file_read")
				? " Use file_read to read files."
				: " Check the available tool definitions before retrying.";
		result_rc = tool_result_error_format(
			result, "tool_not_found",
			"Tool '%s' is not registered in this agent's tool registry.%s", name,
			replacement);
		if (result_rc == 0)
			result_rc = tool_result_finalize(result);
		return result_rc != 0 ? result_rc : rc;
	}
	if (rc != 0)
		return rc;
	if (handle.disabled) {
		rc = NB_ERR_NOT_PERMITTED;
	} else if (handle.exec == NULL) {
		rc = NB_ERR_UNSUPPORTED;
	} else {
		rc = 0;
	}
	if (rc != 0) {
		tool_handle_release(&handle);
		return rc;
	}
	if (result->runtime &&
	    !agent_control_tool_allowed(result->runtime->agents, result->runtime->agent_id, name)) {
		tool_handle_release(&handle);
		result_rc = tool_result_error_copy(result, "agent_coordination_pending",
			"No independent parent task was reserved. Collect child findings or blockers "
			"with wait_agent/send_message before investigation. Interrupt the owner "
			"before taking over its remaining work.");
		if (result_rc == 0)
			result_rc = tool_result_finalize(result);
		return result_rc != 0 ? result_rc : NB_ERR_AGAIN;
	}
	if (result->runtime && result->runtime->agents &&
	    agent_control_shell_readonly(result->runtime->agents, result->runtime->agent_id) &&
	    !(handle.flags & (TOOL_FLAG_READONLY | TOOL_FLAG_MANAGED_STATE)) &&
	    strcmp(name, "exec") && strcmp(name, "background") && strcmp(name, "monitor") &&
	    strcmp(name, "apply_patch")) {
		tool_handle_release(&handle);
		(void)tool_result_error_format(
			result, "permission_denied",
			"Tool '%s' has not been declared read-only and is unavailable in this "
			"agent's workspace scope. Ask the primary agent to perform the operation "
			"or use a tool with explicit read-only metadata. Workspace writes must "
			"use apply_patch within assigned write_paths.",
			name);
		(void)tool_result_finalize(result);
		return NB_ERR_PERMISSION;
	}
	struct tool_target target NB_CLEANUP(guardrail_probe_end) = {0};
	struct tool_runtime_context probe = {0};
	if (result->runtime) {
		probe = *result->runtime;
		probe.target = &target;
	}

	rc = tool_registry_validate_call(reg, name, args_json, result->runtime ? &probe : NULL,
					  false);
	if (rc) {
		tool_handle_release(&handle);
		result_rc = rc == NB_ERR_EXISTS ?
			tool_result_error_format(result, "duplicate_submission",
				"%s: this output already has a submission. Check its status "
				"and retained assets. Do not resubmit.", name) :
			tool_result_error_format(result, "tool_constraint_violation",
				"%s: use the assigned model, inputs and exact tool_parameters. "
				"Check task status before retrying. No side effect started.", name);
		if (!result_rc)
			result_rc = tool_result_finalize(result);

		return result_rc ? result_rc : rc;
	}

	rc = tool_arguments_check(&handle, name, args_json, result);
	if (rc) {
		tool_handle_release(&handle);
		if (rc == NB_ERR_INVAL)
			rc = guardrail_schema_rejection(result);

		result_rc = tool_result_finalize(result);
		return result_rc ? result_rc : rc;
	}

	rc = guardrail_probe_begin(name, args_json, result->runtime, &target);
	if (rc) {
		tool_handle_release(&handle);
		result_rc = tool_result_error_format(result, "model_admission_failed",
			"%s: could not wait for model availability (%s). No request was sent.",
			name, nb_status_str(rc));
		if (!result_rc)
			result_rc = tool_result_finalize(result);

		return result_rc ? result_rc : rc;
	}

	rc = guardrail_before_tool(name, args_json, result, &target);
	if (rc) {
		tool_handle_release(&handle);
		if (result->envelope) {
			result_rc = tool_result_finalize(result);
			return result_rc ? result_rc : rc;
		}

		return rc;
	}

	if (handle.permission_context &&
	    (!(handle.flags & (TOOL_FLAG_READONLY | TOOL_FLAG_INTERNAL_APPROVAL)) ||
	     (result->runtime && result->runtime->permission_require_user))) {
		struct permission_review review = {0};
		struct tool_operation operation = {
			.review_out = &review,
			.kind = TOOL_OP_TOOL_CALL,
			.agent_id = result->runtime ? result->runtime->agent_id : NULL,
			.source_turn_id = result->runtime ? result->runtime->turn_id : NULL,
			.tool_name = name,
			.principal = name,
			.action = args_json,
			.details_json = args_json,
			.require_user =
				result->runtime ? result->runtime->permission_require_user : 0,
		};
		rc = tool_context_check_operation(handle.permission_context, &operation);
		if (rc == NB_ERR_PERMISSION || rc == NB_ERR_NOT_PERMITTED)
			(void)tool_result_error_format(
				result, "permission_denied",
				"%s Do not retry through another tool or route to "
				"bypass this decision.",
				review.reason[0] ? review.reason : "Permission was not granted.");
	} else {
		rc = 0;
	}
	if (rc == 0 && result->runtime && result->runtime->mutation_begin &&
	    !(handle.flags & (TOOL_FLAG_READONLY | TOOL_FLAG_MANAGED_STATE)) &&
	    strcmp(name, "apply_patch") && strcmp(name, "exec") && strcmp(name, "monitor"))
		rc = result->runtime->mutation_begin(result->runtime->mutation_user_data, name);

	struct tool_image_source source = {0};
	if (rc == 0 && result->runtime) {
		struct tool_runtime_context validation = *result->runtime;
		validation.target = &target;
		if (!strcmp(name, "img_gen"))
			validation.image_source = &source;

		if (handle.permission_context)
			validation.permission_context = handle.permission_context;

		rc = tool_registry_validate_call(reg, name, args_json, &validation, true);
		if (rc == NB_ERR_EXISTS)
			tool_result_error_format(result, "duplicate_submission",
				"%s: another submission already owns this output. "
				"Check its status. Do not resubmit.", name);
	}

	unsigned retries = 0;
	if (rc == 0)
		rc = tool_execute_admitted(&handle, name, args_json, result,
			!strcmp(name, "img_gen") ? &source : NULL, &target, &retries);

	tool_handle_release(&handle);
	if (rc > 0) {
		rc = NB_ERR_PROTOCOL;
	}
	if (result->envelope != NULL) {
		ok = cJSON_GetObjectItemCaseSensitive(result->envelope, "ok");
		if (!cJSON_IsObject(result->envelope) || !cJSON_IsBool(ok)) {
			if (rc == 0) {
				rc = NB_ERR_PROTOCOL;
			}
			tool_result_clear(result);
		} else if (rc == 0 && cJSON_IsFalse(ok)) {
			rc = tool_error_code(result->envelope);
		} else if (rc < 0 && cJSON_IsTrue(ok)) {
			const cJSON *payload =
				cJSON_GetObjectItemCaseSensitive(result->envelope, "data");
			const char *diagnostic = cJSON_GetStringValue(
				cJSON_GetObjectItemCaseSensitive(payload, "text"));
			char *owned = diagnostic != NULL ? strdup(diagnostic) : NULL;
			if (diagnostic != NULL && owned == NULL) {
				tool_result_clear(result);
				return NB_ERR_NOMEM;
			}
			result_rc = tool_result_error_copy(
				result, "tool_failed",
				owned != NULL ? owned
					      : nb_err_str(morph_error_descriptions(),
							   MORPH_ERROR_COUNT, rc));
			free(owned);
			if (result_rc != 0) {
				return result_rc;
			}
		}
	}
	if (rc < 0 && result->envelope == NULL) {
		result_rc = tool_result_error_copy(
			result,
			rc == NB_ERR_INVAL	     ? "invalid_arguments"
			: rc == NB_ERR_PERMISSION    ? "permission_denied"
			: rc == NB_ERR_NOT_PERMITTED ? "approval_unavailable"
						     : "tool_failed",
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
		if (result_rc != 0) {
			return result_rc;
		}
	}
	rc = guardrail_after_tool(name, args_json, result, &target, rc, retries);
	result_rc = tool_result_finalize(result);
	return result_rc != 0 ? result_rc : rc;
}
