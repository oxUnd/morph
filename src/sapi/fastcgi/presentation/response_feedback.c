#include "sapi/fastcgi/presentation/response_feedback.h"
#include "cJSON.h"
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <nb/err.h>
#include <nb/hash.h>
#include <nb/str.h>
#include <math.h>
#include <string.h>

int fcgi_response_feedback_id(const cJSON *message, char out[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY])
{
	const char *role = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "role"));
	const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "kind"));
	const char *content =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "content"));
	const char *turn =
		cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "turn_id"));
	double sequence =
		cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(message, "sequence_no"));
	if (!out || !role || strcmp(role, "assistant") ||
	    (kind && !strcmp(kind, "assistant_tool_calls")) || !content || !*content)
		return NB_ERR_NO_DATA;

	if (!isfinite(sequence) || sequence < 1 || sequence > 9007199254740990.0 ||
	    floor(sequence) != sequence)
		return NB_ERR_RANGE;

	nb_buf input NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf hex NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf identity NB_CLEANUP(nb_buf_cleanup) = {0};
	if (!nb_buf_append_cstr(&input, turn ? turn : "") || !nb_buf_append_char(&input, '\0') ||
	    !nb_buf_append_cstr(&input, content))
		return NB_ERR_NOMEM;

	nb_str text = nb_buf_str(&input);
	unsigned char digest[NB_SHA256_DIGEST_SIZE];
	nb_sha256(text.ptr, text.len, digest);
	int rc = nb_hex_encode(digest, sizeof(digest), false, &hex, NULL);
	if (rc)
		return rc;

	if (!nb_buf_printf(&identity, "%.0f.%s", sequence, nb_buf_cstr(&hex)))
		return NB_ERR_NOMEM;

	return nb_str_copy_to(nb_buf_str(&identity), out, FCGI_RESPONSE_FEEDBACK_ID_CAPACITY);
}

int fcgi_response_feedback_sequence(const char *response, int64_t *sequence)
{
	if (!response || !sequence || strlen(response) >= FCGI_RESPONSE_FEEDBACK_ID_CAPACITY)
		return NB_ERR_INVAL;

	const char *separator = strchr(response, '.');
	if (!separator || separator == response || strlen(separator + 1) != 64 || *response == '0')
		return NB_ERR_INVAL;

	for (const char *p = response; p < separator; p++) {
		if (*p < '0' || *p > '9')
			return NB_ERR_INVAL;
	}

	for (const char *p = separator + 1; *p; p++) {
		if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')))
			return NB_ERR_INVAL;
	}

	int64_t parsed = 0;
	bool parsed_ok =
		nb_str_to_i64(nb_str_from_parts(response, (size_t)(separator - response)), &parsed);
	if (!parsed_ok || parsed < 1 || parsed > INT64_C(9007199254740990))
		return NB_ERR_INVAL;

	*sequence = parsed;
	return NB_OK;
}

int fcgi_response_feedback_enrich(struct session_store *store, const char *user,
				  const char *session, cJSON *history)
{
	cJSON *items = cJSON_GetObjectItemCaseSensitive(history, "items");
	if (!cJSON_IsArray(items) || cJSON_GetArraySize(items) > FCGI_RESPONSE_FEEDBACK_PAGE_MAX)
		return NB_ERR_INVAL;

	const char *responses[FCGI_RESPONSE_FEEDBACK_PAGE_MAX] = {0};
	size_t count = 0;
	cJSON *item;
	cJSON_ArrayForEach (item, items) {
		char identity[FCGI_RESPONSE_FEEDBACK_ID_CAPACITY];
		int rc = fcgi_response_feedback_id(item, identity);
		if (rc == NB_ERR_NO_DATA)
			continue;

		if (rc)
			return rc;

		cJSON *id = cJSON_AddStringToObject(item, "feedback_id", identity);
		if (!id || !cJSON_AddNullToObject(item, "feedback_rating"))
			return NB_ERR_NOMEM;

		responses[count++] = cJSON_GetStringValue(id);
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = store_response_feedback_list(store, user, session, responses, count, &json);
	if (rc)
		return rc;

	cJSON *ratings NB_CLEANUP(cJSON_DeleteOwner) = cJSON_Parse(json);
	if (!ratings)
		return NB_ERR_NOMEM;

	cJSON_ArrayForEach (item, items) {
		const char *id =
			cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "feedback_id"));
		const char *rating =
			id ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ratings, id))
			   : NULL;
		if (rating) {
			cJSON_DeleteItemFromObjectCaseSensitive(item, "feedback_rating");
			if (!cJSON_AddStringToObject(item, "feedback_rating", rating))
				return NB_ERR_NOMEM;
		}
	}

	return NB_OK;
}
