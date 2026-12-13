#include "vid_gen.h"
#include "cJSON.h"
#include <nb/cleanup.h>
#include "agent/tool_runtime.h"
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
	const cJSON *resolution = cJSON_GetObjectItemCaseSensitive(root, "resolution");
	if (resolution && video_gen_validate_resolution(local.video_llm,
		cJSON_GetStringValue(resolution)) != NB_OK) {
		cJSON_Delete(root);
		return vid_gen_setting_error(result, "invalid_resolution",
			"The selected video model does not support this resolution");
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

		cJSON *ri = cJSON_GetObjectItem(root, "reference_images");
		if (cJSON_IsString(ri)) {
			image_paths[0] = ri->valuestring;
			num_images = 1;
		} else if (cJSON_IsArray(ri)) {
			int n = cJSON_GetArraySize(ri);
			if (n > VIDEO_GEN_MAX_REFERENCE_IMAGES) {
				cJSON_Delete(root);
				(void)tool_result_success_json_text_copy(
					result, "{\"error\":\"too many reference images\"}");
				return NB_ERR_INVAL;
			}
			for (int i = 0; i < n; i++) {
				cJSON *item = cJSON_GetArrayItem(ri, i);
				if (cJSON_IsString(item)) {
					image_paths[num_images++] = item->valuestring;
				}
			}
		}

		cJSON *rv = cJSON_GetObjectItem(root, "reference_videos");
		if (cJSON_IsString(rv)) {
			video_paths[0] = rv->valuestring;
			num_videos = 1;
		} else if (cJSON_IsArray(rv)) {
			int n = cJSON_GetArraySize(rv);
			if (n > VIDEO_GEN_MAX_REFERENCE_VIDEOS) {
				cJSON_Delete(root);
				(void)tool_result_success_json_text_copy(
					result, "{\"error\":\"too many reference videos\"}");
				return NB_ERR_INVAL;
			}
			for (int i = 0; i < n; i++) {
				cJSON *item = cJSON_GetArrayItem(rv, i);
				if (cJSON_IsString(item)) {
					video_paths[num_videos++] = item->valuestring;
				}
			}
		}

		cJSON *ra = cJSON_GetObjectItem(root, "reference_audios");
		if (cJSON_IsString(ra)) {
			audio_paths[0] = ra->valuestring;
			num_audios = 1;
		} else if (cJSON_IsArray(ra)) {
			int n = cJSON_GetArraySize(ra);
			if (n > VIDEO_GEN_MAX_REFERENCE_AUDIOS) {
				cJSON_Delete(root);
				(void)tool_result_success_json_text_copy(
					result, "{\"error\":\"too many reference audios\"}");
				return NB_ERR_INVAL;
			}
			for (int i = 0; i < n; i++) {
				cJSON *audio = cJSON_GetArrayItem(ra, i);
				if (cJSON_IsString(audio))
					audio_paths[num_audios++] = audio->valuestring;
			}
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
	}

	const char *output_dir = tctx ? tool_context_output_dir_borrow(tctx) : NULL;
	struct video_result vid_res = {0};
	int rc = video_gen_create(ctx ? ctx->video_llm : NULL, prompt,
				  num_images > 0 ? image_paths_to_send : NULL,
				  num_images,
				  num_videos > 0 ? video_paths_to_send : NULL,
				  num_videos,
				  num_audios > 0 ? audio_paths_to_send : NULL,
				  num_audios, generate_audio,
				  duration, output_dir, &vid_res);
	cJSON_Delete(root);

	if (rc < 0) {
		if (vid_res.error_msg[0]) {
			char *buf NB_CLEANUP(nb_charp_cleanup) =
				malloc(strlen(vid_res.error_msg) + 64);
			if (buf) {
				snprintf(buf, strlen(vid_res.error_msg) + 64,
					 "{\"error\":\"%s\"}", vid_res.error_msg);
				(void)tool_result_success_json_text_copy(result, buf);
			} else {
				(void)tool_result_success_json_text_copy(
					result, "{\"error\":\"video generation failed\"}");
			}
		} else {
			char err_buf[256];
			snprintf(err_buf, sizeof(err_buf),
				 "{\"error\":\"video generation failed: %s\"}",
				 nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
			(void)tool_result_success_json_text_copy(result, err_buf);
		}
		return rc;
	}

	size_t msg_len = strlen(vid_res.path) + 64;
	char *msg NB_CLEANUP(nb_charp_cleanup) = malloc(msg_len);
	if (!msg)
		return NB_ERR_NOMEM;
	snprintf(msg, msg_len, "video generated: %s (%ds)",
		 vid_res.path, vid_res.duration_seconds);
	(void)tool_result_success_json_text_copy(result, msg);
	(void)tool_result_add_video_copy(result, vid_res.path, vid_res.duration_seconds);
	nb_log_write(result && result->runtime ? result->runtime->http.logger : NULL, NB_LOG_DEBUG,
		     "vid_gen: %s", msg);

	return 0;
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
		"and reference_audios arrays. Never call vid_gen multiple times for "
		"the same video. Assets are labeled image#1, video#1, audio#1, etc., "
		"in order. Use these labels in the prompt to reference specific "
		"assets. Reference videos and audios require Seedance 2.0+. "
		"Local MP4/MOV reference videos are uploaded automatically through "
		"Ark Files using the selected video model connection; HTTP(S) "
		"reference URLs are used directly. Use at least 2 seconds per "
		"reference video for Seedance 2.0.";
	const char *input_schema =
		"{\"type\":\"object\",\"properties\":{" MODEL_MEDIA_OPTIONS_SCHEMA
		"\"prompt\":{\"type\":\"string\",\"description\":\"Text description "
		"of the video. Use image#1, video#1, audio#1, etc. to reference "
		"assets\"},"
		"\"reference_images\":{\"type\":\"array\",\"items\":{\"type\":"
		"\"string\"},\"description\":\"Ordered local reference image paths\"},"
		"\"reference_videos\":{\"type\":\"array\",\"items\":{\"type\":"
		"\"string\"},\"description\":\"Ordered local paths or HTTP(S) URLs "
		"for reference videos. Local MP4/MOV files are uploaded through Ark "
		"Files; URLs are passed through unchanged. No video Base64 input\"},"
		"\"reference_audios\":{\"type\":\"array\",\"maxItems\":3,\"items\":"
		"{\"type\":\"string\"},\"description\":\"Ordered local MP3/WAV paths "
		"or HTTP(S) URLs; requires a reference image or video\"},"
		"\"generate_audio\":{\"type\":\"boolean\",\"description\":\"Generate "
		"synchronized audio; defaults true when supported and is required "
		"with reference_audios\"},"
		"\"duration\":{\"type\":\"integer\",\"description\":\"Video duration "
		"in seconds\"},\"resolution\":{\"type\":\"string\",\"enum\":[\"480p\","
		"\"720p\",\"1080p\",\"4k\"],\"description\":\"Output resolution; only "
		"values supported by the selected model are accepted\"}},"
		"\"required\":[\"prompt\"]}";
	struct tool_spec spec NB_CLEANUP(tool_spec_cleanup) = {
		.origin = TOOL_ORIGIN_BUILTIN,
		.flags = TOOL_FLAG_MEDIA | TOOL_FLAG_MANAGED_STATE,
		.name = "vid_gen",
		.description = description,
		.input_schema = input_schema,
		.output_schema = TOOL_OBJECT_OUTPUT_SCHEMA,
		.exec = vid_gen_exec,
		.user_data = ctx,
		.user_data_destroy = vid_gen_context_destroy,
	};
	int rc = tool_register_take(reg, &spec);
	if (rc == 0)
		tool_set_timeout(reg, "vid_gen", 600);
	return rc;
}
