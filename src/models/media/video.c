#include "models/video_gen.h"
#include "models/video_provider.h"
#include "models/model.h"
#include "models/adapters/registry.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <nb/utf8.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

int video_gen_capabilities(const struct model *model, struct video_capabilities *caps)
{
	const struct video_provider_ops *ops;

	if (!model || !caps)
		return NB_ERR_INVAL;
	ops = video_provider_resolve(model);
	if (!ops)
		return NB_ERR_UNSUPPORTED;
	int rc = ops->capabilities(model, caps);
	if (rc)
		return rc;

	caps->references = model_reference_resolve(model, true, caps->references);
	caps->supports_reference_images = caps->references.images > 0;
	caps->supports_multi_reference_images = caps->references.images > 1;
	caps->supports_reference_videos = caps->references.videos > 0;
	caps->supports_reference_audios = caps->references.audios > 0;
	if (caps->supports_reference_audios)
		caps->supports_generate_audio = 1;

	return NB_OK;
}

static int video_capability_error(struct model *self, struct video_result *result,
				  const char *capability)
{
	const char *adapter = video_gen_adapter_name(self);
	const char *model_id = self && self->model_id[0] ? self->model_id : "(not configured)";

	snprintf(result->error_msg, sizeof(result->error_msg),
		 "video adapter '%s' does not support %s for model '%s'",
		 adapter ? adapter : "(unknown)", capability, model_id);
	if (self) {
		size_t length = nb_utf8_clamp_bytes(result->error_msg,
						    sizeof(self->result.last_error) - 1);
		memcpy(self->result.last_error, result->error_msg, length);
		self->result.last_error[length] = 0;
	}

	return NB_ERR_UNSUPPORTED;
}

const char *const *video_gen_ratios(void)
{
	static const char *const values[] = {
		"16:9", "9:16", "1:1", "4:3", "3:4", "21:9", NULL};
	return values;
}

int video_gen_validate_ratio(const struct model *model, const char *ratio)
{
	struct video_capabilities caps = {0};
	if (!ratio || video_gen_capabilities(model, &caps) || !caps.resolutions)
		return NB_ERR_INVAL;

	for (const char *const *item = video_gen_ratios(); *item; item++) {
		if (!strcmp(*item, ratio))
			return NB_OK;
	}

	return NB_ERR_INVAL;
}

int video_gen_validate_resolution(const struct model *model, const char *resolution)
{
	if (!model || !resolution)
		return NB_ERR_INVAL;

	static const char *const values[] = {"480p", "720p", "1080p", "4k"};
	struct video_capabilities caps = {0};
	int rc = video_gen_capabilities(model, &caps);
	if (rc != NB_OK)
		return rc;

	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		if (!strcmp(resolution, values[i]) && (caps.resolutions & (1u << i)))
			return NB_OK;
	}

	return NB_ERR_INVAL;
}

int video_gen_create(struct model *self, const char *prompt, const char **image_paths,
		     int num_images, const char **video_paths, int num_videos,
		     const char **audio_paths, int num_audios, int generate_audio, int duration,
		     const char *output_dir, struct video_result *result)
{
	const struct video_request request = {
		.prompt = prompt, .image_paths = image_paths, .num_images = num_images,
		.video_paths = video_paths, .num_videos = num_videos,
		.audio_paths = audio_paths, .num_audios = num_audios,
		.generate_audio = generate_audio, .duration = duration,
	};
	return video_gen_submit(self, &request, output_dir, NULL, result);
}

int video_gen_resume(struct model *self, const char *id, int duration,
		     const char *output_dir, struct video_result *result)
{
	return video_gen_collect(self, id, duration, output_dir, NULL, result);
}

int video_gen_collect(struct model *self, const char *id, int duration, const char *output_dir,
		      const struct video_task_observer *observer, struct video_result *result)
{
	const struct video_provider_ops *ops = video_provider_resolve(self);
	if (!ops || !result || !ops->valid_id(id) || !self->api_base[0] ||
	    !model_api_key_borrow(self)[0])
		return NB_ERR_INVAL;

	self->result = (struct model_result){0};
	memset(result, 0, sizeof(*result));
	if (nb_str_copy_to(nb_str_from_cstr(id), result->task_id, sizeof(result->task_id)))
		return NB_ERR_RANGE;

	const struct video_request request = {.duration = duration};
	return video_task_run(self, ops, &request, NULL, output_dir, observer, result);
}

int video_gen_submit(struct model *self, const struct video_request *request,
		     const char *output_dir, const struct video_task_observer *observer,
		     struct video_result *result)
{
	if (!request)
		return NB_ERR_INVAL;

	const char *prompt = request->prompt;
	const char **image_paths = request->image_paths;
	const char **video_paths = request->video_paths;
	const char **audio_paths = request->audio_paths;
	int num_images = request->num_images, num_videos = request->num_videos;
	int num_audios = request->num_audios, generate_audio = request->generate_audio;
	int duration = request->duration;
	const struct video_provider_ops *ops;
	struct video_capabilities caps;
	int rc;

	if (!self || !prompt || !result || num_images < 0 || num_videos < 0 || num_audios < 0 ||
	    num_images > VIDEO_GEN_MAX_REFERENCE_IMAGES ||
	    num_videos > VIDEO_GEN_MAX_REFERENCE_VIDEOS ||
	    num_audios > VIDEO_GEN_MAX_REFERENCE_AUDIOS || (num_images > 0 && !image_paths) ||
	    (num_videos > 0 && !video_paths) || (num_audios > 0 && !audio_paths) ||
	    generate_audio < -1 || generate_audio > 1)
		return NB_ERR_INVAL;
	self->result = (struct model_result){.failure.phase = MEDIA_PHASE_PREPARE};
	memset(result, 0, sizeof(*result));
	if (!self->model_id[0]) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video_gen: no model configured");
		return MORPH_ERR_NOT_CONFIGURED;
	}
	for (int i = 0; i < num_images; i++)
		if (!image_paths[i] || !image_paths[i][0])
			return NB_ERR_INVAL;
	for (int i = 0; i < num_videos; i++)
		if (!video_paths[i] || !video_paths[i][0])
			return NB_ERR_INVAL;
	for (int i = 0; i < num_audios; i++)
		if (!audio_paths[i] || !audio_paths[i][0])
			return NB_ERR_INVAL;

	ops = video_provider_resolve(self);
	if (!ops) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "unsupported video adapter for provider '%s'", self->provider);
		return NB_ERR_UNSUPPORTED;
	}
	rc = video_gen_capabilities(self, &caps);
	if (rc != 0) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "unsupported video adapter for provider '%s'", self->provider);
		return rc;
	}
	if (duration > 0 && caps.max_duration > 0 &&
	    (duration < caps.min_duration || duration > caps.max_duration)) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "video duration must be between %d and %d seconds for this model",
			 caps.min_duration, caps.max_duration);
		return NB_ERR_INVAL;
	}

	if (num_images > 0 && !caps.supports_reference_images)
		return video_capability_error(self, result, "reference images");
	if (num_images > 1 && !caps.supports_multi_reference_images)
		return video_capability_error(self, result, "multiple reference images");
	if (num_videos > 0 && !caps.supports_reference_videos)
		return video_capability_error(self, result, "reference videos");
	if (num_audios > 0 && !caps.supports_reference_audios)
		return video_capability_error(self, result, "reference audios");
	rc = reference_counts_check(caps.references,
		num_images, num_videos, num_audios, result->error_msg, sizeof(result->error_msg));
	if (rc)
		return rc;

	if (num_audios > 0 && num_images == 0 && num_videos == 0) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "reference audio requires a reference image or video");
		return NB_ERR_INVAL;
	}
	if (num_audios > 0 && generate_audio == 0) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "reference audio requires generate_audio=true");
		return NB_ERR_INVAL;
	}
	if (generate_audio == 1 && !caps.supports_generate_audio)
		return video_capability_error(self, result, "audio generation");
	if (num_audios > 0)
		generate_audio = 1;
	else if (generate_audio < 0 && caps.supports_generate_audio)
		generate_audio = 1;

	/* Validate the effective settings, including inherited options, before
	 * preparing any external reference or starting an upload. */
	cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) = self->extra_body_json[0] ?
		cJSON_ParseWithOpts(self->extra_body_json, NULL, true) : NULL;
	if (self->extra_body_json[0] && !cJSON_IsObject(extra))
		return MORPH_ERR_CONFIG;

	const cJSON *ratio = cJSON_GetObjectItemCaseSensitive(extra, "ratio");
	const cJSON *resolution = cJSON_GetObjectItemCaseSensitive(extra, "resolution");
	struct video_options options = {
		.ratio = cJSON_GetStringValue(ratio),
		.resolution = cJSON_GetStringValue(resolution),
		.multi_reference = caps.supports_multi_reference_images != 0,
	};
	if (ratio && video_gen_validate_ratio(self, options.ratio)) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "vid_gen: ratio is unsupported. Choose a supported aspect ratio.");
		return NB_ERR_INVAL;
	}

	if (resolution && video_gen_validate_resolution(self, options.resolution)) {
		snprintf(result->error_msg, sizeof(result->error_msg),
			 "vid_gen: resolution is unsupported. Choose a supported resolution.");
		return NB_ERR_INVAL;
	}

	struct video_request effective = *request;
	effective.generate_audio = generate_audio;
	return video_task_run(self, ops, &effective, &options, output_dir, observer, result);
}
