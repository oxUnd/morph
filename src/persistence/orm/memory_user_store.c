#include "memory_user_store.h"
#include "business_store.h"
#include "internal.h"
#include "memory_repository.h"
#include "memory_summary_store.h"
#include "preferences.h"
#include <nb/buf.h>
#include <nb/utf8.h>
#include <string.h>

static int memory_user_evidence_check(struct db *db,
	const struct memory_user_evidence *evidence)
{
	char *input NB_CLEANUP(nb_charp_cleanup) = NULL;
	nb_buf token NB_CLEANUP(nb_buf_cleanup) = {0};
	int64_t id = 0;

	if (!evidence || !evidence->token || !evidence->quote || evidence->session_id <= 0 ||
	    strlen(evidence->quote) > 4096 ||
	    nb_utf8_validate(nb_str_from_cstr(evidence->quote), NULL) != NB_UTF8_OK ||
	    nb_utf8_count(nb_str_from_cstr(evidence->quote)) < 4)
		return NB_ERR_INVAL;

	int rc = evidence_store_latest_user_copy(db, evidence->session_id, &id, &input);

	if (rc != NB_OK)
		return rc;

	if (!input || !strstr(input, evidence->quote))
		return NB_ERR_STALE;

	if (!nb_buf_printf(&token, "history:%lld", (long long)id))
		return NB_ERR_NOMEM;

	return strcmp(nb_buf_cstr(&token), evidence->token) ? NB_ERR_STALE : NB_OK;
}

int memory_user_note_save(struct db *db, const char *title, const char *text,
	const char *source, const char *scope, const struct memory_user_evidence *evidence)
{
	struct orm_scope lease NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(db, &lease);

	if (rc == NB_OK)
		rc = memory_user_evidence_check(db, evidence);

	if (rc == NB_OK)
		rc = memory_store_prepare_session(db, evidence->session_id);

	if (rc == NB_OK)
		rc = memory_note_save(db, evidence->session_id, title, text, source,
			evidence->token, scope);

	return rc;
}

int memory_user_record_edit(struct db *db, int64_t session_id, const char *kind, int64_t id,
	int64_t version, const char *expected, const char *replacement, const char *source,
	const struct memory_user_evidence *evidence)
{
	struct orm_scope lease NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(db, &lease);

	if (rc == NB_OK)
		rc = memory_user_evidence_check(db, evidence);

	if (rc == NB_OK)
		rc = memory_record_edit(db, session_id, kind, id, version, expected, replacement,
			source);

	return rc;
}

int memory_user_preference_set(struct db *db, const char *scope, const char *key,
	const char *value, const struct memory_user_evidence *evidence)
{
	struct orm_scope lease NB_CLEANUP(orm_scope_cleanup) = {0};
	int rc = orm_scope_begin(db, &lease);

	if (rc == NB_OK)
		rc = memory_user_evidence_check(db, evidence);

	if (rc == NB_OK)
		rc = preference_set(db, evidence->session_id, scope, key, value, evidence->quote,
			evidence->token);

	return rc;
}
