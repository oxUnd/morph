#ifndef MORPH_FCGI_CANVAS_BOARD_H
#define MORPH_FCGI_CANVAS_BOARD_H

#include "cJSON.h"
#include <stdbool.h>
#include <stdint.h>

struct session_store;

#define FCGI_CANVAS_OBJECT_LIMIT 300
#define FCGI_CANVAS_ASSET_LIMIT 3000
#define FCGI_CANVAS_ITEM_LIMIT 3300
#define FCGI_CANVAS_BYTES_LIMIT (8U * 1024U * 1024U)

const char *canvas_task_modality(const char *operation);
int canvas_document_validate(const cJSON *document);
bool canvas_document_has_content(const cJSON *document);
bool canvas_document_references_retained(const cJSON *before, const cJSON *after);
/* First generation card retaining this file, including older results. */
const char *canvas_output_owner_borrow(const cJSON *items, const cJSON *file);
int canvas_document_object_count(const cJSON *items);

struct fcgi_canvas_board {
	char id[40];
	char owner[64];
	char role[16];
	char revision[65];
	char *document;
	int64_t member_since;
};

void fcgi_canvas_board_cleanup(struct fcgi_canvas_board *board);
/* Only for an already authorized session, as in the owner's event stream. */
int canvas_board_has_content(struct session_store *store, const char *session, bool *out);
int canvas_board_get(struct session_store *store, const char *session, const char *actor,
		     struct fcgi_canvas_board *out);
int canvas_board_put(struct session_store *store, const char *session, const char *actor,
		     const char *expected, const char *document, struct fcgi_canvas_board *out);
int canvas_board_snapshot(struct session_store *store, const char *session, const char *actor,
			  char **out);
/* Scoped to actor/session; successful replay returns an owned result. */
int canvas_command_replay(struct session_store *store, const char *session, const char *actor,
			  const char *request_id, const char *request_json, char **out);
int canvas_command_commit(struct session_store *store, const char *session, const char *actor,
			  const char *request_id, const char *request_json, const char *expected,
			  const char *document, const cJSON *changes, char **out);
int canvas_command_undo_document(struct session_store *store, const char *session, const char *actor,
				 const char *request_id, const char *expected, char **out);
int canvas_board_members(struct session_store *store, const char *session, const char *actor,
			 const char *username, const char *role);
int canvas_board_comment(struct session_store *store, const char *session, const char *actor,
			 const char *item, const char *text);
int canvas_board_shared(struct session_store *store, const char *actor, char **out);
int canvas_board_file(struct session_store *store, const char *session, const char *actor,
		      const char *item, char owner[64], char root[16], char **path);

#endif
