#include "sapi/fastcgi/presentation/media_refs.h"
#include <nb/cleanup.h>
#include <nb/file.h>
#include "sapi/fastcgi/services/turn_job_internal.h"
#include "sapi/fastcgi/agent_bridge.h"
#include "sapi/fastcgi/session_store.h"
#include "sapi/fastcgi/event_store.h"
#include "persistence/orm/fcgi_artifacts.h"
#include "cJSON.h"
#include "errors.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <nb/buf.h>
#include <sys/stat.h>

static const char *bridge_output_dir(struct fcgi_turn_job *j)
{
	return fcgi_artifact_output_dir_borrow(j->bridge);
}

static const char *artifact_mime(const char *kind, const char *path)
{
	const char *dot = strrchr(path, '.');

	if (strcmp(kind, "image") == 0) {
		if (dot && strcmp(dot, ".jpg") == 0)
			return "image/jpeg";
		if (dot && strcmp(dot, ".jpeg") == 0)
			return "image/jpeg";
		if (dot && strcmp(dot, ".webp") == 0)
			return "image/webp";
		return "image/png";
	}
	if (!strcmp(kind, "video"))
		return dot && !strcmp(dot, ".webm") ? "video/webm" : "video/mp4";

	return "application/octet-stream";
}

static const char *artifact_kind_for_path(const char *path)
{
	const char *dot;

	if (!path)
		return NULL;
	dot = strrchr(path, '.');
	if (!dot)
		return NULL;
	if (strcmp(dot, ".png") == 0 || strcmp(dot, ".jpg") == 0 || strcmp(dot, ".jpeg") == 0 ||
	    strcmp(dot, ".webp") == 0)
		return "image";
	if (strcmp(dot, ".mp4") == 0 || strcmp(dot, ".webm") == 0 || strcmp(dot, ".mov") == 0 ||
	    strcmp(dot, ".mkv") == 0)
		return "video";
	return NULL;
}

static int relative_under_root(const char *root, const char *path, char rel[512])
{
	nb_buf relative NB_CLEANUP(nb_buf_destroy) = {0};
	return nb_path_relative_under(&relative, path, root, false, NULL) == NB_OK &&
	       !nb_buf_empty(&relative) && nb_str_copy_to(nb_buf_str(&relative), rel, 512) == NB_OK;
}

static void artifact_publish_ready(struct fcgi_turn_job *j, const struct fcgi_turn_artifact *a)
{
	cJSON *obj;
	char *json;

	obj = cJSON_CreateObject();
	if (!obj)
		return;
	cJSON_AddStringToObject(obj, "id", a->id);
	cJSON_AddStringToObject(obj, "kind", a->kind);
	cJSON_AddStringToObject(obj, "mime", a->mime);
	cJSON_AddStringToObject(obj, "filename", a->filename);
	cJSON_AddNumberToObject(obj, "size_bytes", (double)a->size_bytes);
	cJSON_AddStringToObject(obj, "url", a->url);
	cJSON_AddStringToObject(obj, "turn_id", j->turn_id);
	json = cJSON_PrintUnformatted(obj);
	cJSON_Delete(obj);
	if (!json)
		return;
	events_publish(j->store, j->session_id, "artifact_ready", json);
	free(json);
}

struct fcgi_turn_artifact *fcgi_media_artifact_borrow(struct fcgi_turn_job *j, const char *path,
						      const char *kind)
{
	nb_buf expanded_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	char rel[512];
	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {0};
	const char *real;
	char *expanded;
	struct stat st;
	const char *filename;
	struct fcgi_turn_artifact *a;
	char artifact_id[64];

	if (!j || !path || !kind)
		return NULL;
	expanded = (nb_path_expand(&expanded_path_buffer, path, NULL) == NB_OK
			    ? strdup(nb_buf_cstr(&expanded_path_buffer))
			    : NULL);
	if (!expanded)
		return NULL;
	if (stat(expanded, &st) != 0 || !S_ISREG(st.st_mode)) {
		free(expanded);
		return NULL;
	}
	if (nb_path_canonical(&canonical, expanded, NULL) != NB_OK) {
		free(expanded);
		return NULL;
	}
	free(expanded);
	real = nb_buf_cstr(&canonical);
	nb_buf tenant_root NB_CLEANUP(nb_buf_cleanup) = {0};
	if (nb_path_concat(&tenant_root, bridge_output_dir(j), j->user_id) != NB_OK ||
	    !nb_path_is_within(real, nb_buf_cstr(&tenant_root), false))
		return NULL;

	if (!relative_under_root(bridge_output_dir(j), real, rel))
		return NULL;
	for (int i = 0; i < j->artifacts_count; i++) {
		if (strcmp(j->artifacts[i].path, real) == 0)
			return &j->artifacts[i];
	}
	if (j->artifacts_count >= (int)(sizeof(j->artifacts) / sizeof(j->artifacts[0])))
		return NULL;

	filename = strrchr(real, '/');
	filename = filename ? filename + 1 : real;
	a = &j->artifacts[j->artifacts_count];
	memset(a, 0, sizeof(*a));
	snprintf(a->path, sizeof(a->path), "%s", real);
	snprintf(a->kind, sizeof(a->kind), "%s", kind);
	snprintf(a->mime, sizeof(a->mime), "%s", artifact_mime(kind, real));
	snprintf(a->filename, sizeof(a->filename), "%.*s", (int)sizeof(a->filename) - 1, filename);
	a->size_bytes = st.st_size;
	if (store_artifact_register(j->store, j->user_id, j->session_id, a->kind, a->mime,
				    a->filename, rel, st.st_size, artifact_id) != 0) {
		memset(a, 0, sizeof(*a));
		return NULL;
	}
	snprintf(a->id, sizeof(a->id), "%s", artifact_id);
	snprintf(a->url, sizeof(a->url), "/api/sessions/%s/files/content?artifact=%s",
		 j->session_id, artifact_id);
	j->artifacts_count++;
	artifact_publish_ready(j, a);
	return a;
}

static int path_char(int c)
{
	return c > 32 && c != '"' && c != '\'' && c != '<' && c != '>' && c != '[' && c != ']' &&
	       c != '(' && c != ')' && c != '{' && c != '}';
}

static void trim_candidate_path(char *path)
{
	size_t len;

	len = strlen(path);
	while (len > 0 && (path[len - 1] == ')' || path[len - 1] == ',' || path[len - 1] == '.' ||
			   path[len - 1] == ';' || path[len - 1] == ':' || path[len - 1] == '!')) {
		path[len - 1] = '\0';
		len--;
	}
}

static int append_artifact_tag(nb_buf *buf, const struct fcgi_turn_artifact *artifact)
{
	if (!artifact)
		return NB_ERR_INVAL;

	return nb_buf_printf(buf, "![Generated %s](%s)", artifact->kind, artifact->url)
		       ? NB_OK : NB_ERR_NOMEM;
}

static int candidate_path(struct fcgi_turn_job *j, const char *token, char out[PATH_MAX])
{
	nb_buf output_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int output_path_status = NB_OK;

	if (!token || !*token)
		return 0;
	if (token[0] == '/' || token[0] == '~') {
		snprintf(out, PATH_MAX, "%s", token);
		return 1;
	}
	if (((output_path_status =
		      nb_path_concat(&output_path_buffer, bridge_output_dir(j), token)) != NB_OK
		     ? output_path_status
	     : (output_path_status = nb_str_copy_to(nb_buf_str(&output_path_buffer), out,
						    PATH_MAX)) == NB_ERR_RANGE
		     ? NB_ERR_NAME_TOO_LONG
		     : output_path_status) != 0)
		return 0;
	return 1;
}

char *fcgi_media_refs_render_copy(struct fcgi_turn_job *job, const char *text)
{
	if (!text)
		return strdup("");

	/* Keep Markdown and persisted history identical. File presentation belongs
	 * to the file manager; scanning only preserves legacy artifact discovery. */
	const char *cursor = text;
	while (*cursor) {
		while (*cursor && !path_char((unsigned char)*cursor))
			cursor++;

		const char *start = cursor;
		while (*cursor && path_char((unsigned char)*cursor))
			cursor++;

		size_t length = (size_t)(cursor - start);
		char token[PATH_MAX];
		char path[PATH_MAX];
		if (!length || length >= sizeof(token))
			continue;

		memcpy(token, start, length);
		token[length] = '\0';
		trim_candidate_path(token);
		const char *kind = artifact_kind_for_path(token);
		if (kind && candidate_path(job, token, path))
			fcgi_media_artifact_borrow(job, path, kind);
	}

	return strdup(text);
}

char *fcgi_media_refs_summary_copy(struct fcgi_turn_job *j)
{
	nb_buf out NB_CLEANUP(nb_buf_cleanup) = {0};

	if (!j || j->artifacts_count <= 0)
		return NULL;
	if ((nb_buf_init(&out), nb_buf_reserve(&out, 256) ? 0 : NB_ERR_NOMEM) < 0)
		return NULL;
	nb_buf_append_cstr(&out, "Generation stopped after reaching the iteration limit, "
				 "but these artifacts were created:\n\n");
	for (int i = 0; i < j->artifacts_count; i++) {
		struct fcgi_turn_artifact *a = &j->artifacts[i];
		nb_buf_printf(&out, "%d. `%s`\n\n", i + 1, a->path);
		append_artifact_tag(&out, a);
		nb_buf_append_cstr(&out, "\n\n");
	}
	return (nb_buf_ok(&out) ? strdup(nb_buf_cstr(&out)) : NULL);
}
