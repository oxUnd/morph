#define _GNU_SOURCE
#include "image_gen.h"
#include "image_provider.h"
#include "media_output.h"
#include "models/llm.h"
#include <nb/log.h>
#include <nb/file.h>
#include <nb/encoding.h>
#include <nb/str.h>
#include <nb/hash.h>
#include "media/image.h"
#include <nb/cleanup.h>
#include "cJSON.h"
#include <nb/buf.h>
#include "errors.h"
#include "http/request.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <time.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "stb_image.h"

void image_input_snapshot_cleanup(struct image_input_snapshot *snapshot)
{
	if (!snapshot)
		return;

	if (snapshot->path[0])
		nb_file_remove(snapshot->path, NULL);

	memset(snapshot, 0, sizeof(*snapshot));
}

static unsigned int image_exif_u16(const unsigned char *bytes, bool little_endian)
{
	return little_endian ? (unsigned int)bytes[0] | (unsigned int)bytes[1] << 8
			     : (unsigned int)bytes[0] << 8 | (unsigned int)bytes[1];
}

static uint32_t image_exif_u32(const unsigned char *bytes, bool little_endian)
{
	return little_endian
		? (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
		  (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24
		: (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
		  (uint32_t)bytes[2] << 8 | (uint32_t)bytes[3];
}

/* Orientation belongs to IFD0. Malformed orientation metadata is unsafe for
 * strict selections because browser and native decoders may interpret it differently. */
static int image_tiff_orientation(const unsigned char *bytes, size_t length)
{
	if (length < 8 || (memcmp(bytes, "II", 2) && memcmp(bytes, "MM", 2)))
		return 0;

	bool little_endian = bytes[0] == 'I';
	if (image_exif_u16(bytes + 2, little_endian) != 42)
		return 0;

	size_t offset = image_exif_u32(bytes + 4, little_endian);
	if (offset > length || length - offset < 2)
		return 0;

	unsigned int count = image_exif_u16(bytes + offset, little_endian);
	offset += 2;
	if (count > (length - offset) / 12)
		return 0;

	int orientation = 1;
	bool found = false;
	for (unsigned int index = 0; index < count; index++) {
		const unsigned char *entry = bytes + offset + (size_t)index * 12;
		if (image_exif_u16(entry, little_endian) != 0x0112)
			continue;

		if (found || image_exif_u16(entry + 2, little_endian) != 3 ||
		    image_exif_u32(entry + 4, little_endian) != 1)
			return 0;

		orientation = (int)image_exif_u16(entry + 8, little_endian);
		found = true;
	}

	return orientation;
}

int image_source_orientation(const unsigned char *bytes, size_t length)
{
	if (!bytes && length)
		return 0;

	if (length >= 8 && !memcmp(bytes, "\x89PNG\r\n\x1a\n", 8)) {
		for (size_t offset = 8; length - offset >= 12;) {
			size_t chunk_length = image_exif_u32(bytes + offset, false);
			if (chunk_length > length - offset - 12)
				return 0;

			if (!memcmp(bytes + offset + 4, "eXIf", 4))
				return image_tiff_orientation(bytes + offset + 8, chunk_length);

			offset += chunk_length + 12;
		}

		return 1;
	}

	if (length < 2 || bytes[0] != 0xff || bytes[1] != 0xd8)
		return 1;

	size_t offset = 2;
	while (offset < length) {
		if (bytes[offset++] != 0xff)
			return 0;

		while (offset < length && bytes[offset] == 0xff)
			offset++;

		if (offset == length)
			return 0;

		unsigned int marker = bytes[offset++];
		if (marker == 0xda || marker == 0xd9)
			return 1;

		if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8))
			continue;

		if (length - offset < 2)
			return 0;

		size_t segment_length = image_exif_u16(bytes + offset, false);
		if (segment_length < 2 || segment_length > length - offset)
			return 0;

		if (marker == 0xe1 && segment_length >= 8 &&
		    !memcmp(bytes + offset + 2, "Exif\0\0", 6)) {
			int orientation = image_tiff_orientation(bytes + offset + 8,
							 segment_length - 8);
			if (orientation != 1)
				return orientation;
		}

		offset += segment_length;
	}

	return 1;
}

int image_source_sha256_validate(const char *hash)
{
	if (!hash || strlen(hash) != 64)
		return NB_ERR_INVAL;

	for (size_t index = 0; index < 64; index++) {
		if (!((hash[index] >= '0' && hash[index] <= '9') ||
		      (hash[index] >= 'a' && hash[index] <= 'f')))
			return NB_ERR_INVAL;
	}

	return NB_OK;
}

int image_input_snapshot_create(const char *source, const char *output_dir,
				struct image_input_snapshot *out)
{
	if (!source || !out || out->path[0])
		return NB_ERR_INVAL;

	nb_buf bytes NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf hash NB_CLEANUP(nb_buf_cleanup) = {0};
	struct image_input_snapshot snapshot NB_CLEANUP(image_input_snapshot_cleanup) = {0};
	int rc = nb_file_read_all(source, &bytes, MORPH_MEDIA_MAX_FILE_BYTES, NULL);
	int channels = 0;
	if (rc)
		return rc;

	if (!stbi_info_from_memory((const unsigned char *)bytes.ptr, (int)bytes.len,
		&snapshot.width, &snapshot.height, &channels))
		return NB_ERR_FORMAT;

	snapshot.channels = channels;
	snapshot.orientation = image_source_orientation((const unsigned char *)bytes.ptr, bytes.len);

	size_t pixel_bytes = 0;
	rc = image_pixel_bytes(snapshot.width, snapshot.height, 4, &pixel_bytes);
	if (rc)
		return rc;

	unsigned char digest[32];
	nb_sha256(bytes.ptr, bytes.len, digest);
	rc = nb_hex_encode(digest, sizeof(digest), false, &hash, NULL);
	if (!rc)
		rc = nb_str_copy_to(nb_buf_str(&hash), snapshot.sha256, sizeof(snapshot.sha256));

	const char *extension = image_format_extension(image_format_detect(
		(const unsigned char *)bytes.ptr, bytes.len));
	if (rc || !extension)
		return rc ? rc : NB_ERR_FORMAT;

	rc = media_output_write(output_dir, "edit_source", extension, bytes.ptr, bytes.len,
				snapshot.path, sizeof(snapshot.path));
	if (rc)
		return rc;

	*out = snapshot;
	memset(&snapshot, 0, sizeof(snapshot));
	return NB_OK;
}

struct image_request_snapshots {
	struct image_input_snapshot references[IMAGE_GEN_MAX_REFERENCE_IMAGES];
	struct image_input_snapshot mask;
};

static void image_request_snapshots_cleanup(struct image_request_snapshots *snapshots)
{
	for (size_t index = 0; index < IMAGE_GEN_MAX_REFERENCE_IMAGES; index++)
		image_input_snapshot_cleanup(&snapshots->references[index]);

	image_input_snapshot_cleanup(&snapshots->mask);
}

int image_provider_build_request_meta(const struct model *model, const char *path, nb_buf *url,
				      nb_buf *auth)
{
	if (!model || !path || !url || !auth || url == auth)
		return NB_ERR_INVAL;
	if (url->ptr || auth->ptr)
		return NB_ERR_EXISTS;
	nb_buf url_owner NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf auth_owner NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = (nb_buf_init(&url_owner),
		  nb_buf_reserve(&url_owner, strlen(model->api_base) + strlen(path) + 1)
			  ? 0
			  : NB_ERR_NOMEM);
	if (rc == 0)
		rc = (nb_buf_printf(&url_owner, "%s%s", model->api_base, path) ? 0 : NB_ERR_NOMEM);
	if (rc == 0)
		rc = model_authorization_header_create(model, &auth_owner);
	if (rc != 0)
		return rc;
	(nb_buf_destroy(url), nb_buf_move(url, &url_owner));
	(nb_buf_destroy(auth), nb_buf_move(auth, &auth_owner));
	return 0;
}

nb_http_timeouts image_provider_timeouts(const struct model *model)
{
	return (nb_http_timeouts){
		.connect_ms = http_timeout_ms(model->connect_timeout_seconds > 0 ?
			model->connect_timeout_seconds : 30),
		.idle_ms = http_timeout_ms(model->idle_timeout_seconds > 0 ?
			model->idle_timeout_seconds : 300),
		.total_ms = http_timeout_ms(model->timeout_seconds),
	};
}

static const struct image_provider_ops *image_provider_resolve(const struct model *model)
{
	const char *name;

	if (!model)
		return NULL;

	name = model->adapter[0] ? model->adapter : model->provider;
	if (strcmp(name, "openai-images") == 0 ||
	    (!model->adapter[0] && strcmp(name, "openai") == 0))
		return image_openai_provider_borrow();

	if (strcmp(name, "volcengine-images") == 0 ||
	    (!model->adapter[0] && strcmp(name, "volcengine") == 0))
		return image_volcengine_provider_borrow();

	return NULL;
}

static media_failure_classifier image_classifier(const struct model *model)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);
	return ops ? ops->classify_failure : NULL;
}

int image_provider_post_json(struct model *model, const char *path, const char *label,
			     const char *body, struct image_payload *payload)
{
	nb_buf response_body NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf url NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf auth NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *headers[1];
	int rc;

	if (!label || !body || !payload)
		return NB_ERR_INVAL;
	if (payload->data)
		return NB_ERR_EXISTS;
	rc = image_provider_build_request_meta(model, path, &url, &auth);
	if (rc != 0)
		return rc;
	headers[0] = nb_buf_cstr(&auth);
	nb_http_client *http_client NB_CLEANUP(http_client_cleanup) = NULL;
	nb_http_call *http_call NB_CLEANUP(http_call_cleanup) = NULL;
	nb_vec native_headers NB_CLEANUP(nb_vec_cleanup) = {0};
	nb_http_request http_request;

	nb_vec_init(&native_headers, sizeof(nb_http_header));
	rc = http_headers_parse(&native_headers, headers, 1);
	if (rc == NB_OK) {
		nb_http_header content_type = {NB_STR_LIT("Content-Type"),
					       NB_STR_LIT("application/json")};
		if (!nb_vec_push_copy(&native_headers, &content_type))
			rc = NB_ERR_NOMEM;
	}

	http_request_init(&http_request, "POST", nb_buf_cstr(&url));
	http_request.body = nb_str_from_cstr(body);
	http_request.headers =
		(nb_http_headers){(const nb_http_header *)native_headers.data, native_headers.len};
	http_request.timeouts = image_provider_timeouts(model);
	if (rc == NB_OK)
		rc = http_client_open(&model->http, &http_client);

	if (rc == NB_OK)
		rc = http_request_run(&model->http, http_client, &http_request, NULL, &http_call);

	const nb_http_result *http_result = nb_http_call_result(http_call);
	const nb_http_response *response = http_result ? http_result->response : NULL;
	if (rc == NB_OK)
		rc = nb_http_call_take_body(http_call, &response_body, NULL);

	nb_buf_cleanup(&auth);
	nb_buf_cleanup(&url);
	if (rc == 0) {
		if (response->status_code != 200) {
			media_failure_parse_body(model, response->status_code, response_body.ptr,
						 image_classifier(model));
			snprintf(model->last_error, sizeof(model->last_error),
				 "%s returned HTTP %d: %.400s", label, response->status_code,
				 response_body.ptr ? response_body.ptr : "");
			rc = MORPH_ERR_API;
		} else {
			rc = image_provider_parse_response(model, nb_buf_cstr(&response_body),
							   payload);
		}
	}
	return rc;
}

const char *image_gen_ext_from_headers(nb_http_headers headers)
{
	nb_str type = NB_STR_NULL;
	if (!nb_http_headers_get(headers, NB_STR_LIT("Content-Type"), &type))
		return NULL;

	return image_format_extension(image_format_from_mime(type));
}

const char *image_gen_ext_from_magic(const unsigned char *data, size_t len)
{
	const char *extension = image_format_extension(image_format_detect(data, len));
	return extension ? extension : "png";
}

static const char *style_prefix(const char *style)
{
	if (!style || !*style)
		return "";
	if (strcmp(style, "realistic") == 0)
		return "Realistic photography style: ";
	if (strcmp(style, "cartoon") == 0)
		return "Cartoon/anime style: ";
	if (strcmp(style, "oil-painting") == 0)
		return "Oil painting style: ";
	if (strcmp(style, "watercolor") == 0)
		return "Watercolor painting style: ";
	if (strcmp(style, "sketch") == 0)
		return "Pencil sketch style: ";
	if (strcmp(style, "cyberpunk") == 0)
		return "Cyberpunk style: ";
	if (strcmp(style, "vintage") == 0)
		return "Vintage/retro style: ";
	if (strcmp(style, "minimalist") == 0)
		return "Minimalist flat design: ";
	return "";
}

int image_gen_validate_size(const char *size)
{
	const long long min_pixels = 2560LL * 1440LL;
	const long long max_pixels = 4096LL * 4096LL;
	char *end = NULL;
	long width;
	long height;
	long long pixels;

	if (!size || !*size)
		return 0;

	if (strcmp(size, "2k") == 0 || strcmp(size, "4k") == 0)
		return 0;

	errno = 0;
	width = strtol(size, &end, 10);
	if (errno != 0 || end == size || !end || *end != 'x')
		return NB_ERR_INVAL;
	if (width <= 0 || width > INT_MAX)
		return NB_ERR_INVAL;

	size = end + 1;
	errno = 0;
	height = strtol(size, &end, 10);
	if (errno != 0 || end == size || !end || *end != '\0')
		return NB_ERR_INVAL;
	if (height <= 0 || height > INT_MAX)
		return NB_ERR_INVAL;

	pixels = (long long)width * (long long)height;
	if (pixels < min_pixels || pixels > max_pixels)
		return NB_ERR_INVAL;

	return 0;
}

static int64_t image_units_from_dims(int width, int height)
{
	int64_t pixels;

	if (width <= 0 || height <= 0)
		return 1;
	pixels = (int64_t)width * (int64_t)height;
	return (pixels + 999999) / 1000000;
}

static void image_report_usage(struct model *self, const struct image_payload *payload,
			       const struct image_result *result)
{
	struct model_usage usage;

	if (payload && payload->has_usage)
		usage = payload->usage;
	else
		memset(&usage, 0, sizeof(usage));
	snprintf(usage.provider, sizeof(usage.provider), "%s", self ? self->provider : "openai");
	snprintf(usage.model, sizeof(usage.model), "%s", self ? self->model_id : "");
	snprintf(usage.kind, sizeof(usage.kind), "model_image");
	if (!usage.usage_source[0])
		snprintf(usage.usage_source, sizeof(usage.usage_source), "estimated");
	usage.image_units = result ? image_units_from_dims(result->width, result->height) : 1;
	model_report_usage(self, &usage);
}

int image_gen_adapter_supported(const char *provider, const char *adapter)
{
	const char *name;

	if (!provider)
		return 0;
	name = adapter && adapter[0] ? adapter : provider;
	if (strcmp(name, "openai-images") == 0 || strcmp(name, "volcengine-images") == 0)
		return 1;
	if ((!adapter || !adapter[0]) &&
	    (strcmp(name, "openai") == 0 || strcmp(name, "volcengine") == 0))
		return 1;
	return 0;
}

const char *image_gen_adapter_name(const struct model *model)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);

	return ops ? ops->name : NULL;
}

int image_gen_capabilities(const struct model *model, struct image_capabilities *caps)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);
	if (!caps)
		return NB_ERR_INVAL;

	memset(caps, 0, sizeof(*caps));
	return ops ? ops->capabilities(model, caps) : NB_ERR_UNSUPPORTED;
}

int image_gen_validate_size_for_model(const struct model *model, const char *size)
{
	const struct image_provider_ops *ops = image_provider_resolve(model);
	char normalized[64];

	if (!ops)
		return NB_ERR_UNSUPPORTED;
	return ops->normalize_size(model, size, normalized, sizeof(normalized));
}

void image_payload_cleanup(struct image_payload *payload)
{
	if (!payload)
		return;
	free(payload->data);
	memset(payload, 0, sizeof(*payload));
}

int image_provider_parse_response(struct model *model, const char *response_json,
				  struct image_payload *payload)
{
	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	cJSON *data;
	cJSON *first;
	cJSON *value;
	cJSON *usage;

	if (!response_json || !payload)
		return NB_ERR_INVAL;
	if (payload->data)
		return NB_ERR_EXISTS;
	struct image_payload parsed NB_CLEANUP(image_payload_cleanup) = {0};
	root = cJSON_Parse(response_json);
	if (!root)
		return NB_ERR_PARSE;
	const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
	if (cJSON_IsObject(error)) {
		media_failure_parse(model, 200, error, image_classifier(model));
		return MORPH_ERR_API;
	}

	data = cJSON_GetObjectItem(root, "data");
	if (!cJSON_IsArray(data) || cJSON_GetArraySize(data) == 0) {
		return NB_ERR_PROTOCOL;
	}
	first = cJSON_GetArrayItem(data, 0);
	error = cJSON_GetObjectItemCaseSensitive(first, "error");
	if (cJSON_IsObject(error)) {
		media_failure_parse(model, 200, error, image_classifier(model));
		return MORPH_ERR_API;
	}

	value = cJSON_GetObjectItem(first, "b64_json");
	if (cJSON_IsString(value) && value->valuestring) {
		parsed.kind = IMAGE_PAYLOAD_BASE64;
		parsed.data = strdup(value->valuestring);
		if (!parsed.data) {
			return NB_ERR_NOMEM;
		}
	} else {
		value = cJSON_GetObjectItem(first, "url");
		if (cJSON_IsString(value) && value->valuestring) {
			parsed.kind = IMAGE_PAYLOAD_URL;
			parsed.data = strdup(value->valuestring);
			if (!parsed.data) {
				return NB_ERR_NOMEM;
			}
		}
	}
	if (!parsed.data) {
		return NB_ERR_PROTOCOL;
	}
	value = cJSON_GetObjectItem(root, "output_format");
	snprintf(parsed.output_format, sizeof(parsed.output_format), "%s",
		 cJSON_IsString(value) && value->valuestring ? value->valuestring : "png");
	value = cJSON_GetObjectItem(root, "created");
	if (cJSON_IsNumber(value))
		parsed.usage.created = (int64_t)value->valuedouble;
	usage = cJSON_GetObjectItem(root, "usage");
	if (cJSON_IsObject(usage)) {
		value = cJSON_GetObjectItem(usage, "input_tokens");
		if (cJSON_IsNumber(value))
			parsed.usage.input_tokens = (int64_t)value->valuedouble;
		value = cJSON_GetObjectItem(usage, "output_tokens");
		if (cJSON_IsNumber(value))
			parsed.usage.output_tokens = (int64_t)value->valuedouble;
		value = cJSON_GetObjectItem(usage, "total_tokens");
		if (cJSON_IsNumber(value))
			parsed.usage.total_tokens = (int64_t)value->valuedouble;
		snprintf(parsed.usage.usage_source, sizeof(parsed.usage.usage_source), "api");
		parsed.has_usage = 1;
	}

	(void)model;
	*payload = parsed;
	memset(&parsed, 0, sizeof(parsed));
	return 0;
}

static int image_materialize(struct model *model,
			     const struct image_payload *payload, const char *output_dir,
			     struct image_result *result)
{
	nb_buf output_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int output_dir_status = NB_OK;

	nb_buf decoded NB_CLEANUP(nb_buf_destroy) = {0};
	char *out_dir NB_CLEANUP(nb_charp_cleanup) = NULL;
	char out_path[PATH_MAX];
	const char *ext;
	size_t decoded_len = 0;
	int rc;

	if (!payload || !payload->data || !result)
		return NB_ERR_INVAL;
	out_dir = ((output_dir_status = nb_path_expand(
			    &output_dir_buffer,
			    output_dir && output_dir[0] ? output_dir : "~/.morph/output", NULL)) ==
				   NB_OK
			   ? strdup(nb_buf_cstr(&output_dir_buffer))
			   : NULL);
	if (!out_dir)
		return output_dir_status != NB_OK ? output_dir_status : NB_ERR_NOMEM;
	rc = nb_file_mkdir(out_dir, true, NULL);
	if (rc != 0)
		return rc;
	if (payload->kind == IMAGE_PAYLOAD_URL) {
		snprintf(result->url, sizeof(result->url), "%s", payload->data);
		nb_http_timeouts timeouts = image_provider_timeouts(model);
		rc = media_output_download_timed(&model->http, payload->data, out_dir, "img",
			NULL, out_path, sizeof(out_path), &timeouts);
		if (rc != NB_OK) {
			model->failure.kind = TOOL_FAILURE_PENDING;
			snprintf(model->last_error, sizeof(model->last_error),
				"Image generated but download failed (%s). Do not resubmit.",
				nb_status_str(rc));
		}

		if (rc != 0)
			return rc;
	} else {
		nb_status status = nb_base64_decode(nb_str_from_cstr(payload->data), NB_B64_STD,
						    &decoded, NULL);
		decoded_len = nb_buf_len(&decoded);
		if (status != NB_OK || decoded_len == 0) {
			rc = NB_ERR_PARSE;
			return rc;
		}
		if (strcmp(payload->output_format, "jpeg") == 0 ||
		    strcmp(payload->output_format, "jpg") == 0) {
			ext = "jpg";
		} else if (strcmp(payload->output_format, "webp") == 0) {
			ext = "webp";
		} else if (strcmp(payload->output_format, "png") == 0) {
			ext = "png";
		} else {
			ext = image_gen_ext_from_magic((const unsigned char *)nb_buf_cstr(&decoded),
						       decoded_len);
		}
		rc = media_output_write(out_dir, "img", ext, nb_buf_cstr(&decoded), decoded_len,
					out_path, sizeof(out_path));
		if (rc != 0)
			return rc;
	}
	snprintf(result->path, sizeof(result->path), "%s", out_path);
	{
		int channels = 0;
		unsigned char *image =
			stbi_load(out_path, &result->width, &result->height, &channels, 0);
		if (image)
			stbi_image_free(image);
	}
	return 0;
}

int image_gen_create(struct model *self, const char *prompt, const char *style, const char *size,
		     const char **image_paths, int image_count, const char *output_dir,
		     struct image_result *result)
{
	return image_gen_create_masked(self, prompt, style, size, image_paths, image_count, NULL,
				       output_dir, result);
}

static void image_gen_pixels_cleanup(unsigned char **pixels)
{
	stbi_image_free(*pixels);
	*pixels = NULL;
}

static int image_gen_finish_transparent(struct image_result *result)
{
	int width = 0, height = 0, channels = 0;
	unsigned char *pixels NB_CLEANUP(image_gen_pixels_cleanup) =
		image_load_bounded_copy(result->path, &width, &height, &channels, 4);
	if (!pixels || (channels != 2 && channels != 4))
		return NB_ERR_FORMAT;

	bool transparent = false;
	for (size_t offset = 3; offset < (size_t)width * (size_t)height * 4; offset += 4) {
		if (pixels[offset] != 255) {
			transparent = true;
			break;
		}
	}

	if (!transparent)
		return NB_ERR_FORMAT;

	image_gen_pixels_cleanup(&pixels);
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_printf(&output, "%s.transparent.png", result->path) ||
	    nb_buf_len(&output) >= sizeof(result->path))
		return NB_ERR_RANGE;

	struct image_edit_region frame = {0, 0, width, height};
	int rc = image_composite_edit_file(result->path, result->path, &frame, NULL,
					  nb_buf_cstr(&output));
	return rc ? rc : nb_str_copy_to(nb_buf_str(&output), result->path, sizeof(result->path));
}

int image_gen_create_masked(struct model *self, const char *prompt, const char *style,
			    const char *size, const char **image_paths, int image_count,
			    const char *mask_path, const char *output_dir,
			    struct image_result *result)
{
	const struct image_provider_ops *ops;
	struct image_capabilities caps;
	struct image_payload payload NB_CLEANUP(image_payload_cleanup) = {0};
	struct image_request request;
	struct image_request_snapshots snapshots NB_CLEANUP(image_request_snapshots_cleanup) = {0};
	const char *fixed_references[IMAGE_GEN_MAX_REFERENCE_IMAGES] = {0};
	nb_buf prompt_buf NB_CLEANUP(nb_buf_cleanup) = {0};
	char normalized_size[64];
	int rc;

	if (!prompt || !result || image_count < 0 || image_count > IMAGE_GEN_MAX_REFERENCE_IMAGES ||
	    (image_count > 0 && !image_paths))
		return NB_ERR_INVAL;
	for (int i = 0; i < image_count; i++) {
		if (!image_paths[i] || !image_paths[i][0])
			return NB_ERR_INVAL;
	}
	memset(result, 0, sizeof(*result));
	memset(&payload, 0, sizeof(payload));
	if (!model_api_key_borrow(self)[0])
		return MORPH_ERR_NOT_CONFIGURED;
	ops = image_provider_resolve(self);
	if (!ops) {
		snprintf(self->last_error, sizeof(self->last_error),
			 "unsupported image adapter for provider '%s'", self->provider);
		return NB_ERR_UNSUPPORTED;
	}
	rc = ops->normalize_size(self, size, normalized_size, sizeof(normalized_size));
	if (rc != 0)
		return rc;
	rc = ops->capabilities(self, &caps);
	if (rc != 0)
		return rc;

	if (mask_path && (!caps.supports_mask || image_count != 1)) {
		snprintf(self->last_error, sizeof(self->last_error),
			 "Pixel masks require a supported image adapter and exactly one source "
			 "image");
		return NB_ERR_UNSUPPORTED;
	}

	int source_width = 0, source_height = 0;
	if (mask_path) {
		int mask_width = 0, mask_height = 0, mask_channels = 0;
		rc = image_probe_size(image_paths[0], &source_width, &source_height);
		if (!rc)
			rc = image_validate_file(mask_path);

		if (rc || !stbi_info(mask_path, &mask_width, &mask_height, &mask_channels) ||
		    source_width != mask_width || source_height != mask_height ||
		    (mask_channels != 2 && mask_channels != 4)) {
			snprintf(self->last_error, sizeof(self->last_error),
				 "Edit mask must have an alpha channel and match the source dimensions");
			return rc ? rc : NB_ERR_INVAL;
		}
	}

	if (image_count > 1 && !caps.supports_multi_reference) {
		snprintf(self->last_error, sizeof(self->last_error),
			 "image adapter '%s' does not support multiple reference "
			 "images for model '%s'",
			 ops->name, self->model_id);
		return NB_ERR_UNSUPPORTED;
	}
	if (image_count > 0 && !caps.supports_edit) {
		snprintf(self->last_error, sizeof(self->last_error),
			 "image adapter '%s' does not support reference edits "
			 "for model '%s'",
			 ops->name, self->model_id);
		return NB_ERR_UNSUPPORTED;
	}

	rc = reference_counts_check(model_reference_limits(self, 0), image_count, 0, 0,
		self->last_error, sizeof(self->last_error));
	if (rc)
		return rc;

	for (int index = 0; index < image_count; index++) {
		rc = image_input_snapshot_create(image_paths[index], output_dir,
						 &snapshots.references[index]);
		if (rc)
			return rc;

		fixed_references[index] = snapshots.references[index].path;
	}

	if (image_count > 0)
		image_paths = fixed_references;

	if (mask_path) {
		rc = image_input_snapshot_create(mask_path, output_dir, &snapshots.mask);
		if (rc)
			return rc;

		if (snapshots.mask.width != snapshots.references[0].width ||
		    snapshots.mask.height != snapshots.references[0].height ||
		    (snapshots.mask.channels != 2 && snapshots.mask.channels != 4))
			return NB_ERR_INVAL;

		if (snapshots.references[0].orientation != 1) {
			snprintf(self->last_error, sizeof(self->last_error),
				 "Precise edits require normalized image orientation; export a PNG copy first");
			return NB_ERR_UNSUPPORTED;
		}

		source_width = snapshots.references[0].width;
		source_height = snapshots.references[0].height;
		mask_path = snapshots.mask.path;
	}

	if ((nb_buf_init(&prompt_buf),
	     nb_buf_reserve(&prompt_buf, strlen(prompt) + 64) ? 0 : NB_ERR_NOMEM) != 0)
		return NB_ERR_NOMEM;
	const char *prefix = style_prefix(style);
	if (style && *style && !*prefix)
		rc = nb_buf_printf(&prompt_buf, "Style: %s\n", style) ? NB_OK : NB_ERR_NOMEM;
	else
		rc = nb_buf_append_cstr(&prompt_buf, prefix) ? NB_OK : NB_ERR_NOMEM;

	if (rc == 0)
		rc = (nb_buf_append_cstr(&prompt_buf, prompt) ? 0 : NB_ERR_NOMEM);
	if (rc != 0) {
		nb_buf_cleanup(&prompt_buf);
		return rc;
	}

	if (mask_path && !nb_buf_append_cstr(&prompt_buf,
		" Return the entire source frame, never a cropped region. Preserve its framing. "
		"The full-frame candidate will be mapped to the source dimensions, and protected "
		"pixels will be restored exactly from the source."))
		return NB_ERR_NOMEM;

	memset(&request, 0, sizeof(request));
	request.prompt = nb_buf_cstr(&prompt_buf);
	request.size = normalized_size;
	request.reference_images = image_paths;
	request.reference_image_count = image_count;
	request.mask_path = mask_path;
	cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(self->extra_body_json);
	const char *background =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(extra, "background"));
	if (background && strcmp(background, "auto")) {
		if (!caps.supports_background) {
			snprintf(self->last_error, sizeof(self->last_error),
				 "Background transparency is unsupported by the selected image "
				 "adapter");
			return NB_ERR_UNSUPPORTED;
		}

		request.background = background;
	}

	const cJSON *seed = cJSON_GetObjectItemCaseSensitive(extra, "seed");
	if (seed) {
		double number = cJSON_GetNumberValue(seed);
		if (!cJSON_IsNumber(seed) || !isfinite(number) || number < 0 || number > INT_MAX ||
		    floor(number) != number)
			return NB_ERR_INVAL;

		if (strcmp(ops->name, "volcengine-images")) {
			snprintf(self->last_error, sizeof(self->last_error),
				 "Seed is unsupported by the selected image adapter");
			return NB_ERR_UNSUPPORTED;
		}

		request.has_seed = 1;
		request.seed = (int)number;
	}

	self->failure = (struct tool_failure){0};
	self->last_error[0] = 0;
	rc = ops->execute(self, &request, &payload);
	if (rc && !self->failure.kind && !self->last_error[0] && rc != NB_ERR_INVAL)
		self->failure.kind = TOOL_FAILURE_PENDING;

	if (rc == NB_ERR_TIMEOUT || rc == NB_ERR_CANCELLED || (rc && !self->last_error[0]))
		snprintf(self->last_error, sizeof(self->last_error),
			"Image request failed (%s). Remote outcome unknown. Do not resubmit.",
			nb_status_str(rc));

	nb_buf_cleanup(&prompt_buf);
	if (rc != 0) {
		image_payload_cleanup(&payload);
		return rc;
	}
	/* The provider already returned an output. A save or edit failure
	 * must never authorize another billable POST. */
	self->failure.kind = TOOL_FAILURE_PENDING;
	rc = image_materialize(self, &payload, output_dir, result);
	if (rc == 0) {
		image_report_usage(self, &payload, result);
		self->failure.kind = TOOL_FAILURE_FATAL;
	}

	if (!rc && image_count > 0) {
		memcpy(result->source_sha256, snapshots.references[0].sha256,
		       sizeof(result->source_sha256));
		result->source_width = snapshots.references[0].width;
		result->source_height = snapshots.references[0].height;
		result->candidate_width = result->width;
		result->candidate_height = result->height;
	}

	if (!rc && background && !strcmp(background, "transparent") && !mask_path) {
		rc = image_gen_finish_transparent(result);
		if (rc) {
			snprintf(self->last_error, sizeof(self->last_error),
				 "The image provider returned no transparent pixels; an opaque "
				 "background is not a valid transparent result");
			return rc;
		}
	}

	if (!rc && mask_path) {
		nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
		if (!nb_buf_printf(&output, "%s.edit.png", result->path) ||
		    nb_buf_len(&output) >= sizeof(result->path))
			return NB_ERR_RANGE;

		rc = image_composite_edit_file(image_paths[0], result->path, NULL, mask_path,
					       nb_buf_cstr(&output));
		if (rc) {
			snprintf(self->last_error, sizeof(self->last_error),
				 "Could not preserve protected source pixels in the edited image");
			return rc;
		}

		result->source_width = source_width;
		result->source_height = source_height;
		result->candidate_width = result->width;
		result->candidate_height = result->height;
		result->width = source_width;
		result->height = source_height;
		result->protected_pixels_preserved = 1;
		memcpy(result->source_sha256, snapshots.references[0].sha256,
		       sizeof(result->source_sha256));
		rc = nb_str_copy_to(nb_buf_str(&output), result->path, sizeof(result->path));
	}

	if (!rc)
		self->failure.kind = TOOL_FAILURE_NONE;

	image_payload_cleanup(&payload);
	return rc;
}
