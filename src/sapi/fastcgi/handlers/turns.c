#include "sapi/fastcgi/handlers/handlers.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/presentation/media_refs.h"
#include "sapi/fastcgi/handlers/files.h"
#include "sapi/fastcgi/services/input_resources.h"
#include "persistence/orm/fcgi_sessions.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/err.h>

void handle_post_turn(request_t *request)
{
	const char *session = path_param_borrow(request, "id");
	if (!session || !store_session_owned_by(request->store, session, request->user_id)) {
		reply_403(request);
		return;
	}

	cJSON *input NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *result NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &input);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	const char *prompt =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, "prompt"));
	const cJSON *title_value = cJSON_GetObjectItemCaseSensitive(input, "title_input");
	if (title_value && !cJSON_IsString(title_value)) {
		reply_400(request, "title_input must be a string");
		return;
	}

	if (!prompt || !*prompt) {
		reply_400(request, "prompt must be a nonempty string");
		return;
	}

	const cJSON *create = cJSON_GetObjectItemCaseSensitive(input, "canvas_create");
	if (create && !cJSON_IsBool(create)) {
		reply_400(request, "canvas_create must be a boolean");
		return;
	}

	nb_buf direction NB_CLEANUP(nb_buf_destroy) = {0};
	const char *intent = prompt;
	if (cJSON_IsTrue(create)) {
		if (!nb_buf_append_cstr(&direction,
			FCGI_CREATE_PREFIX "For this turn only, coordinate these steps in order.\n"
			"1. Immediately call canvas_inspect({}). For more items use next_offset "
			"as offset with limit 1 to 20.\n"
			"Plan the outputs. Honor explicit requests for output types "
			"and quantities. Infer missing details from the brief, conversation "
			"and current canvas. Keep the scope aligned with the user's goal and "
			"avoid unnecessary deliverables.\n"
			"Then identify which inputs each output needs. Honor requests for "
			"independent work and the requested dependency direction. A shared "
			"theme alone does not imply a dependency.\n"
			"2. Before spawning workers or generating content, "
			"publish the waiting cards together with canvas_create using the "
			"inspected revision and a fresh request_id. Use one add_generation "
			"operation per creative task, including one separate card for EACH "
			"requested alternative, with modality (text/image/video/audio), a short "
			"name and a self-contained prompt in the user's language. Give new "
			"cards unique ref values without @. Only prefix references with @ "
			"when using them. In the SAME batch use connect for each required "
			"input, including selected references. Set source to the input and "
			"target to the card that uses it. Shared prompt wording cannot replace "
			"this edge. Leave independent outputs unconnected. Preserve existing "
			"work. Do not add placeholder notes or group alternatives as versions.\n"
			"3. Immediately call canvas_run with a new request_id, the returned "
			"revision and node_ids from the created cards so they queue together "
			"in this Chat turn. Use the actual IDs, not @refs. A single matching "
			"output starts automatically. Follow its returned input once.\n"
			"4. Read the returned steps and dependencies. Run independent tasks "
			"in parallel. Wait for each upstream result to be completed or reused "
			"before spawning its dependent worker. If an input fails, report the "
			"blocked task without falling back to text-only generation. "
			"If canvas_run returned input, execute it yourself. "
			"Otherwise call spawn_agent with "
			"canvas_run_id and canvas_node_id as structured arguments for each ready "
			"step. For text use fork_turns=none with the configured model_key. "
			"Chat injects exact inputs including reference_images for video and "
			"records generated assets or complete final text. "
			"Workers should not repeat canvas_run, search files or call canvas_result. "
			"Only configure formats explicitly requested by the user. Otherwise omit "
			"size, ratio, duration, count and model_key so defaults and reference "
			"following apply. Use model_options or canvas_inspect view=models. "
			"Image size encodes ratio. Video size is a listed preset, not pixels. "
			"On a parameter error, correct the rejected call. For saved card "
			"settings use canvas_apply. Never cancel to recover. "
			"Never search memory or past runs for tool usage. "
			"Wait for all workers and verify results on the original cards. "
			"On endpoint_closed keep inputs and successful cards. Use canvas_apply "
			"to switch failed cards to a different compatible model, then canvas_run "
			"with a fresh request_id for those cards only. "
			"Do not add duplicate files. Report failures honestly." FCGI_CREATE_BRIEF) ||
		    !nb_buf_append_cstr(&direction, prompt)) {
			reply_500(request, "creative brief allocation failed");
			return;
		}

		intent = nb_buf_cstr(&direction);
	}

	char *model_input NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = fcgi_input_resources_copy(request,
					 cJSON_GetObjectItemCaseSensitive(input, "attachments"),
					 cJSON_GetObjectItemCaseSensitive(input, "resources"),
					 intent, &model_input);
	if (rc) {
		fcgi_input_resources_error(request, rc);
		return;
	}

	rc = fcgi_bridge_start_key(request->bridge, request->user_id, session, model_input,
				   prompt, cJSON_GetStringValue(title_value), NULL, &result);
	if (rc == NB_ERR_NO_SPACE || rc == NB_ERR_AGAIN) {
		reply_json(request, 429, "{\"error\":\"quota_exceeded\"}");
		return;
	}

	if (rc) {
		reply_runtime_error(request, rc);
		return;
	}

	cJSON_AddBoolToObject(result, "accepted", 1);
	char *json NB_CLEANUP(nb_charp_cleanup) = cJSON_PrintUnformatted(result);
	if (!json) {
		reply_500(request, "response allocation failed");
		return;
	}

	reply_202_json(request, json);
}
