#ifndef MORPH_ORM_FCGI_UPLOADS_H
#define MORPH_ORM_FCGI_UPLOADS_H

#include <stdint.h>

struct session_store;
struct cJSON;

struct session_upload {
	const char *root;
	const char *path;
	const char *file_id;
	int64_t created_at;
};

int store_session_upload(struct session_store *store, const char *user, const char *session,
			 const struct session_upload *upload);
int store_upload_cursor(struct session_store *store, const char *user, const char *session,
			int64_t *before);
int store_upload_advance(struct session_store *store, const char *user, const char *session,
			 int64_t before, int64_t next);

struct mention_page {
	int64_t uploads;
	int64_t artifacts;
	int limit;
	int more;
};
int store_mention_page(struct session_store *store, const char *user, const char *session,
		       struct mention_page *page, struct cJSON *items);

#endif
