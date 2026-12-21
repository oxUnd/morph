#ifndef MORPH_ORM_FCGI_CANVAS_INTERNAL_H
#define MORPH_ORM_FCGI_CANVAS_INTERNAL_H

#include "persistence/orm/fcgi_canvas_board.h"

struct orm_scope;
int orm_fcgi_canvas_backfill(struct orm_scope *scope);

/* Caller owns the store write transaction. */
int orm_fcgi_canvas_write(struct session_store *store, const char *session, const char *actor,
	const char *expected, const char *document, struct fcgi_canvas_board *out);

int orm_fcgi_canvas_digest(const char *text, char out[65]);
int orm_fcgi_canvas_sequence(struct session_store *store, const char *session, int64_t *out);

#endif
