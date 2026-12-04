#include "auth.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_tokens.h"
#include "security.h"
#include <nb/str.h>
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

	char user_id[64];
	/* Validate both credential and current account on every request. Cached
	 * roles/tokens would otherwise survive demotion, disablement or revocation. */
	return login_token_verify(request->store, request->auth_hdr + 7, user_id, NULL, NULL,
				  NULL) &&
	       store_user_get_active(request->store, user_id, &user) == NB_OK &&
	       identity_apply(request, &user);
}
