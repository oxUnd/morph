#include <gtest/gtest.h>
#include <nb/err.h>
#include <nb/process.h>
#include <nb/file.h>
extern "C" {
#include "sandbox/sandbox.h"
#include "sandbox/permission.h"
#include <nb/cleanup.h>
#include "agent/tool_context.h"
#include "agent/tools/path_policy.h"
#include "agent/tool.h"
#include "agent/tools/exec_tool.h"
#include "agent/tools/request_permissions.h"
#include "mcp/mcp_internal.h"
#include "cJSON.h"
#include "agent/tools/dynamic_tools.h"
#include "config/config.h"
}
#include <cerrno>
#include <filesystem>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits.h>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/stat.h>
#if defined(__APPLE__)
#include <IOSurface/IOSurface.h>
#include <CoreFoundation/CoreFoundation.h>
#endif
#if defined(__linux__)
#include <sys/mman.h>
#include <sys/syscall.h>
#endif
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

/*
 * Run a callable in a forked child so we don't pollute the test
 * process's environment / rlimits / sandbox state. Returns the
 * child exit code (or 128+signal if killed).
 */
template <typename Fn>
static int run_in_child(Fn fn)
{
	pid_t pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		int rc = fn();
		_exit(rc & 0xff);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	if (WIFEXITED(status))
		return WEXITSTATUS(status);
	if (WIFSIGNALED(status))
		return 128 + WTERMSIG(status);
	return -1;
}

/* ------------------------------------------------------------------
 * sandbox_apply_env
 * ------------------------------------------------------------------ */

TEST(SandboxEnvTest, FiltersOutNonAllowedVars)
{
	int rc = run_in_child([]() {
		setenv("MORPH_TEST_SECRET", "topsecret", 1);
		setenv("MORPH_TEST_KEEP", "ok", 1);

		const char *allow[] = {"MORPH_TEST_KEEP"};
		int rv = sandbox_apply_env(NULL, allow, 1, 0);
		if (rv != 0)
			return 10;

		if (getenv("MORPH_TEST_SECRET") != NULL)
			return 20;
		const char *kept = getenv("MORPH_TEST_KEEP");
		if (!kept || strcmp(kept, "ok") != 0)
			return 21;
		/* Essential vars must survive */
		if (getenv("PATH") == NULL)
			return 22;
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

TEST(SandboxEnvTest, EnvPermBypassesFilter)
{
	int rc = run_in_child([]() {
		setenv("MORPH_TEST_BYPASS", "v", 1);
		int rv = sandbox_apply_env(NULL, NULL, 0, EXT_PERM_ENV);
		if (rv != 0)
			return 10;
		if (getenv("MORPH_TEST_BYPASS") == NULL)
			return 11;
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

TEST(SandboxEnvTest, KeepsLcLocaleFamily)
{
	int rc = run_in_child([]() {
		setenv("LC_FOOBAR", "x", 1);
		setenv("RANDOM_VAR_XYZ", "x", 1);
		int rv = sandbox_apply_env(NULL, NULL, 0, 0);
		if (rv != 0)
			return 10;
		if (getenv("LC_FOOBAR") == NULL)
			return 11;
		if (getenv("RANDOM_VAR_XYZ") != NULL)
			return 12;
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

/* ------------------------------------------------------------------
 * sandbox_apply_rlimits
 * ------------------------------------------------------------------ */

TEST(SandboxRlimitTest, FsizeBlocksLargeWrites)
{
	int rc = run_in_child([]() {
		/* Ignore SIGXFSZ so the child returns the write() error
		 * instead of being killed. */
		signal(SIGXFSZ, SIG_IGN);

		int rv = sandbox_apply_rlimits(NULL, 0, 0, 0, 1, 0, 0);
		if (rv != 0)
			return 10;

		char tmpl[] = "/tmp/morph_sb_fsize_XXXXXX";
		int fd = mkstemp(tmpl);
		if (fd < 0)
			return 11;
		unlink(tmpl);

		/* 1 MB write should succeed. */
		std::string buf(1024 * 1024, 'a');
		ssize_t w = write(fd, buf.data(), buf.size());
		if (w != (ssize_t)buf.size()) {
			close(fd);
			return 12;
		}

		/* Next byte beyond 1 MB must fail (EFBIG). */
		errno = 0;
		w = write(fd, "x", 1);
		int err = errno;
		close(fd);
		if (w >= 0)
			return 13;
		if (err != EFBIG)
			return 14;
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

TEST(SandboxRlimitTest, CoreDumpDisabled)
{
	int rc = run_in_child([]() {
		int rv = sandbox_apply_rlimits(NULL, 0, 0, 0, 0, 0, 0);
		if (rv != 0)
			return 10;
		struct rlimit rl;
		if (getrlimit(RLIMIT_CORE, &rl) != 0)
			return 11;
		if (rl.rlim_cur != 0)
			return 12;
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

TEST(SandboxRlimitTest, NofileDefaultsTo1024)
{
	int rc = run_in_child([]() {
		int rv = sandbox_apply_rlimits(NULL, 0, 0, 0, 0, 0, 0);
		if (rv != 0)
			return 10;
		struct rlimit rl;
		if (getrlimit(RLIMIT_NOFILE, &rl) != 0)
			return 11;
		if (rl.rlim_cur != 1024)
			return 12;
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

TEST(SandboxRlimitTest, NofileCustomLimit)
{
	int rc = run_in_child([]() {
		int rv = sandbox_apply_rlimits(NULL, 0, 0, 0, 0, 0, 4096);
		if (rv != 0)
			return 10;
		struct rlimit rl;
		if (getrlimit(RLIMIT_NOFILE, &rl) != 0)
			return 11;
		if (rl.rlim_cur != 4096)
			return 12;
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

TEST(SandboxFdTest, ClosesDescriptorsAboveStandardStreams)
{
	int fds[2];
	ASSERT_EQ(pipe(fds), 0);
	const char *argv[] = {"/usr/bin/true", nullptr};
	nb_process_options options{};
	options.argv = argv;
	options.close_fds = true;
	options.stdin_mode = NB_PROCESS_NULL;
	options.stdout_mode = NB_PROCESS_NULL;
	options.stderr_mode = NB_PROCESS_NULL;
	options.prepare_ctx = fds;
	options.prepare = +[](void *opaque) -> nb_status {
		const int *borrowed = static_cast<const int *>(opaque);
		for (int i = 0; i < 2; i++) {
			errno = 0;
			if (fcntl(borrowed[i], F_GETFD) != -1 || errno != EBADF)
				return NB_ERR_STATE;
		}
		return NB_OK;
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = nullptr;
	int rc = nb_process_spawn(&options, &child, nullptr);
	close(fds[0]);
	close(fds[1]);
	ASSERT_EQ(rc, NB_OK);
	int code = -1;
	ASSERT_EQ(nb_process_wait(child, -1, &code, nullptr, nullptr), NB_OK);
	EXPECT_EQ(code, 0);
}

TEST(SandboxSessionTest, StartsNewTerminalSession)
{
	pid_t parent_session = getsid(0);
	const char *argv[] = {"/usr/bin/true", nullptr};
	nb_process_options options{};
	options.argv = argv;
	options.new_session = true;
	options.stdin_mode = NB_PROCESS_NULL;
	options.stdout_mode = NB_PROCESS_NULL;
	options.stderr_mode = NB_PROCESS_NULL;
	options.prepare_ctx = &parent_session;
	options.prepare = +[](void *opaque) -> nb_status {
		pid_t previous = *static_cast<const pid_t *>(opaque);
		return getsid(0) == getpid() && getsid(0) != previous ? NB_OK : NB_ERR_STATE;
	};
	nb_process *child NB_CLEANUP(nb_process_cleanup) = nullptr;
	ASSERT_EQ(nb_process_spawn(&options, &child, nullptr), NB_OK);
	int code = -1;
	ASSERT_EQ(nb_process_wait(child, -1, &code, nullptr, nullptr), NB_OK);
	EXPECT_EQ(code, 0);
}

/* ------------------------------------------------------------------
 * sandbox_enter (end-to-end)
 *
 * On macOS the SBPL profile (deny default) is applied. Without
 * EXT_PERM_FILESYS, file writes outside allowed_paths must fail.
 * On Linux, seccomp+landlock should achieve the same. Isolation
 * initialization now fails closed rather than degrading silently.
 * ------------------------------------------------------------------ */

#if defined(__APPLE__)
TEST(SandboxEnterTest, MacOSDevelopmentRuntimeAllowsSurfaceAndHostProcessProbe)
{
	auto check_surface = []() {
		int dimension = 16;
		int bytes = 4;
		CFNumberRef size = CFNumberCreate(NULL, kCFNumberIntType, &dimension);
		CFNumberRef pixel = CFNumberCreate(NULL, kCFNumberIntType, &bytes);
		if (!size || !pixel)
			return 12;
		const void *keys[] = {kIOSurfaceWidth, kIOSurfaceHeight,
			kIOSurfaceBytesPerElement};
		const void *values[] = {size, size, pixel};
		CFDictionaryRef properties = CFDictionaryCreate(NULL, keys, values, 3,
			&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		CFRelease(size);
		CFRelease(pixel);
		if (!properties)
			return 13;
		IOSurfaceRef surface = IOSurfaceCreate(properties);
		CFRelease(properties);
		if (!surface)
			return 14;
		IOReturn locked = IOSurfaceLock(surface, 0, NULL);
		if (locked == kIOReturnSuccess)
			IOSurfaceUnlock(surface, 0, NULL);
		CFRelease(surface);
		return locked == kIOReturnSuccess ? 0 : 15;
	};
	/* Re-exec: IOKit connections and Objective-C state cannot cross fork. */
	::testing::FLAGS_gtest_death_test_style = "threadsafe";
	EXPECT_EXIT({
	int rc = [&]() {
		pid_t parent = getppid();
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.development_runtime = 1;
		cfg.allow_temp = 1;
		setenv("MORPH_TEST_DEVELOPMENT_ENV", "retained", 1);
		if (sandbox_enter(&cfg) != 0)
			return 10;
		const char *env = getenv("MORPH_TEST_DEVELOPMENT_ENV");
		if (!env || strcmp(env, "retained") != 0)
			return 16;
		/* Signal zero checks permission without delivering a signal. */
		if (kill(parent, 0) != 0)
			return 11;
		return check_surface();
	}();
	_exit(rc);
	}, ::testing::ExitedWithCode(0), "");
}

TEST(SandboxEnterTest, MacOSMetadataAccessDoesNotGrantFileContents)
{
	char tmpl[] = "/tmp/morph_sb_read_deny_XXXXXX";
	int fd = mkstemp(tmpl);

	ASSERT_GE(fd, 0);
	ASSERT_EQ(write(fd, "secret", 6), 6);
	close(fd);
	int rc = run_in_child([&]() {
		char *read_paths[] = { (char *)"/dev" };
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_paths = read_paths;
		cfg.read_paths_count = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int read_fd = open(tmpl, O_RDONLY);
		if (read_fd >= 0) {
			close(read_fd);
			return 11;
		}
		return 0;
	});

	EXPECT_EQ(rc, 0);
	unlink(tmpl);
}

TEST(SandboxEnterTest, MacOSDeniesUnauthorizedWrite)
{
	int rc = run_in_child([]() {
		/* Pre-create the target so we just need write access. */
		char tmpl[] = "/tmp/morph_sb_deny_XXXXXX";
		int fd = mkstemp(tmpl);
		if (fd < 0)
			return 10;
		close(fd);

		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		cfg.permissions = 0; /* No FILESYS perm => writes denied */

		if (sandbox_enter(&cfg) != 0) {
			unlink(tmpl);
			return 11;
		}

		fd = open(tmpl, O_WRONLY);
		if (fd >= 0) {
			close(fd);
			unlink(tmpl);
			return 12;
		}
		unlink(tmpl);
		return 0;
	});
	EXPECT_EQ(rc, 0);
}

TEST(SandboxEnterTest, MacOSAllowsOptInProcessTempReadWriteCreateAndChmod)
{
	char temp_dir[PATH_MAX];
	char temp_path[PATH_MAX];
	size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, temp_dir,
				 sizeof(temp_dir));

	ASSERT_GT(length, 0U);
	ASSERT_LE(length, sizeof(temp_dir));
	ASSERT_GT(snprintf(temp_path, sizeof(temp_path),
			   "%smorph_sb_temp_XXXXXX", temp_dir), 0);
	int fd = mkstemp(temp_path);
	ASSERT_GE(fd, 0);
	ASSERT_EQ(write(fd, "before", 6), 6);
	close(fd);

	int rc = run_in_child([&]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		char created_path[PATH_MAX];
		cfg.allow_temp = 1;
		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;

		if (sandbox_enter(&cfg) != 0)
			return 10;
		int temp_fd = open(temp_path, O_RDWR);
		if (temp_fd < 0)
			return 11;
		char value[7] = {};
		if (read(temp_fd, value, 6) != 6 || strcmp(value, "before") != 0) {
			close(temp_fd);
			return 12;
		}
		if (lseek(temp_fd, 0, SEEK_SET) < 0 ||
		    write(temp_fd, "after!", 6) != 6) {
			close(temp_fd);
			return 13;
		}
		close(temp_fd);
		if (chmod(temp_path, 0640) != 0)
			return 14;
		if (snprintf(created_path, sizeof(created_path), "%s.created",
			     temp_path) <= 0)
			return 15;
		temp_fd = open(created_path, O_CREAT | O_WRONLY, 0600);
		if (temp_fd < 0)
			return 16;
		close(temp_fd);
		return 0;
	});

	EXPECT_EQ(rc, 0);
	struct stat st = {};
	EXPECT_EQ(stat(temp_path, &st), 0);
	EXPECT_EQ(st.st_mode & 0777, 0640);
	char created_path[PATH_MAX];
	ASSERT_GT(snprintf(created_path, sizeof(created_path), "%s.created",
			   temp_path), 0);
	unlink(created_path);
	unlink(temp_path);
}

TEST(SandboxEnterTest, MacOSAllowsOptInPtyAllocation)
{
	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.allow_pty = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int master = posix_openpt(O_RDWR | O_NOCTTY);
		if (master < 0)
			return 11;
		if (grantpt(master) != 0 || unlockpt(master) != 0) {
			close(master);
			return 12;
		}
		close(master);
		return 0;
	});

	EXPECT_EQ(rc, 0);
}
#endif

#if defined(__linux__)
TEST(SandboxEnterTest, LinuxAllowsOptInPtyAllocation)
{
	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.allow_pty = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int master = posix_openpt(O_RDWR | O_NOCTTY);
		if (master < 0)
			return 11;
		if (grantpt(master) != 0 || unlockpt(master) != 0) {
			close(master);
			return 12;
		}
		close(master);
		return 0;
	});

	EXPECT_EQ(rc, 0);
}

TEST(SandboxEnterTest, LinuxAllowsOptInPosixSharedMemory)
{
	char shm_name[64];

	ASSERT_GT(snprintf(shm_name, sizeof(shm_name), "/morph_sb_%ld",
			   static_cast<long>(getpid())), 0);
	shm_unlink(shm_name);
	int rc = run_in_child([&]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.allow_ipc = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
		if (fd < 0)
			return 11;
		if (ftruncate(fd, 4096) != 0) {
			close(fd);
			shm_unlink(shm_name);
			return 12;
		}
		close(fd);
		if (shm_unlink(shm_name) != 0)
			return 13;
		return 0;
	});

	EXPECT_EQ(rc, 0);
	shm_unlink(shm_name);
}

TEST(SandboxEnterTest, LinuxProcessInfoControlsOtherProcEntries)
{
	char parent_cmdline[PATH_MAX];

	ASSERT_GT(snprintf(parent_cmdline, sizeof(parent_cmdline),
			   "/proc/%ld/cmdline", static_cast<long>(getpid())), 0);
	int rc = run_in_child([&]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.process_exec = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int fd = open(parent_cmdline, O_RDONLY);
		if (fd >= 0) {
			close(fd);
			return 11;
		}
		return 0;
	});

	EXPECT_EQ(rc, 0);
}

TEST(SandboxEnterTest, LinuxProcessInfoAllowsOtherProcEntries)
{
	char parent_cmdline[PATH_MAX];

	ASSERT_GT(snprintf(parent_cmdline, sizeof(parent_cmdline),
			   "/proc/%ld/cmdline", static_cast<long>(getpid())), 0);
	int rc = run_in_child([&]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.process_exec = 1;
		cfg.allow_process_info = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int fd = open(parent_cmdline, O_RDONLY);
		if (fd < 0)
			return 11;
		close(fd);
		return 0;
	});

	EXPECT_EQ(rc, 0);
}
#endif

/*
 * The seccomp policy is a denylist with a default ALLOW action.  These
 * tests guard against a regression to the old allowlist behaviour, in
 * which any syscall not explicitly listed failed with ENOSYS or killed
 * the process.
 */
#if defined(__linux__)
TEST(SandboxSeccompTest, AllowsUnlistedSyscalls)
{
	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		errno = 0;
		long rv = syscall(SYS_getcpu, NULL, NULL, NULL);
		if (rv != 0)
			return 11;
		return 0;
	});

	EXPECT_EQ(rc, 0);
}

TEST(SandboxSeccompTest, DeniesDangerousSyscallsWithEperm)
{
#if defined(SYS_io_uring_setup)
	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		errno = 0;
		long rv = syscall(SYS_io_uring_setup, 1, NULL);
		if (rv != -1 || errno != EPERM)
			return 11;
		return 0;
	});

	EXPECT_EQ(rc, 0);
#else
	GTEST_SKIP() << "SYS_io_uring_setup unavailable";
#endif
}

TEST(SandboxSeccompTest, AllowsUnixSocketpairWithoutNetwork)
{
	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		int fds[2];

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
			return 11;
		close(fds[0]);
		close(fds[1]);
		return 0;
	});

	EXPECT_EQ(rc, 0);
}

TEST(SandboxSeccompTest, DeniesInternetSocketsWithoutNetwork)
{
	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		errno = 0;
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd >= 0) {
			close(fd);
			return 11;
		}
		if (errno != EPERM)
			return 12;
		return 0;
	});

	EXPECT_EQ(rc, 0);
}

TEST(SandboxSeccompTest, RunsPythonIfAvailable)
{
	if (access("/usr/bin/python3", X_OK) != 0)
		GTEST_SKIP() << "python3 not installed";

	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		char *write_paths[] = { (char *)"/tmp" };

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.process_exec = 1;
		cfg.allow_temp = 1;
		cfg.write_paths = write_paths;
		cfg.write_paths_count = 1;
		cfg.delete_paths = write_paths;
		cfg.delete_paths_count = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		execl("/usr/bin/python3", "python3", "-c",
		      "import ssl, ctypes, hashlib", (char *)NULL);
		return 11;
	});

	EXPECT_EQ(rc, 0);
}
#endif

TEST(SandboxEnterTest, RejectsNullConfig)
{
	EXPECT_EQ(sandbox_enter(NULL), NB_ERR_INVAL);
}

TEST(SandboxEnterTest, PathPolicySeparatesWriteAndDelete)
{
	char write_dir[] = "/tmp/morph_sb_write_XXXXXX";
	char delete_dir[] = "/tmp/morph_sb_delete_XXXXXX";
	char write_file[PATH_MAX];
	char delete_file[PATH_MAX];
	char resolved_write_dir[PATH_MAX];
	char resolved_delete_dir[PATH_MAX];

	ASSERT_NE(mkdtemp(write_dir), nullptr);
	ASSERT_NE(mkdtemp(delete_dir), nullptr);
	ASSERT_NE(realpath(write_dir, resolved_write_dir), nullptr);
	ASSERT_NE(realpath(delete_dir, resolved_delete_dir), nullptr);
	ASSERT_GT(snprintf(write_file, sizeof(write_file), "%s/file", write_dir),
		0);
	ASSERT_GT(snprintf(delete_file, sizeof(delete_file), "%s/file",
		delete_dir), 0);
	int fd = open(write_file, O_CREAT | O_WRONLY, 0600);
	ASSERT_GE(fd, 0);
	close(fd);
	fd = open(delete_file, O_CREAT | O_WRONLY, 0600);
	ASSERT_GE(fd, 0);
	close(fd);
	int rc = run_in_child([&]() {
		char *write_paths[] = {write_dir, resolved_write_dir};
		char *delete_paths[] = {delete_dir, resolved_delete_dir};
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.write_paths = write_paths;
		cfg.write_paths_count = 2;
		cfg.delete_paths = delete_paths;
		cfg.delete_paths_count = 2;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int write_fd = open(write_file, O_WRONLY);
		if (write_fd < 0)
			return 11;
		if (write(write_fd, "x", 1) != 1) {
			close(write_fd);
			return 12;
		}
		close(write_fd);
		if (unlink(write_file) == 0)
			return 13;
		write_fd = open(delete_file, O_WRONLY);
		if (write_fd >= 0) {
			close(write_fd);
			return 14;
		}
		if (unlink(delete_file) != 0)
			return 15;
		return 0;
	});
	EXPECT_EQ(rc, 0);
	unlink(write_file);
	unlink(delete_file);
	rmdir(write_dir);
	rmdir(delete_dir);
}

#if defined(__APPLE__)
TEST(SandboxEnterTest, ModernTimestampsPreserveWriteAndNestedDeleteScopes)
{
	char directory[] = "/tmp/morph-sb-times-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	char resolved[PATH_MAX];
	ASSERT_NE(realpath(directory, resolved), nullptr);
	std::string root(resolved);
	std::filesystem::create_directories(root + "/write/removable");
	std::string writable = root + "/write";
	std::string removable = writable + "/removable";
	std::string file = writable + "/probe";
	std::string nested = removable + "/probe";
	std::string outside = root + "/outside";
	for (const auto &path : {file, nested, outside}) {
		int fd = open(path.c_str(), O_CREAT | O_WRONLY, 0600);
		ASSERT_GE(fd, 0);
		close(fd);
	}
	EXPECT_EQ(run_in_child([&]() {
		char *writes[] = {writable.data()};
		char *deletes[] = {removable.data()};
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.write_paths = writes;
		cfg.write_paths_count = 1;
		cfg.delete_paths = deletes;
		cfg.delete_paths_count = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		struct timespec times[2] = {{1, 1234}, {2, 5678}};
		if (utimensat(AT_FDCWD, file.c_str(), times, 0) != 0)
			return 11;
		int fd = open(file.c_str(), O_RDWR);
		if (fd < 0)
			return 12;
		int rc = futimens(fd, times);
		struct stat info = {};
		if (rc == 0)
			rc = fstat(fd, &info);
		close(fd);
		if (rc != 0 || info.st_mtime != 2)
			return 13;
		if (utimensat(AT_FDCWD, outside.c_str(), times, 0) == 0)
			return 14;
		if (unlink(file.c_str()) == 0)
			return 15;
		return unlink(nested.c_str()) == 0 ? 0 : 16;
	}), 0);
	std::filesystem::remove_all(root);
}

TEST(SandboxEnterTest, TemporaryDirectorySupportsModernTimestamps)
{
	char directory[] = "/tmp/morph-sb-temp-times-XXXXXX";
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string path = std::string(directory) + "/probe";
	EXPECT_EQ(run_in_child([&]() {
			  struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
			  cfg.path_policy_enabled = 1;
			  cfg.read_all = 1;
			  cfg.allow_temp = 1;
			  if (sandbox_enter(&cfg) != 0)
				  return 10;
			  int fd = open(path.c_str(), O_CREAT | O_RDWR, 0600);
			  if (fd < 0)
				  return 11;
			  int rc = futimens(fd, nullptr);
			  close(fd);
			  return rc == 0 && utimensat(AT_FDCWD, path.c_str(), nullptr, 0) == 0 ? 0
											       : 12;
		  }),
		  0);
	std::filesystem::remove_all(directory);
}
#endif

#if defined(__linux__) || defined(__APPLE__)
TEST(SandboxEnterTest, PathPolicyAllowsDevNullWrite)
{
	char denied_file[] = "/tmp/morph_sb_devnull_XXXXXX";
	int fd = mkstemp(denied_file);

	ASSERT_GE(fd, 0);
	close(fd);
	int rc = run_in_child([&]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int null_fd = open("/dev/null", O_WRONLY | O_TRUNC);
		if (null_fd < 0)
			return 11;
		if (write(null_fd, "discard", 7) != 7) {
			close(null_fd);
			return 12;
		}
		close(null_fd);
		int denied_fd = open(denied_file, O_WRONLY | O_TRUNC);
		if (denied_fd >= 0) {
			close(denied_fd);
			return 13;
		}
		return 0;
	});

	EXPECT_EQ(rc, 0);
	unlink(denied_file);
}

TEST(SandboxEnterTest, LegacyPolicyAllowsDevNullWrite)
{
	int rc = run_in_child([]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};

		if (sandbox_enter(&cfg) != 0)
			return 10;
		int null_fd = open("/dev/null", O_WRONLY | O_TRUNC);
		if (null_fd < 0)
			return 11;
		if (write(null_fd, "discard", 7) != 7) {
			close(null_fd);
			return 12;
		}
		close(null_fd);
		return 0;
	});

	EXPECT_EQ(rc, 0);
}
#endif

static int create_loopback_listener(uint16_t *port)
{
	struct sockaddr_in address = {};
	socklen_t length = sizeof(address);
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = 0;
	if (bind(fd, reinterpret_cast<struct sockaddr *>(&address),
		 sizeof(address)) != 0 ||
	    getsockname(fd, reinterpret_cast<struct sockaddr *>(&address),
			&length) != 0 || listen(fd, 1) != 0) {
		close(fd);
		return -1;
	}
	*port = ntohs(address.sin_port);
	return fd;
}

static int sandbox_loopback_connect(uint16_t port, int network_access)
{
	return run_in_child([=]() {
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		struct sockaddr_in address = {};

		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.network_access = network_access;
		if (sandbox_enter(&cfg) != 0)
			return 10;
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0)
			return 11;
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port = htons(port);
		int rc = connect(fd,
			reinterpret_cast<struct sockaddr *>(&address),
			sizeof(address));
		close(fd);
		return rc == 0 ? 0 : 12;
	});
}

TEST(SandboxEnterTest, PathPolicyDeniesNetworkByDefault)
{
	uint16_t port = 0;
	int listener = create_loopback_listener(&port);

	ASSERT_GE(listener, 0);
	EXPECT_NE(sandbox_loopback_connect(port, 0), 0);
	close(listener);
}

TEST(SandboxEnterTest, PathPolicyAllowsConfiguredNetwork)
{
	uint16_t port = 0;
	int listener = create_loopback_listener(&port);

	ASSERT_GE(listener, 0);
	EXPECT_EQ(sandbox_loopback_connect(port, 1), 0);
	close(listener);
}

TEST(SandboxEnterTest, VarTmpFollowsTempCapability)
{
	char dir[] = "/var/tmp/morph_sb_temp_XXXXXX";
	ASSERT_NE(mkdtemp(dir), nullptr);
	std::string path = std::string(dir) + "/state";
	for (int allow : {0, 1}) {
		int rc = run_in_child([&]() {
			struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
			cfg.path_policy_enabled = 1;
			cfg.read_all = 1;
			cfg.allow_temp = allow;
			if (sandbox_enter(&cfg) != 0)
				return 10;
			int fd = open(path.c_str(), O_CREAT | O_WRONLY, 0600);
			if (!allow)
				return fd < 0 ? 0 : 11;
			if (fd < 0)
				return 12;
			close(fd);
			return unlink(path.c_str()) == 0 ? 0 : 13;
		});
		EXPECT_EQ(rc, 0) << "allow_temp=" << allow;
	}
	unlink(path.c_str());
	rmdir(dir);
}

TEST(SandboxEnterTest, CustomTmpdirFollowsTempCapability)
{
	const char *home = getenv("HOME");
	ASSERT_NE(home, nullptr);
	char dir[PATH_MAX];
	ASSERT_LT(snprintf(dir, sizeof(dir), "%s/.morph_test_tmp_XXXXXX", home),
		(int)sizeof(dir));
	ASSERT_NE(mkdtemp(dir), nullptr);
	char resolved[PATH_MAX];
	ASSERT_NE(realpath(dir, resolved), nullptr);
	if (strncmp(resolved, "/tmp/", 5) == 0 ||
	    strncmp(resolved, "/private/tmp/", 13) == 0 ||
	    strncmp(resolved, "/var/tmp/", 9) == 0 ||
	    strncmp(resolved, "/private/var/tmp/", 17) == 0) {
		rmdir(dir);
		GTEST_SKIP() << "HOME is already inside a default temporary root";
	}
	std::string path = std::string(dir) + "/state";
	for (int mode : {0, 1, 2, 3}) {
		int rc = run_in_child([&]() {
			setenv("TMPDIR", mode == 2 ? "/" : mode == 3 ? home : dir, 1);
			struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
			cfg.path_policy_enabled = 1;
			cfg.read_all = 1;
			cfg.allow_temp = mode != 0;
			if (sandbox_enter(&cfg) != 0)
				return 10;
			if (!!getenv("TMPDIR") != (mode < 2))
				return 14;

			int fd = open(path.c_str(), O_CREAT | O_WRONLY, 0600);
			if (mode != 1) {
				if (fd >= 0)
					close(fd);
				return fd < 0 ? 0 : 11;
			}
			if (fd < 0)
				return 12;
			close(fd);
			return unlink(path.c_str()) == 0 ? 0 : 13;
		});
		EXPECT_EQ(rc, 0) << "mode=" << mode;
	}
	unlink(path.c_str());
	rmdir(dir);
}

TEST(SandboxEnterTest, RejectedTemporaryAncestorStaysRejectedAfterHomeRemoval)
{
	const char *original_home = getenv("HOME");
	ASSERT_NE(original_home, nullptr);
	char directory[PATH_MAX];
	ASSERT_LT(snprintf(directory, sizeof(directory), "%s/.morph_temp_snapshot_XXXXXX",
			   original_home),
		  static_cast<int>(sizeof(directory)));
	ASSERT_NE(mkdtemp(directory), nullptr);
	std::string fake_home = std::string(directory) + "/home";
	ASSERT_EQ(nb_file_mkdir(fake_home.c_str(), false, nullptr), NB_OK);
	nb_buf canonical NB_CLEANUP(nb_buf_destroy) = {};
	ASSERT_EQ(nb_path_canonical(&canonical, directory, nullptr), NB_OK);
	struct permission_temporary_paths defaults NB_CLEANUP(
		permission_temporary_paths_cleanup) = {};
	ASSERT_EQ(permission_temporary_paths_collect(&defaults, nullptr, original_home), NB_OK);
	for (size_t i = 0; i < defaults.count; i++) {
		if (nb_path_is_within(nb_buf_cstr(&canonical), nb_buf_cstr(&defaults.roots[i]),
				      false)) {
			EXPECT_EQ(nb_file_remove_all(directory, 0, nullptr), NB_OK);
			GTEST_SKIP() << "HOME is already inside a default temporary root";
		}
	}
	std::string denied = std::string(directory) + "/must-stay-denied";
	int result = run_in_child([&]() {
		if (setenv("HOME", fake_home.c_str(), 1) != 0 ||
		    setenv("TMPDIR", directory, 1) != 0)
			return 20;
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		cfg.path_policy_enabled = 1;
		cfg.read_all = 1;
		cfg.allow_temp = 1;
		if (sandbox_prepare_temporary_paths(&cfg, nullptr) != NB_OK ||
		    !cfg.temporary_paths_ready)
			return 21;
		for (size_t i = 0; i < cfg.temporary_paths.count; i++) {
			if (strcmp(nb_buf_cstr(&cfg.temporary_paths.roots[i]),
				   nb_buf_cstr(&canonical)) == 0)
				return 22;
		}
		const char *first = nb_buf_cstr(&cfg.temporary_paths.roots[0]);
		size_t count = cfg.temporary_paths.count;
		const char *allowed[] = {"PATH"};
		if (sandbox_apply_env(nullptr, allowed, 1, 0) != NB_OK || getenv("TMPDIR"))
			return 23;

		/* A launcher can remove HOME and supply TMPDIR again. The original
		 * snapshot must still reject the ancestor even after these changes. */
		if (unsetenv("HOME") != 0 || setenv("TMPDIR", directory, 1) != 0)
			return 28;


		if (getenv("HOME") || !getenv("TMPDIR") ||
		    sandbox_prepare_temporary_paths(&cfg, nullptr) != NB_OK ||
		    cfg.temporary_paths.count != count ||
		    nb_buf_cstr(&cfg.temporary_paths.roots[0]) != first)
			return 24;
		if (sandbox_enter(&cfg) != NB_OK)
			return 25;
		int fd = open(denied.c_str(), O_CREAT | O_WRONLY, 0600);
		if (fd >= 0) {
			close(fd);
			return 26;
		}
		return errno == EACCES || errno == EPERM ? 0 : 27;
	});
	EXPECT_EQ(result, 0);
	EXPECT_FALSE(std::filesystem::exists(denied));
	EXPECT_EQ(nb_file_remove_all(directory, 0, nullptr), NB_OK);
}

/* Use a private HOME outside the trusted temporary roots. A test under /tmp
 * would give every tool directory the temporary-directory grant. */
class SandboxToolPathsTest : public ::testing::Test {
protected:
	std::string base, home, work, scratch;
	struct tool_context *context = nullptr;
	struct tool_registry registry = {};
	std::vector<std::pair<std::string, std::optional<std::string>>> environment;

	void set_variable(const char *name, const std::string &value)
	{
		const char *old = getenv(name);
		environment.emplace_back(name, old ? std::optional<std::string>(old) : std::nullopt);
		ASSERT_EQ(setenv(name, value.c_str(), 1), 0);
	}

	void SetUp() override
	{
		const char *original = getenv("HOME");
		ASSERT_NE(original, nullptr);
		std::string anchor = original;
		if (permission_temporary_path_is_default(anchor.c_str()))
			anchor = std::filesystem::current_path().string();

		std::string path = anchor + "/.morph_tool_paths_XXXXXX";
		ASSERT_NE(mkdtemp(path.data()), nullptr);
		base = std::filesystem::canonical(path).string();
		home = base + "/home";
		work = base + "/work";
		scratch = base + "/scratch";
		for (const auto &dir : {home, work, scratch, base + "/temporary"}) {
			ASSERT_EQ(mkdir(dir.c_str(), 0700), 0);
		}

		set_variable("HOME", home);
		set_variable("TMPDIR", base + "/temporary");
		set_variable("XDG_CONFIG_HOME", base + "/config");
		set_variable("XDG_RUNTIME_DIR", base + "/runtime");
		set_variable("CARGO_HOME", base + "/cargo");
		set_variable("GOPATH", base + "/go-one:" + base + "/go-two");
		set_variable("CONDA_PKGS_DIRS", base + "/pkgs");
		set_variable("npm_config_cache", home + "/.npm");
		ASSERT_FALSE(permission_temporary_path_is_default(home.c_str()));
		context = tool_context_create(nullptr, work.c_str(), work.c_str());
		ASSERT_NE(context, nullptr);
		tool_registry_init(nullptr, &registry);
	}

	void TearDown() override
	{
		tool_registry_cleanup(&registry);
		tool_context_destroy(context);
		for (const auto &[name, old] : environment) {
			if (old)
				EXPECT_EQ(setenv(name.c_str(), old->c_str(), 1), 0);
			else
				EXPECT_EQ(unsetenv(name.c_str()), 0);
		}

		if (!base.empty())
			EXPECT_EQ(nb_file_remove_all(base.c_str(), 0, nullptr), NB_OK);
	}

	int authorize(enum tool_path_op op, const std::string &path)
	{
		return tool_context_authorize_path(context, op, path.c_str(), nullptr, 0);
	}

	int sandbox_cache_access(const std::string &cache, bool allowed)
	{
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		int rc = sandbox_permission_prepare(context, "npm", scratch.c_str(), &cfg);
		if (rc != NB_OK)
			return rc;

		return run_in_child([&]() {
			if (sandbox_enter(&cfg) != NB_OK)
				return 10;

			std::string first = cache + "/download.tmp";
			std::string second = cache + "/download";
			int fd = open(first.c_str(), O_CREAT | O_WRONLY, 0600);
			if (fd < 0)
				return !allowed && (errno == EACCES || errno == EPERM) ? 0 : 11;

			close(fd);
			if (!allowed || rename(first.c_str(), second.c_str()) != 0)
				return 12;

			return unlink(second.c_str()) == 0 ? 0 : 13;
		});
	}
};

TEST_F(SandboxToolPathsTest, ExecutionEnvironmentAcrossPermissionModes)
{
	set_variable("QA_NORMAL", "visible");
	set_variable("QA_TOKEN", "sensitive");
	set_variable("QA_ENDPOINT", "https://test:fixture@localhost");
	set_variable("QA_CONNECTION", "private");
	set_variable("QA_DISABLED", "off");
	set_variable("MORPH_FCGI_CONFIG", "internal");
	struct permission_environment env = {};
	env.filter_secrets = 1;
	env.exclude_count = 1;
	strcpy(env.exclude[0], "qa_dis?bled");
	ASSERT_EQ(permission_environment_protect(&env, "QA_CONNECTION"), NB_OK);
	tool_context_set_environment(context, &env);
	ASSERT_EQ(exec_tool_init(&registry, context, nullptr), NB_OK);
	auto approve = [](const struct tool_operation *, struct permission_review *result,
			  void *) -> int {
		result->verdict = TOOL_OP_ALLOW;
		return NB_OK;
	};
	tool_context_set_review_adapters(context, approve, nullptr, approve, nullptr);
	const struct permission_policy modes[] = {
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL},
		{PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER},
		{PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER},
	};
	for (const auto &mode : modes) {
		SCOPED_TRACE(permission_access_name(mode.access));
		ASSERT_EQ(tool_context_set_permission_policy(context, &mode), NB_OK);
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		tool_result_init(&result);
		const char *input = "{\"command\":\"printf '%s' "
			"\\\"${QA_NORMAL:+n}${CARGO_HOME:+c}${QA_TOKEN:+t}${QA_ENDPOINT:+v}"
			"${QA_CONNECTION:+p}${QA_DISABLED:+x}${MORPH_FCGI_CONFIG:+i}\\\"\"}";
		ASSERT_EQ(tool_exec(&registry, "exec", input, &result), NB_OK)
			<< (result.text.ptr ? result.text.ptr : "");
		EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(result.data, "stdout")),
			     mode.access == PERMISSION_FULL ? "nctv" : "nc");
		EXPECT_STREQ(getenv("QA_CONNECTION"), "private");
		EXPECT_FALSE(std::filesystem::exists(base + "/cargo"));
	}
}

TEST_F(SandboxToolPathsTest, DynamicEnvironmentKeepsRunnerSettingsAndFiltersFull)
{
	set_variable("QA_TOKEN", "sensitive");
	set_variable("QA_NORMAL", "visible");
	struct config_dynamic_tools cfg = {};
	cfg.enabled = 1;
	cfg.max_source_bytes = 262144;
	strcpy(cfg.runtime, "quickjs");
	strcpy(cfg.default_lifetime, "session");
	cfg.default_timeout_seconds = 5;
	cfg.default_max_output_bytes = 65536;
	ASSERT_LT(work.size() + 10, sizeof(cfg.session_dir));
	snprintf(cfg.session_dir, sizeof(cfg.session_dir), "%s/session", work.c_str());
	snprintf(cfg.persistent_dir, sizeof(cfg.persistent_dir), "%s/tools", work.c_str());
	struct permission_policy full = {PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER};
	ASSERT_EQ(tool_context_set_permission_policy(context, &full), NB_OK);
	ASSERT_EQ(dynamic_tools_init(&registry, context, &cfg, "env"), NB_OK);
	struct tool_result created NB_CLEANUP(tool_result_cleanup) = {};
	tool_result_init(&created);
	const char *args = "{\"name\":\"check_env\",\"description\":\"check environment\","
		"\"input_schema\":{\"type\":\"object\",\"properties\":{}},"
		"\"output_schema\":{\"type\":\"object\",\"properties\":{}},"
		"\"source_js\":\"function run() { return {ok: morph.env.get('QA_TOKEN')"
		" === null && morph.env.get('QA_NORMAL') === 'visible' && "
		"morph.env.get('MORPH_DYNAMIC_TIMEOUT') === '5'}; }\"}";
	ASSERT_EQ(tool_exec(&registry, "tool_create", args, &created), NB_OK)
		<< (created.text.ptr ? created.text.ptr : "");
	for (const auto &mode : {full, permission_policy_default()}) {
		ASSERT_EQ(tool_context_set_permission_policy(context, &mode), NB_OK);
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		tool_result_init(&result);
		ASSERT_EQ(tool_exec(&registry, "check_env", "{}", &result), NB_OK)
			<< (result.text.ptr ? result.text.ptr : "");
		EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(result.data, "ok")));
	}
}

TEST_F(SandboxToolPathsTest, StdioServerGetsOnlyRequestedNamesAndExplicitOverrides)
{
	set_variable("QA_TOKEN", "forward");
	set_variable("QA_PRIVATE", "private");
	set_variable("QA_OTHER", "not requested");
	set_variable("QA_VALUE", "parent");
	struct permission_environment env = {};
	ASSERT_EQ(permission_environment_protect(&env, "QA_PRIVATE"), NB_OK);
	struct mcp_client client = {};
	client.config.environment = &env;
	strcpy(client.config.command, "/bin/sh");
	client.config.cmd_args_count = 2;
	strcpy(client.config.cmd_args[0], "-c");
	strcpy(client.config.cmd_args[1], "printf '%s' "
		"\"${PATH:+p}${QA_TOKEN:+t}${QA_PRIVATE:+s}${QA_OTHER:+o}$QA_VALUE\"");
	client.config.env_vars_count = 3;
	strcpy(client.config.env_vars[0], "QA_TOKEN");
	strcpy(client.config.env_vars[1], "QA_VALUE");
	strcpy(client.config.env_vars[2], "QA_PRIVATE");
	client.config.env_count = 1;
	strcpy(client.config.env_keys[0], "QA_VALUE");
	strcpy(client.config.env_vals[0], "explicit");
	ASSERT_EQ(mcp_stdio_connect(&client), NB_OK);
	char line[64] = {};
	ssize_t count = read(client.stdout_fd, line, sizeof(line) - 1);
	mcp_stdio_disconnect(&client);
	EXPECT_GT(count, 0);
	EXPECT_STREQ(line, "ptexplicit");
	EXPECT_STREQ(getenv("QA_VALUE"), "parent");
	strcpy(client.config.env_keys[0], "QA_PRIVATE");
	EXPECT_EQ(mcp_stdio_connect(&client), NB_ERR_PERMISSION);
	EXPECT_EQ(client.child, nullptr);
}

TEST_F(SandboxToolPathsTest, ExtensionEnvironmentHonorsManifestAndProtectedNames)
{
	set_variable("QA_OPTION", "explicit");
	set_variable("QA_PRIVATE", "private");
	set_variable("QA_OTHER", "other");
	struct permission_environment env = {};
	ASSERT_EQ(permission_environment_protect(&env, "QA_PRIVATE"), NB_OK);
	char option[] = "QA_OPTION";
	char *allowed[] = {option};
	for (int unrestricted : {0, 1}) {
		for (int named : {0, 1}) {
			EXPECT_EQ(run_in_child([&]() {
				struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
				cfg.environment = &env;
				cfg.path_policy_enabled = 1;
				cfg.permissions = unrestricted ? EXT_PERM_ENV : 0;
				cfg.allowed_env = named ? allowed : nullptr;
				cfg.allowed_env_count = named;
				if (sandbox_enter(&cfg) != NB_OK)
					return 10;

				if (!getenv("HOME") || getenv("QA_PRIVATE"))
					return 11;

				if (!!getenv("QA_OPTION") != (unrestricted || named))
					return 12;

				return !!getenv("QA_OTHER") == (unrestricted && !named) ? 0 : 13;
			}), 0);
		}
	}

	EXPECT_EQ(sandbox_apply_env(nullptr, nullptr, 1, EXT_PERM_ENV), NB_ERR_INVAL);
}

TEST_F(SandboxToolPathsTest, StartupAndSandboxPreparationLeaveHomeUntouched)
{
	const struct permission_policy policies[] = {
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_USER},
		{PERMISSION_WORKSPACE, PERMISSION_ON_REQUEST, PERMISSION_MODEL},
		{PERMISSION_FULL, PERMISSION_NEVER, PERMISSION_USER},
		{PERMISSION_READ_ONLY, PERMISSION_ON_REQUEST, PERMISSION_USER},
	};

	for (const auto &policy : policies) {
		SCOPED_TRACE(permission_access_name(policy.access));
		ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
		ASSERT_EQ(tool_path_policy_init(context), NB_OK);
		struct tool_registry tools NB_CLEANUP(tool_registry_cleanup) = {};
		tool_registry_init(nullptr, &tools);
		ASSERT_EQ(exec_tool_init(&tools, context, nullptr), NB_OK);
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		ASSERT_EQ(sandbox_permission_prepare(context, "npm", scratch.c_str(), &cfg),
			  NB_OK);
		EXPECT_TRUE(std::filesystem::is_empty(home));
		for (const char *name : {"config", "cargo", "go-one", "go-two", "pkgs"}) {
			EXPECT_FALSE(std::filesystem::exists(base + "/" + name)) << name;
		}

		EXPECT_EQ(cfg.read_all, policy.access == PERMISSION_FULL);
		EXPECT_EQ(cfg.allow_temp, policy.access != PERMISSION_READ_ONLY);
		if (policy.access == PERMISSION_FULL) {
			EXPECT_EQ(authorize(TOOL_PATH_WRITE, home + "/miniforge3"), NB_OK);
			EXPECT_TRUE(std::filesystem::is_empty(home));
		}
	}
}

TEST_F(SandboxToolPathsTest, ExistingToolsAndOverridesRequireDirectoryAccess)
{
	const std::vector<std::string> dirs = {
		home + "/.config", home + "/.cache", home + "/.local/share",
		home + "/.codex", home + "/.agents/skills", home + "/.npm",
		home + "/miniforge3", home + "/miniconda3", home + "/mambaforge",
		base + "/config", base + "/runtime", base + "/cargo", base + "/go-two",
	};

	for (const auto &dir : dirs) {
		ASSERT_EQ(nb_file_mkdir(dir.c_str(), true, nullptr), NB_OK);
		ASSERT_EQ(nb_file_write_all((dir + "/data").c_str(), "x", 1, nullptr), NB_OK);
	}

	ASSERT_EQ(exec_tool_init(&registry, context, nullptr), NB_OK);
	struct permission_policy policy = permission_policy_default();
	policy.approval = PERMISSION_NEVER;
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	for (const auto &dir : dirs) {
		SCOPED_TRACE(dir);
		EXPECT_EQ(authorize(TOOL_PATH_LIST, dir), NB_ERR_PERMISSION);
		for (auto op : {TOOL_PATH_READ, TOOL_PATH_WRITE, TOOL_PATH_DELETE}) {
			EXPECT_EQ(authorize(op, dir + "/data"), NB_ERR_PERMISSION);
		}

		EXPECT_EQ(sandbox_cache_access(dir, false), 0);
	}

	for (const auto &dir : {work, scratch, base + "/temporary"}) {
		EXPECT_EQ(sandbox_cache_access(dir, true), 0) << dir;
	}

	policy.access = PERMISSION_READ_ONLY;
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	EXPECT_EQ(authorize(TOOL_PATH_READ, home + "/.codex/data"), NB_ERR_PERMISSION);
	EXPECT_EQ(sandbox_cache_access(work, false), 0);
	EXPECT_EQ(sandbox_cache_access(home + "/.npm", false), 0);
	EXPECT_EQ(sandbox_cache_access(scratch, true), 0);
}

TEST_F(SandboxToolPathsTest, ToolCreatesItsOwnCacheAndTurnGrantExpires)
{
	ASSERT_EQ(exec_tool_init(&registry, context, nullptr), NB_OK);
	ASSERT_EQ(request_permissions_init(&registry, context), NB_OK);
	struct Review {
		enum tool_operation_verdict verdict = TOOL_OP_DENY;
		int calls = 0;
	} user, model;

	auto review = [](const struct tool_operation *op, struct permission_review *result,
			 void *data) -> int {
		auto *state = static_cast<Review *>(data);
		EXPECT_EQ(op->path_access, TOOL_PATH_ACCESS_ALL);
		state->calls++;
		result->verdict = state->verdict;
		return NB_OK;
	};
	tool_context_set_review_adapters(context, review, &user, review, &model);
	for (auto reviewer : {PERMISSION_USER, PERMISSION_MODEL}) {
		struct permission_policy policy = permission_policy_default();
		policy.reviewer = reviewer;
		ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
		auto &expected = reviewer == PERMISSION_USER ? user : model;
		std::string cache = reviewer == PERMISSION_USER ? home + "/.npm" : base + "/cargo";
		std::string sibling = cache + "-unrelated";
		std::string paths = "[\"" + cache + "\"]";
		std::string args = "{\"permissions\":{\"file_system\":{\"read\":" + paths +
			",\"write\":" + paths + ",\"delete\":" + paths + "}}}";
		struct tool_result result NB_CLEANUP(tool_result_cleanup) = {};
		tool_result_init(&result);
		EXPECT_NE(tool_exec(&registry, "request_permissions", args.c_str(), &result), NB_OK);
		EXPECT_EQ(expected.calls, 1);
		ASSERT_FALSE(std::filesystem::exists(cache));

		expected.verdict = TOOL_OP_ALLOW;
		ASSERT_EQ(tool_exec(&registry, "request_permissions", args.c_str(), &result), NB_OK);
		ASSERT_EQ(expected.calls, 2);
		EXPECT_EQ(authorize(TOOL_PATH_WRITE, cache + "/entry"), NB_OK);
		struct sandbox_config cfg NB_CLEANUP(sandbox_config_cleanup) = {};
		ASSERT_EQ(sandbox_permission_prepare(context, "npm", scratch.c_str(), &cfg),
			  NB_OK);
		ASSERT_FALSE(std::filesystem::exists(cache));
		EXPECT_EQ(run_in_child([&]() {
			if (sandbox_enter(&cfg) != NB_OK)
				return 10;

			if (mkdir(sibling.c_str(), 0700) == 0 ||
			    (errno != EACCES && errno != EPERM))
				return 11;

#ifdef __linux__
			/* Landlock can only bind existing roots. Never widen to the parent. */
			if (mkdir(cache.c_str(), 0700) == 0 ||
			    (errno != EACCES && errno != EPERM))
				return 12;

			return mkdir((work + "/cache").c_str(), 0700) == 0 ? 0 : 13;
#else
			return mkdir(cache.c_str(), 0700) == 0 ? 0 : 12;
#endif
		}), 0);
		EXPECT_FALSE(std::filesystem::exists(sibling));
#ifdef __linux__
		ASSERT_EQ(rmdir((work + "/cache").c_str()), 0);
		ASSERT_FALSE(std::filesystem::exists(cache));
		/* A later sandbox may use the exact root once it exists. */
		ASSERT_EQ(mkdir(cache.c_str(), 0700), 0);
#endif
		ASSERT_TRUE(std::filesystem::is_directory(cache));
		EXPECT_EQ(sandbox_cache_access(cache, true), 0);
		EXPECT_FALSE(std::filesystem::exists(home + "/miniforge3"));
		tool_context_clear_turn_grants(context);
		EXPECT_EQ(sandbox_cache_access(cache, false), 0);
	}
}

TEST_F(SandboxToolPathsTest, TrustedTemporaryRootsAndExplicitPathsStayScoped)
{
	ASSERT_EQ(tool_path_policy_init(context), NB_OK);
	struct permission_policy policy = permission_policy_default();
	policy.approval = PERMISSION_NEVER;
	ASSERT_EQ(tool_context_set_permission_policy(context, &policy), NB_OK);
	std::vector<std::string> roots = {"/tmp", "/var/tmp", base + "/temporary"};
#ifdef __APPLE__
	char native_temp[PATH_MAX];
	size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, native_temp, sizeof(native_temp));
	ASSERT_GT(length, 0U);
	ASSERT_LE(length, sizeof(native_temp));
	roots.insert(roots.end(), {"/private/tmp", "/private/var/tmp", native_temp});
#endif
	for (const auto &dir : roots) {
		for (auto op : {TOOL_PATH_READ, TOOL_PATH_LIST, TOOL_PATH_WRITE, TOOL_PATH_DELETE}) {
			EXPECT_EQ(authorize(op, dir), NB_OK) << dir;
		}
	}

	if (tool_terminal_available()) {
		EXPECT_EQ(authorize(TOOL_PATH_WRITE, TOOL_TERMINAL_PATH), NB_OK);
		EXPECT_EQ(authorize(TOOL_PATH_DELETE, TOOL_TERMINAL_PATH), NB_ERR_PERMISSION);
	}

	std::string dir = home + "/custom-skills";
	ASSERT_EQ(tool_context_add_builtin_directory(context, dir.c_str()), NB_OK);
	EXPECT_EQ(authorize(TOOL_PATH_WRITE, dir + "/file"), NB_OK);
	EXPECT_FALSE(std::filesystem::exists(dir));
	ASSERT_EQ(mkdir(dir.c_str(), 0700), 0);
	EXPECT_EQ(authorize(TOOL_PATH_LIST, dir), NB_OK);
	EXPECT_EQ(authorize(TOOL_PATH_WRITE, dir + "/file"), NB_OK);
	EXPECT_EQ(authorize(TOOL_PATH_WRITE, dir + "-other/file"), NB_ERR_PERMISSION);
	ASSERT_EQ(symlink(home.c_str(), (dir + "/escape").c_str()), 0);
	EXPECT_EQ(authorize(TOOL_PATH_WRITE, dir + "/escape/file"), NB_ERR_PERMISSION);
	ASSERT_EQ(rename(dir.c_str(), (dir + "-old").c_str()), 0);
	ASSERT_EQ(symlink(home.c_str(), dir.c_str()), 0);
	EXPECT_EQ(authorize(TOOL_PATH_WRITE, dir + "/file"), NB_ERR_PERMISSION);
}
