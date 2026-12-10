#ifndef MORPH_ORM_FCGI_SHARES_H
#define MORPH_ORM_FCGI_SHARES_H

#include <stddef.h>
#include <stdint.h>

struct session_store;
struct orm_scope;

#define FCGI_SHARE_ID_CAPACITY 69
#define FCGI_SHARE_DOCUMENT_MAX (24U * 1024U * 1024U)

struct fcgi_share {
	char id[FCGI_SHARE_ID_CAPACITY];
	int64_t created_at;
	char *document;
};

void fcgi_share_cleanup(struct fcgi_share *share);
/* Owner lookups/creation return metadata only; public reads also copy document. */
int store_share_get_owned(struct session_store *store, const char *user, const char *session,
			  const char *response, struct fcgi_share *out);
int store_share_get_public(struct session_store *store, const char *id, struct fcgi_share *out);
int store_share_create(struct session_store *store, const char *user, const char *session,
		       const char *response, const char *document, struct fcgi_share *out);
int store_share_revoke(struct session_store *store, const char *user, const char *session,
		       const char *response);
/* Called inside the caller-owned session deletion transaction. */
int orm_fcgi_shares_forget(struct orm_scope *scope, const char *user, const char *session);

#endif
