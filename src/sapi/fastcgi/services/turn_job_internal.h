#ifndef MORPH_FCGI_SERVICES_TURN_JOB_INTERNAL_H
#define MORPH_FCGI_SERVICES_TURN_JOB_INTERNAL_H
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
struct fcgi_bridge;
struct session_store;
struct cJSON;

/* Web presentation only. Runtime owns execution, cancellation and interactions. */
struct fcgi_turn_job {
	struct fcgi_bridge *bridge;
	struct session_store *store;
	char session_id[64];
	char user_id[64];
	char turn_id[96];
	struct fcgi_turn_artifact {
		char path[PATH_MAX];
		char id[64];
		char kind[16];
		char mime[64];
		char filename[128];
		char url[256];
		int64_t size_bytes;
	} artifacts[32];
	int artifacts_count;
	int canvas_lane;
	struct cJSON *generations;
};
#endif
