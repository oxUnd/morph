#include "vid_gen.h"
#include "persistence/orm/runtime_store.h"
#include <nb/hash.h>
#include <nb/encoding.h>
#include "cJSON.h"
#include <nb/cleanup.h>
#include "agent/tool_runtime.h"
#include "agent/guardrail_recovery.h"
#include "agent/tool_model.h"
#include "models/llm.h"
#include "agent/tool_context.h"
#include "models/video_gen.h"
#include "render/video.h"
#include <nb/log.h>
#include "errors.h"
#include "cJSON.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <limits.h>
#include <math.h>

struct vid_gen_context {
	struct model *video_llm;
	struct tool_context *tctx;
};

static int vid_gen_setting_error(struct tool_result *result, const char *code,
	const char *message)
{
	int rc = tool_result_error_copy(result, code, message);
	return rc != NB_OK ? rc : NB_ERR_INVAL;
}

static void vid_gen_context_destroy(void *user_data)
{
	free(user_data);
}

static int is_http_url(const char *s)
{
	return s && (strncmp(s, "http://", 7) == 0 ||
		     strncmp(s, "https://", 8) == 0);
}

static int is_supported_audio_path(const char *path)
{
	const char *ext;

	if (is_http_url(path))
		return 1;
	ext = path ? strrchr(path, '.') : NULL;
	return ext && (strcasecmp(ext, ".mp3") == 0 ||
		       strcasecmp(ext, ".wav") == 0);
}

struct video_pending {
	struct video_task_observer observer;
	struct runtime_video_scope owner;
	struct tool_result *result;
	const cJSON *input;
	const char *id;
	int duration;
	int saved;
	nb_buf *list;
};

static int video_pending_save(void *context, const char *id, int duration)
{
	struct video_pending *pending = context;
	int rc = runtime_video_save(&pending->owner, id, duration);
	pending->saved = rc == NB_OK;
	int saved = guardrail_video_accepted(pending->result, pending->input,
					    pending->owner.key, id);
	return rc ? rc : saved;
}

static int video_pending_remove(void *context, const char *id)
{
	struct video_pending *pending = context;
	if (!pending->saved)
		return NB_OK;

	int rc = runtime_video_remove(&pending->owner, id);
	if (rc == NB_OK || rc == NB_ERR_NO_DATA)
		pending->saved = 0;

	return rc;
}

static int video_pending_visit(const char *id, int duration, void *data)
{
	struct video_pending *pending = data;
	if (!pending->id)
		return nb_buf_printf(pending->list, "%s (%ds)\n", id, duration)
			? NB_OK : NB_ERR_NOMEM;

	if (!strcmp(id, pending->id)) {
		pending->duration = duration;
		pending->saved = 1;
	}

	return NB_OK;
}

static int video_pending_init(struct video_pending *pending, struct model *model,
	const struct tool_runtime_context *runtime)
{
	if (!runtime || !runtime->db || !model)
		return NB_OK;

	pending->owner.session_id = runtime->root_session_id > 0 ?
		runtime->root_session_id : runtime->memory_session_id;
	if (pending->owner.session_id <= 0)
		return NB_OK;

	pending->owner.db = runtime->db;
	const char *parts[] = {runtime->user_id ? runtime->user_id : "", model->provider,
		model->adapter, model->api_base, model->model_id};
	nb_sha256_ctx hash;
	unsigned char digest[32];
	nb_buf encoded NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_sha256_init(&hash);
	for (size_t i = 0; i < NB_ARRAY_SIZE(parts); i++)
		nb_sha256_update(&hash, parts[i], strlen(parts[i]) + 1);

	nb_sha256_final(&hash, digest);
	int rc = nb_hex_encode(digest, sizeof(digest), false, &encoded, NULL);
	if (rc != NB_OK)
		return rc;

	pending->observer = (struct video_task_observer){
		.accepted = video_pending_save, .collected = video_pending_remove,
		.context = pending,
	};
	return nb_str_copy_to(nb_buf_str(&encoded), pending->owner.key, sizeof(pending->owner.key));
}

static int video_complete(struct tool_result *result, struct video_pending *pending,
	int rc, const struct video_result *video)
{
	if (pending->owner.db && *video->task_id && (!rc || video->terminal_failure)) {
		int saved = guardrail_video_finished(result, pending->owner.key, video->task_id);
		if (saved)
			nb_log_write(result->runtime->http.logger, NB_LOG_WARN,
				"vid_gen: could not resolve task evidence (%d)", saved);
	}

	if (pending->saved && (rc == NB_OK || video->terminal_failure)) {
		int removed = runtime_video_remove(&pending->owner, video->task_id);
		if (removed != NB_OK)
			nb_log_write(result->runtime->http.logger, NB_LOG_WARN,
				"vid_gen: could not clear task %s", video->task_id);
	}

	if (rc != NB_OK) {
		const char *message = video->error_msg[0] ? video->error_msg :
			nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc);
		if (video->task_id[0] && !video->terminal_failure) {
			bool denied = result->failure.kind == TOOL_FAILURE_NEEDS_USER;
			if (!denied)
				result->failure.kind = TOOL_FAILURE_PENDING;

			memcpy(result->failure.task, video->task_id, sizeof(result->failure.task));
			tool_result_error_format(result, denied ? "needs_user" : "video_pending",
				"%s. Remote task %s was accepted. Do not resubmit. %s",
				message, video->task_id, pending->saved ?
				"Use action=resume with this task_id and the same model." :
				"Task was not saved. Check the provider using this ID.");
		} else {
			if (!result->failure.kind && video->terminal_failure)
				result->failure.kind = TOOL_FAILURE_FATAL;

			tool_result_error_copy(result, "video_failed", message);
		}

		return rc;
	}

	int status = tool_result_success_format(result, "video generated: %s (%ds)",
		video->path, video->duration_seconds);
	if (status != NB_OK)
		return status;

	return tool_result_add_video_copy(result, video->path, video->duration_seconds);
}

static int video_input_paths(const cJSON *value, const char **paths, int capacity, int *count)
{
	if (!value)
		return NB_OK;

	if (cJSON_IsString(value)) {
		if (!*value->valuestring)
			return NB_ERR_INVAL;

		paths[0] = value->valuestring;
		*count = 1;
		return NB_OK;
	}

	if (!cJSON_IsArray(value))
		return NB_ERR_INVAL;

	*count = cJSON_GetArraySize(value);
	if (*count > capacity)
		return NB_ERR_RANGE;

	int i = 0;
	const cJSON *item;
	cJSON_ArrayForEach(item, value) {
		const char *path = cJSON_GetStringValue(item);
		if (!path || !*path)
			return NB_ERR_INVAL;

		paths[i++] = path;
	}

	return NB_OK;
}

static int vid_gen_exec(const char *args_json, struct tool_result *result, void *user_data)
{
	struct vid_gen_context local = {0};
	struct tool_model_request model_request NB_CLEANUP(tool_model_request_cleanup) = {0};

	if (user_data)
		local = *(struct vid_gen_context *)user_data;
	struct vid_gen_context *ctx = user_data ? &local : NULL;
	struct tool_context *tctx = ctx ? ctx->tctx : NULL;

	if (!result)
		return NB_ERR_INVAL;

	result->failure.phase = MEDIA_PHASE_PREPARE;
	cJSON *root = cJSON_Parse(args_json);
	int selection_rc = tool_model_request_init(&model_request, "video", root,
		result->runtime, local.video_llm);
	if (selection_rc != NB_OK) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_model_key", "Unknown or invalid video model key");
		return selection_rc;
	}

	local.video_llm = model_request.model;
	int options_rc = model_media_options_apply(ctx ? ctx->video_llm : NULL, root);
	if (options_rc) {
		cJSON_Delete(root);
		tool_result_error_copy(result, "invalid_media_settings", nb_status_str(options_rc));
		return options_rc;
	}
	const cJSON *ratio = cJSON_GetObjectItemCaseSensitive(root, "ratio");
	if (ratio && video_gen_validate_ratio(local.video_llm, cJSON_GetStringValue(ratio))) {
		cJSON_Delete(root);
		return vid_gen_setting_error(result, "invalid_ratio",
			"The selected video model does not support this aspect ratio");
	}

	const cJSON *resolution = cJSON_GetObjectItemCaseSensitive(root, "resolution");
	if (resolution && video_gen_validate_resolution(local.video_llm,
		cJSON_GetStringValue(resolution)) != NB_OK) {
		cJSON_Delete(root);
		return vid_gen_setting_error(result, "invalid_resolution",
			"The selected video model does not support this resolution");
	}

	const char *output_dir = tctx ? tool_context_output_dir_borrow(tctx) : NULL;
	struct video_pending pending = {0};
	int prepared = video_pending_init(&pending, local.video_llm, result->runtime);
	const cJSON *operation = cJSON_GetObjectItemCaseSensitive(root, "action");
	const cJSON *task = cJSON_GetObjectItemCaseSensitive(root, "task_id");
	const char *action = operation ? cJSON_GetStringValue(operation) : "generate";
	int resume = action && !strcmp(action, "resume");
	int list = action && !strcmp(action, "list");
	pending.id = cJSON_GetStringValue(task);
	if (prepared || !action || (!list && !resume && strcmp(action, "generate")) ||
	    (resume ? !pending.id || !*pending.id : task != NULL)) {
		cJSON_Delete(root);
		return vid_gen_setting_error(result, "invalid_action",
			"Use generate, list or resume with a saved task_id");
	}

	if (resume || list) {
		nb_buf tasks NB_CLEANUP(nb_buf_cleanup) = {0};
		pending.list = &tasks;
		int rc = pending.owner.db ? runtime_video_visit(&pending.owner,
			video_pending_visit, &pending) : NB_ERR_NO_DATA;
		if (list && rc == NB_OK)
			rc = tool_result_success_text_copy(result, tasks.len ?
				nb_buf_cstr(&tasks) : "No pending video tasks");

		if (rc || (resume && !pending.saved)) {
			cJSON_Delete(root);
			return vid_gen_setting_error(result, "video_task_unavailable",
				"No matching task for this conversation and model");
		}

		if (list) {
			cJSON_Delete(root);
			return NB_OK;
		}

		struct video_result resumed = {0};
		result->failure.phase = MEDIA_PHASE_NONE;
		rc = video_gen_collect(local.video_llm, pending.id, pending.duration,
			output_dir, &pending.observer, &resumed);
		cJSON_Delete(root);
		if (local.video_llm)
			result->failure = local.video_llm->result.failure;

		return video_complete(result, &pending, rc, &resumed);
	}

	const char *prompt = NULL;
	const char *image_paths[VIDEO_GEN_MAX_REFERENCE_IMAGES];
	int num_images = 0;
	const char *video_paths[VIDEO_GEN_MAX_REFERENCE_VIDEOS];
	int num_videos = 0;
	const char *audio_paths[VIDEO_GEN_MAX_REFERENCE_AUDIOS];
	int num_audios = 0;
	int generate_audio = -1;
	int duration = 5;

	memset(image_paths, 0, sizeof(image_paths));
	memset(video_paths, 0, sizeof(video_paths));
	memset(audio_paths, 0, sizeof(audio_paths));

	if (root) {
		cJSON *p = cJSON_GetObjectItem(root, "prompt");
		if (cJSON_IsString(p)) prompt = p->valuestring;

		int images_rc = video_input_paths(cJSON_GetObjectItem(root, "reference_images"),
			image_paths, VIDEO_GEN_MAX_REFERENCE_IMAGES, &num_images);
		int videos_rc = video_input_paths(cJSON_GetObjectItem(root, "reference_videos"),
			video_paths, VIDEO_GEN_MAX_REFERENCE_VIDEOS, &num_videos);
		int audios_rc = video_input_paths(cJSON_GetObjectItem(root, "reference_audios"),
			audio_paths, VIDEO_GEN_MAX_REFERENCE_AUDIOS, &num_audios);
		const struct reference_limits host = {
			.images = VIDEO_GEN_MAX_REFERENCE_IMAGES,
			.videos = VIDEO_GEN_MAX_REFERENCE_VIDEOS,
			.audios = VIDEO_GEN_MAX_REFERENCE_AUDIOS,
			.total = VIDEO_GEN_MAX_REFERENCES,
		};
		struct reference_limits limits = local.video_llm
			? model_reference_limits(local.video_llm, 1) : host;
		char diagnostic[192];
		if (reference_counts_check(limits, num_images, num_videos, num_audios,
					   diagnostic, sizeof(diagnostic))) {
			cJSON_Delete(root);
			tool_result_error_copy(result, "reference_limit", diagnostic);
			return NB_ERR_INVAL;
		}

		if (images_rc || videos_rc || audios_rc) {
			cJSON_Delete(root);
			tool_result_error_copy(result, "invalid_references",
				"Each reference must be a non-empty path or supported URL.");
			return NB_ERR_INVAL;
		}

		cJSON *ga = cJSON_GetObjectItem(root, "generate_audio");
		if (cJSON_IsBool(ga))
			generate_audio = cJSON_IsTrue(ga) ? 1 : 0;

		cJSON *d = cJSON_GetObjectItem(root, "duration");
		if (d) {
			if (!cJSON_IsNumber(d) || !isfinite(d->valuedouble) ||
			    d->valuedouble < -1 || d->valuedouble > INT_MAX ||
			    floor(d->valuedouble) != d->valuedouble) {
				cJSON_Delete(root);
				return vid_gen_setting_error(result, "invalid_duration",
					"Video duration must be a supported whole number "
					"of seconds");
			}

			duration = (int)d->valuedouble;
		}
	}

	if (!prompt) {
		cJSON_Delete(root);
		(void)tool_result_success_json_text_copy(
			result, "{\"error\":\"missing 'prompt' parameter. "
				"Usage: vid_gen({\\\"prompt\\\": \\\"a flying drone\\\", "
				"\\\"reference_images\\\": [\\\"img1.jpg\\\", \\\"img2.png\\\"], "
				"\\\"reference_videos\\\": [\\\"clip1.mp4\\\"], "
				"\\\"reference_audios\\\": [\\\"music.mp3\\\"]})\"}");
		return NB_ERR_INVAL;
	}

	char resolved_images[VIDEO_GEN_MAX_REFERENCE_IMAGES][PATH_MAX];
	char resolved_videos[VIDEO_GEN_MAX_REFERENCE_VIDEOS][PATH_MAX];
	char resolved_audios[VIDEO_GEN_MAX_REFERENCE_AUDIOS][PATH_MAX];
	const char *image_paths_to_send[VIDEO_GEN_MAX_REFERENCE_IMAGES];
	const char *video_paths_to_send[VIDEO_GEN_MAX_REFERENCE_VIDEOS];
	const char *audio_paths_to_send[VIDEO_GEN_MAX_REFERENCE_AUDIOS];

	for (int i = 0; i < num_images; i++) {
		image_paths_to_send[i] = image_paths[i];
		if (tctx && image_paths[i] && image_paths[i][0]) {
			int rc = tool_context_authorize_path(
				tctx, TOOL_PATH_READ, image_paths[i],
				resolved_images[i], sizeof(resolved_images[i]));
			if (rc < 0) {
				cJSON_Delete(root);
				if (rc == NB_ERR_NOT_FOUND)
					(void)tool_result_success_json_text_copy(
						result,
						"{\"error\":\"reference image not found\"}");
				else
					(void)tool_result_success_json_text_copy(
						result, "{\"error\":\"read path outside workspace: "
							"permission denied\"}");
				return rc;
			}
			image_paths_to_send[i] = resolved_images[i];
		}

		int checked = guardrail_check_reference(result, image_paths_to_send[i]);
		if (checked) {
			cJSON_Delete(root);
			return checked;
		}
	}

	for (int i = 0; i < num_videos; i++) {
		video_paths_to_send[i] = video_paths[i];
		if (tctx && video_paths[i] && video_paths[i][0] &&
		    !is_http_url(video_paths[i])) {
			int rc = tool_context_authorize_path(
				tctx, TOOL_PATH_READ, video_paths[i],
				resolved_videos[i], sizeof(resolved_videos[i]));
			if (rc < 0) {
				cJSON_Delete(root);
				if (rc == NB_ERR_NOT_FOUND)
					(void)tool_result_success_json_text_copy(
						result,
						"{\"error\":\"reference video not found\"}");
				else
					(void)tool_result_success_json_text_copy(
						result, "{\"error\":\"read path outside workspace: "
							"permission denied\"}");
				return rc;
			}
			video_paths_to_send[i] = resolved_videos[i];
		}

		int checked = guardrail_check_reference(result, video_paths_to_send[i]);
		if (checked) {
			cJSON_Delete(root);
			return checked;
		}
	}

	for (int i = 0; i < num_audios; i++) {
		audio_paths_to_send[i] = audio_paths[i];
		if (!is_supported_audio_path(audio_paths[i])) {
			cJSON_Delete(root);
			(void)tool_result_success_json_text_copy(
				result, "{\"error\":\"reference audio must be MP3 or WAV\"}");
			return NB_ERR_INVAL;
		}
		if (tctx && !is_http_url(audio_paths[i])) {
			int auth_rc = tool_context_authorize_path(
				tctx, TOOL_PATH_READ, audio_paths[i],
				resolved_audios[i], sizeof(resolved_audios[i]));
			if (auth_rc < 0) {
				cJSON_Delete(root);
				if (auth_rc == NB_ERR_NOT_FOUND)
					(void)tool_result_success_json_text_copy(
						result,
						"{\"error\":\"reference audio not found\"}");
				else
					(void)tool_result_success_json_text_copy(
						result, "{\"error\":\"read path outside workspace: "
							"permission denied\"}");
				return auth_rc;
			}
			audio_paths_to_send[i] = resolved_audios[i];
		}

		int checked = guardrail_check_reference(result, audio_paths_to_send[i]);
		if (checked) {
			cJSON_Delete(root);
			return checked;
		}
	}

	pending.result = result;
	pending.input = root;
	struct video_result vid_res = {0};
	const struct video_request request = {
		.prompt = prompt, .image_paths = image_paths_to_send, .num_images = num_images,
		.video_paths = video_paths_to_send, .num_videos = num_videos,
		.audio_paths = audio_paths_to_send, .num_audios = num_audios,
		.generate_audio = generate_audio, .duration = duration,
	};
	result->failure.phase = MEDIA_PHASE_NONE;
	int rc = video_gen_submit(local.video_llm, &request, output_dir,
				  &pending.observer, &vid_res);
	cJSON_Delete(root);

	if (local.video_llm)
		result->failure = local.video_llm->result.failure;

	return video_complete(result, &pending, rc, &vid_res);
}

int vid_gen_init(struct tool_registry *reg, struct model *video_llm,
		 struct tool_context *tctx)
{
	if (!reg)
		return NB_ERR_INVAL;

	struct vid_gen_context *ctx = malloc(sizeof(*ctx));
	if (!ctx)
		return NB_ERR_NOMEM;
	ctx->video_llm = video_llm;
	ctx->tctx = tctx;

	const char *description =
		"Generate a video from a text prompt with optional reference "
		"images, videos, and audios. IMPORTANT: Always pass ALL reference "
		"assets in a single call via the reference_images, reference_videos, "
		"and reference_audios arrays. Avoid duplicate submissions. Assets "
		"are labeled image#1, video#1, audio#1, etc., "
		"in order. Use these labels in the prompt to reference specific "
		"assets. Follow the selected model reference limits. "
		"Local MP4/MOV reference videos are uploaded automatically through "
		"Ark Files using the selected video model connection; HTTP(S) "
		"reference URLs are used directly. Output "
		"duration does not trim inputs. Check local clips with ffprobe via exec. "
		"For excess duration, honor the requested interval or select a relevant "
		"segment. Use FFmpeg via exec to trim to a new MP4, verify it and keep "
		"all originals and reference order. If explicitly rejected for input "
		"limits, retry once with corrected inputs. Stop on moderation, copyright or "
		"privacy rejection. Never rewrite, replace, delegate or switch models to "
		"retry a rejected goal. Never resubmit an accepted "
		"or uncertain job. Respect exact Canvas bindings. If a bound path must "
		"change, report the required replacement for a new run. "
		"Generate requires prompt. After interruption use action=list then "
		"action=resume with task_id and the same model_key in this conversation. "
		"Resume only queries an existing task. Cancellation stops local waiting.";
	const char *input_schema =
		"{\"type\":\"object\",\"properties\":{" MODEL_MEDIA_OPTIONS_SCHEMA
		"\"action\":{\"type\":\"string\",\"enum\":[\"generate\",\"list\",\"resume\"]},"
		"\"task_id\":{\"type\":\"string\"},"
		"\"prompt\":{\"type\":\"string\",\"description\":\"Text description "
		"of the video. Use image#1, video#1, audio#1, etc. to reference "
		"assets\"},"
		"\"reference_images\":{\"type\":\"array\",\"maxItems\":30,\"items\":{\"type\":"
		"\"string\"},\"description\":\"Ordered local reference image paths\"},"
		"\"reference_videos\":{\"type\":\"array\",\"maxItems\":10,\"items\":{\"type\":"
		"\"string\"},\"description\":\"Ordered local paths or HTTP(S) URLs "
		"for reference videos. Local MP4/MOV files are uploaded through Ark "
		"Files; URLs are passed through unchanged. No video Base64 input\"},"
		"\"reference_audios\":{\"type\":\"array\",\"maxItems\":10,\"items\":"
		"{\"type\":\"string\"},\"description\":\"Ordered local MP3/WAV paths "
		"or HTTP(S) URLs; requires a reference image or video\"},"
		"\"generate_audio\":{\"type\":\"boolean\",\"description\":\"Generate "
		"synchronized audio; defaults true when supported and is required "
		"with reference_audios\"},"
		"\"duration\":{\"type\":\"integer\",\"description\":\"Output duration "
		"in seconds, independent of reference clip length\"},\"resolution\":{\"type\":\"string\",\"enum\":[\"480p\","
		"\"720p\",\"1080p\",\"4k\"],\"description\":\"Output resolution; only "
		"values supported by the selected model are accepted\"},"
		"\"ratio\":{\"type\":\"string\",\"description\":\"Supported output aspect "
		"ratio, e.g. 16:9 or 9:16, independent of resolution\"}},"
		"\"required\":[]}";
	struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {
		.origin = TOOL_ORIGIN_BUILTIN,
		.flags = TOOL_FLAG_MEDIA | TOOL_FLAG_MANAGED_STATE | TOOL_FLAG_OWNS_TIMEOUT,
		.name = "vid_gen",
		.description = description,
		.input_schema = input_schema,
		.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
		.exec = vid_gen_exec,
		.user_data = ctx,
		.user_data_destroy = vid_gen_context_destroy,
	};
	return tool_register_take(reg, &spec);
}
