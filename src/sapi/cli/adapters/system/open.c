#include "sapi/cli/adapters/system/open.h"

#include "errors.h"
#include <nb/cleanup.h>
#include <nb/process.h>

#define CLI_OPEN_WAIT_MS 1500
#define CLI_OPEN_POLL_MS 50

static int cli_open_await(nb_process *child, const struct nb_cancel *cancel)
{
	bool exited = false;
	int code = 0;
	int remaining = CLI_OPEN_WAIT_MS;
	int rc = NB_OK;
	while (remaining > 0) {
		int slice = remaining < CLI_OPEN_POLL_MS ? remaining : CLI_OPEN_POLL_MS;
		rc = nb_process_wait(child, slice, &code, &exited, NULL);
		if (rc != NB_ERR_TIMEOUT)
			break;

		if (cancel && nb_cancel_requested(cancel))
			return NB_ERR_CANCELLED;

		remaining -= slice;
	}

	if (rc)
		return rc;

	return exited && code == 0 ? NB_OK : MORPH_ERR_PROCESSING;
}

int cli_system_open_path(const char *path, const struct nb_cancel *cancel)
{
	if (!path || !*path)
		return NB_ERR_INVAL;

#if defined(__APPLE__)
	const char *const argv[] = {"open", path, NULL};
#elif defined(__CYGWIN__)
	const char *const argv[] = {"cygstart", path, NULL};
#elif defined(_WIN32)
	const char *const argv[] = {"cmd.exe", "/c", "start", "", path, NULL};
#else
	const char *const argv[] = {"xdg-open", path, NULL};
#endif
	const nb_process_options options = {
		.argv = argv,
		.search_path = true,
		.close_fds = true,
		.new_session = true,
		.stdin_mode = NB_PROCESS_NULL,
		.stdout_mode = NB_PROCESS_NULL,
		.stderr_mode = NB_PROCESS_NULL,
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = NULL;
	int rc = nb_process_spawn(&options, &child, NULL);
	if (rc)
		return rc;

	return cli_open_await(child, cancel);
}
