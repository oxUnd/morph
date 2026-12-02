#ifndef MORPH_HISTORY_INTERNAL_H
#define MORPH_HISTORY_INTERNAL_H

#include "history.h"
#include "react.h"
#include "persistence/orm/history_store.h"
#include <nb/vec.h>
#include <nb/cleanup.h>

/* Internal history contracts; transformations return owned strings. */
char *history_redacted_text_create(struct react_context *ctx, const char *text);
char *history_redacted_json_create(struct react_context *ctx, const char *text);
char *history_user_content_create(const struct model_history_item *item);
int history_item_tokens(const struct model_history_item *item, struct tokenizer *tokenizer,
			const char *text);
int history_store_turn_outcomes(struct db *db, int64_t session_id, const char *turn_id,
				const char *status, int error_code, struct tokenizer *tokenizer,
				int *changed);
int history_tool_input_borrow(const cJSON *call, enum tool_input_kind *kind, const char **input);

struct history_prepared_record {
	struct model_history_insert item;
	char *content;
	char *payload;
	char *key;
};

void history_prepared_record_cleanup(struct history_prepared_record *record);
int history_prepare_user(struct react_context *ctx, const char *content,
			  struct history_prepared_record *record);
int history_prepare_assistant(struct react_context *ctx, const char *content,
			       struct history_prepared_record *record);
int history_prepare_turn_outcomes(struct history_edit *edit, const char *turn_id,
	const char *status, int error_code, struct tokenizer *tokenizer, int *changed);

#endif
