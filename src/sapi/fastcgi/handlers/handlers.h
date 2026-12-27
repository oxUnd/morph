/* handlers.h — handler entry points referenced by the router */
#ifndef MORPH_FCGI_HANDLERS_H
#define MORPH_FCGI_HANDLERS_H

#include "../fcgi_io.h"

/* health */
void handle_health(request_t *r);

/* users / setup */
void handle_install(request_t *r);
void handle_signup(request_t *r);
void handle_login(request_t *r);
void handle_logout(request_t *r);
void handle_me_quota(request_t *r);

void handle_skills(request_t *r);
void handle_me(request_t *r);
void handle_admin_users(request_t *r);
void handle_admin_usage(request_t *r);
void handle_admin_user_update(request_t *r);
void handle_admin_invites(request_t *r);
void handle_admin_invite_create(request_t *r);
void handle_admin_invite_update(request_t *r);
void handle_admin_invite_uses(request_t *r);

/* sessions */
void handle_create_session(request_t *r);
void handle_list_sessions(request_t *r);
void handle_get_session(request_t *r);
void handle_update_session(request_t *r);
void handle_list_messages(request_t *r);
void handle_response_feedback(request_t *r);
void handle_response_share(request_t *request);
void handle_public_share(request_t *request);
void handle_delete_session(request_t *r);

/* Background process inspection. */
void handle_list_jobs(request_t *r);
void handle_read_job(request_t *r);
void handle_list_agents(request_t *r);
void handle_agent_events(request_t *r);

/* turns */
void handle_post_turn(request_t *r);

/* canvas */
void handle_canvas_workspace(request_t *r);
void handle_canvas_operations(request_t *r);
void handle_canvas_resources(request_t *r);
void handle_canvas_runs(request_t *r);
void handle_canvas_members(request_t *r);
void handle_canvas_comments(request_t *r);
void handle_shared_canvases(request_t *r);
void handle_canvas_file(request_t *r);
void handle_copy_canvas_files(request_t *r);
void handle_get_canvas(request_t *r);
void handle_add_canvas_node(request_t *r);
void handle_patch_canvas_node(request_t *r);

/* actions (Web → Agent) */
void handle_post_action(request_t *r);

/* events (Agent → Web, SSE) */
void handle_sse(request_t *r);

/* File manager: owned mounts, metadata and authenticated content. */
void handle_file_command(request_t *request);
void handle_file_state(request_t *request);
void handle_file_job(request_t *request);
void handle_file_cancel(request_t *request);
void handle_file_mentions(request_t *request);
void handle_file_upload_session(request_t *request);
void handle_file_chunk(request_t *request);
void handle_file_tags(request_t *request);
void handle_save_file_tags(request_t *request);
void handle_file_transfer(request_t *request);
void handle_list_files(request_t *r);
void handle_process_file(request_t *r);
void handle_upload_file(request_t *r);
void handle_file_meta(request_t *r);
void handle_file_media(request_t *request);
void handle_file_content(request_t *r);

/* artifacts */
void handle_list_artifacts(request_t *r);
void handle_artifact_meta(request_t *r);
void handle_get_artifact(request_t *r);

#endif
