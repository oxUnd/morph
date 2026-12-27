/* router.c — minimal pattern router with `:id` capture
 *
 * Intentionally tiny — no regex, no dependencies.  Patterns only support
 * static segments and `:name` placeholders, which is sufficient for the
 * Morph API surface.
 */
#include "router.h"
#include "persistence/orm/fcgi_users.h"
#include "auth.h"
#include "handlers/handlers.h"
#include "services/input_resources.h"

#include <string.h>

typedef void (*handler_fn)(request_t *);

typedef struct {
	const char *method;
	const char *pattern; /* e.g. /api/sessions/:id/turns */
	handler_fn fn;
	int needs_auth;
	int allowed_during_setup;
} route_t;

/* ------------ routing table ------------ */
static const route_t ROUTES[] = {
	/* health */
	{"GET", "/api/health", handle_health, 0, 1},
	{"POST", "/api/install", handle_install, 0, 1},
	{"POST", "/api/signup", handle_signup, 0, 0},
	{"POST", "/api/login", handle_login, 0, 0},
	{"POST", "/api/logout", handle_logout, 1, 0},
	{"GET", "/api/me/quota", handle_me_quota, 1, 0},

	{"GET", "/api/skills", handle_skills, 1, 0},
	{"GET", "/api/me", handle_me, 1, 0},
	{"GET", "/api/admin/users", handle_admin_users, 1, 0},
	{"GET", "/api/admin/usage", handle_admin_usage, 1, 0},
	{"PATCH", "/api/admin/users/:user", handle_admin_user_update, 1, 0},
	{"GET", "/api/admin/invitations", handle_admin_invites, 1, 0},
	{"POST", "/api/admin/invitations", handle_admin_invite_create, 1, 0},
	{"PATCH", "/api/admin/invitations/:invite", handle_admin_invite_update, 1, 0},
	{"GET", "/api/admin/invitations/:invite/uses", handle_admin_invite_uses, 1, 0},

	/* sessions */
	{"POST", "/api/sessions", handle_create_session, 1, 0},
	{"GET", "/api/sessions", handle_list_sessions, 1, 0},
	{"GET", "/api/sessions/:id", handle_get_session, 1, 0},
	{"PATCH", "/api/sessions/:id", handle_update_session, 1, 0},
	{"GET", "/api/sessions/:id/messages", handle_list_messages, 1, 0},
	{"PUT", "/api/sessions/:id/responses/:response/feedback", handle_response_feedback, 1, 0},
	{"GET", "/api/sessions/:id/responses/:response/share", handle_response_share, 1, 0},
	{"POST", "/api/sessions/:id/responses/:response/share", handle_response_share, 1, 0},
	{"DELETE", "/api/sessions/:id/responses/:response/share", handle_response_share, 1, 0},
	{"GET", "/api/public/share", handle_public_share, 0, 0},
	{"DELETE", "/api/sessions/:id", handle_delete_session, 1, 0},
	{"GET", "/api/sessions/:id/jobs", handle_list_jobs, 1, 0},
	{"GET", "/api/sessions/:id/jobs/:job", handle_read_job, 1, 0},
	{"GET", "/api/sessions/:id/agents", handle_list_agents, 1, 0},
	{"GET", "/api/sessions/:id/agents/events", handle_agent_events, 1, 0},

	/* turns (one ReAct round) */
	{"POST", "/api/sessions/:id/turns", handle_post_turn, 1, 0},

	/* canvas */
	{"GET", "/api/canvases/shared", handle_shared_canvases, 1, 0},
	{"GET", "/api/canvas/:id", handle_canvas_workspace, 1, 0},
	{"PUT", "/api/canvas/:id", handle_canvas_workspace, 1, 0},
	{"GET", "/api/canvas/:id/operations", handle_canvas_operations, 1, 0},
	{"POST", "/api/canvas/:id/plan", handle_canvas_runs, 1, 0},
	{"GET", "/api/canvas/:id/models", handle_canvas_runs, 1, 0},
	{"POST", "/api/canvas/:id/runs", handle_canvas_runs, 1, 0},
	{"GET", "/api/canvas/:id/runs", handle_canvas_runs, 1, 0},
	{"GET", "/api/canvas/:id/runs/:run", handle_canvas_runs, 1, 0},
	{"POST", "/api/canvas/:id/runs/:run/cancel", handle_canvas_runs, 1, 0},
	{"GET", "/api/canvas/:id/resources/:kind", handle_canvas_resources, 1, 0},
	{"GET", "/api/canvas/:id/resources/:kind/:resource", handle_canvas_resources, 1, 0},
	{"PUT", "/api/canvas/:id/resources/:kind/:resource", handle_canvas_resources, 1, 0},
	{"DELETE", "/api/canvas/:id/resources/:kind/:resource", handle_canvas_resources, 1, 0},
	{"POST", "/api/canvas/:id/members", handle_canvas_members, 1, 0},
	{"POST", "/api/canvas/:id/comments", handle_canvas_comments, 1, 0},
	{"GET", "/api/canvas/:id/files/:item", handle_canvas_file, 1, 0},
	{"POST", "/api/canvas/:id/clipboard/files", handle_copy_canvas_files, 1, 0},
	{"GET", "/api/sessions/:id/canvas", handle_get_canvas, 1, 0},
	{"POST", "/api/sessions/:id/canvas/nodes", handle_add_canvas_node, 1, 0},
	{"PATCH", "/api/sessions/:id/canvas/nodes/:node", handle_patch_canvas_node, 1, 0},

	/* actions (Web → Agent) */
	{"POST", "/api/sessions/:id/actions", handle_post_action, 1, 0},

	/* events (Agent → Web, SSE) */
	{"GET", "/api/sessions/:id/events", handle_sse, 1, 0},

	/* file manager */
	{"GET", "/api/sessions/:id/files", handle_list_files, 1, 0},
	{"POST", "/api/sessions/:id/files", handle_upload_file, 1, 0},
	{"POST", "/api/sessions/:id/files/commands", handle_file_command, 1, 0},
	{"GET", "/api/sessions/:id/files/state", handle_file_state, 1, 0},
	{"GET", "/api/sessions/:id/files/jobs/:item", handle_file_job, 1, 0},
	{"POST", "/api/sessions/:id/files/jobs/:item/cancel", handle_file_cancel, 1, 0},
	{"GET", "/api/sessions/:id/files/mentions", handle_file_mentions, 1, 0},
	{"POST", "/api/sessions/:id/files/uploads", handle_file_upload_session, 1, 0},
	{"POST", "/api/sessions/:id/files/uploads/:item", handle_file_chunk, 1, 0},
	{"GET", "/api/sessions/:id/files/tags", handle_file_tags, 1, 0},
	{"POST", "/api/sessions/:id/files/tags", handle_save_file_tags, 1, 0},
	{"POST", "/api/sessions/:id/files/transfer", handle_file_transfer, 1, 0},
	{"POST", "/api/sessions/:id/files/process", handle_process_file, 1, 0},
	{"POST", "/api/sessions/:id/resources/resolve", handle_resolve_input_resource, 1, 0},
	{"GET", "/api/sessions/:id/files/meta", handle_file_meta, 1, 0},
	{"GET", "/api/sessions/:id/files/media", handle_file_media, 1, 0},
	{"GET", "/api/sessions/:id/files/content", handle_file_content, 1, 0},
	{"HEAD", "/api/sessions/:id/files/content", handle_file_content, 1, 0},

	/* artifacts */
	{"GET", "/api/sessions/:id/artifacts", handle_list_artifacts, 1, 0},
	{"GET", "/api/artifacts/:artifact/meta", handle_artifact_meta, 1, 0},
	{"GET", "/api/artifacts/:artifact", handle_get_artifact, 1, 0},
};

#define N_ROUTES (sizeof(ROUTES) / sizeof(ROUTES[0]))

/* ------------ pattern matcher ------------ */
/* Returns 1 on match (and fills r->params); 0 otherwise. */
static int match_pattern(const char *pattern, const char *path, request_t *r)
{
	r->n_params = 0;
	const char *p = pattern;
	const char *u = path;

	while (*p && *u) {
		if (*p == '/') {
			if (*u != '/')
				return 0;
			p++;
			u++;
			continue;
		}
		/* segment boundaries */
		const char *p_seg_end = strchr(p, '/');
		if (!p_seg_end)
			p_seg_end = p + strlen(p);
		const char *u_seg_end = strchr(u, '/');
		if (!u_seg_end)
			u_seg_end = u + strlen(u);

		if (*p == ':') {
			/* capture */
			if (r->n_params >= FCGI_MAX_PATH_PARAMS)
				return 0;
			size_t klen = (size_t)(p_seg_end - p - 1);
			size_t vlen = (size_t)(u_seg_end - u);
			if (klen >= sizeof(r->params[0].key))
				return 0;
			if (vlen >= sizeof(r->params[0].val))
				return 0;
			memcpy(r->params[r->n_params].key, p + 1, klen);
			r->params[r->n_params].key[klen] = '\0';
			memcpy(r->params[r->n_params].val, u, vlen);
			r->params[r->n_params].val[vlen] = '\0';
			r->n_params++;
		} else {
			/* literal */
			size_t plen = (size_t)(p_seg_end - p);
			size_t ulen = (size_t)(u_seg_end - u);
			if (plen != ulen || strncmp(p, u, plen) != 0)
				return 0;
		}
		p = p_seg_end;
		u = u_seg_end;
	}
	/* both must be exhausted (allow optional trailing /) */
	while (*u == '/')
		u++;
	while (*p == '/')
		p++;
	return *p == '\0' && *u == '\0';
}

/* ------------ entry ------------ */
int router_dispatch(request_t *r)
{
	if (!r->method || !r->path) {
		reply_400(r, "missing method/path");
		return 0;
	}

	for (size_t i = 0; i < N_ROUTES; i++) {
		const route_t *rt = &ROUTES[i];
		if (strcmp(rt->method, r->method) != 0)
			continue;
		if (!match_pattern(rt->pattern, r->path, r))
			continue;

		if (!rt->allowed_during_setup && store_setup_required(r->store)) {
			reply_json(r, 403, "{\"error\":\"setup_required\"}");
			return 0;
		}
		int authorized = !rt->needs_auth ||
			(rt->fn == handle_file_content ? auth_check_file_content(r) : auth_check(r));
		if (!authorized) {
			reply_401(r);
			return 0;
		}
		rt->fn(r);
		return r->handed_off ? 1 : 0;
	}
	reply_404(r);
	return 0;
}
