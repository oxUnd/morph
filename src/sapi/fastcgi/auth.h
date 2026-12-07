/* auth.h — authentication / authorization */
#ifndef MORPH_FCGI_AUTH_H
#define MORPH_FCGI_AUTH_H

#include "fcgi_io.h"

struct fcgi_auth *auth_create(const char *trust_header);
void auth_destroy(struct fcgi_auth *auth);
int  auth_check(request_t *r);
/* Cookie authentication is restricted to native file-content GET/HEAD. */
int auth_check_file_content(request_t *request);
int auth_file_cookie_copy(request_t *request, const char *session, char *out, size_t capacity);

#endif
