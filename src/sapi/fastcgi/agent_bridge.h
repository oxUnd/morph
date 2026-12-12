#ifndef MORPH_FCGI_AGENT_BRIDGE_H
#define MORPH_FCGI_AGENT_BRIDGE_H
#include "cJSON.h"
#include <stdint.h>
#include <stddef.h>
struct fcgi_bridge;
struct session_store;

int fcgi_bridge_init(struct fcgi_bridge **out, struct session_store *store, const char *state_path);
void fcgi_bridge_stop(struct fcgi_bridge *bridge);
void fcgi_bridge_shutdown(struct fcgi_bridge *bridge);
/* Owned JSON results. All core operations go through runtime/client.h. */
int fcgi_bridge_request(struct fcgi_bridge *bridge, const char *user, const char *method,
			const cJSON *params, cJSON **out);
int fcgi_bridge_session_request(struct fcgi_bridge *bridge, const char *user, const char *session,
				const char *method, const cJSON *params, cJSON **out);
int fcgi_bridge_start(struct fcgi_bridge *bridge, const char *user, const char *session,
		      const char *input, cJSON **out);
int fcgi_bridge_start_inputs(struct fcgi_bridge *bridge, const char *user, const char *session,
			     const char *input, const char *display, cJSON **out);
int fcgi_bridge_start_key(struct fcgi_bridge *bridge, const char *user, const char *session,
			  const char *input, const char *display, const char *key, cJSON **out);
int fcgi_bridge_canvas_clear(struct fcgi_bridge *bridge, const char *user, const char *session);
int fcgi_bridge_canvas_prepare(struct fcgi_bridge *bridge, const char *user, const char *session,
			       int slot);
int fcgi_bridge_canvas_start(struct fcgi_bridge *bridge, const char *user, const char *session,
			     int slot, const char *input, const char *display, const char *key,
			     cJSON **out);
int fcgi_bridge_canvas_request(struct fcgi_bridge *bridge, const char *user, const char *session,
			       int slot, const char *method, const cJSON *params, cJSON **out);
int fcgi_bridge_action(struct fcgi_bridge *bridge, const char *user, const char *session,
		       const char *type, const cJSON *payload);
int fcgi_bridge_snapshot(struct fcgi_bridge *bridge, const char *user, const char *session,
			 cJSON **out);
void fcgi_bridge_session_removed(struct fcgi_bridge *bridge, const char *user, const char *session);
void fcgi_bridge_status(struct fcgi_bridge *bridge, int *users, int *sessions);
/* Bounds snapshot allocation/serialization across creation and public reads. */
int fcgi_bridge_share_acquire(struct fcgi_bridge *bridge);
void fcgi_bridge_share_release(struct fcgi_bridge *bridge);
const char *fcgi_artifact_output_dir_borrow(struct fcgi_bridge *bridge);
/* Used only by the administrator's read-only credit-ledger projection. */
const char *fcgi_bridge_state_dir_borrow(struct fcgi_bridge *bridge);
/* Copies the authenticated user's file mounts; never exposes runtime state. */
int fcgi_bridge_file_roots(struct fcgi_bridge *bridge, const char *user,
			   char *workspace, char *output, size_t capacity);
#endif
