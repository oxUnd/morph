#ifndef MORPH_FCGI_CANVAS_BOARD_H
#define MORPH_FCGI_CANVAS_BOARD_H

#include "cJSON.h"

struct session_store;

struct fcgi_canvas_board {
	char id[40];
	char owner[64];
	char role[16];
	char revision[65];
	char *document;
};

void fcgi_canvas_board_cleanup(struct fcgi_canvas_board *board);
int canvas_board_get(struct session_store *store, const char *session, const char *actor,
		     struct fcgi_canvas_board *out);
int canvas_board_put(struct session_store *store, const char *session, const char *actor,
		     const char *expected, const char *document, struct fcgi_canvas_board *out);
int canvas_board_snapshot(struct session_store *store, const char *session, const char *actor,
			  char **out);
int canvas_board_members(struct session_store *store, const char *session, const char *actor,
			 const char *username, const char *role);
int canvas_board_comment(struct session_store *store, const char *session, const char *actor,
			 const char *item, const char *text);
int canvas_board_shared(struct session_store *store, const char *actor, char **out);
int canvas_board_file(struct session_store *store, const char *session, const char *actor,
		      const char *item, char owner[64], char root[16], char **path);

#endif
