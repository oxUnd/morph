#ifndef MORPH_MEMORY_USER_STORE_H
#define MORPH_MEMORY_USER_STORE_H

#include "persistence/orm/database.h"

#ifdef __cplusplus
extern "C" {
#endif

struct memory_user_evidence {
	int64_t session_id;
	const char *token;
	const char *quote;
};

/* Recheck the latest user input while serializing the model write. Visibility
 * and other application callbacks must finish before entering these APIs. */
int memory_user_note_save(struct db *db, const char *title, const char *text,
	const char *source, const char *scope, const struct memory_user_evidence *evidence);
int memory_user_record_edit(struct db *db, int64_t session_id, const char *kind, int64_t id,
	int64_t version, const char *expected, const char *replacement, const char *source,
	const struct memory_user_evidence *evidence);
int memory_user_preference_set(struct db *db, const char *scope, const char *key,
	const char *value, const struct memory_user_evidence *evidence);

#ifdef __cplusplus
}
#endif
#endif
