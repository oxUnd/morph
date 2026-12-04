#ifndef MORPH_ORM_FCGI_ACCOUNTS_INTERNAL_H
#define MORPH_ORM_FCGI_ACCOUNTS_INTERNAL_H

#include "persistence/orm/internal.h"

/* Caller owns the registration transaction and connection scope. */
int orm_fcgi_invitation_consume(struct orm_scope *scope, const char *code, const char *user_id,
				const char *username);

#endif
