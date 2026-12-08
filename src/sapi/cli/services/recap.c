#include "sapi/cli/services/recap.h"
#include "sapi/cli/application.h"
#include "sapi/cli/presentation/output.h"
#include "config/config.h"
#include "cJSON.h"
#include "sapi/cli/services/event_queue.h"
#include "sapi/cli/services/sessions.h"
#include "sapi/cli/services/command_job.h"
#include "errors.h"
#include <nb/cancel.h>
#include <nb/time.h>

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <time.h>

static int cli_recap_progress_request(struct cli_application *ctx, const char *method,
	int automatic, int64_t session_id, struct runtime_recap_progress *out)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;

	if (!params || !cJSON_AddBoolToObject(params, "automatic", automatic))
		return NB_ERR_NOMEM;

	if (session_id > 0 && !cJSON_AddNumberToObject(params, "session_id", (double)session_id))
		return NB_ERR_NOMEM;

	int rc = session_id > 0 ? cli_sessions_request(ctx, method, params, &result)
		: cli_sessions_request_current(ctx, method, params, &result);

	if (rc != 0)
		return rc;

	out->session_id = (int64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(result, "session_id"));
	out->history_id = (int64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(result, "history_id"));
	out->revision = (uint64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(result, "revision"));
	out->completed_turns = (int)cJSON_GetNumberValue(
		cJSON_GetObjectItem(result, "completed_turns"));
	return 0;
}

static void cli_recap_runtime_cancel(struct cli_application *ctx)
{
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;

	if (ctx->sessions && cli_sessions_current_id(ctx) > 0)
		(void)cli_sessions_request_current(ctx, "recap.cancel", NULL, &result);
	else
		runtime_recap_cancel(ctx->runtime);
}

static int cli_recap_runtime_current(struct cli_application *ctx,
	const struct runtime_recap_progress *progress)
{
	cJSON *params NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;

	if (!ctx->sessions)
		return runtime_recap_is_current(ctx->runtime, progress);

	if (!params ||
	    !cJSON_AddNumberToObject(params, "history_id", (double)progress->history_id) ||
	    !cJSON_AddNumberToObject(params, "revision", (double)progress->revision) ||
	    !cJSON_AddNumberToObject(params, "completed_turns", progress->completed_turns))
		return 0;

	int rc = cli_sessions_request_current(ctx, "recap.is_current", params, &result);

	return rc == 0 && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result, "current"));
}

int64_t cli_recap_now(void)
{
	int64_t now = nb_time_monotonic_ns();

	return now > 0 ? now / 1000000 : 0;
}

int cli_recap_due(const struct cli_recap_state *state, int64_t now)
{
	int64_t since = state->unfocused_since > state->last_finished ? state->unfocused_since
								      : state->last_finished;

	if (state->progress.session_id <= 0 || state->progress.history_id <= 0 ||
	    !state->unfocused_since || !state->last_finished || state->pending ||
	    state->progress.completed_turns < 3 ||
	    (state->has_recap && state->progress.completed_turns - state->last_recapped_turns < 2))
		return 0;

	return state->retry_at ? now >= state->retry_at : now - since >= CLI_RECAP_DELAY_MS;
}

void cli_recap_set_renderer(struct cli_application *ctx,
			    const struct cli_recap_renderer *renderer)
{
	if (!ctx)
		return;

	ctx->recap.renderer = renderer;
}

void cli_recap_focus(struct cli_application *ctx, int focused, int64_t now)
{
	if (!ctx)
		return;

	if (focused) {
		ctx->recap.unfocused_since = 0;
		ctx->recap.retry_at = 0;
		ctx->recap.retried = 0;
		if (ctx->recap.pending && ctx->recap.automatic)
			cli_recap_runtime_cancel(ctx);
	} else if (!ctx->recap.unfocused_since) {
		ctx->recap.unfocused_since = now;
	}
}

void cli_recap_turn_finished(struct cli_application *ctx, int64_t now)
{
	ctx->recap.last_finished = now;
	ctx->recap.retry_at = 0;
	ctx->recap.retried = 0;
	ctx->recap.next_poll = 0;
}

static void cli_recap_seen(struct cli_recap_state *state, int save)
{
	size_t oldest = 0;

	for (size_t i = 0; i < CLI_RECAP_SESSION_CACHE_MAX; i++) {
		if (state->seen[i].session_id == state->progress.session_id) {
			state->seen[i].used = ++state->seen_clock;
			if (save)
				state->seen[i].completed_turns = state->last_recapped_turns;
			else {
				state->last_recapped_turns = state->seen[i].completed_turns;
				state->has_recap = 1;
			}

			return;
		}

		if (state->seen[i].used < state->seen[oldest].used)
			oldest = i;
	}

	if (save) {
		state->seen[oldest].session_id = state->progress.session_id;
		state->seen[oldest].completed_turns = state->last_recapped_turns;
		state->seen[oldest].used = ++state->seen_clock;
	}
}

static void cli_recap_failure(struct cli_application *ctx, int rc, int automatic)
{
	if (automatic) {
		if (!ctx->recap.retried) {
			ctx->recap.retried = 1;
			ctx->recap.retry_at = cli_recap_now() + CLI_RECAP_RETRY_MS;
		} else {
			/* Retry only once for this revision or focus interval. */
			ctx->recap.retry_at = INT64_MAX;
		}

		return;
	}

	if (rc == NB_ERR_CANCELLED)
		return;

	if (ctx->recap.renderer && ctx->recap.renderer->failed)
		ctx->recap.renderer->failed(ctx, rc);
}

struct cli_recap_start_call {
	int automatic;
	int result;
	int wait;
	int stop_result;
	int64_t session_id;
	struct runtime_recap_progress progress;
};

static int cli_recap_prepare_on_owner(struct cli_application *ctx, void *data)
{
	struct cli_recap_start_call *call = data;
	call->wait = !ctx->input_status.enabled;
	call->session_id = cli_sessions_current_id(ctx);
	if (ctx->turn_active)
		return NB_ERR_BUSY;

	if (ctx->recap.pending)
		return NB_ERR_STATE;

	if (call->session_id <= 0)
		return NB_ERR_NO_DATA;

	cJSON_Delete(ctx->recap_deferred);
	ctx->recap_deferred = NULL;
	ctx->recap_starting_session = call->session_id;
	return NB_OK;
}

static int cli_recap_started_on_owner(struct cli_application *ctx, void *data)
{
	const struct cli_recap_start_call *call = data;
	cJSON *deferred NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	if (call->session_id > 0 && ctx->recap_starting_session == call->session_id) {
		ctx->recap_starting_session = 0;
		deferred = cJSON_StealOwner(&ctx->recap_deferred);
	}

	if (call->session_id > 0 && cli_sessions_current_id(ctx) != call->session_id)
		return NB_ERR_CANCELLED;

	if (call->result != NB_OK) {
		cli_recap_failure(ctx, call->result, call->automatic);
		return call->result;
	}

	ctx->recap.request = call->progress;
	ctx->recap.pending = 1;
	ctx->recap.result_code = 0;
	ctx->recap.automatic = call->automatic;
	if (ctx->recap.progress.session_id != ctx->recap.request.session_id) {
		ctx->recap.has_recap = 0;
		ctx->recap.last_finished = cli_recap_now();
		ctx->recap.retry_at = 0;
		ctx->recap.retried = 0;
	}

	/* A metadata request advances the request revision, not the conversation. */
	ctx->recap.progress = ctx->recap.request;
	cli_recap_seen(&ctx->recap, 0);
	if (deferred) {
		const struct morph_event event = {
			.type = MORPH_EVENT_BACKGROUND, .name = "session.recap",
			.phase = "end", .data = deferred,
		};
		cli_recap_event(ctx, &event);
	}

	return NB_OK;
}

static int cli_recap_wait_on_owner(struct cli_application *ctx, void *data)
{
	const struct cli_recap_start_call *call = data;
	if (cli_sessions_current_id(ctx) != call->session_id)
		return NB_ERR_CANCELLED;

	if (!ctx->recap.pending)
		return ctx->recap.result_code;

	if (call->stop_result) {
		cli_recap_runtime_cancel(ctx);
		return call->stop_result;
	}

	return NB_ERR_AGAIN;
}

static int cli_recap_wait_worker(struct cli_application *ctx, struct cli_recap_start_call *call)
{
	int64_t deadline = nb_time_monotonic_ms() + 60000;
	for (;;) {
		if (cli_command_job_is_current(ctx->input_job) &&
		    nb_cancel_requested(&ctx->input_job->cancel))
			call->stop_result = NB_ERR_CANCELLED;
		else if (nb_time_monotonic_ms() >= deadline)
			call->stop_result = NB_ERR_TIMEOUT;

		int rc = cli_event_queue_call_owner(ctx, cli_recap_wait_on_owner, call);
		if (rc != NB_ERR_AGAIN)
			return rc;

		nb_time_sleep_ms(25);
	}
}

int cli_recap_start(struct cli_application *ctx, int automatic)
{
	struct cli_recap_start_call call = {.automatic = automatic};
	if (ctx->sessions && !cli_event_queue_is_owner(ctx)) {
		call.result = cli_event_queue_call_owner(ctx, cli_recap_prepare_on_owner, &call);
		if (call.result == NB_OK)
			call.result = cli_recap_progress_request(ctx, "recap.request", automatic,
				call.session_id, &call.progress);

		int rc = cli_event_queue_call_owner(ctx, cli_recap_started_on_owner, &call);
		return rc || automatic || !call.wait ? rc : cli_recap_wait_worker(ctx, &call);
	}

	/* Manual client requests belong to the command worker. The owner may only
	 * reach this branch while another command is already occupying that worker. */
	if (ctx->turn_active || (ctx->sessions && !automatic))
		call.result = NB_ERR_BUSY;
	else if (ctx->sessions && cli_sessions_current_id(ctx) > 0)
		call.result = cli_recap_progress_request(ctx, "recap.request", automatic, 0,
			&call.progress);
	else
		call.result = runtime_recap_request(ctx->runtime, automatic, &call.progress);

	int rc = cli_recap_started_on_owner(ctx, &call);
	if (rc)
		return rc;

	/* The interactive loop stays responsive. Other fronts wait only on explicit /recap. */
	while (!automatic && !ctx->input_status.enabled && ctx->events && ctx->recap.pending) {
		struct pollfd wake = {cli_event_queue_wake_fd(ctx), POLLIN, 0};

		(void)poll(&wake, 1, 100);
		(void)cli_event_queue_drain(ctx);
		(void)cli_sessions_drain(ctx);
	}

	return ctx->recap.pending ? 0 : ctx->recap.result_code;
}

void cli_recap_tick(struct cli_application *ctx, int64_t now)
{
	struct runtime_recap_progress progress;
	struct cli_recap_state *state = &ctx->recap;
	const struct config *config;
	int64_t session_id;

	if (!ctx->runtime || ctx->turn_active || cli_output_overlay_visible(ctx) ||
	    now < state->next_poll)
		return;

	state->next_poll = now + 1000;
	/* A new CLI has no session until its first submitted turn. */
	if (runtime_session_current_id(ctx->runtime, &session_id) != 0)
		return;

	if (session_id <= 0) {
		state->progress = (struct runtime_recap_progress){0};
		state->has_recap = 0;
		state->last_finished = 0;
		state->retry_at = 0;
		state->retried = 0;
		return;
	}

	config = runtime_config_borrow(ctx->runtime);
	/* Client polling must not cold-load a focused idle actor and reserve its
	 * management slot. The synchronous compatibility runtime is already resident. */
	if (ctx->sessions && !state->pending && (!state->unfocused_since || !config ||
	    !config->general.auto_recap))
		return;

	int rc = ctx->sessions ? cli_recap_progress_request(ctx, "recap.progress", 0, 0, &progress) :
		runtime_recap_progress(ctx->runtime, &progress);

	if (rc != 0)
		return;

	if (progress.session_id != state->progress.session_id) {
		state->has_recap = 0;
		state->progress = progress;
		cli_recap_seen(state, 0);
		state->last_finished = now;
		state->retry_at = 0;
		state->retried = 0;
		if (state->unfocused_since)
			state->unfocused_since = now;
	} else if (progress.revision != state->progress.revision ||
		   progress.history_id != state->progress.history_id) {
		cli_recap_turn_finished(ctx, now);
	}

	state->progress = progress;
	if (config && config->general.auto_recap && cli_recap_due(state, now))
		(void)cli_recap_start(ctx, 1);
}

void cli_recap_event(struct cli_application *ctx, const struct morph_event *event)
{
	const cJSON *data = event->data;
	const char *keys[] = {"session_id", "history_id", "revision", "completed_turns"};
	const cJSON *error = cJSON_GetObjectItem(data, "error_code");

	if (!event->phase || strcmp(event->phase, "end") != 0)
		return;

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		const cJSON *field = cJSON_GetObjectItem(data, keys[i]);

		if (!cJSON_IsNumber(field) || !isfinite(field->valuedouble) ||
		    field->valuedouble < 0 || field->valuedouble >= (double)INT64_MAX ||
		    (i == 3 && field->valuedouble > INT_MAX))
			return;
	}

	if (!cJSON_IsNumber(error) || !isfinite(error->valuedouble) ||
	    error->valuedouble < INT_MIN || error->valuedouble > INT_MAX)
		return;

	struct runtime_recap_progress progress = {
		.session_id =
			(int64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(data, "session_id")),
		.history_id =
			(int64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(data, "history_id")),
		.revision = (uint64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(data, "revision")),
		.completed_turns =
			(int)cJSON_GetNumberValue(cJSON_GetObjectItem(data, "completed_turns")),
	};
	int automatic = cJSON_IsTrue(cJSON_GetObjectItem(data, "automatic"));
	int rc = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(data, "error_code"));
	const char *summary = cJSON_GetStringValue(cJSON_GetObjectItem(data, "summary"));
	const char *next = cJSON_GetStringValue(cJSON_GetObjectItem(data, "next_action"));

	/* A fast backend may finish before the worker publishes its accepted
	 * request. Retain the result until that request's identity is installed. */
	if (ctx->recap_starting_session > 0 &&
	    progress.session_id == ctx->recap_starting_session) {
		cJSON *copy NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Duplicate(data, 1);
		if (copy) {
			cJSON_Delete(ctx->recap_deferred);
			ctx->recap_deferred = cJSON_StealOwner(&copy);
		}

		return;
	}

	if (progress.session_id != ctx->recap.request.session_id ||
	    progress.revision != ctx->recap.request.revision ||
	    progress.history_id != ctx->recap.request.history_id)
		return;

	ctx->recap.pending = 0;
	ctx->recap.result_code = rc;
	if (ctx->turn_active || !cli_recap_runtime_current(ctx, &progress))
		return;

	if (automatic && !runtime_config_borrow(ctx->runtime)->general.auto_recap)
		return;

	if (rc < 0 || !summary || !summary[0]) {
		ctx->recap.result_code = rc < 0 ? rc : NB_ERR_PROTOCOL;
		if (ctx->presentation_mode != CLI_PRESENT_EVENTS_JSON)
			cli_recap_failure(ctx, ctx->recap.result_code, automatic);

		return;
	}

	ctx->recap.last_recapped_turns = progress.completed_turns;
	ctx->recap.progress = progress;
	ctx->recap.has_recap = 1;
	cli_recap_seen(&ctx->recap, 1);
	ctx->recap.retry_at = 0;
	if (ctx->presentation_mode == CLI_PRESENT_EVENTS_JSON)
		return;

	if (ctx->recap.renderer && ctx->recap.renderer->show)
		ctx->recap.renderer->show(ctx, summary, next);
}
