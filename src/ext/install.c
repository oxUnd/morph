#include <nb/process.h>
#include <nb/utf8.h>
#include "install.h"
#include "ext.h"
#include "manifest.h"
#include <nb/file.h>
#include "errors.h"
#include <nb/log.h>
#include <nb/str.h>
#include <nb/cleanup.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int valid_subdir(const char *s)
{
	if (!s || !s[0])
		return 1;
	if (s[0] == '/')
		return 0;
	const char *p = s;
	while (*p) {
		const char *slash = strchr(p, '/');
		size_t len = slash ? (size_t)(slash - p) : strlen(p);
		if (len == 0)
			return 0;
		if ((len == 1 && p[0] == '.') ||
		    (len == 2 && p[0] == '.' && p[1] == '.'))
			return 0;
		for (size_t i = 0; i < len; i++) {
			char ch = p[i];
			if (!nb_str_is_alnum(nb_str_from_parts(&(ch), 1), "-_.+"))
				return 0;
		}
		if (!slash)
			break;
		p = slash + 1;
	}
	return 1;
}

static int copy_part(char *dst, size_t dst_size,
		     const char *start, size_t len)
{
	if (!dst || dst_size == 0 || !start)
		return NB_ERR_INVAL;
	if (len + 1 > dst_size)
		return NB_ERR_NAME_TOO_LONG;
	memcpy(dst, start, len);
	dst[len] = '\0';
	return 0;
}

int ext_source_parse(const char *source, struct ext_source *out)
{
	const char *prefix = "github:";
	const char *https_prefix = "https://github.com/";
	size_t prefix_len = strlen(prefix);
	size_t https_prefix_len = strlen(https_prefix);

	if (!source || !out)
		return NB_ERR_INVAL;
	memset(out, 0, sizeof(*out));

	if (strncmp(source, https_prefix, https_prefix_len) == 0) {
		const char *spec = source + https_prefix_len;
		const char *owner_end = strchr(spec, '/');
		if (!owner_end)
			return NB_ERR_INVAL;
		const char *repo_start = owner_end + 1;
		const char *repo_end = strchr(repo_start, '/');
		if (!repo_end)
			return NB_ERR_INVAL;
		if (strncmp(repo_end, "/tree/", 6) != 0)
			return NB_ERR_INVAL;
		const char *ref_start = repo_end + 6;
		const char *ref_end = strchr(ref_start, '/');
		if (!ref_end)
			return NB_ERR_INVAL;

		int rc = copy_part(out->owner, sizeof(out->owner),
				   spec, (size_t)(owner_end - spec));
		if (rc < 0)
			return rc;
		rc = copy_part(out->repo, sizeof(out->repo),
			       repo_start, (size_t)(repo_end - repo_start));
		if (rc < 0)
			return rc;
		rc = copy_part(out->ref, sizeof(out->ref),
			       ref_start, (size_t)(ref_end - ref_start));
		if (rc < 0)
			return rc;
		rc = copy_part(out->subdir, sizeof(out->subdir),
			       ref_end + 1, strlen(ref_end + 1));
		if (rc < 0)
			return rc;
		if (!nb_str_is_alnum(nb_str_from_cstr(out->owner), "-_") ||
		    !nb_str_is_alnum(nb_str_from_cstr(out->repo), "-_.") ||
		    !nb_str_is_alnum(nb_str_from_cstr(out->ref), "-_./+") ||
		    !valid_subdir(out->subdir))
			return NB_ERR_INVAL;
		return 0;
	}

	if (strncmp(source, prefix, prefix_len) != 0)
		return NB_ERR_INVAL;

	const char *spec = source + prefix_len;
	const char *sub = strstr(spec, "//");
	size_t main_len = sub ? (size_t)(sub - spec) : strlen(spec);
	if (sub) {
		int rc = copy_part(out->subdir, sizeof(out->subdir),
				   sub + 2, strlen(sub + 2));
		if (rc < 0)
			return rc;
		if (!valid_subdir(out->subdir))
			return NB_ERR_INVAL;
	}

	const char *slash = memchr(spec, '/', main_len);
	if (!slash)
		return NB_ERR_INVAL;
	const char *at = memchr(slash + 1, '@',
				main_len - (size_t)(slash + 1 - spec));
	const char *repo_end = at ? at : spec + main_len;
	if (slash == spec || repo_end == slash + 1)
		return NB_ERR_INVAL;

	int rc = copy_part(out->owner, sizeof(out->owner),
			   spec, (size_t)(slash - spec));
	if (rc < 0)
		return rc;
	rc = copy_part(out->repo, sizeof(out->repo),
		       slash + 1, (size_t)(repo_end - slash - 1));
	if (rc < 0)
		return rc;
	if (at) {
		if (at + 1 == spec + main_len)
			return NB_ERR_INVAL;
		rc = copy_part(out->ref, sizeof(out->ref),
			       at + 1, (size_t)(spec + main_len - at - 1));
		if (rc < 0)
			return rc;
	} else {
		(void)nb_str_copy_to(
			nb_str_from_parts("HEAD",
					  nb_utf8_clamp_bytes("HEAD", sizeof(out->ref) - 1)),
			out->ref, (sizeof(out->ref) - 1) + 1);
	}

	if (!nb_str_is_alnum(nb_str_from_cstr(out->owner), "-_") ||
	    !nb_str_is_alnum(nb_str_from_cstr(out->repo), "-_.") ||
	    !nb_str_is_alnum(nb_str_from_cstr(out->ref), "-_./+"))
		return NB_ERR_INVAL;

	return 0;
}

static int run_cmd(char *const argv[], const char *cwd,
		   const struct ext_install_options *opts)
{
	int captured = opts && opts->output;
	nb_process_options options = {
		.argv = (const char *const *)argv,
		.cwd = cwd,
		.search_path = true,
		.close_fds = true,
		.new_group = captured,
		.stdin_mode = captured ? NB_PROCESS_NULL : NB_PROCESS_INHERIT,
		.stdout_mode = captured ? NB_PROCESS_PIPE : NB_PROCESS_INHERIT,
		.stderr_mode = captured ? NB_PROCESS_PIPE : NB_PROCESS_INHERIT,
		.merge_stderr = captured,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (rc != NB_OK)
		return rc;

	if (captured) {
		nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
		size_t length;

		do {
			nb_buf_clear(&output);
			rc = nb_process_read(child, false, &output, BUFSIZ, -1, &length, NULL);
			if (rc != NB_OK)
				return rc;

			if (length) {
				rc = opts->output(output.ptr, output.len, opts->user_data);
				if (rc < 0)
					return rc;
			}
		} while (length);
	}

	int code = 0;
	rc = nb_process_wait(child, -1, &code, NULL, NULL);
	return rc != NB_OK ? rc : code == 0 ? NB_OK : MORPH_ERR_PROCESSING;
}

static int run_cmd_capture(char *const argv[], const char *cwd,
			   char *dst, size_t dst_size,
			   const struct ext_install_options *opts)
{
	if (!dst || dst_size == 0)
		return NB_ERR_INVAL;
	dst[0] = '\0';
	nb_process_options options = {
		.argv = (const char *const *)argv,
		.cwd = cwd,
		.search_path = true,
		.close_fds = true,
		.new_group = true,
		.stdin_mode = NB_PROCESS_NULL,
		.stderr_mode = opts && opts->output ? NB_PROCESS_PIPE : NB_PROCESS_INHERIT,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (rc != NB_OK)
		return rc;
	nb_buf output NB_CLEANUP(nb_buf_cleanup) = {0};
	nb_buf errors NB_CLEANUP(nb_buf_cleanup) = {0};
	bool truncated = false;
	nb_process_exchange_options exchange = {.max_output = BUFSIZ,
						 .stdout_truncated = &truncated};
	int code = 0;
	rc = nb_process_exchange(child, "", 0, &exchange, &output, &errors, &code, NULL);
	if (opts && opts->output && errors.len) {
		int output_rc = opts->output(errors.ptr, errors.len, opts->user_data);

		if (output_rc < 0)
			return output_rc;
	}

	if (rc != NB_OK)
		return rc;
	if (code != 0)
		return MORPH_ERR_PROCESSING;
	nb_str trimmed = nb_str_rtrim(nb_buf_str(&output));
	if (truncated || trimmed.len >= dst_size)
		return NB_ERR_TOO_BIG;

	memcpy(dst, trimmed.ptr, trimmed.len);
	dst[trimmed.len] = '\0';
	return NB_OK;
}

static int git_fetch_source(const struct ext_source *src, const char *repo_dir,
			    const char *base_url, char *resolved_ref,
			    size_t resolved_ref_size, const struct ext_install_options *opts)
{
	char url[PATH_MAX];
	const char *base = base_url && base_url[0] ?
		base_url : "https://github.com";
	int n = snprintf(url, sizeof(url), "%s/%s/%s.git",
			 base, src->owner, src->repo);
	if (n < 0 || (size_t)n >= sizeof(url))
		return NB_ERR_NAME_TOO_LONG;

	char *init_argv[] = {"git", "init", (char *)repo_dir, NULL};
	int rc = run_cmd(init_argv, NULL, opts);
	if (rc < 0)
		return rc;
	char *remote_argv[] = {
		"git", "-C", (char *)repo_dir, "remote", "add",
		"origin", url, NULL
	};
	rc = run_cmd(remote_argv, NULL, opts);
	if (rc < 0)
		return rc;
	char *fetch_argv[] = {
		"git", "-C", (char *)repo_dir, "fetch", "--depth", "1",
		"origin", (char *)src->ref, NULL
	};
	rc = run_cmd(fetch_argv, NULL, opts);
	if (rc < 0)
		return rc;
	char *checkout_argv[] = {
		"git", "-C", (char *)repo_dir, "checkout", "--detach",
		"FETCH_HEAD", NULL
	};
	rc = run_cmd(checkout_argv, NULL, opts);
	if (rc < 0)
		return rc;
	char *rev_argv[] = {
		"git", "-C", (char *)repo_dir, "rev-parse", "HEAD", NULL
	};
	return run_cmd_capture(rev_argv, NULL, resolved_ref,
			       resolved_ref_size, opts);
}

static int find_manifest_path(const char *dir, char *dst, size_t dst_size)
{
	nb_buf manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int manifest_path_status = NB_OK;
	nb_buf fallback_manifest_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int fallback_manifest_path_status = NB_OK;

	int rc = ((manifest_path_status =
			   nb_path_concat(&manifest_path_buffer, dir, "manifest.toml")) != NB_OK
			  ? manifest_path_status
		  : (manifest_path_status = nb_str_copy_to(nb_buf_str(&manifest_path_buffer), dst,
							   dst_size)) == NB_ERR_RANGE
			  ? NB_ERR_NAME_TOO_LONG
			  : manifest_path_status);
	if (rc < 0)
		return rc;
	if (nb_file_exists(dst))
		return 0;
	rc = ((fallback_manifest_path_status = nb_path_concat(&fallback_manifest_path_buffer, dir,
							      "morph-ext.toml")) != NB_OK
		      ? fallback_manifest_path_status
	      : (fallback_manifest_path_status = nb_str_copy_to(
			 nb_buf_str(&fallback_manifest_path_buffer), dst, dst_size)) == NB_ERR_RANGE
		      ? NB_ERR_NAME_TOO_LONG
		      : fallback_manifest_path_status);
	if (rc < 0)
		return rc;
	if (nb_file_exists(dst))
		return 0;
	return NB_ERR_NOT_FOUND;
}

static int prompt_confirm(const struct ext_install_options *opts,
			  const struct ext_manifest *m)
{
	FILE *in = opts && opts->in ? opts->in : stdin;
	FILE *out = opts && opts->out ? opts->out : stdout;
	nb_buf summary NB_CLEANUP(nb_buf_destroy) = {0};
	char answer[16];
	int rc = manifest_install_summary(m, &summary);

	if (rc != NB_OK)
		return rc;

	if (opts && opts->output) {
		rc = opts->output(summary.ptr, summary.len, opts->user_data);
		if (rc < 0)
			return rc;
	} else if (fwrite(summary.ptr, 1, summary.len, out) != summary.len || fflush(out)) {
		return NB_ERR_IO;
	}

	if (opts && opts->yes)
		return 1;

	if (opts && opts->confirm)
		return opts->confirm(m, opts->user_data);

	if (fprintf(out, "Install and trust this extension? [y/N] ") < 0 || fflush(out))
		return NB_ERR_IO;
	if (!fgets(answer, sizeof(answer), in))
		return 0;
	return answer[0] == 'y' || answer[0] == 'Y';
}

static int run_build_command(const char *package_dir, const char *command,
			     const struct ext_install_options *opts)
{
	char *argv[] = {"/bin/sh", "-c", (char *)command, NULL};
	return run_cmd(argv, package_dir, opts);
}

static nb_status ext_package_copy_filter(const char *source, const char *destination,
					 const nb_file_copy_entry *entry, bool *include,
					 void *context, nb_err *err)
{
	(void)destination;
	(void)context;
	(void)err;
	*include = !(entry->depth > 0 && !strcmp(nb_path_basename(source), ".git")) &&
		   (entry->info.is_regular || entry->info.is_dir || entry->info.is_symlink);
	return NB_OK;
}

static int validate_ext_name(const char *name)
{
	return nb_str_is_alnum(nb_str_from_cstr(name), "-_.");
}

static int ext_install_package(struct nb_log *logger, const struct ext_source *src,
			       const char *directory, const struct ext_install_options *opts,
			       struct ext_install_result *result)
{
	nb_buf repository_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int repository_dir_status = NB_OK;
	nb_buf package_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int package_dir_status = NB_OK;
	nb_buf entry_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int entry_path_status = NB_OK;
	nb_buf install_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	nb_buf target_dir_buffer NB_CLEANUP(nb_buf_destroy) = {0};
	int target_dir_status = NB_OK;

	char repo_dir[PATH_MAX];
	char package_dir[PATH_MAX];
	char manifest_path[PATH_MAX];
	char entry_path[PATH_MAX];
	char target_dir[PATH_MAX];
	char target_tmp[PATH_MAX];
	char resolved_ref[64] = {0};
	struct ext_manifest m NB_CLEANUP(ext_manifest_cleanup) = {0};
	int rc = 0;
	const char *install_dir = opts && opts->install_dir ?
		opts->install_dir : "~/.morph/exts";

	rc = ((repository_dir_status = nb_path_concat(&repository_dir_buffer, directory, "repo")) !=
			      NB_OK
		      ? repository_dir_status
	      : (repository_dir_status = nb_str_copy_to(nb_buf_str(&repository_dir_buffer),
							repo_dir, sizeof(repo_dir))) == NB_ERR_RANGE
		      ? NB_ERR_NAME_TOO_LONG
		      : repository_dir_status);
	if (rc < 0)
		return rc;
	rc = git_fetch_source(src, repo_dir, opts ? opts->github_base_url : NULL,
			      resolved_ref, sizeof(resolved_ref), opts);
	if (rc < 0)
		return rc;

	if (src->subdir[0])
		rc = ((package_dir_status =
			       nb_path_concat(&package_dir_buffer, repo_dir, src->subdir)) != NB_OK
			      ? package_dir_status
		      : (package_dir_status = nb_str_copy_to(nb_buf_str(&package_dir_buffer),
							     package_dir, sizeof(package_dir))) ==
				      NB_ERR_RANGE
			      ? NB_ERR_NAME_TOO_LONG
			      : package_dir_status);
	else
		rc = copy_part(package_dir, sizeof(package_dir),
			       repo_dir, strlen(repo_dir));
	if (rc < 0)
		return rc;

	rc = find_manifest_path(package_dir, manifest_path,
				sizeof(manifest_path));
	if (rc < 0)
		return rc;
	rc = manifest_parse_file(logger, manifest_path, &m);
	if (rc < 0)
		return rc;
	if (!m.name[0] || !m.entry[0] || !validate_ext_name(m.name) ||
	    !valid_subdir(m.entry)) {
		rc = NB_ERR_INVAL;
		return rc;
	}

	int confirmed = prompt_confirm(opts, &m);

	if (confirmed <= 0)
		return confirmed < 0 ? confirmed : NB_ERR_CANCELLED;

	if (m.build_command[0]) {
		rc = run_build_command(package_dir, m.build_command, opts);
		if (rc < 0)
			return rc;
	}

	rc = ((entry_path_status = nb_path_concat(&entry_path_buffer, package_dir, m.entry)) !=
			      NB_OK
		      ? entry_path_status
	      : (entry_path_status = nb_str_copy_to(nb_buf_str(&entry_path_buffer), entry_path,
						    sizeof(entry_path))) == NB_ERR_RANGE
		      ? NB_ERR_NAME_TOO_LONG
		      : entry_path_status);
	if (rc < 0)
		return rc;
	if (!nb_file_exists(entry_path)) {
		rc = NB_ERR_NOT_FOUND;
		return rc;
	}

	char *expanded_install NB_CLEANUP(nb_charp_cleanup) =
		(nb_path_expand(&install_dir_buffer, install_dir, NULL) == NB_OK
			 ? strdup(nb_buf_cstr(&install_dir_buffer))
			 : NULL);
	if (!expanded_install) {
		rc = NB_ERR_NOMEM;
		return rc;
	}
	rc = nb_file_mkdir(expanded_install, true, NULL);
	if (rc == 0)
		rc = ((target_dir_status = nb_path_concat(&target_dir_buffer, expanded_install,
							  m.name)) != NB_OK
			      ? target_dir_status
		      : (target_dir_status = nb_str_copy_to(nb_buf_str(&target_dir_buffer),
							    target_dir, sizeof(target_dir))) ==
				      NB_ERR_RANGE
			      ? NB_ERR_NAME_TOO_LONG
			      : target_dir_status);
	nb_charp_cleanup(&expanded_install);
	if (rc < 0)
		return rc;
	if (nb_file_exists(target_dir)) {
		rc = NB_ERR_EXISTS;
		return rc;
	}
	int n = snprintf(target_tmp, sizeof(target_tmp), "%s.tmp.%ld",
			 target_dir, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(target_tmp)) {
		rc = NB_ERR_NAME_TOO_LONG;
		return rc;
	}
	(void)nb_file_remove_all(target_tmp, 0, NULL);
	rc = nb_file_copy(package_dir, target_tmp,
			  &(nb_file_copy_options){.recursive = true,
						  .preserve_mode = true,
						  .copy_symlinks = true,
						  .overwrite = true,
						  .filter = ext_package_copy_filter},
			  NULL);
	if (rc < 0)
		return rc;
	if (rename(target_tmp, target_dir) != 0) {
		rc = nb_status_from_errno(errno, NULL);
		(void)nb_file_remove_all(target_tmp, 0, NULL);
		return rc;
	}

	if (result) {
		(void)nb_str_copy_to(
			nb_str_from_parts(m.name,
					  nb_utf8_clamp_bytes(m.name, sizeof(result->name) - 1)),
			result->name, (sizeof(result->name) - 1) + 1);
		(void)nb_str_copy_to(
			nb_str_from_parts(
				target_dir,
				nb_utf8_clamp_bytes(target_dir, sizeof(result->path) - 1)),
			result->path, (sizeof(result->path) - 1) + 1);
		(void)nb_str_copy_to(
			nb_str_from_parts(resolved_ref,
					  nb_utf8_clamp_bytes(resolved_ref,
							      sizeof(result->resolved_ref) - 1)),
			result->resolved_ref, (sizeof(result->resolved_ref) - 1) + 1);
	}

	return rc;
}

int ext_install_source(struct nb_log *logger, const char *source,
		       const struct ext_install_options *opts, struct ext_install_result *result)
{
	nb_buf temporary_path_buffer NB_CLEANUP(nb_buf_destroy) = {0};

	struct ext_source src;
	char temporary[PATH_MAX];
	const char *tmp_base = getenv("TMPDIR");
	int rc;

	if (!source)
		return NB_ERR_INVAL;
	if (result)
		memset(result, 0, sizeof(*result));
	rc = ext_source_parse(source, &src);
	if (rc < 0)
		return rc;
	if (!tmp_base || !tmp_base[0])
		tmp_base = "/tmp";
	rc = nb_file_temp_dir(&temporary_path_buffer, tmp_base, "morph-ext-", NULL);
	if (rc == NB_OK)
		rc = nb_str_copy_to(nb_buf_str(&temporary_path_buffer), temporary,
				    sizeof(temporary));
	if (rc != NB_OK) {
		if (!nb_buf_empty(&temporary_path_buffer))
			(void)nb_file_remove_all(nb_buf_cstr(&temporary_path_buffer), 0, NULL);
		return rc == NB_ERR_RANGE ? NB_ERR_NAME_TOO_LONG : rc;
	}

	rc = ext_install_package(logger, &src, temporary, opts, result);
	(void)nb_file_remove_all(temporary, 0, NULL);
	if (rc < 0)
		nb_log_write(logger, NB_LOG_ERROR, "ext install failed for %s: %s", source,
			     nb_err_str(morph_error_descriptions(), MORPH_ERROR_COUNT, rc));
	return rc;
}
