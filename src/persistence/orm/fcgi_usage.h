#ifndef MORPH_ORM_FCGI_USAGE_H
#define MORPH_ORM_FCGI_USAGE_H

#include <stdint.h>

struct session_store;

struct fcgi_usage_filter {
	int64_t from;
	int64_t until;
	int year;
};

/* Administrator-only, read-only credit-ledger summaries for Web identities. */
int store_admin_token_usage(struct session_store *store, const char *actor,
			    const char *runtime_root, int limit, int offset, char **out_json);
int store_admin_token_usage_filtered(struct session_store *store, const char *actor,
				     const char *runtime_root, int limit, int offset,
				     const struct fcgi_usage_filter *filter, char **out_json);

#endif
