#include "handlers.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_invitations.h"
#include "persistence/orm/fcgi_usage.h"
#include "sapi/fastcgi/agent_bridge.h"
#include <nb/cleanup.h>
#include <nb/err.h>
#include <nb/url.h>
#include <nb/encoding.h>
#include <nb/buf.h>
#include <nb/str.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int admin_required(request_t *request)
{
	if (!strcmp(request->role, "admin"))
		return 1;

	reply_403(request);
	return 0;
}

static void admin_error(request_t *request, int rc)
{
	if (rc == NB_ERR_NOT_PERMITTED)
		reply_403(request);
	else if (rc == NB_ERR_NOT_FOUND)
		reply_404(request);
	else if (rc == NB_ERR_BUSY)
		reply_json(request, 409,
			   "{\"error\":\"last_admin\",\"message\":\"At least one enabled "
			   "administrator must remain\"}");
	else if (rc == NB_ERR_INVAL)
		reply_400(request, "invalid management request");
	else
		reply_500(request, "management operation failed");
}

static int pagination(request_t *request, int *limit, int *offset)
{
	int64_t requested_limit = query_i64(request, "limit", 50);
	int64_t requested_offset = query_i64(request, "offset", 0);
	if (requested_limit < 1 || requested_limit > 200 || requested_offset < 0 ||
	    requested_offset > INT_MAX) {
		reply_400(request, "invalid pagination");
		return 0;
	}

	*limit = (int)requested_limit;
	*offset = (int)requested_offset;
	return 1;
}

void handle_me(request_t *request)
{
	cJSON *json NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (json) {
		cJSON_AddStringToObject(json, "user_id", request->user_id);
		cJSON_AddStringToObject(json, "username", request->username);
		cJSON_AddStringToObject(json, "role", request->role);
	}

	char *body NB_CLEANUP(nb_charp_cleanup) = json ? cJSON_PrintUnformatted(json) : NULL;
	if (body)
		reply_200_json(request, body);
	else
		reply_500(request, "identity response failed");
}

void handle_admin_users(request_t *request)
{
	int limit, offset;
	if (!admin_required(request) || !pagination(request, &limit, &offset))
		return;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = store_admin_users_list(request->store, request->user_id, limit, offset, &json);
	if (rc)
		admin_error(request, rc);
	else
		reply_200_json(request, json);
}

static int usage_filter(request_t *request, struct fcgi_usage_filter *filter)
{
	nb_url_query_iter iterator;
	nb_url_query_init(&iterator, nb_str_from_cstr(request->query));
	nb_str key, value;
	unsigned seen = 0;
	while (nb_url_query_next(&iterator, &key, &value)) {
		unsigned field = nb_str_eq(key, NB_STR_LIT("from")) ? 1U
			: nb_str_eq(key, NB_STR_LIT("until")) ? 2U
			: nb_str_eq(key, NB_STR_LIT("year")) ? 4U : 0U;
		if (!field)
			continue;

		nb_buf decoded NB_CLEANUP(nb_buf_cleanup) = {0};
		int64_t number;
		if ((seen & field) || !value.ptr || nb_url_decode(value, true, &decoded, NULL) ||
		    !nb_str_to_i64(nb_buf_str(&decoded), &number) || number < 0)
			return NB_ERR_INVAL;

		seen |= field;
		if (field == 1U)
			filter->from = number;
		else if (field == 2U)
			filter->until = number;
		else if (number >= 1970 && number <= 2100)
			filter->year = (int)number;
		else
			return NB_ERR_INVAL;
	}

	return (seen & 3U) == 1U || (seen & 3U) == 2U || ((seen & 3U) == 3U && !filter->until)
		? NB_ERR_INVAL : NB_OK;
}

void handle_admin_usage(request_t *request)
{
	int limit, offset;
	if (!admin_required(request) || !pagination(request, &limit, &offset))
		return;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	struct fcgi_usage_filter filter = {0};
	int rc = usage_filter(request, &filter);
	if (!rc)
		rc = store_admin_token_usage_filtered(request->store, request->user_id,
			fcgi_bridge_state_dir_borrow(request->bridge), limit, offset,
			&filter, &json);

	if (rc)
		admin_error(request, rc);
	else
		reply_200_json(request, json);
}

void handle_admin_user_update(request_t *request)
{
	if (!admin_required(request))
		return;

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	const cJSON *role = cJSON_GetObjectItemCaseSensitive(body, "role");
	const cJSON *disabled = cJSON_GetObjectItemCaseSensitive(body, "disabled");
	if ((role && !cJSON_IsString(role)) || (disabled && !cJSON_IsBool(disabled)) ||
	    (!role && !disabled)) {
		reply_400(request, "role must be admin or user; disabled must be boolean");
		return;
	}

	rc = store_admin_user_update(request->store, request->user_id,
				     path_param_borrow(request, "user"), cJSON_GetStringValue(role),
				     disabled ? cJSON_IsTrue(disabled) : -1);
	if (rc)
		admin_error(request, rc);
	else
		reply_204(request);
}

void handle_admin_invites(request_t *request)
{
	int limit, offset;
	if (!admin_required(request) || !pagination(request, &limit, &offset))
		return;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc = store_admin_invites_list(request->store, request->user_id, limit, offset, &json);
	if (rc)
		admin_error(request, rc);
	else
		reply_200_json(request, json);
}

static int integer_option(const cJSON *body, const char *name, int64_t fallback, int64_t maximum,
			  int64_t *out)
{
	const cJSON *item = cJSON_GetObjectItemCaseSensitive(body, name);
	if (!item || cJSON_IsNull(item)) {
		*out = cJSON_IsNull(item) ? 0 : fallback;
		return 1;
	}

	double value = cJSON_GetNumberValue(item);
	if (!cJSON_IsNumber(item) || !isfinite(value) || floor(value) != value || value < 0 ||
	    value > (double)maximum)
		return 0;

	*out = (int64_t)value;
	return 1;
}

void handle_admin_invite_create(request_t *request)
{
	if (!admin_required(request))
		return;

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	int64_t count, uses, expires;
	const cJSON *label = cJSON_GetObjectItemCaseSensitive(body, "label");
	if (!integer_option(body, "count", 1, 100, &count) ||
	    !integer_option(body, "max_uses", 1, 1000, &uses) ||
	    !integer_option(body, "expires_at", (int64_t)time(NULL) + 7 * 86400,
			    INT64_C(9007199254740991), &expires) ||
	    (label && !cJSON_IsString(label))) {
		reply_400(request, "invalid invitation settings");
		return;
	}

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	rc = store_admin_invites_create(request->store, request->user_id, (int)count, uses, expires,
					label ? cJSON_GetStringValue(label) : "", &json);
	if (rc)
		admin_error(request, rc);
	else
		reply_201_json(request, json);
}

void handle_admin_invite_update(request_t *request)
{
	if (!admin_required(request))
		return;

	cJSON *body NB_CLEANUP(cJSON_DeleteOwner) = NULL;
	int rc = fcgi_request_object(request, &body);
	if (rc) {
		reply_body_error(request, rc);
		return;
	}

	const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(body, "enabled");
	if (!cJSON_IsBool(enabled)) {
		reply_400(request, "enabled must be boolean");
		return;
	}

	rc = store_admin_invite_set_enabled(request->store, request->user_id,
					    path_param_borrow(request, "invite"),
					    cJSON_IsTrue(enabled));
	if (rc)
		admin_error(request, rc);
	else
		reply_204(request);
}

void handle_admin_invite_uses(request_t *request)
{
	int limit, offset;
	if (!admin_required(request) || !pagination(request, &limit, &offset))
		return;

	char *json NB_CLEANUP(nb_charp_cleanup) = NULL;
	int rc =
		store_admin_invite_uses(request->store, request->user_id,
					path_param_borrow(request, "invite"), limit, offset, &json);
	if (rc)
		admin_error(request, rc);
	else
		reply_200_json(request, json);
}
