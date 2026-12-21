#ifndef MORPH_ORM_FCGI_MODELS_H
#define MORPH_ORM_FCGI_MODELS_H

#include "persistence/orm/database.h"
#include <norm/orm.h>

struct orm_fcgi_artifacts_row {
	nb_str id;
	nb_str user_id;
	nb_str session_id;
	nb_str kind;
	nb_str mime;
	nb_str filename;
	nb_str relative_path;
	int64_t size_bytes;
	nb_str status;
	int64_t created_at;
	int64_t expires_at;
	bool missing_expires_at;
	nb_str generation_json;
	bool missing_generation_json;
};
extern const struct norm_model orm_fcgi_artifacts;

struct orm_fcgi_canvas_nodes_row {
	nb_str id;
	nb_str session_id;
	nb_str parent_id;
	bool missing_parent_id;
	nb_str kind;
	double x;
	bool missing_x;
	double y;
	bool missing_y;
	double w;
	bool missing_w;
	double h;
	bool missing_h;
	nb_str content_ref;
	bool missing_content_ref;
	nb_str meta;
	bool missing_meta;
	int64_t created_at;
	int64_t updated_at;
	bool has_content;
	bool missing_has_content;
};
extern const struct norm_model orm_fcgi_canvas_nodes;

struct orm_fcgi_canvas_operation_row {
	nb_str id;
	nb_str session_id;
	nb_str actor_id;
	int64_t sequence;
	nb_str operation_id;
	nb_str base_revision;
	nb_str revision;
	nb_str delta_json;
	int64_t delta_bytes;
};
extern const struct norm_model orm_fcgi_canvas_operation;

struct orm_fcgi_canvas_command_row {
	nb_str id;
	nb_str session_id;
	nb_str actor_id;
	nb_str request_json;
	nb_str before_document;
	nb_str after_revision;
	nb_str response_json;
	int64_t created_at;
};
extern const struct norm_model orm_fcgi_canvas_command;

struct orm_fcgi_canvas_resource_row {
	nb_str id;
	nb_str session_id;
	nb_str actor_id;
	nb_str kind;
	nb_str value_json;
	nb_str revision;
	int64_t created_at;
	int64_t updated_at;
};
extern const struct norm_model orm_fcgi_canvas_resource;

struct orm_fcgi_canvas_lane_row {
	nb_str id;
	nb_str session_id;
	nb_str actor_id;
	int64_t runtime_id;
};
extern const struct norm_model orm_fcgi_canvas_lane;

struct orm_fcgi_quota_profiles_row {
	nb_str name;
	int64_t daily_turns;
	int64_t daily_images;
	int64_t daily_videos;
	int64_t storage_bytes;
	int64_t max_concurrent_turns;
};
extern const struct norm_model orm_fcgi_quota_profiles;

struct orm_fcgi_running_turns_row {
	nb_str id;
	nb_str user_id;
	nb_str session_id;
	int64_t started_at;
	int64_t heartbeat_at;
};
extern const struct norm_model orm_fcgi_running_turns;

struct orm_fcgi_session_upload_row {
	nb_str session_id;
	nb_str file_id;
	nb_str user_id;
	nb_str root;
	nb_str path;
	int64_t created_at;
};
extern const struct norm_model orm_fcgi_session_upload;

struct orm_fcgi_session_owner_row {
	nb_str session_id;
	nb_str user_id;
	int64_t runtime_id;
	nb_str title;
	bool missing_title;
	int64_t uploads_before;
	bool missing_uploads_before;
};
extern const struct norm_model orm_fcgi_session_owner;

struct orm_fcgi_response_feedback_row {
	nb_str user_id;
	nb_str session_id;
	nb_str response_id;
	int64_t message_sequence;
	nb_str turn_id;
	nb_str rating;
	int64_t created_at;
	int64_t updated_at;
};
extern const struct norm_model orm_fcgi_response_feedback;

struct orm_fcgi_file_state_row {
	nb_str key;
	int64_t revision;
	nb_str document;
};
extern const struct norm_model orm_fcgi_file_state;
struct orm_fcgi_file_tags_row {
	nb_str user_id;
	int64_t revision;
	nb_str tags;
};
extern const struct norm_model orm_fcgi_file_tags;

struct orm_fcgi_share_row {
	nb_str id;
	nb_str user_id;
	nb_str session_id;
	nb_str response_id;
	nb_str document_json;
	int64_t size_bytes;
	int64_t created_at;
};
extern const struct norm_model orm_fcgi_share;

struct orm_fcgi_usage_daily_row {
	nb_str user_id;
	nb_str day;
	int64_t turns;
	int64_t images;
	int64_t videos;
};
extern const struct norm_model orm_fcgi_usage_daily;

struct orm_fcgi_usage_storage_row {
	nb_str user_id;
	int64_t used_bytes;
};
extern const struct norm_model orm_fcgi_usage_storage;

struct orm_fcgi_user_quota_row {
	nb_str user_id;
	nb_str profile;
};
extern const struct norm_model orm_fcgi_user_quota;

struct orm_fcgi_users_row {
	int64_t id;
	nb_str user_id;
	nb_str username;
	nb_str password_hash;
	nb_str role;
	int64_t disabled;
	int64_t created_at;
	int64_t updated_at;
};
extern const struct norm_model orm_fcgi_users;

struct orm_fcgi_login_tokens_row {
	nb_str token_hash;
	nb_str user_id;
	nb_str username;
	nb_str role;
	int64_t expires_at;
};
extern const struct norm_model orm_fcgi_login_tokens;
struct orm_fcgi_invitation_row {
	nb_str id;
	nb_str code_hash;
	nb_str code_hint;
	nb_str label;
	nb_str created_by;
	int64_t enabled;
	int64_t max_uses;
	int64_t uses;
	int64_t expires_at;
	bool missing_expires_at;
	int64_t created_at;
	int64_t last_used_at;
	bool missing_last_used_at;
};
extern const struct norm_model orm_fcgi_invitation;

struct orm_fcgi_invitation_use_row {
	nb_str user_id;
	nb_str invitation_id;
	nb_str username;
	int64_t used_at;
};
extern const struct norm_model orm_fcgi_invitation_use;
#endif
