#include "auth.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_tokens.h"
#include "security.h"
#include <nb/str.h>
#include <nb/buf.h>
#include <nb/cleanup.h>
#include <nb/encoding.h>
#include <stdlib.h>
#include <string.h>

struct fcgi_auth {
	char trust_header[64];
};

struct fcgi_auth *auth_create(const char *trust_header)
{
	struct fcgi_auth *context = calloc(1, sizeof(*context));
	if (!context)
		return NULL;

	if (trust_header && nb_str_copy_to(nb_str_from_cstr(trust_header), context->trust_header,
					   sizeof(context->trust_header))) {
		free(context);
		return NULL;
	}

	return context;
}

void auth_destroy(struct fcgi_auth *context)
{
	free(context);
}

static int identity_apply(request_t *request, const struct fcgi_user *user)
{
	int rc = nb_str_copy_to(nb_str_from_cstr(user->user_id), request->user_id,
				sizeof(request->user_id));
	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(user->username), request->username,
				    sizeof(request->username));

	if (!rc)
		rc = nb_str_copy_to(nb_str_from_cstr(user->role), request->role,
				    sizeof(request->role));

	return rc == NB_OK;
}

static int token_identity_apply(request_t *request, const char *token)
{
	char user_id[64];
	struct fcgi_user user = {0};
	return login_token_verify(request->store, token, user_id, NULL, NULL, NULL) &&
	       store_user_get_active(request->store, user_id, &user) == NB_OK &&
	       identity_apply(request, &user);
}

int auth_check(request_t *request)
{
	if (!request || !request->store)
		return 0;

	struct fcgi_user user = {0};
	struct fcgi_auth *context = request->auth;
	if (context && context->trust_header[0] && request->trust_user && *request->trust_user)
		return store_user_get_active(request->store, request->trust_user, &user) == NB_OK &&
		       identity_apply(request, &user);

	char username[128], password[256];
	if (fcgi_basic_decode(request->auth_hdr, username, sizeof(username), password,
			      sizeof(password)) &&
	    store_verify_user(request->store, username, password, &user))
		return identity_apply(request, &user);

	if (!request->auth_hdr || strncmp(request->auth_hdr, "Bearer ", 7))
		return 0;

	/* Validate both credential and current account on every request. Cached
	 * roles/tokens would otherwise survive demotion, disablement or revocation. */
	return token_identity_apply(request, request->auth_hdr + 7);
}

int auth_check_file_content(request_t *request)
{
	if (auth_check(request))
		return 1;

	if (!request || !request->store || !request->cookie_hdr ||
	    (request->auth_hdr && *request->auth_hdr) || !request->method ||
	    (strcmp(request->method, "GET") && strcmp(request->method, "HEAD")))
		return 0;

	char token[64] = {0};
	int found = 0;
	nb_str cookies = nb_str_from_cstr(request->cookie_hdr);
	while (cookies.len) {
		const char *separator = memchr(cookies.ptr, ';', cookies.len);
		size_t length = separator ? (size_t)(separator - cookies.ptr) : cookies.len;
		nb_str cookie = nb_str_trim(nb_str_from_parts(cookies.ptr, length));
		const char prefix[] = "morph_file=";
		if (cookie.len >= sizeof(prefix) - 1 &&
		    !memcmp(cookie.ptr, prefix, sizeof(prefix) - 1)) {
			if (found || nb_str_copy_to(nb_str_from_parts(
				cookie.ptr + sizeof(prefix) - 1,
				cookie.len - (sizeof(prefix) - 1)), token, sizeof(token)) != NB_OK)
				return 0;

			found = 1;
		}

		cookies.ptr += length + (separator ? 1 : 0);
		cookies.len -= length + (separator ? 1 : 0);
	}

	return token[0] && token_identity_apply(request, token);
}

int auth_file_cookie_copy(request_t *request, const char *session, char *out, size_t capacity)
{
	if (!request || !session || !out || !capacity)
		return NB_ERR_INVAL;

	out[0] = '\0';
	if (!request->auth_hdr || strncmp(request->auth_hdr, "Bearer ", 7))
		return NB_OK;

	char user_id[64];
	if (!login_token_verify(request->store, request->auth_hdr + 7, user_id, NULL, NULL,
				NULL) || strcmp(user_id, request->user_id))
		return NB_ERR_PERMISSION;

	nb_buf encoded NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf cookie NB_CLEANUP(nb_buf_destroy) = {0};
	int rc = nb_url_encode(nb_str_from_cstr(session), false, &encoded, NULL);
	if (rc != NB_OK)
		return rc;

	if (!nb_buf_printf(&cookie,
		"morph_file=%s; Path=/api/sessions/%s/files/content; HttpOnly; SameSite=Strict%s",
		request->auth_hdr + 7, nb_buf_cstr(&encoded),
		request->secure ? "; Secure" : ""))
		return NB_ERR_NOMEM;

	return nb_str_copy_to(nb_buf_str(&cookie), out, capacity);
}
