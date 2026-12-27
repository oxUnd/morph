#include "skill.h"
#include <nb/cleanup.h>
#include "skill_parse.h"
#include <nb/log.h>
#include <nb/file.h>
#include <nb/buf.h>
#include "errors.h"
#include <nb/utf8.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>

static void skill_entry_cleanup(struct skill_entry **owner)
{
	if (!owner || !*owner)
		return;
	free((*owner)->body);
	free(*owner);
	*owner = NULL;
}

void skill_registry_init(struct nb_log *logger, struct skill_registry *reg)
{
	if (!reg)
		return;
	memset(reg, 0, sizeof(*reg));
	reg->logger = logger;
	reg->by_name = nb_map_new_with_cap(16);
}

void skill_registry_cleanup(struct skill_registry *reg)
{
	if (!reg)
		return;
	for (int i = 0; i < reg->count; i++) {
		struct skill_entry **entry = nb_vec_at(&reg->entries, (size_t)i);
		skill_entry_cleanup(entry);
	}
	reg->count = 0;
	nb_map_free(reg->by_name);
	reg->by_name = NULL;
	nb_vec_cleanup(&reg->entries);
}

struct skill_entry *skill_entry_borrow_at(const struct skill_registry *reg, size_t index)
{
	struct skill_entry **entry = reg ? nb_vec_at(&reg->entries, index) : NULL;
	return entry ? *entry : NULL;
}

struct skill_entry *skill_borrow(struct skill_registry *reg, const char *name)
{
	if (!reg || !name)
		return NULL;
	return nb_map_get_cstr(reg->by_name, name);
}

int skill_registry_add_copy(struct skill_registry *reg, const struct skill_entry *source)
{
	struct skill_entry *entry NB_CLEANUP(skill_entry_cleanup) = NULL;
	struct skill_entry **slot;
	int rc;

	if (!reg || !source || !source->fm.name[0])
		return NB_ERR_INVAL;
	if (skill_borrow(reg, source->fm.name))
		return NB_ERR_EXISTS;
	if (reg->count == INT_MAX)
		return NB_ERR_RANGE;
	entry = calloc(1, sizeof(*entry));
	if (!entry)
		return NB_ERR_NOMEM;
	entry->logger = source->logger;
	entry->fm = source->fm;
	memcpy(entry->skill_dir, source->skill_dir, sizeof(entry->skill_dir));
	memcpy(entry->skill_md_path, source->skill_md_path, sizeof(entry->skill_md_path));
	entry->enabled = source->enabled;
	entry->explicit_only = source->explicit_only;
	entry->activated = source->activated;
	entry->body_loaded = source->body_loaded;
	if (source->body) {
		entry->body = strdup(source->body);
		if (!entry->body)
			return NB_ERR_NOMEM;
	}
	if (!reg->entries.elem_size) {
		rc = (nb_vec_init(&reg->entries, sizeof(entry)),
		      nb_vec_reserve(&reg->entries, 16) ? 0 : NB_ERR_NOMEM);
		if (rc != 0)
			return rc;
	}
	if (!reg->by_name) {
		reg->by_name = nb_map_new_with_cap(16);
		if (!reg->by_name)
			return NB_ERR_NOMEM;
	}
	slot = nb_vec_push(&reg->entries);
	if (!slot)
		return NB_ERR_NOMEM;
	if (!nb_map_put_cstr(reg->by_name, entry->fm.name, entry, NULL)) {
		nb_vec_pop(&reg->entries);
		return NB_ERR_NOMEM;
	}
	*slot = entry;
	entry = NULL;
	reg->count++;
	return 0;
}

int skill_discover_configured(struct skill_registry *reg, const char *workdir,
			     const char *user_dir)
{
	nb_buf project_skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf canonical_skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf user_skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	int rc = 0;
	int initial;

	if (!reg)
		return NB_ERR_INVAL;
	initial = reg->count;

	if (workdir && *workdir) {
		rc = nb_path_concat(&project_skill_dir_buffer, workdir, ".agents/skills");
		if (rc == NB_OK)
			rc = nb_path_expand(&canonical_skill_dir_buffer,
					    nb_buf_cstr(&project_skill_dir_buffer), NULL);
		if (rc == NB_OK)
			rc = nb_path_canonical_missing(&canonical_skill_dir_buffer,
						       nb_buf_cstr(&canonical_skill_dir_buffer),
						       NULL);
		if (rc != NB_OK)
			return rc;
		rc = skill_discover(reg, nb_buf_cstr(&canonical_skill_dir_buffer));
		if (rc < 0)
			return rc;
	}
	rc = skill_discover(reg, user_dir && *user_dir ? user_dir : "~/.morph/skills");
	if (rc < 0)
		return rc;
	char *default_dir =
		(nb_path_expand(&user_skill_dir_buffer, "~/.morph/skills", NULL) == NB_OK
			 ? strdup(nb_buf_cstr(&user_skill_dir_buffer))
			 : NULL);
	int use_shared = !user_dir || !*user_dir ||
		strcmp(user_dir, "~/.morph/skills") == 0 ||
		(default_dir && strcmp(user_dir, default_dir) == 0);

	free(default_dir);
	if (use_shared) {
		rc = skill_discover(reg, "~/.agents/skills");
		if (rc < 0)
			return rc;
	}
	return reg->count - initial;
}

/* Morph supports a block mapping with a boolean policy. A broken policy
 * must never silently enable automatic invocation. */
static int skill_explicit_only(const char *directory)
{
	nb_buf path NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf yaml NB_CLEANUP(nb_buf_destroy) = {0};
	if (nb_path_concat(&path, directory, "agents/morph.yaml"))
		return 1;

	struct stat info;
	if (lstat(nb_buf_cstr(&path), &info))
		return errno != ENOENT;

	if (!S_ISREG(info.st_mode) ||
	    nb_file_read_all(nb_buf_cstr(&path), &yaml, 65536, NULL) ||
	    memchr(nb_buf_cstr(&yaml), 0, nb_buf_len(&yaml)))
		return 1;

	int policy = 0, declared = 0, seen = 0, restricted = 0;
	if (!nb_buf_append_char(&yaml, '\n'))
		return 1;

	nb_str line;
	while (nb_buf_next_line(&yaml, &line)) {
		size_t comment = nb_str_find_char(line, '#');
		if (comment < line.len)
			line.len = comment;

		nb_str text = nb_str_trim(line);
		if (!text.len)
			continue;

		if (text.ptr == line.ptr) {
			policy = nb_str_eq_cstr(text, "policy:");
			if (policy && declared)
				return 1;

			if (policy)
				declared = 1;

			if (!policy && nb_str_starts_with(text, NB_STR_LIT("policy")))
				return 1;

			continue;
		}

		if (!policy)
			continue;

		size_t key = 0;
		while (key < text.len && text.ptr[key] != ':')
			key++;

		if (seen || key == text.len ||
		    !nb_str_eq_cstr(nb_str_trim(nb_str_from_parts(text.ptr, key)),
				    "allow_implicit_invocation"))
			return 1;

		nb_str value = nb_str_trim(nb_str_from_parts(text.ptr + key + 1,
							     text.len - key - 1));
		seen = 1;
		restricted = !nb_str_eq_cstr(value, "true");
	}

	return restricted || (declared && !seen);
}

int skill_discover(struct skill_registry *reg, const char *dir_path)
{
	nb_buf expanded_skill_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int expanded_skill_dir_status = NB_OK;
	nb_buf skill_subdir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int skill_subdir_status = NB_OK;
	nb_buf skill_manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int skill_manifest_path_status = NB_OK;

	if (!reg || !dir_path)
		return NB_ERR_INVAL;

	char *expanded = ((expanded_skill_dir_status = nb_path_expand(&expanded_skill_dir_buffer,
								      dir_path, NULL)) == NB_OK
				  ? strdup(nb_buf_cstr(&expanded_skill_dir_buffer))
				  : NULL);
	if (!expanded)
		return expanded_skill_dir_status != NB_OK ? expanded_skill_dir_status
							  : NB_ERR_NOMEM;

	struct stat st;
	if (stat(expanded, &st) != 0 || !S_ISDIR(st.st_mode)) {
		free(expanded);
		return 0;
	}

	nb_err directory_error = {0};
	nb_dir *dir NB_CLEANUP(nb_dir_cleanup) = nb_dir_open(expanded, &directory_error);
	if (!dir) {
		int err = directory_error.code;
		free(expanded);
		return err;
	}

	int discovered = 0;
	nb_dir_entry entry;
	const nb_dir_entry *ent = &entry;
	while (nb_dir_next(dir, &entry) != NULL) {
		if (ent->name[0] == '.')
			continue;

		char subdir[SKILL_PATH_MAX];
		if (((skill_subdir_status =
			      nb_path_concat(&skill_subdir_buffer, expanded, ent->name)) != NB_OK
			     ? skill_subdir_status
		     : (skill_subdir_status = nb_str_copy_to(nb_buf_str(&skill_subdir_buffer),
							     subdir, sizeof(subdir))) ==
				     NB_ERR_RANGE
			     ? NB_ERR_NAME_TOO_LONG
			     : skill_subdir_status) != 0)
			continue;

		struct stat sub_st;
		if (stat(subdir, &sub_st) != 0 || !S_ISDIR(sub_st.st_mode))
			continue;

		char skill_md_path[SKILL_PATH_MAX];
		if (((skill_manifest_path_status = nb_path_concat(&skill_manifest_path_buffer,
								  subdir, "SKILL.md")) != NB_OK
			     ? skill_manifest_path_status
		     : (skill_manifest_path_status = nb_str_copy_to(
				nb_buf_str(&skill_manifest_path_buffer), skill_md_path,
				sizeof(skill_md_path))) == NB_ERR_RANGE
			     ? NB_ERR_NAME_TOO_LONG
			     : skill_manifest_path_status) != 0)
			continue;

		if (stat(skill_md_path, &sub_st) != 0) {
			nb_log_write(reg ? reg->logger : NULL, NB_LOG_DEBUG,
				     "skill_discover: no SKILL.md in %s", subdir);
			continue;
		}

		struct skill_frontmatter fm;
		memset(&fm, 0, sizeof(fm));
		int rc = skill_parse_frontmatter(reg ? reg->logger : NULL, skill_md_path, &fm);
		if (rc < 0) {
			nb_log_write(reg ? reg->logger : NULL, NB_LOG_WARN,
				     "skill_discover: failed to parse %s: %d", skill_md_path, rc);
			continue;
		}

		if (fm.description[0] == '\0') {
			nb_log_write(reg ? reg->logger : NULL, NB_LOG_WARN,
				     "skill_discover: skipping %s, missing description",
				     fm.name[0] ? fm.name : ent->name);
			continue;
		}

		if (fm.name[0] == '\0') {
			if (strlen(ent->name) >= sizeof(fm.name) ||
			    nb_utf8_validate(nb_str_from_cstr(ent->name), NULL) ||
			    nb_utf8_count(nb_str_from_cstr(ent->name)) > SKILL_NAME_MAX_CHARS) {
				nb_log_write(reg->logger, NB_LOG_WARN,
					     "skill_discover: skill directory name is too long");
				continue;
			}
			memcpy(fm.name, ent->name, strlen(ent->name) + 1);
			nb_log_write(reg ? reg->logger : NULL, NB_LOG_DEBUG,
				     "skill_discover: using dir name as skill name: %s",
				     ent->name);
		}

		if (skill_borrow(reg, fm.name)) {
			nb_log_write(
				reg ? reg->logger : NULL, NB_LOG_INFO,
				"skill_discover: '%s' already registered, skipping duplicate from "
				"%s",
				fm.name, subdir);
			continue;
		}

		struct skill_entry e = {.logger = reg->logger, .fm = fm, .enabled = 1};
		e.explicit_only = skill_explicit_only(subdir);
		memcpy(e.skill_dir, subdir, strlen(subdir) + 1);
		memcpy(e.skill_md_path, skill_md_path, strlen(skill_md_path) + 1);
		rc = skill_registry_add_copy(reg, &e);
		if (rc != 0) {
			free(expanded);
			return rc;
		}
		discovered++;
		nb_log_write(reg ? reg->logger : NULL, NB_LOG_INFO, "skill_discover: found '%s'",
			     fm.name);
	}

	free(expanded);
	int directory_status = nb_dir_status(dir);
	return directory_status != NB_OK ? directory_status : discovered;
}

static int skill_load(struct skill_entry *skill)
{
	if (!skill)
		return NB_ERR_INVAL;

	if (!skill->enabled)
		return NB_ERR_PERMISSION;

	if (!skill->body_loaded) {
		char *body = NULL;
		struct skill_frontmatter fm_tmp;
		memset(&fm_tmp, 0, sizeof(fm_tmp));
		int rc = skill_parse_file(skill ? skill->logger : NULL, skill->skill_md_path,
					  &fm_tmp, &body);
		if (rc < 0) {
			nb_log_write(skill ? skill->logger : NULL, NB_LOG_ERROR,
				     "skill_activate: failed to read %s: %d", skill->skill_md_path,
				     rc);
			return rc;
		}
		free(skill->body);
		skill->body = body;
		skill->body_loaded = 1;
	}

	return NB_OK;
}

static size_t skill_name_length(nb_str text)
{
	size_t offset = 0;
	while (offset < text.len) {
		size_t start = offset;
		uint32_t cp;
		if (!nb_utf8_decode(text, &offset, &cp, NULL))
			return start;

		enum nb_utf8_class kind = nb_utf8_classify_codepoint(cp);
		if (cp != '-' && cp != '_' && kind != NB_UTF8_CLASS_LETTER &&
		    kind != NB_UTF8_CLASS_UPPER && kind != NB_UTF8_CLASS_LOWER &&
		    kind != NB_UTF8_CLASS_MARK && kind != NB_UTF8_CLASS_NUMBER)
			return start;
	}

	return offset;
}

int skill_mention_name(const char *name)
{
	if (!name || !*name)
		return 0;

	nb_str text = nb_str_from_cstr(name);
	return skill_name_length(text) == text.len;
}

int skill_select_mentions(struct skill_registry *reg, const char *input)
{
	if (!reg)
		return NB_OK;

	for (int i = 0; i < reg->count; i++)
		skill_entry_borrow_at(reg, (size_t)i)->mentioned = 0;

	if (!input)
		return NB_OK;

	const char *limit = input + strlen(input);
	for (const char *p = input; (p = strchr(p, '$')); p++) {
		if (p != input && !strchr(" \t\r\n(", p[-1]))
			continue;

		nb_str tail = nb_str_from_parts(p + 1, (size_t)(limit - p - 1));
		size_t len = skill_name_length(tail);
		if (!len || len >= SKILL_NAME_MAX)
			continue;

		if (len < tail.len) {
			uint32_t cp;
			size_t pos = len;
			if (!nb_utf8_decode(tail, &pos, &cp, NULL) ||
			    (cp < 128 && !strchr(" \r\n\t,.:;!?)]", (int)cp)))
				continue;
		}

		char name[SKILL_NAME_MAX];
		memcpy(name, p + 1, len);
		name[len] = 0;
		struct skill_entry *entry = skill_borrow(reg, name);
		if (!entry || !entry->enabled)
			continue;

		int rc = skill_load(entry);
		if (rc)
			return rc;

		entry->mentioned = 1;
	}

	return NB_OK;
}

int skill_activate(struct skill_entry *skill)
{
	int rc = skill_load(skill);
	if (rc)
		return rc;

	skill->activated = 1;
	nb_log_write(skill ? skill->logger : NULL, NB_LOG_INFO, "skill_activate: activated '%s'",
		     skill->fm.name);
	return 0;
}

void skill_deactivate(struct skill_entry *skill)
{
	if (!skill)
		return;
	free(skill->body);
	skill->body = NULL;
	skill->body_loaded = 0;
	skill->activated = 0;
	nb_log_write(skill ? skill->logger : NULL, NB_LOG_INFO,
		     "skill_deactivate: deactivated '%s'", skill->fm.name);
}

static int skill_entry_compare(const void *left, const void *right)
{
	const struct skill_entry *const *a = left;
	const struct skill_entry *const *b = right;

	return strcmp((*a)->fm.name, (*b)->fm.name);
}

int skill_sorted_entries_borrow(const struct skill_registry *reg,
				const struct skill_entry **entries, size_t capacity)
{
	if (!reg || !entries)
		return NB_ERR_INVAL;
	if ((size_t)reg->count > capacity)
		return NB_ERR_NO_SPACE;
	for (int i = 0; i < reg->count; i++)
		entries[i] = skill_entry_borrow_at(reg, (size_t)i);
	qsort(entries, (size_t)reg->count, sizeof(entries[0]), skill_entry_compare);
	return reg->count;
}

void skill_entry_list_cleanup(const struct skill_entry ***entries)
{
	if (!entries)
		return;
	free(*entries);
	*entries = NULL;
}

int skill_sorted_entries_create(const struct skill_registry *reg,
				const struct skill_entry ***out)
{
	const struct skill_entry **entries NB_CLEANUP(skill_entry_list_cleanup) = NULL;
	int rc;

	if (!reg || !out)
		return NB_ERR_INVAL;
	if (*out)
		return NB_ERR_EXISTS;
	if (!reg->count)
		return 0;
	entries = calloc((size_t)reg->count, sizeof(*entries));
	if (!entries)
		return NB_ERR_NOMEM;
	rc = skill_sorted_entries_borrow(reg, entries, (size_t)reg->count);
	if (rc < 0)
		return rc;
	*out = entries;
	entries = NULL;
	return 0;
}

void skill_deactivate_all(struct skill_registry *reg)
{
	if (!reg)
		return;
	for (int i = 0; i < reg->count; i++)
		skill_deactivate(skill_entry_borrow_at(reg, (size_t)i));
}

int skill_activated_instructions_create(struct skill_registry *reg, char **out)
{
	nb_buf buf NB_CLEANUP(nb_buf_cleanup) = {0};
	int rc;

	if (!out)
		return NB_ERR_INVAL;
	if (*out)
		return NB_ERR_EXISTS;
	if (!reg)
		return 0;
	const struct skill_entry **entries NB_CLEANUP(skill_entry_list_cleanup) = NULL;

	rc = skill_sorted_entries_create(reg, &entries);
	if (rc < 0)
		return rc;
	rc = (nb_buf_init(&buf), nb_buf_reserve(&buf, 8192) ? 0 : NB_ERR_NOMEM);
	if (rc != 0)
		return rc;
	for (int i = 0; i < reg->count; i++) {
		const struct skill_entry *e = entries[i];

		if (!e->enabled || (!e->activated && !e->mentioned) || !e->body || !e->body[0])
			continue;
		rc = (nb_buf_printf(&buf, "<skill name=\"%s\" dir=\"%s\">\n%s\n</skill>\n\n",
				    e->fm.name, e->skill_dir, e->body)
			      ? 0
			      : NB_ERR_NOMEM);
		if (rc != 0) {
			nb_buf_cleanup(&buf);
			return rc;
		}
	}
	if (buf.len) {
		*out = (nb_buf_ok(&buf) ? strdup(nb_buf_cstr(&buf)) : NULL);
		if (!*out)
			rc = NB_ERR_NOMEM;
	}
	nb_buf_cleanup(&buf);
	return rc;
}

int skill_build_catalog(struct skill_registry *reg, char *buf, size_t buf_size)
{
	if (!reg || !buf || buf_size == 0)
		return NB_ERR_INVAL;
	const struct skill_entry **entries NB_CLEANUP(skill_entry_list_cleanup) = NULL;
	int rc = skill_sorted_entries_create(reg, &entries);

	if (rc < 0)
		return rc;

	size_t len = 0;
	int written = 0;

	for (int i = 0; i < reg->count; i++) {
		const struct skill_entry *e = entries[i];
		if (!e->enabled || e->explicit_only)
			continue;

		int n = snprintf(buf + len, buf_size - len, "- %s: %s\n",
				 e->fm.name, e->fm.description);
		if (n < 0 || (size_t)n >= buf_size - len)
			return NB_ERR_NO_SPACE;
		len += (size_t)n;
		written++;
	}

	if (written == 0)
		buf[0] = '\0';

	return written;
}
