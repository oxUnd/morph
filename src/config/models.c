#include "config/models.h"
#include "config/settings.h"
#include "cJSON.h"
#include "errors.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/str.h>
#include <stddef.h>
#include <string.h>

struct model_config_field {
	const char *name;
	size_t offset;
	size_t capacity;
};

#define MODEL_STRING_FIELD(field) \
	{#field, offsetof(struct config_model_entry, field), \
	 sizeof(((struct config_model_entry *)0)->field)}
#define MODEL_INTEGER_FIELD(field) \
	{#field, offsetof(struct config_model_entry, field), 0}

static const struct model_config_field model_fields[] = {
	MODEL_STRING_FIELD(provider), MODEL_STRING_FIELD(adapter), MODEL_STRING_FIELD(model),
	MODEL_STRING_FIELD(api_base), MODEL_STRING_FIELD(api_key_env), MODEL_STRING_FIELD(api_key),
	MODEL_STRING_FIELD(extra_body_json), MODEL_INTEGER_FIELD(context_limit),
	MODEL_INTEGER_FIELD(max_tokens), MODEL_INTEGER_FIELD(timeout_seconds),
	MODEL_INTEGER_FIELD(retry_count), MODEL_INTEGER_FIELD(poll_interval_seconds),
	MODEL_INTEGER_FIELD(connect_timeout_seconds), MODEL_INTEGER_FIELD(idle_timeout_seconds),
	MODEL_INTEGER_FIELD(poll_idle_timeout_seconds),
	MODEL_INTEGER_FIELD(poll_timeout_seconds),
};

const char *config_model_type_name(size_t index)
{
	static const char *const types[] = {"text", "image", "video", "audio"};
	return index < sizeof(types) / sizeof(types[0]) ? types[index] : NULL;
}

int config_model_type_index(const char *type)
{
	for (size_t i = 0; type && i < CONFIG_MODEL_KIND_COUNT; i++) {
		if (!strcmp(type, config_model_type_name(i)))
			return (int)i;
	}

	return NB_ERR_NOT_FOUND;
}

int config_model_type_supported(const char *type)
{
	return config_model_type_index(type) >= 0;
}

int config_model_key_valid(const char *key)
{
	if (!key || !*key || strlen(key) >= CONFIG_MODEL_KEY_MAX || !strcmp(key, "models") ||
	    !strcmp(key, "capabilities"))
		return 0;

	for (size_t i = 0; i < sizeof(model_fields) / sizeof(model_fields[0]); i++) {
		if (!strcmp(key, model_fields[i].name))
			return 0;
	}

	for (size_t i = 0; key[i]; i++) {
		unsigned char c = (unsigned char)key[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
			continue;

		if (i && ((c >= '0' && c <= '9') || c == '_' || c == '-'))
			continue;

		return 0;
	}

	return 1;
}

const struct config_model_entry *config_model_default(const struct config *config,
						     const char *type)
{
	if (!config || !type)
		return NULL;

	if (!strcmp(type, "text"))
		return &config->models.text;

	if (!strcmp(type, "image"))
		return &config->models.image;

	if (!strcmp(type, "video"))
		return &config->models.video;

	if (!strcmp(type, "audio"))
		return &config->models.audio;

	return NULL;
}

void config_model_entry_defaults(const char *type, struct config_model_entry *out)
{
	memset(out, 0, sizeof(*out));
	if (!strcmp(type, "text") || !strcmp(type, "image")) {
		strcpy(out->provider, "openai");
		strcpy(out->api_base, "https://api.openai.com/v1");
		strcpy(out->api_key_env, "OPENAI_API_KEY");
		if (!strcmp(type, "text")) {
			strcpy(out->model, "gpt-4o");
			out->context_limit = 128000;
			out->max_tokens = 4096;
			out->timeout_seconds = 300;
			out->retry_count = 3;
		} else {
			strcpy(out->model, "dall-e-3");
			out->connect_timeout_seconds = 30;
			out->idle_timeout_seconds = 300;
		}
	} else if (!strcmp(type, "video")) {
		strcpy(out->provider, "volcengine");
		strcpy(out->model, "doubao-seedance-2-0-260128");
		strcpy(out->api_base, "https://ark.cn-beijing.volces.com/api/v3");
		strcpy(out->api_key_env, "VOLCENGINE_API_KEY");
		out->poll_interval_seconds = 5;
		out->poll_idle_timeout_seconds = 180;
	} else if (!strcmp(type, "audio")) {
		out->timeout_seconds = 600;
	} else {
		out->timeout_seconds = 300;
		out->retry_count = 3;
	}
}

int config_reference_options(const nb_toml_value *table, const char *type,
			     struct reference_options *out)
{
	const nb_toml_value *caps = nb_toml_table_get_cstr(table, "capabilities");
	if (!caps)
		return NB_OK;

	int video = !strcmp(type, "video");
	if ((!video && strcmp(type, "image")) || nb_toml_type_of(caps) != NB_TOML_TABLE)
		return NB_ERR_INVAL;

	struct reference_limits *limits = &out->limits;
	const int images = video ? VIDEO_GEN_MAX_REFERENCE_IMAGES : IMAGE_GEN_MAX_REFERENCE_IMAGES;
	const struct {
		const char *key;
		int *field;
		int max;
	} fields[] = {
		{"max_reference_images", &limits->images, images},
		{"max_total_references", &limits->total, video ? VIDEO_GEN_MAX_REFERENCES : images},
		{"max_reference_videos", &limits->videos, VIDEO_GEN_MAX_REFERENCE_VIDEOS},
		{"max_reference_audios", &limits->audios, VIDEO_GEN_MAX_REFERENCE_AUDIOS},
		{"reference_video_min_seconds", &limits->video_min, 86400},
		{"reference_video_max_seconds", &limits->video_max, 86400},
		{"reference_video_total_seconds", &limits->video_total, 86400},
		{"reference_audio_min_seconds", &limits->audio_min, 86400},
		{"reference_audio_max_seconds", &limits->audio_max, 86400},
		{"reference_audio_total_seconds", &limits->audio_total, 86400},
	};
	for (size_t i = 0; i < nb_toml_table_size(caps); i++) {
		nb_str key = nb_toml_table_key_at(caps, i);
		const nb_toml_value *value = nb_toml_table_value_at(caps, i);
		if (nb_str_eq(key, NB_STR_LIT("instructions"))) {
			if (nb_toml_type_of(value) != NB_TOML_STRING ||
			    nb_str_copy_to(nb_toml_string(value), out->instructions,
					   sizeof(out->instructions)))
				return NB_ERR_INVAL;

			continue;
		}

		size_t count = video ? sizeof(fields) / sizeof(fields[0]) : 2;
		size_t index = 0;
		while (index < count && !nb_str_eq(key, nb_str_from_cstr(fields[index].key)))
			index++;

		if (index == count || nb_toml_type_of(value) != NB_TOML_INTEGER)
			return NB_ERR_INVAL;

		int64_t number = nb_toml_integer(value);
		if (number < 0 || number > fields[index].max)
			return NB_ERR_RANGE;

		*fields[index].field = number ? (int)number : -1;
	}

	if ((limits->video_min > 0 &&
	     ((limits->video_max > 0 && limits->video_min > limits->video_max) ||
	      (limits->video_total > 0 && limits->video_min > limits->video_total))) ||
	    (limits->audio_min > 0 &&
	     ((limits->audio_max > 0 && limits->audio_min > limits->audio_max) ||
	      (limits->audio_total > 0 && limits->audio_min > limits->audio_total))))
		return NB_ERR_INVAL;

	return NB_OK;
}

int config_model_entry_load(const nb_toml_value *table, struct config_model_entry *out)
{
	if (!out)
		return NB_ERR_INVAL;

	for (size_t i = 0; i < sizeof(model_fields) / sizeof(model_fields[0]); i++) {
		const struct model_config_field *field = &model_fields[i];
		const nb_toml_value *value = nb_toml_table_get_cstr(table, field->name);
		if (!value)
			continue;

		char *target = (char *)out + field->offset;
		if (field->capacity) {
			if (nb_toml_type_of(value) != NB_TOML_STRING)
				return NB_ERR_INVAL;

			int rc = nb_str_copy_to(nb_toml_string(value), target, field->capacity);
			if (rc != NB_OK)
				return rc;
		} else {
			if (nb_toml_type_of(value) != NB_TOML_INTEGER)
				return NB_ERR_INVAL;

			*(int *)target = (int)nb_toml_integer(value);
		}
	}

	return NB_OK;
}

int config_model_entry_override(const nb_toml_value *table, struct config_model_entry *out)
{
	const nb_toml_value *provider = nb_toml_table_get_cstr(table, "provider");
	const nb_toml_value *adapter = nb_toml_table_get_cstr(table, "adapter");
	if (provider && strcmp(nb_toml_string(provider).ptr, out->provider)) {
		out->api_base[0] = '\0';
		out->api_key[0] = '\0';
		out->api_key_env[0] = '\0';
		out->adapter[0] = '\0';
		out->extra_body_json[0] = '\0';
	} else if (adapter && strcmp(nb_toml_string(adapter).ptr, out->adapter)) {
		out->extra_body_json[0] = '\0';
	}

	if (nb_toml_table_get_cstr(table, "api_key_env"))
		out->api_key[0] = '\0';

	if (nb_toml_table_get_cstr(table, "api_key"))
		out->api_key_env[0] = '\0';

	return config_model_entry_load(table, out);
}

int config_model_options_load(const nb_toml_value *models, struct config_models *out)
{
	const char *const types[] = {"text", "image", "video", "audio"};
	int enabled = 0;
	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		const nb_toml_value *entry = nb_toml_table_get_cstr(models, types[i]);
		if (nb_toml_table_get_cstr(entry, "models"))
			enabled = 1;
	}

	if (!enabled)
		return NB_OK;

	nb_buf serialized NB_CLEANUP(nb_buf_destroy) = {0};
	if (!nb_buf_append_cstr(&serialized, "model="))
		return nb_buf_status(&serialized);

	int rc = config_settings_append(&serialized, models, NULL);
	if (rc != NB_OK)
		return rc;

	if (serialized.len >= sizeof(out->options_toml))
		return MORPH_ERR_CONFIG;

	memcpy(out->options_toml, nb_buf_cstr(&serialized), serialized.len + 1);
	return NB_OK;
}

int config_model_resolve(const struct config *config, const char *type, const char *key,
			 struct config_model_entry *out)
{
	const struct config_model_entry *base = config_model_default(config, type);
	if (!base || !out)
		return NB_ERR_INVAL;

	*out = *base;
	if ((!key || !*key) && !config->models.options_toml[0])
		return NB_OK;

	if ((key && *key && !config_model_key_valid(key)) || !config->models.options_toml[0])
		return NB_ERR_NOT_FOUND;

	nb_toml *doc NB_CLEANUP(nb_toml_cleanup) =
		nb_toml_parse(nb_str_from_cstr(config->models.options_toml), NULL);
	if (!doc)
		return MORPH_ERR_CONFIG;

	const nb_toml_value *models = nb_toml_table_get_cstr(nb_toml_root(doc), "model");
	const nb_toml_value *entry = nb_toml_table_get_cstr(models, type);
	config_model_entry_defaults(type, out);
	int rc = config_model_entry_load(entry, out);
	if (!rc)
		rc = config_reference_options(entry, type, &out->references);

	if (rc != NB_OK || !key || !*key)
		return rc;

	const nb_toml_value *keys = nb_toml_table_get_cstr(entry, "models");
	int found = 0;
	for (size_t i = 0; i < nb_toml_array_size(keys); i++) {
		if (nb_str_eq(nb_toml_string(nb_toml_array_get(keys, i)), nb_str_from_cstr(key)))
			found = 1;
	}

	if (!found)
		return NB_ERR_NOT_FOUND;

	const nb_toml_value *option = nb_toml_table_get_cstr(entry, key);
	memset(&out->references, 0, sizeof(out->references));
	rc = config_model_entry_override(option, out);
	if (!rc)
		rc = config_reference_options(option, type, &out->references);


	return rc;
}

int config_model_keys_copy(const struct config *config, const char *type, cJSON **out)
{
	if (!config_model_default(config, type) || !out)
		return NB_ERR_INVAL;

	if (*out)
		return NB_ERR_EXISTS;

	cJSON *keys NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateArray();
	if (!keys)
		return NB_ERR_NOMEM;

	if (config->models.options_toml[0]) {
		nb_toml *doc NB_CLEANUP(nb_toml_cleanup) =
			nb_toml_parse(nb_str_from_cstr(config->models.options_toml), NULL);
		if (!doc)
			return MORPH_ERR_CONFIG;

		const nb_toml_value *models = nb_toml_table_get_cstr(nb_toml_root(doc), "model");
		const nb_toml_value *entry = nb_toml_table_get_cstr(models, type);
		const nb_toml_value *list = nb_toml_table_get_cstr(entry, "models");
		for (size_t i = 0; i < nb_toml_array_size(list); i++) {
			const nb_toml_value *item = nb_toml_array_get(list, i);
			cJSON *value = cJSON_CreateString(nb_toml_string(item).ptr);
			if (!value || !cJSON_AddItemToArray(keys, value)) {
				cJSON_Delete(value);
				return NB_ERR_NOMEM;
			}
		}
	}

	*out = cJSON_StealOwner(&keys);
	return NB_OK;
}
