#include "persistence/orm/fcgi_usage.h"
#include "persistence/orm/fcgi_users.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/records.h"
#include "sapi/fastcgi/session_store_internal.h"
#include "cJSON.h"
#include <nb/buf.h>
#include <nb/encoding.h>
#include <nb/file.h>
#include <nb/str.h>
#include <nb/time.h>
#include <nb/vec.h>
#include <inttypes.h>
#include <stdio.h>
#include <time.h>

#define USAGE_DEADLINE_NS INT64_C(10000000000)

struct usage_counts {
	int64_t input_tokens;
	int64_t output_tokens;
};

struct usage_event {
	int64_t input_tokens;
	int64_t output_tokens;
	int64_t created_at;
};

struct usage_day {
	int64_t day;
	int64_t input_tokens;
	int64_t output_tokens;
};

struct usage_timeline {
	int64_t from;
	nb_vec days;
};

struct usage_period {
	struct fcgi_usage_filter filter;
	struct usage_timeline daily;
	struct usage_timeline activity;
};

static void usage_period_cleanup(struct usage_period *period)
{
	nb_vec_destroy(&period->daily.days);
	nb_vec_destroy(&period->activity.days);
}

static int usage_year_start(int year, int64_t *out)
{
	char date[32];
	int length = snprintf(date, sizeof(date), "%04d-01-01T00:00:00Z", year);
	int64_t ns;
	if (length < 0 || (size_t)length >= sizeof(date) || !nb_time_parse_rfc3339(date, &ns))
		return NB_ERR_INVAL;

	*out = ns / INT64_C(1000000000);
	return NB_OK;
}

static int usage_timeline_init(struct usage_timeline *timeline, int64_t from, int64_t until)
{
	timeline->from = from / 86400;
	size_t count = (size_t)((until - from) / 86400);
	nb_vec_init(&timeline->days, sizeof(struct usage_counts));
	void *days = nb_vec_push_n(&timeline->days, count);
	if (!days)
		return NB_ERR_NOMEM;

	memset(days, 0, count * sizeof(struct usage_counts));
	return NB_OK;
}

static int usage_period_init(struct usage_period *period, const struct fcgi_usage_filter *filter)
{
	if (filter)
		period->filter = *filter;

	if (!period->filter.year) {
		time_t now = time(NULL);
		struct tm utc = {0};
		if (!gmtime_r(&now, &utc))
			return NB_ERR_INVAL;

		period->filter.year = utc.tm_year + 1900;
	}

	int64_t start, end, maximum;
	if (period->filter.year < 1970 || period->filter.year > 2100 ||
	    usage_year_start(period->filter.year, &start) ||
	    usage_year_start(period->filter.year + 1, &end) || usage_year_start(2101, &maximum))
		return NB_ERR_INVAL;

	int64_t from = period->filter.from;
	int64_t until = period->filter.until;
	if (from < 0 || until < 0 || from % 86400 || until % 86400 ||
	    (until && (until <= from || until - from > 366 * INT64_C(86400))) || (!until && from) ||
	    until > maximum)
		return NB_ERR_INVAL;

	int rc = usage_timeline_init(&period->activity, start, end);
	if (!rc)
		rc = usage_timeline_init(&period->daily, until ? from : start, until ? until : end);

	return rc;
}

struct usage_user {
	nb_str user_id;
	nb_str username;
	nb_str role;
	int64_t disabled;
};

struct usage_connection {
	struct norm_db *pool;
	struct norm_conn *connection;
};

/* This descriptor is used only for SELECT on an explicitly read-only connection.
 * It neither registers a schema nor changes the core accounting implementation. */
static const struct norm_field usage_count_fields[] = {
	NORM_FIELD(struct usage_counts, input_tokens, NORM_TYPE_I64, 0),
	NORM_FIELD(struct usage_counts, output_tokens, NORM_TYPE_I64, 0),
};
static const struct norm_field usage_event_fields[] = {
	NORM_FIELD(struct usage_event, input_tokens, NORM_TYPE_I64, 0),
	NORM_FIELD(struct usage_event, output_tokens, NORM_TYPE_I64, 0),
	NORM_FIELD(struct usage_event, created_at, NORM_TYPE_I64, 0),
};
static const struct norm_model usage_events =
	NORM_MODEL(struct usage_event, "credit_events", usage_event_fields);
static const struct norm_model usage_summary =
	NORM_MODEL(struct usage_counts, "", usage_count_fields);
static const struct norm_field usage_user_fields[] = {
	NORM_FIELD(struct usage_user, user_id, NORM_TYPE_TEXT, 0),
	NORM_FIELD(struct usage_user, username, NORM_TYPE_TEXT, 0),
	NORM_FIELD(struct usage_user, role, NORM_TYPE_TEXT, 0),
	NORM_FIELD(struct usage_user, disabled, NORM_TYPE_I64, 0),
};
static const struct norm_model usage_users = NORM_MODEL(struct usage_user, "", usage_user_fields);
static const struct norm_field usage_day_fields[] = {
	NORM_FIELD(struct usage_day, day, NORM_TYPE_I64, 0),
	NORM_FIELD(struct usage_day, input_tokens, NORM_TYPE_I64, 0),
	NORM_FIELD(struct usage_day, output_tokens, NORM_TYPE_I64, 0),
};
static const struct norm_model usage_days = NORM_MODEL(struct usage_day, "", usage_day_fields);

static int usage_days_read(struct usage_connection *owner, const struct norm_call *call,
			   const struct usage_period *period, struct norm_rows **out)
{
	const struct norm_table_ref events = norm_table(&usage_events, NB_STR_LIT("e"));
	const struct norm_term input = norm_term_column(norm_table_col(&events, 0));
	const struct norm_term output = norm_term_column(norm_table_col(&events, 1));
	const struct norm_term created = norm_term_column(norm_table_col(&events, 2));
	const struct norm_term seconds = norm_term_value(norm_i64(86400));
	const struct norm_term divided = norm_term_binary(NORM_BINARY_DIVIDE, &created, &seconds);
	const struct norm_term day = norm_term_cast(&divided, NORM_TYPE_I64);
	const struct norm_expr daily[] = {
		norm_ge(norm_table_col(&events, 2), norm_i64(period->daily.from * 86400)),
		norm_lt(norm_table_col(&events, 2),
			norm_i64((period->daily.from + (int64_t)period->daily.days.len) * 86400)),
	};
	const struct norm_expr activity[] = {
		norm_ge(norm_table_col(&events, 2), norm_i64(period->activity.from * 86400)),
		norm_lt(norm_table_col(&events, 2),
			norm_i64((period->activity.from + (int64_t)period->activity.days.len) *
				 86400)),
	};
	const struct norm_expr ranges[] = {norm_and(daily, 2), norm_and(activity, 2)};
	const struct norm_query_field fields[] = {
		{.value = day, .into = 0},
		{.value = norm_term_call(NORM_FUNCTION_SUM, &input, 1), .into = 1},
		{.value = norm_term_call(NORM_FUNCTION_SUM, &output, 1), .into = 2},
	};
	const struct norm_query query = {.from = &events,
					 .projection = &usage_days,
					 .fields = fields,
					 .field_count = NB_ARRAY_SIZE(fields),
					 .where = norm_or(ranges, 2),
					 .group = &day,
					 .group_count = 1};
	struct norm_error error = {0};
	return orm_status(NULL, norm_query_select(owner->connection, &query, call, out, &error),
			  &error);
}

static void usage_connection_cleanup(struct usage_connection *owner)
{
	if (owner->connection)
		norm_conn_release(&owner->connection, NULL);

	if (owner->pool)
		norm_db_close(&owner->pool, NULL, NULL);
}

static int usage_users_read(struct session_store *store, int64_t deadline, struct norm_rows **out)
{
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	const struct norm_table_ref users = norm_table(&orm_fcgi_users, NB_STR_LIT("u"));
	const struct norm_query_field fields[] = {
		{.value = norm_term_column(norm_table_col(&users, 1)), .into = 0},
		{.value = norm_term_column(norm_table_col(&users, 2)), .into = 1},
		{.value = norm_term_column(norm_table_col(&users, 4)), .into = 2},
		{.value = norm_term_column(norm_table_col(&users, 5)), .into = 3},
	};
	const struct norm_query_order order = {.value = norm_term_column(norm_table_col(&users, 2)),
					       .direction = NORM_ASC};
	const struct norm_query query = {.from = &users,
					 .projection = &usage_users,
					 .fields = fields,
					 .field_count = NB_ARRAY_SIZE(fields),
					 .order = &order,
					 .order_count = 1};
	int rc = orm_scope_begin(&store->db, &scope);
	if (!rc) {
		scope.call.deadline_ns = deadline;
		rc = orm_read(&scope, &query, out);
	}

	return rc;
}

static int usage_ledger_read(struct nb_log *logger, const char *path, int64_t deadline,
			     const struct usage_period *period, struct usage_counts *out,
			     struct norm_rows **out_days)
{
	nb_buf url NB_CLEANUP(nb_buf_cleanup) = {0};
	struct usage_connection owner NB_CLEANUP(usage_connection_cleanup) = {0};
	struct norm_rows *rows NB_CLEANUP(orm_rows_cleanup) = NULL;
	struct norm_rows *days NB_CLEANUP(orm_rows_cleanup) = NULL;
	struct norm_error error = {0};
	int64_t remaining = nb_time_remaining_ns(deadline);
	if (!remaining)
		return NB_ERR_TIMEOUT;

	if (!nb_buf_append_cstr(&url, "sqlite:///"))
		return NB_ERR_NOMEM;

	nb_str value = nb_str_from_cstr(path);
	if (value.len && value.ptr[0] == '/') {
		value.ptr++;
		value.len--;
	}

	int rc = nb_url_encode(value, false, &url, NULL);
	if (rc)
		return rc;

	const struct norm_db_options options = {.url = nb_buf_str(&url),
						.pool_max = 1,
						.read_only = true,
						.connect_timeout_ms =
							remaining / INT64_C(1000000) + 1,
						.logger = logger};
	const struct norm_call call = {.deadline_ns = deadline};
	rc = norm_db_open(&options, &owner.pool, &error);
	if (!rc)
		rc = norm_db_acquire(owner.pool, &call, &owner.connection, &error);

	const struct norm_tx_options transaction = {.read_only = true};
	if (!rc)
		rc = norm_tx_begin(owner.connection, &transaction, &call, &error);

	const struct norm_table_ref events = norm_table(&usage_events, NB_STR_LIT("e"));
	const struct norm_term input = norm_term_column(norm_table_col(&events, 0));
	const struct norm_term output = norm_term_column(norm_table_col(&events, 1));
	const struct norm_term inputs[] = {norm_term_call(NORM_FUNCTION_SUM, &input, 1),
					   norm_term_value(norm_i64(0))};
	const struct norm_term outputs[] = {norm_term_call(NORM_FUNCTION_SUM, &output, 1),
					    norm_term_value(norm_i64(0))};
	const struct norm_query_field fields[] = {
		{.value = norm_term_call(NORM_FUNCTION_COALESCE, inputs, NB_ARRAY_SIZE(inputs)),
		 .into = 0},
		{.value = norm_term_call(NORM_FUNCTION_COALESCE, outputs, NB_ARRAY_SIZE(outputs)),
		 .into = 1},
	};
	const struct norm_expr range[] = {
		norm_ge(norm_table_col(&events, 2), norm_i64(period->filter.from)),
		norm_lt(norm_table_col(&events, 2), norm_i64(period->filter.until)),
	};
	const struct norm_query query = {.from = &events,
					 .projection = &usage_summary,
					 .fields = fields,
					 .field_count = NB_ARRAY_SIZE(fields),
					 .where = period->filter.until ? norm_and(range, 2)
								       : (struct norm_expr){0}};
	if (!rc)
		rc = norm_query_select(owner.connection, &query, &call, &rows, &error);

	if (!rc && norm_rows_count(rows))
		*out = *(const struct usage_counts *)norm_rows_at(rows, 0);

	if (!rc && (out->input_tokens < 0 || out->output_tokens < 0 ||
		    out->input_tokens > INT64_MAX - out->output_tokens))
		rc = NB_ERR_RANGE;

	if (!rc)
		rc = usage_days_read(&owner, &call, period, &days);

	for (size_t index = 0; !rc && index < norm_rows_count(days); index++) {
		const struct usage_day *row = norm_rows_at(days, index);
		if (row->input_tokens < 0 || row->output_tokens < 0 ||
		    row->input_tokens > INT64_MAX - row->output_tokens)
			rc = NB_ERR_RANGE;
	}

	if (!rc)
		rc = norm_tx_commit(owner.connection, &call, &error);

	if (!rc) {
		*out_days = days;
		days = NULL;
	}

	return orm_status(NULL, rc, &error);
}

static int usage_user_read(struct nb_log *logger, const char *root, const char *user,
			   int64_t deadline, const struct usage_period *period,
			   struct usage_counts *out, struct norm_rows **days)
{
	if (!user || !*user || !strcmp(user, ".") || !strcmp(user, "..") || strlen(user) >= 64 ||
	    !nb_str_is_alnum(nb_str_from_cstr(user), "_-.") || root[0] != '/')
		return NB_ERR_INVAL;

	nb_buf directory NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf path NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc = nb_path_concat(&directory, root, user);
	nb_file_info info = {0};
	if (!rc)
		rc = nb_file_stat(nb_buf_cstr(&directory), false, &info, NULL);

	if (rc == NB_ERR_NOT_FOUND)
		return NB_OK;

	if (rc || !info.is_dir || info.is_symlink)
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	rc = nb_path_concat(&path, nb_buf_cstr(&directory), "core.db");
	if (!rc)
		rc = nb_file_stat(nb_buf_cstr(&path), false, &info, NULL);

	if (rc || !info.is_regular || info.is_symlink)
		return rc ? rc : NB_ERR_NOT_PERMITTED;

	return usage_ledger_read(logger, nb_buf_cstr(&path), deadline, period, out, days);
}

static int usage_counts_json(cJSON *parent, const char *name, const struct usage_counts *counts)
{
	if (!counts)
		return cJSON_AddNullToObject(parent, name) ? NB_OK : NB_ERR_NOMEM;

	cJSON *json = cJSON_AddObjectToObject(parent, name);
	if (!json)
		return NB_ERR_NOMEM;

	const int64_t values[] = {counts->input_tokens, counts->output_tokens,
				  counts->input_tokens + counts->output_tokens};
	const char *const names[] = {"input_tokens", "output_tokens", "total_tokens"};
	for (size_t index = 0; index < NB_ARRAY_SIZE(values); index++) {
		char text[32];
		int length = snprintf(text, sizeof(text), "%" PRId64, values[index]);
		if (length < 0 || (size_t)length >= sizeof(text) ||
		    !cJSON_AddStringToObject(json, names[index], text))
			return NB_ERR_NOMEM;
	}

	return NB_OK;
}

static int usage_user_json(cJSON *items, const struct usage_user *user,
			   const struct usage_counts *counts)
{
	cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	if (!item || !cJSON_AddStringToObject(item, "user_id", user->user_id.ptr) ||
	    !cJSON_AddStringToObject(item, "username", user->username.ptr) ||
	    !cJSON_AddStringToObject(item, "role", user->role.ptr) ||
	    !cJSON_AddBoolToObject(item, "disabled", user->disabled != 0))
		return NB_ERR_NOMEM;

	int rc = usage_counts_json(item, "usage", counts);
	if (rc)
		return rc;

	if (!cJSON_AddItemToArray(items, item))
		return NB_ERR_NOMEM;

	item = NULL;
	return NB_OK;
}

static int usage_counts_add(struct usage_counts *total, const struct usage_counts *counts)
{
	if (counts->input_tokens > INT64_MAX - total->input_tokens ||
	    counts->output_tokens > INT64_MAX - total->output_tokens)
		return NB_ERR_RANGE;

	total->input_tokens += counts->input_tokens;
	total->output_tokens += counts->output_tokens;
	return total->input_tokens > INT64_MAX - total->output_tokens ? NB_ERR_RANGE : NB_OK;
}

static int usage_timeline_add(struct usage_timeline *timeline, const struct norm_rows *rows)
{
	for (size_t index = 0; index < norm_rows_count(rows); index++) {
		const struct usage_day *row = norm_rows_at(rows, index);
		int64_t offset = row->day - timeline->from;
		if (offset < 0 || (uint64_t)offset >= timeline->days.len)
			continue;

		const struct usage_counts counts = {row->input_tokens, row->output_tokens};
		int rc = usage_counts_add(nb_vec_at(&timeline->days, (size_t)offset), &counts);
		if (rc)
			return rc;
	}

	return NB_OK;
}

static int usage_timeline_json(cJSON *root, const char *name, const struct usage_timeline *timeline)
{
	cJSON *items = cJSON_AddArrayToObject(root, name);
	if (!items)
		return NB_ERR_NOMEM;

	for (size_t index = 0; index < timeline->days.len; index++) {
		time_t timestamp = (time_t)((timeline->from + (int64_t)index) * 86400);
		struct tm utc = {0};
		char date[11];
		if (!gmtime_r(&timestamp, &utc) ||
		    strftime(date, sizeof(date), "%Y-%m-%d", &utc) != 10)
			return NB_ERR_RANGE;

		cJSON *item NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
		if (!item || !cJSON_AddStringToObject(item, "date", date))
			return NB_ERR_NOMEM;

		int rc = usage_counts_json(item, "usage", nb_vec_at(&timeline->days, index));
		if (rc)
			return rc;

		if (!cJSON_AddItemToArray(items, item))
			return NB_ERR_NOMEM;

		item = NULL;
	}

	return NB_OK;
}

int store_admin_token_usage(struct session_store *store, const char *actor,
			    const char *runtime_root, int limit, int offset, char **out_json)
{
	return store_admin_token_usage_filtered(store, actor, runtime_root, limit, offset, NULL,
						out_json);
}

int store_admin_token_usage_filtered(struct session_store *store, const char *actor,
				     const char *runtime_root, int limit, int offset,
				     const struct fcgi_usage_filter *filter, char **out_json)
{
	if (!store || !runtime_root || !*runtime_root || !out_json || *out_json ||
	    runtime_root[0] != '/' || limit < 1 || limit > 200 || offset < 0)
		return NB_ERR_INVAL;

	if (!store_user_is_admin(store, actor))
		return NB_ERR_NOT_PERMITTED;

	struct usage_period period NB_CLEANUP(usage_period_cleanup) = {0};
	int rc = usage_period_init(&period, filter);
	if (rc)
		return rc;

	int64_t deadline = nb_time_deadline_after_ns(USAGE_DEADLINE_NS);
	struct norm_rows *users NB_CLEANUP(orm_rows_cleanup) = NULL;
	rc = usage_users_read(store, deadline, &users);
	if (rc)
		return rc;

	cJSON *root NB_CLEANUP(cJSON_DeleteOwner) = cJSON_CreateObject();
	cJSON *items = root ? cJSON_AddArrayToObject(root, "items") : NULL;
	if (!items)
		return NB_ERR_NOMEM;

	struct usage_counts total = {0};
	size_t unavailable = 0;
	size_t count = norm_rows_count(users);
	for (size_t index = 0; index < count; index++) {
		const struct usage_user *user = norm_rows_at(users, index);
		struct usage_counts counts = {0};
		struct norm_rows *days NB_CLEANUP(orm_rows_cleanup) = NULL;
		int read_rc =
			nb_time_remaining_ns(deadline)
				? usage_user_read(store->db.logger, runtime_root, user->user_id.ptr,
						  deadline, &period, &counts, &days)
				: NB_ERR_TIMEOUT;
		if (read_rc) {
			unavailable++;
		} else {
			rc = usage_counts_add(&total, &counts);
			if (!rc)
				rc = usage_timeline_add(&period.daily, days);

			if (!rc)
				rc = usage_timeline_add(&period.activity, days);

			if (rc)
				return rc;
		}

		if (index >= (size_t)offset && index - (size_t)offset < (size_t)limit) {
			rc = usage_user_json(items, user, read_rc ? NULL : &counts);
			if (rc)
				return rc;
		}
	}

	rc = usage_counts_json(root, "totals", &total);
	if (!rc)
		rc = usage_timeline_json(root, "daily", &period.daily);

	if (!rc)
		rc = usage_timeline_json(root, "activity", &period.activity);

	if (rc || !cJSON_AddNumberToObject(root, "limit", limit) ||
	    !cJSON_AddNumberToObject(root, "offset", offset) ||
	    !cJSON_AddBoolToObject(root, "has_more", (uint64_t)offset + (uint64_t)limit < count) ||
	    !cJSON_AddNumberToObject(root, "user_count", (double)count) ||
	    !cJSON_AddNumberToObject(root, "unavailable_users", (double)unavailable) ||
	    !cJSON_AddBoolToObject(root, "complete", unavailable == 0) ||
	    !cJSON_AddNumberToObject(root, "as_of", (double)time(NULL)) ||
	    !cJSON_AddNumberToObject(root, "year", period.filter.year) ||
	    !cJSON_AddStringToObject(root, "timezone", "UTC"))
		return rc ? rc : NB_ERR_NOMEM;

	*out_json = cJSON_PrintUnformatted(root);
	return *out_json ? NB_OK : NB_ERR_NOMEM;
}
