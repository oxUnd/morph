#ifndef MORPH_FCGI_SESSION_STORE_H
#define MORPH_FCGI_SESSION_STORE_H

struct nb_log;
struct db_options;
struct session_store;

#ifdef __cplusplus
extern "C" {
#endif

/* Independent Web state; never open a runtime database through this interface. */
struct session_store *session_store_open(struct nb_log *logger, const char *path);
struct session_store *session_store_open_options(struct nb_log *logger,
						 const struct db_options *options);
void session_store_close(struct session_store *store);
int store_maintenance(struct session_store *store);

#ifdef __cplusplus
}
#endif
#endif
