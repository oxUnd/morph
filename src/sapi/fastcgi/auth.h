/* auth.h — authentication / authorization */
#ifndef MORPH_FCGI_AUTH_H
#define MORPH_FCGI_AUTH_H

#include "fcgi_io.h"

struct fcgi_auth *auth_create(const char *trust_header);
void auth_destroy(struct fcgi_auth *auth);
int  auth_check(request_t *r);

#endif
