#include "models/model.h"
#include "errors.h"
#include <nb/cleanup.h>
#include <nb/str.h>
#include <limits.h>
#include <math.h>
#include <string.h>

const char *model_api_key_borrow(const struct model *model)
{
	if (!model)
		return "";

	if (model->api_key_borrowed)
		return model->api_key_borrowed;

	return model->api_key_owned ? model->api_key_owned : model->api_key;
}

int model_authorization_header_create(const struct model *model, nb_buf *header)
{
	nb_buf candidate NB_CLEANUP(nb_buf_cleanup) = {0};
	const char *key = model_api_key_borrow(model);
	int rc;

	if (!model || !header)
		return NB_ERR_INVAL;
	if (header->ptr)
		return NB_ERR_EXISTS;
	if (strpbrk(key, "\r\n"))
		return NB_ERR_INVAL;
	rc = (nb_buf_printf(&candidate, "Authorization: Bearer %s", key) ? 0 : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;
	nb_buf_move(header, &candidate);
	return 0;
}

struct model *model_request_view_init(const struct model *source,
				      const struct http_control *control, struct model *storage)
{
	if (!source || !storage || storage == source)
		return NULL;

	*storage = *source;
	storage->result = (struct model_result){0};
	if (source->api_key_owned) {
		storage->api_key_borrowed = source->api_key_owned;
		storage->api_key_owned = NULL;
	}

	if (control)
		storage->request.http = *control;
	return storage;
}

int model_media_id_borrow(const cJSON *value, const char **out)
{
	const char *name = cJSON_GetStringValue(value);
	if (!out || !name || !*name || strlen(name) >= sizeof(((struct model *)0)->model_id) ||
	    strpbrk(name, "\r\n\t"))
		return NB_ERR_INVAL;

	*out = name;
	return NB_OK;
}

int model_media_id_set(struct model *view, const char *id)
{
	if (!view || !id || !*id)
		return NB_ERR_INVAL;

	if (!strcmp(view->model_id, id))
		return NB_OK;

	int rc = nb_str_copy_to(nb_str_from_cstr(id), view->model_id, sizeof(view->model_id));
	if (!rc)
		memset(&view->references, 0, sizeof(view->references));

	return rc;
}

int model_media_options_apply(struct model *view, const cJSON *parameters)
{
	const cJSON *model = cJSON_GetObjectItemCaseSensitive(parameters, "model");
	const cJSON *seed = cJSON_GetObjectItemCaseSensitive(parameters, "seed");
	const cJSON *background = cJSON_GetObjectItemCaseSensitive(parameters, "background");
	const cJSON *resolution = cJSON_GetObjectItemCaseSensitive(parameters, "resolution");
	const cJSON *ratio = cJSON_GetObjectItemCaseSensitive(parameters, "ratio");
	if (!model && !seed && !background && !resolution && !ratio)
		return NB_OK;

	if (!view)
		return MORPH_ERR_NOT_CONFIGURED;

	if (model) {
		const char *name = NULL;
		int rc = model_media_id_borrow(model, &name);
		if (!rc)
			rc = model_media_id_set(view, name);

		if (rc)
			return rc;
	}

	if (seed || background || resolution || ratio) {
		double number = cJSON_GetNumberValue(seed);
		if (seed && (!cJSON_IsNumber(seed) || !isfinite(number) || number < 0 ||
			     number > INT_MAX || floor(number) != number))
			return NB_ERR_INVAL;

		cJSON *extra NB_CLEANUP(cJSON_DeleteOwner) =
			view->extra_body_json[0] ? cJSON_Parse(view->extra_body_json)
						 : cJSON_CreateObject();
		if (!cJSON_IsObject(extra))
			return NB_ERR_INVAL;

		if (seed) {
			cJSON_DeleteItemFromObjectCaseSensitive(extra, "seed");
			if (!cJSON_AddNumberToObject(extra, "seed", number))
				return NB_ERR_NOMEM;
		}

		if (background) {
			const char *name = cJSON_GetStringValue(background);
			if (!name || (strcmp(name, "transparent") && strcmp(name, "opaque") &&
				      strcmp(name, "auto")))
				return NB_ERR_INVAL;

			cJSON_DeleteItemFromObjectCaseSensitive(extra, "background");
			if (!cJSON_AddStringToObject(extra, "background", name))
				return NB_ERR_NOMEM;
		}

		if (ratio) {
			if (!cJSON_IsString(ratio))
				return NB_ERR_INVAL;

			cJSON_DeleteItemFromObjectCaseSensitive(extra, "ratio");
			if (!cJSON_AddStringToObject(extra, "ratio", ratio->valuestring))
				return NB_ERR_NOMEM;
		}

		if (resolution) {
			const char *value = cJSON_GetStringValue(resolution);
			if (!value || (strcmp(value, "480p") && strcmp(value, "720p") &&
			    strcmp(value, "1080p") && strcmp(value, "4k")))
				return NB_ERR_INVAL;

			cJSON_DeleteItemFromObjectCaseSensitive(extra, "resolution");
			if (!cJSON_AddStringToObject(extra, "resolution", value))
				return NB_ERR_NOMEM;
		}

		char *text NB_CLEANUP(cJSON_FreeTextOwner) = cJSON_PrintUnformatted(extra);
		return !text ? NB_ERR_NOMEM
			     : nb_str_copy_to(nb_str_from_cstr(text), view->extra_body_json,
					      sizeof(view->extra_body_json));
	}

	return NB_OK;
}
