#ifndef MORPH_FILE_MANAGER_H
#define MORPH_FILE_MANAGER_H
#include "sapi/fastcgi/fcgi_io.h"
#include <limits.h>
#include <nb/buf.h>
#include <sys/stat.h>
struct tool_registry;
struct file_workers;
struct file_progress {
	nb_atomic_int cancel;
	nb_atomic_i64 bytes;
	nb_atomic_int completed;
};
struct file_state {
	struct session_store *store;
	char key[128];
	int64_t revision;
	cJSON *data;
};
#define FILE_PRIVATE ".morph-private"
#define FILE_CHUNK (4 * 1024 * 1024)
struct session_store *fcgi_file_store(struct fcgi_bridge *bridge);
struct file_workers *fcgi_file_workers(struct fcgi_bridge *bridge);
int file_workers_open(struct file_workers **out);
void file_workers_stop(struct file_workers *workers);
void file_workers_join(struct file_workers *workers);
void file_workers_close(struct file_workers *workers);
int file_tools_register(struct tool_registry *tools, struct fcgi_bridge *bridge);
int file_state_open(struct file_state *state, struct session_store *store, const char *user,
		    const char *section);
int file_state_save(struct file_state *state);
void file_state_cleanup(struct file_state *state);
int file_operation_run(request_t *request, const cJSON *body, struct file_progress *progress,
		       cJSON **out);
int file_operation_body(request_t *request, cJSON **out);
int file_operation_owner(request_t *request);
void file_operation_failure(request_t *request, int rc);
void file_operation_reply(request_t *request, const cJSON *document);
int file_tags_valid(const cJSON *tags);
int file_name_valid(const char *name);
int file_id_valid(const char *id);
const char *file_string(const cJSON *object, const char *name);
int file_private_open(const char *root, int *out);
int file_journal_follow(struct fcgi_bridge *bridge, const char *user, char root[16],
			char path[PATH_MAX], int *fd, struct stat *info);
int file_candidate(nb_buf *out, const char *name, int directory, int suffix);
int file_publish(int parent, const char *source, int destination, const char *name);
int file_hash(const void *data, size_t length, char hex[65]);
void file_descriptor_cleanup(int *fd);
#endif
