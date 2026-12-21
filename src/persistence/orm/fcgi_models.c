#include <norm/query.h>
#include "persistence/orm/fcgi_store.h"
#include "persistence/orm/fcgi_canvas_internal.h"
#include "persistence/orm/fcgi_models.h"
#include "persistence/orm/internal.h"
#include <stddef.h>
#include "persistence/orm/fcgi_file_tags.h"

/* Existing SQLite text values have no application length bound. */
static const struct norm_field fcgi_artifacts_fields[] = {
	{
		.column = NB_STR_LIT("id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, id),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("user_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, user_id),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->user_id),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("session_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, session_id),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->session_id),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("kind"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, kind),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->kind),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("mime"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, mime),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->mime),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("filename"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, filename),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->filename),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("relative_path"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, relative_path),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->relative_path),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("size_bytes"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_artifacts_row, size_bytes),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->size_bytes),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("0"),
	},
	{
		.column = NB_STR_LIT("status"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_artifacts_row, status),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->status),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("'ready'"),
	},
	{
		.column = NB_STR_LIT("created_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_artifacts_row, created_at),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->created_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("expires_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_artifacts_row, expires_at),
		.size = sizeof(((struct orm_fcgi_artifacts_row *)0)->expires_at),
		.null_offset = offsetof(struct orm_fcgi_artifacts_row, missing_expires_at),
		.flags = NORM_FIELD_NULLABLE,
	},
	NORM_NULLABLE_FIELD(struct orm_fcgi_artifacts_row, generation_json, missing_generation_json,
			    NORM_TYPE_TEXT, 0),
};

static const size_t idx_artifacts_user_session_fields[] = {1, 2};
static const struct norm_index fcgi_artifacts_indexes[] = {
	{.name = NB_STR_LIT("idx_artifacts_user_session"),
	 .fields = idx_artifacts_user_session_fields,
	 .field_count = 2,
	 .unique = false},
};

const struct norm_model orm_fcgi_artifacts = {
	.table = NB_STR_LIT("fcgi_artifacts"),
	.size = sizeof(struct orm_fcgi_artifacts_row),
	.alignment = _Alignof(struct orm_fcgi_artifacts_row),
	.fields = fcgi_artifacts_fields,
	.field_count = sizeof(fcgi_artifacts_fields) / sizeof(fcgi_artifacts_fields[0]),
	.indexes = fcgi_artifacts_indexes,
	.index_count = sizeof(fcgi_artifacts_indexes) / sizeof(fcgi_artifacts_indexes[0]),
};

static const struct norm_field fcgi_canvas_nodes_fields[] = {
	{
		.column = NB_STR_LIT("id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, id),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("session_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, session_id),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->session_id),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("parent_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, parent_id),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->parent_id),
		.null_offset = offsetof(struct orm_fcgi_canvas_nodes_row, missing_parent_id),
		.flags = NORM_FIELD_NULLABLE,
	},
	{
		.column = NB_STR_LIT("kind"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, kind),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->kind),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("x"),
		.type = NORM_TYPE_F64,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, x),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->x),
		.null_offset = offsetof(struct orm_fcgi_canvas_nodes_row, missing_x),
		.flags = NORM_FIELD_NULLABLE,
	},
	{
		.column = NB_STR_LIT("y"),
		.type = NORM_TYPE_F64,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, y),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->y),
		.null_offset = offsetof(struct orm_fcgi_canvas_nodes_row, missing_y),
		.flags = NORM_FIELD_NULLABLE,
	},
	{
		.column = NB_STR_LIT("w"),
		.type = NORM_TYPE_F64,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, w),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->w),
		.null_offset = offsetof(struct orm_fcgi_canvas_nodes_row, missing_w),
		.flags = NORM_FIELD_NULLABLE,
	},
	{
		.column = NB_STR_LIT("h"),
		.type = NORM_TYPE_F64,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, h),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->h),
		.null_offset = offsetof(struct orm_fcgi_canvas_nodes_row, missing_h),
		.flags = NORM_FIELD_NULLABLE,
	},
	{
		.column = NB_STR_LIT("content_ref"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, content_ref),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->content_ref),
		.null_offset = offsetof(struct orm_fcgi_canvas_nodes_row, missing_content_ref),
		.flags = NORM_FIELD_NULLABLE,
	},
	{
		.column = NB_STR_LIT("meta"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, meta),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->meta),
		.null_offset = offsetof(struct orm_fcgi_canvas_nodes_row, missing_meta),
		.flags = NORM_FIELD_NULLABLE,
	},
	{
		.column = NB_STR_LIT("created_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, created_at),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->created_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("updated_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_canvas_nodes_row, updated_at),
		.size = sizeof(((struct orm_fcgi_canvas_nodes_row *)0)->updated_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	NORM_NULLABLE_FIELD(struct orm_fcgi_canvas_nodes_row, has_content, missing_has_content,
			    NORM_TYPE_BOOL, 0),
};

static const size_t idx_canvas_sess_fields[] = {1, 11};
static const struct norm_index fcgi_canvas_nodes_indexes[] = {
	{.name = NB_STR_LIT("idx_canvas_sess"),
	 .fields = idx_canvas_sess_fields,
	 .field_count = 2,
	 .unique = false},
};

const struct norm_model orm_fcgi_canvas_nodes = {
	.table = NB_STR_LIT("fcgi_canvas_nodes"),
	.size = sizeof(struct orm_fcgi_canvas_nodes_row),
	.alignment = _Alignof(struct orm_fcgi_canvas_nodes_row),
	.fields = fcgi_canvas_nodes_fields,
	.field_count = sizeof(fcgi_canvas_nodes_fields) / sizeof(fcgi_canvas_nodes_fields[0]),
	.indexes = fcgi_canvas_nodes_indexes,
	.index_count = sizeof(fcgi_canvas_nodes_indexes) / sizeof(fcgi_canvas_nodes_indexes[0]),
};

static const struct norm_field fcgi_quota_profiles_fields[] = {
	{
		.column = NB_STR_LIT("name"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_quota_profiles_row, name),
		.size = sizeof(((struct orm_fcgi_quota_profiles_row *)0)->name),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("daily_turns"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_quota_profiles_row, daily_turns),
		.size = sizeof(((struct orm_fcgi_quota_profiles_row *)0)->daily_turns),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("100"),
	},
	{
		.column = NB_STR_LIT("daily_images"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_quota_profiles_row, daily_images),
		.size = sizeof(((struct orm_fcgi_quota_profiles_row *)0)->daily_images),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("20"),
	},
	{
		.column = NB_STR_LIT("daily_videos"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_quota_profiles_row, daily_videos),
		.size = sizeof(((struct orm_fcgi_quota_profiles_row *)0)->daily_videos),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("5"),
	},
	{
		.column = NB_STR_LIT("storage_bytes"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_quota_profiles_row, storage_bytes),
		.size = sizeof(((struct orm_fcgi_quota_profiles_row *)0)->storage_bytes),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("1073741824"),
	},
	{
		.column = NB_STR_LIT("max_concurrent_turns"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_quota_profiles_row, max_concurrent_turns),
		.size = sizeof(((struct orm_fcgi_quota_profiles_row *)0)->max_concurrent_turns),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("1"),
	},
};

const struct norm_model orm_fcgi_quota_profiles = {
	.table = NB_STR_LIT("fcgi_quota_profiles"),
	.size = sizeof(struct orm_fcgi_quota_profiles_row),
	.alignment = _Alignof(struct orm_fcgi_quota_profiles_row),
	.fields = fcgi_quota_profiles_fields,
	.field_count = sizeof(fcgi_quota_profiles_fields) / sizeof(fcgi_quota_profiles_fields[0]),
};

static const struct norm_field fcgi_running_turns_fields[] = {
	{
		.column = NB_STR_LIT("id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_running_turns_row, id),
		.size = sizeof(((struct orm_fcgi_running_turns_row *)0)->id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("user_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_running_turns_row, user_id),
		.size = sizeof(((struct orm_fcgi_running_turns_row *)0)->user_id),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("session_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_running_turns_row, session_id),
		.size = sizeof(((struct orm_fcgi_running_turns_row *)0)->session_id),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("started_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_running_turns_row, started_at),
		.size = sizeof(((struct orm_fcgi_running_turns_row *)0)->started_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("heartbeat_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_running_turns_row, heartbeat_at),
		.size = sizeof(((struct orm_fcgi_running_turns_row *)0)->heartbeat_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
};

const struct norm_model orm_fcgi_running_turns = {
	.table = NB_STR_LIT("fcgi_running_turns"),
	.size = sizeof(struct orm_fcgi_running_turns_row),
	.alignment = _Alignof(struct orm_fcgi_running_turns_row),
	.fields = fcgi_running_turns_fields,
	.field_count = sizeof(fcgi_running_turns_fields) / sizeof(fcgi_running_turns_fields[0]),
};

static const struct norm_field session_upload_fields[] = {
	NORM_TEXT_FIELD(struct orm_fcgi_session_upload_row, session_id, 64, NORM_FIELD_PRIMARY_KEY),
	NORM_TEXT_FIELD(struct orm_fcgi_session_upload_row, file_id, 128, NORM_FIELD_PRIMARY_KEY),
	NORM_TEXT_FIELD(struct orm_fcgi_session_upload_row, user_id, 64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_session_upload_row, root, 16, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_session_upload_row, path, SIZE_MAX, 0),
	NORM_FIELD(struct orm_fcgi_session_upload_row, created_at, NORM_TYPE_I64, 0),
};
static const size_t upload_order[] = {2, 0, 5, 1};
static const struct norm_index upload_indexes[] = {
	{.name = NB_STR_LIT("idx_session_uploads_recent"),
	 .fields = upload_order,
	 .field_count = NB_ARRAY_SIZE(upload_order)},
};
const struct norm_model orm_fcgi_session_upload = {
	.table = NB_STR_LIT("fcgi_session_uploads"),
	.size = sizeof(struct orm_fcgi_session_upload_row),
	.alignment = _Alignof(struct orm_fcgi_session_upload_row),
	.fields = session_upload_fields,
	.field_count = NB_ARRAY_SIZE(session_upload_fields),
	.indexes = upload_indexes,
	.index_count = NB_ARRAY_SIZE(upload_indexes),
};

static const struct norm_field fcgi_session_owner_fields[] = {
	{.column = NB_STR_LIT("session_id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_session_owner_row, session_id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = NORM_FIELD_PRIMARY_KEY},
	{.column = NB_STR_LIT("user_id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_session_owner_row, user_id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX},
	NORM_FIELD(struct orm_fcgi_session_owner_row, runtime_id, NORM_TYPE_I64, 0),
	{.column = NB_STR_LIT("title"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_session_owner_row, title),
	 .size = sizeof(nb_str),
	 .null_offset = offsetof(struct orm_fcgi_session_owner_row, missing_title),
	 .flags = NORM_FIELD_NULLABLE},
	/* NULL is a pre-upgrade session, zero means no historical pages remain. */
	NORM_NULLABLE_FIELD(struct orm_fcgi_session_owner_row, uploads_before,
			    missing_uploads_before, NORM_TYPE_I64, 0),
};
static const size_t owner_fields[] = {1, 2};
static const struct norm_index owner_indexes[] = {
	{.name = NB_STR_LIT("idx_web_sessions_user"),
	 .fields = owner_fields,
	 .field_count = 2,
	 .unique = true},
};
const struct norm_model orm_fcgi_session_owner = {
	.table = NB_STR_LIT("fcgi_web_sessions"),
	.size = sizeof(struct orm_fcgi_session_owner_row),
	.alignment = _Alignof(struct orm_fcgi_session_owner_row),
	.fields = fcgi_session_owner_fields,
	.field_count = NB_ARRAY_SIZE(fcgi_session_owner_fields),
	.indexes = owner_indexes,
	.index_count = 1,
};

static const struct norm_field fcgi_usage_daily_fields[] = {
	{
		.column = NB_STR_LIT("user_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_usage_daily_row, user_id),
		.size = sizeof(((struct orm_fcgi_usage_daily_row *)0)->user_id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("day"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_usage_daily_row, day),
		.size = sizeof(((struct orm_fcgi_usage_daily_row *)0)->day),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("turns"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_usage_daily_row, turns),
		.size = sizeof(((struct orm_fcgi_usage_daily_row *)0)->turns),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("0"),
	},
	{
		.column = NB_STR_LIT("images"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_usage_daily_row, images),
		.size = sizeof(((struct orm_fcgi_usage_daily_row *)0)->images),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("0"),
	},
	{
		.column = NB_STR_LIT("videos"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_usage_daily_row, videos),
		.size = sizeof(((struct orm_fcgi_usage_daily_row *)0)->videos),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("0"),
	},
};

const struct norm_model orm_fcgi_usage_daily = {
	.table = NB_STR_LIT("fcgi_usage_daily"),
	.size = sizeof(struct orm_fcgi_usage_daily_row),
	.alignment = _Alignof(struct orm_fcgi_usage_daily_row),
	.fields = fcgi_usage_daily_fields,
	.field_count = sizeof(fcgi_usage_daily_fields) / sizeof(fcgi_usage_daily_fields[0]),
};

static const struct norm_field fcgi_response_feedback_fields[] = {
	{
		.column = NB_STR_LIT("user_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = 63,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, user_id),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->user_id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("session_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = 63,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, session_id),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->session_id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("response_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = 95,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, response_id),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->response_id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("message_sequence"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, message_sequence),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->message_sequence),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("turn_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = 63,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, turn_id),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->turn_id),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("rating"),
		.type = NORM_TYPE_TEXT,
		.max_length = 4,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, rating),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->rating),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("created_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, created_at),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->created_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("updated_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_response_feedback_row, updated_at),
		.size = sizeof(((struct orm_fcgi_response_feedback_row *)0)->updated_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
};

const struct norm_model orm_fcgi_response_feedback = {
	.table = NB_STR_LIT("fcgi_response_feedback"),
	.size = sizeof(struct orm_fcgi_response_feedback_row),
	.alignment = _Alignof(struct orm_fcgi_response_feedback_row),
	.fields = fcgi_response_feedback_fields,
	.field_count = NB_ARRAY_SIZE(fcgi_response_feedback_fields),
};

static const struct norm_field fcgi_usage_storage_fields[] = {
	{
		.column = NB_STR_LIT("user_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_usage_storage_row, user_id),
		.size = sizeof(((struct orm_fcgi_usage_storage_row *)0)->user_id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("used_bytes"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_usage_storage_row, used_bytes),
		.size = sizeof(((struct orm_fcgi_usage_storage_row *)0)->used_bytes),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("0"),
	},
};

const struct norm_model orm_fcgi_usage_storage = {
	.table = NB_STR_LIT("fcgi_usage_storage"),
	.size = sizeof(struct orm_fcgi_usage_storage_row),
	.alignment = _Alignof(struct orm_fcgi_usage_storage_row),
	.fields = fcgi_usage_storage_fields,
	.field_count = sizeof(fcgi_usage_storage_fields) / sizeof(fcgi_usage_storage_fields[0]),
};

static const struct norm_field fcgi_user_quota_fields[] = {
	{
		.column = NB_STR_LIT("user_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_user_quota_row, user_id),
		.size = sizeof(((struct orm_fcgi_user_quota_row *)0)->user_id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY,
	},
	{
		.column = NB_STR_LIT("profile"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_user_quota_row, profile),
		.size = sizeof(((struct orm_fcgi_user_quota_row *)0)->profile),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("'free'"),
	},
};

const struct norm_model orm_fcgi_user_quota = {
	.table = NB_STR_LIT("fcgi_user_quota"),
	.size = sizeof(struct orm_fcgi_user_quota_row),
	.alignment = _Alignof(struct orm_fcgi_user_quota_row),
	.fields = fcgi_user_quota_fields,
	.field_count = sizeof(fcgi_user_quota_fields) / sizeof(fcgi_user_quota_fields[0]),
};

static const struct norm_field fcgi_users_fields[] = {
	{
		.column = NB_STR_LIT("id"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_users_row, id),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_PRIMARY_KEY | NORM_FIELD_GENERATED,
	},
	{
		.column = NB_STR_LIT("user_id"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_users_row, user_id),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->user_id),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_UNIQUE,
	},
	{
		.column = NB_STR_LIT("username"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_users_row, username),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->username),
		.null_offset = SIZE_MAX,
		.flags = NORM_FIELD_UNIQUE,
	},
	{
		.column = NB_STR_LIT("password_hash"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_users_row, password_hash),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->password_hash),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("role"),
		.type = NORM_TYPE_TEXT,
		.max_length = SIZE_MAX,
		.offset = offsetof(struct orm_fcgi_users_row, role),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->role),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("'user'"),
	},
	{
		.column = NB_STR_LIT("disabled"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_users_row, disabled),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->disabled),
		.null_offset = SIZE_MAX,
		.flags = 0,
		.default_sql = NB_STR_LIT("0"),
	},
	{
		.column = NB_STR_LIT("created_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_users_row, created_at),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->created_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
	{
		.column = NB_STR_LIT("updated_at"),
		.type = NORM_TYPE_I64,
		.offset = offsetof(struct orm_fcgi_users_row, updated_at),
		.size = sizeof(((struct orm_fcgi_users_row *)0)->updated_at),
		.null_offset = SIZE_MAX,
		.flags = 0,
	},
};

const struct norm_model orm_fcgi_users = {
	.table = NB_STR_LIT("fcgi_users"),
	.size = sizeof(struct orm_fcgi_users_row),
	.alignment = _Alignof(struct orm_fcgi_users_row),
	.fields = fcgi_users_fields,
	.field_count = sizeof(fcgi_users_fields) / sizeof(fcgi_users_fields[0]),
};

static const struct norm_field token_fields[] = {
	{.column = NB_STR_LIT("token_hash"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_login_tokens_row, token_hash),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = NORM_FIELD_PRIMARY_KEY},
	NORM_FIELD(struct orm_fcgi_login_tokens_row, user_id, NORM_TYPE_TEXT, 0),
	NORM_FIELD(struct orm_fcgi_login_tokens_row, username, NORM_TYPE_TEXT, 0),
	NORM_FIELD(struct orm_fcgi_login_tokens_row, role, NORM_TYPE_TEXT, 0),
	NORM_FIELD(struct orm_fcgi_login_tokens_row, expires_at, NORM_TYPE_I64, 0),
};
static const size_t token_expiry_fields[] = {4};
static const struct norm_index token_indexes[] = {
	{.name = NB_STR_LIT("idx_web_tokens_expiry"),
	 .fields = token_expiry_fields,
	 .field_count = 1},
};
const struct norm_model orm_fcgi_login_tokens = {
	.table = NB_STR_LIT("fcgi_login_tokens"),
	.size = sizeof(struct orm_fcgi_login_tokens_row),
	.alignment = _Alignof(struct orm_fcgi_login_tokens_row),
	.fields = token_fields,
	.field_count = 5,
	.indexes = token_indexes,
	.index_count = 1,
};

static const struct norm_field invitation_fields[] = {
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_row, id, 64, NORM_FIELD_PRIMARY_KEY),
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_row, code_hash, 64, NORM_FIELD_UNIQUE),
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_row, code_hint, 64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_row, label, 120, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_row, created_by, 64, 0),
	NORM_FIELD(struct orm_fcgi_invitation_row, enabled, NORM_TYPE_I64, 0),
	NORM_FIELD(struct orm_fcgi_invitation_row, max_uses, NORM_TYPE_I64, 0),
	NORM_FIELD(struct orm_fcgi_invitation_row, uses, NORM_TYPE_I64, 0),
	NORM_NULLABLE_FIELD(struct orm_fcgi_invitation_row, expires_at, missing_expires_at,
			    NORM_TYPE_I64, 0),
	NORM_FIELD(struct orm_fcgi_invitation_row, created_at, NORM_TYPE_I64, 0),
	NORM_NULLABLE_FIELD(struct orm_fcgi_invitation_row, last_used_at, missing_last_used_at,
			    NORM_TYPE_I64, 0),
};
const struct norm_model orm_fcgi_invitation =
	NORM_MODEL(struct orm_fcgi_invitation_row, "fcgi_invitations", invitation_fields);

static const struct norm_field invitation_use_fields[] = {
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_use_row, user_id, 64, NORM_FIELD_PRIMARY_KEY),
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_use_row, invitation_id, 64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_invitation_use_row, username, 64, 0),
	NORM_FIELD(struct orm_fcgi_invitation_use_row, used_at, NORM_TYPE_I64, 0),
};
static const size_t invitation_use_index_fields[] = {1, 3};
static const struct norm_index invitation_use_indexes[] = {
	{.name = NB_STR_LIT("idx_invitation_uses"), .fields = invitation_use_index_fields,
	 .field_count = 2},
};
const struct norm_model orm_fcgi_invitation_use = {
	.table = NB_STR_LIT("fcgi_invitation_uses"),
	.size = sizeof(struct orm_fcgi_invitation_use_row),
	.alignment = _Alignof(struct orm_fcgi_invitation_use_row),
	.fields = invitation_use_fields, .field_count = 4,
	.indexes = invitation_use_indexes, .index_count = 1,
};

static const struct norm_field share_fields[] = {
	NORM_TEXT_FIELD(struct orm_fcgi_share_row, id, 68, NORM_FIELD_PRIMARY_KEY),
	NORM_TEXT_FIELD(struct orm_fcgi_share_row, user_id, 63, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_share_row, session_id, 63, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_share_row, response_id, 95, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_share_row, document_json, 24U * 1024U * 1024U, 0),
	NORM_FIELD(struct orm_fcgi_share_row, size_bytes, NORM_TYPE_I64, 0),
	NORM_FIELD(struct orm_fcgi_share_row, created_at, NORM_TYPE_I64, 0),
};
static const size_t share_response_fields[] = {1, 2, 3};
static const struct norm_index share_indexes[] = {
	{.name = NB_STR_LIT("idx_share_response"), .fields = share_response_fields,
	 .field_count = 3, .unique = true},
};
const struct norm_model orm_fcgi_share = {
	.table = NB_STR_LIT("fcgi_shares"),
	.size = sizeof(struct orm_fcgi_share_row),
	.alignment = _Alignof(struct orm_fcgi_share_row),
	.fields = share_fields, .field_count = NB_ARRAY_SIZE(share_fields),
	.indexes = share_indexes, .index_count = NB_ARRAY_SIZE(share_indexes),
};

static const struct norm_field file_tags_fields[] = {
	NORM_TEXT_FIELD(struct orm_fcgi_file_tags_row, user_id, 63, NORM_FIELD_PRIMARY_KEY),
	NORM_FIELD(struct orm_fcgi_file_tags_row, revision, NORM_TYPE_I64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_file_tags_row, tags, FCGI_TAG_BYTES, 0),
};
const struct norm_model orm_fcgi_file_tags = {
	.table = NB_STR_LIT("fcgi_file_tags"),
	.size = sizeof(struct orm_fcgi_file_tags_row),
	.alignment = _Alignof(struct orm_fcgi_file_tags_row),
	.fields = file_tags_fields, .field_count = NB_ARRAY_SIZE(file_tags_fields),
};

static const struct norm_field file_state_fields[] = {
	NORM_TEXT_FIELD(struct orm_fcgi_file_state_row, key, 128, NORM_FIELD_PRIMARY_KEY),
	NORM_FIELD(struct orm_fcgi_file_state_row, revision, NORM_TYPE_I64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_file_state_row, document, FCGI_STATE_BYTES, 0),
};
const struct norm_model orm_fcgi_file_state = {
	.table = NB_STR_LIT("fcgi_file_state"),
	.size = sizeof(struct orm_fcgi_file_state_row),
	.alignment = _Alignof(struct orm_fcgi_file_state_row),
	.fields = file_state_fields, .field_count = NB_ARRAY_SIZE(file_state_fields),
};

static int fcgi_web_schema_upgrade(struct orm_scope *scope)
{
	struct norm_error error = {0};
	bool has_title = false;
	int rc = orm_transaction_begin(scope, NORM_SQLITE_IMMEDIATE);
	if (rc)
		return rc;

	rc = orm_table_has_column(scope, NULL, "fcgi_web_sessions", "title", &has_title);
	if (rc == NB_OK && !has_title)
		rc = orm_status(scope->database,
				norm_schema_add_column(scope->connection, &orm_fcgi_session_owner,
						       3, orm_scope_call(scope), &error),
				&error);

	bool has_uploads = false;
	if (!rc)
		rc = orm_table_has_column(scope, NULL, "fcgi_web_sessions", "uploads_before",
					  &has_uploads);

	if (!rc && !has_uploads)
		rc = orm_status(scope->database,
				norm_schema_add_column(scope->connection, &orm_fcgi_session_owner,
						       4, orm_scope_call(scope), &error),
				&error);

	bool has_generation = false;
	if (rc == NB_OK)
		rc = orm_table_has_column(scope, NULL, "fcgi_artifacts", "generation_json",
					  &has_generation);

	if (rc == NB_OK && !has_generation)
		rc = orm_status(scope->database,
				norm_schema_add_column(scope->connection, &orm_fcgi_artifacts, 11,
						       orm_scope_call(scope), &error),
				&error);

	bool has_content = false;
	if (!rc)
		rc = orm_table_has_column(scope, NULL, "fcgi_canvas_nodes", "has_content",
					  &has_content);

	if (!rc && !has_content)
		rc = orm_status(scope->database,
				norm_schema_add_column(scope->connection, &orm_fcgi_canvas_nodes,
						       12, orm_scope_call(scope), &error),
				&error);

	if (!rc && !has_content)
		rc = orm_fcgi_canvas_backfill(scope);

	if (rc == NB_OK)
		rc = orm_transaction_commit(scope);

	if (rc != NB_OK)
		orm_transaction_rollback(scope);

	return rc;
}

static const struct norm_field canvas_operation_fields[] = {
	NORM_TEXT_FIELD(struct orm_fcgi_canvas_operation_row, id, 232, NORM_FIELD_PRIMARY_KEY),
	NORM_TEXT_FIELD(struct orm_fcgi_canvas_operation_row, session_id, 64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_canvas_operation_row, actor_id, 64, 0),
	NORM_FIELD(struct orm_fcgi_canvas_operation_row, sequence, NORM_TYPE_I64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_canvas_operation_row, operation_id, 100, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_canvas_operation_row, base_revision, 64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_canvas_operation_row, revision, 64, 0),
	NORM_TEXT_FIELD(struct orm_fcgi_canvas_operation_row, delta_json, 512U * 1024U, 0),
	NORM_FIELD(struct orm_fcgi_canvas_operation_row, delta_bytes, NORM_TYPE_I64, 0),
};
static const size_t canvas_operation_order[] = {1, 3};
static const struct norm_index canvas_operation_indexes[] = {
	{.name = NB_STR_LIT("idx_canvas_operation_order"),
	 .fields = canvas_operation_order,
	 .field_count = NB_ARRAY_SIZE(canvas_operation_order),
	 .unique = true},
};
const struct norm_model orm_fcgi_canvas_operation = {
	.table = NB_STR_LIT("fcgi_canvas_operations"),
	.size = sizeof(struct orm_fcgi_canvas_operation_row),
	.alignment = _Alignof(struct orm_fcgi_canvas_operation_row),
	.fields = canvas_operation_fields,
	.field_count = NB_ARRAY_SIZE(canvas_operation_fields),
	.indexes = canvas_operation_indexes,
	.index_count = NB_ARRAY_SIZE(canvas_operation_indexes),
};

static const struct norm_field canvas_command_fields[] = {
	{.column = NB_STR_LIT("id"), .type = NORM_TYPE_TEXT,
	 .max_length = 64,
	 .offset = offsetof(struct orm_fcgi_canvas_command_row, id),
	 .size = sizeof(nb_str), .null_offset = SIZE_MAX,
	 .flags = NORM_FIELD_PRIMARY_KEY},
	{.column = NB_STR_LIT("session_id"), .type = NORM_TYPE_TEXT,
	 .max_length = 64,
	 .offset = offsetof(struct orm_fcgi_canvas_command_row, session_id),
	 .size = sizeof(nb_str), .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("actor_id"), .type = NORM_TYPE_TEXT,
	 .max_length = 64,
	 .offset = offsetof(struct orm_fcgi_canvas_command_row, actor_id),
	 .size = sizeof(nb_str), .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("request_json"), .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_canvas_command_row, request_json),
	 .size = sizeof(nb_str), .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("before_document"), .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_canvas_command_row, before_document),
	 .size = sizeof(nb_str), .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("after_revision"), .type = NORM_TYPE_TEXT,
	 .max_length = 64,
	 .offset = offsetof(struct orm_fcgi_canvas_command_row, after_revision),
	 .size = sizeof(nb_str), .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("response_json"), .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_canvas_command_row, response_json),
	 .size = sizeof(nb_str), .null_offset = SIZE_MAX,
	 .flags = 0},
	NORM_FIELD(struct orm_fcgi_canvas_command_row, created_at, NORM_TYPE_I64, 0),
};
static const size_t canvas_command_session_fields[] = {1, 7};
static const struct norm_index canvas_command_indexes[] = {
	{.name = NB_STR_LIT("idx_canvas_command_session"),
	 .fields = canvas_command_session_fields, .field_count = 2},
};
const struct norm_model orm_fcgi_canvas_command = {
	.table = NB_STR_LIT("fcgi_canvas_commands"),
	.size = sizeof(struct orm_fcgi_canvas_command_row),
	.alignment = _Alignof(struct orm_fcgi_canvas_command_row),
	.fields = canvas_command_fields,
	.field_count = NB_ARRAY_SIZE(canvas_command_fields),
	.indexes = canvas_command_indexes, .index_count = NB_ARRAY_SIZE(canvas_command_indexes),
};

static const struct norm_field canvas_resource_fields[] = {
	{.column = NB_STR_LIT("id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_resource_row, id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = NORM_FIELD_PRIMARY_KEY},
	{.column = NB_STR_LIT("session_id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_resource_row, session_id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("actor_id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_resource_row, actor_id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("kind"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_resource_row, kind),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("value_json"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = SIZE_MAX,
	 .offset = offsetof(struct orm_fcgi_canvas_resource_row, value_json),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("revision"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_resource_row, revision),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = 0},
	NORM_FIELD(struct orm_fcgi_canvas_resource_row, created_at, NORM_TYPE_I64, 0),
	NORM_FIELD(struct orm_fcgi_canvas_resource_row, updated_at, NORM_TYPE_I64, 0),
};
static const size_t canvas_resource_session_fields[] = {1, 3, 7};
static const size_t canvas_resource_kind_fields[] = {3, 7};
static const struct norm_index canvas_resource_indexes[] = {
	{.name = NB_STR_LIT("idx_canvas_resource_session"),
	 .fields = canvas_resource_session_fields,
	 .field_count = 3},
	{.name = NB_STR_LIT("idx_canvas_resource_kind"),
	 .fields = canvas_resource_kind_fields,
	 .field_count = 2},
};
const struct norm_model orm_fcgi_canvas_resource = {
	.table = NB_STR_LIT("fcgi_canvas_resources"),
	.size = sizeof(struct orm_fcgi_canvas_resource_row),
	.alignment = _Alignof(struct orm_fcgi_canvas_resource_row),
	.fields = canvas_resource_fields,
	.field_count = NB_ARRAY_SIZE(canvas_resource_fields),
	.indexes = canvas_resource_indexes,
	.index_count = NB_ARRAY_SIZE(canvas_resource_indexes),
};

static const struct norm_field canvas_lane_fields[] = {
	{.column = NB_STR_LIT("id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_lane_row, id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = NORM_FIELD_PRIMARY_KEY},
	{.column = NB_STR_LIT("session_id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_lane_row, session_id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = 0},
	{.column = NB_STR_LIT("actor_id"),
	 .type = NORM_TYPE_TEXT,
	 .max_length = 200,
	 .offset = offsetof(struct orm_fcgi_canvas_lane_row, actor_id),
	 .size = sizeof(nb_str),
	 .null_offset = SIZE_MAX,
	 .flags = 0},
	NORM_FIELD(struct orm_fcgi_canvas_lane_row, runtime_id, NORM_TYPE_I64, 0),
};
static const size_t canvas_lane_runtime_fields[] = {2, 3};
static const struct norm_index canvas_lane_indexes[] = {
	{.name = NB_STR_LIT("idx_canvas_lane_runtime"),
	 .fields = canvas_lane_runtime_fields,
	 .field_count = 2,
	 .unique = true},
};
const struct norm_model orm_fcgi_canvas_lane = {
	.table = NB_STR_LIT("fcgi_canvas_lanes"),
	.size = sizeof(struct orm_fcgi_canvas_lane_row),
	.alignment = _Alignof(struct orm_fcgi_canvas_lane_row),
	.fields = canvas_lane_fields,
	.field_count = NB_ARRAY_SIZE(canvas_lane_fields),
	.indexes = canvas_lane_indexes,
	.index_count = NB_ARRAY_SIZE(canvas_lane_indexes),
};

int orm_fcgi_schema(struct db *db)
{
	static const struct norm_model *const models[] = {
		&orm_fcgi_login_tokens,	     &orm_fcgi_artifacts,
		&orm_fcgi_canvas_nodes,	     &orm_fcgi_quota_profiles,
		&orm_fcgi_running_turns,     &orm_fcgi_session_owner,
		&orm_fcgi_usage_daily,	     &orm_fcgi_usage_storage,
		&orm_fcgi_user_quota,	     &orm_fcgi_users,
		&orm_fcgi_invitation,	     &orm_fcgi_invitation_use,
		&orm_fcgi_response_feedback, &orm_fcgi_share, &orm_fcgi_file_tags,
		&orm_fcgi_file_state,         &orm_fcgi_session_upload,
		&orm_fcgi_canvas_command,    &orm_fcgi_canvas_resource,
		&orm_fcgi_canvas_lane,       &orm_fcgi_canvas_operation,
	};
	struct orm_scope scope NB_CLEANUP(orm_scope_cleanup) = {0};
	struct norm_error error = {0};
	const struct norm_schema_options options = {.if_not_exists = true};
	int rc = orm_scope_begin(db, &scope);

	bool core_schema = false;
	if (rc == NB_OK)
		rc = orm_table_has_column(&scope, NULL, "sessions", "id", &core_schema);

	if (rc == NB_OK && core_schema)
		return NB_ERR_NOT_PERMITTED;

	for (size_t i = 0; rc == 0 && i < sizeof(models) / sizeof(models[0]); i++) {
		rc = orm_status(db,
				norm_schema_create(scope.connection, models[i], &options,
						   orm_scope_call(&scope), &error),
				&error);
	}

	if (rc == NB_OK)
		rc = fcgi_web_schema_upgrade(&scope);

	const struct orm_fcgi_quota_profiles_row defaults[] = {
		{.name = NB_STR_LIT("admin"),
		 .daily_turns = -1,
		 .daily_images = -1,
		 .daily_videos = -1,
		 .storage_bytes = -1,
		 .max_concurrent_turns = 4},
		{.name = NB_STR_LIT("free"),
		 .daily_turns = 50,
		 .daily_images = 10,
		 .daily_videos = 2,
		 .storage_bytes = 1073741824,
		 .max_concurrent_turns = 1},
	};
	const struct norm_conflict conflict = {.action = NORM_CONFLICT_NOTHING};
	const struct norm_insert_options insert = {.conflict = &conflict};

	if (rc == 0)
		rc = orm_status(db,
				norm_insert_many(scope.connection, &orm_fcgi_quota_profiles,
						 defaults, NB_ARRAY_SIZE(defaults),
						 sizeof(defaults[0]), &insert,
						 orm_scope_call(&scope), NULL, &error),
				&error);

	return rc;
}
