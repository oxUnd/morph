#ifndef MORPH_FCGI_PRESENTATION_MEDIA_REFS_H
#define MORPH_FCGI_PRESENTATION_MEDIA_REFS_H

#define FCGI_CREATE_PREFIX "Canvas Create in the current conversation. "
#define FCGI_CREATE_BRIEF "\n\nCreative brief:\n"

struct fcgi_turn_job;
struct fcgi_turn_artifact;
struct cJSON;
struct fcgi_bridge;
struct session_store;
struct fcgi_turn_artifact *fcgi_media_artifact_borrow(struct fcgi_turn_job *, const char *path,
						      const char *kind);
char *fcgi_media_refs_render_copy(struct fcgi_turn_job *, const char *text);
char *fcgi_media_refs_summary_copy(struct fcgi_turn_job *);
int fcgi_media_track_event(struct fcgi_turn_job *, const char *name, const char *agent,
			   const struct cJSON *data);
int fcgi_media_generation_restore(struct fcgi_bridge *, struct session_store *, const char *user,
				  const char *path, struct cJSON *generation);
int fcgi_media_history_enrich(struct fcgi_bridge *, struct session_store *, const char *user,
			      const char *session, struct cJSON *history);

#endif
