# Sandbox policy

This document describes the operating-system sandbox used by the `exec` tool and
executable extensions. The policy is capability based: filesystem paths,
network access, PTYs, process inspection, IPC, environment variables, and
resource ceilings are independent permissions.

Installed extensions are trusted independently of session Ask/Auto/Full/Read Only
presets. The executable extension sandbox follows its manifest without
intersecting session authority or cached grants. Native extensions run as trusted
code in the host process; their declarations are installation disclosures, not
an OS sandbox. See [extension installation](extension-development.md#manifest-and-discovery).

## Explicit host execution

`exec` derives its effective policy from the shared permission context. The
`workspace` and `read_only` boundaries use a child OS sandbox. A call can request
`network: true` or `host: true`; the unified reviewer must authorize any missing
access. `approval = "never"` rejects such requests. The `full` boundary uses host
execution directly. See [the policy contract](permissions-design.md).

Host execution has the current user's filesystem and network access. Approval
identifies this scope explicitly. It never happens as an automatic fallback
from a failed sandbox call. Host children still close inherited descriptors and
retain process groups, output limits, timeouts and `background` session control.
The result reports `execution_mode: "host"` or `"sandbox"`. Model-supplied stdin writes
to any existing session pass the shared review gate again, unless the effective
policy or an explicit session grant already allows the call. This also covers
processes retaining earlier filesystem grants after a turn ends. Policy changes return a busy status while a
process or subagent remains active.

Legacy `exec.allow_host_execution`, `exec.network` and `react.hitl_*` settings
are parsed for compatibility. Without `[permissions]`, they migrate to the
conservative `workspace/on_request/user` policy with a warning. An explicit
`[permissions]` table wins; mixed legacy settings produce an override warning.
They are never a second authorization engine.

On macOS this supports AppleScript automation that `System Events` rejects from
a Seatbelt-sandboxed sender even after profile rules allow Apple Events. It does
not grant or reset macOS Automation, Accessibility, or Screen Recording consent.
Grant the required access to the actual responsible terminal/application in
System Settings > Privacy & Security. A denied system permission remains denied.

Example explicit tool arguments:

```json
{"command":"osascript -e 'tell application \"System Events\" to get name of first application process whose frontmost is true'","host":true,"timeout_ms":10000}
```

Offline behavior is covered by `ExecToolTest` and `ProcessTest`. The opt-in live
test requires an unlocked Mac with existing privacy consent:

```sh
MORPH_TEST_HOST_AUTOMATION=1 build/bin/morph-tests --gtest_filter=ExecToolTest.LiveHostAutomationReadsFrontmostApplication
```

## Security invariants

1. macOS Seatbelt starts from an explicit allowlist. Linux seccomp starts from
   an allow-by-default denylist that rejects only sandbox-escape syscalls, and
   Landlock confines filesystem paths.
2. A failed sandbox initialization must stop the child. Executable extensions
   exit with status 126 and are never executed without isolation.
3. Write and delete are separate filesystem capabilities.
4. PTY access never implies general device access. Only the PTY allocator and
   its slave devices receive read, write, and ioctl access.
5. macOS runtime process inspection follows host permissions. Linux defaults to
   self-only `/proc`; explicit `process_info` follows the host's `/proc` DAC
   because morph does not create a PID namespace.
6. macOS runtime Mach lookup and registration support host applications.
7. Temporary-directory access follows the shared trusted-root policy. Package
   caches and third-party configuration directories have no implicit grants.
8. Child processes close all inherited file descriptors above stderr before
   entering the sandbox. Path policies cannot revoke access through a file
   descriptor that was opened by the parent.
9. Child processes start a new terminal session after replacing stdin, stdout,
   and stderr with controlled pipes or `/dev/null`. This prevents an inherited
   controlling terminal from becoming an escape channel through terminal
   ioctls such as `TIOCSTI`.

## Executable extension manifest

Use named capabilities in `manifest.toml`:

```toml
sandbox_capabilities = [
  "network",
  "exec",
  "pty",
  "process_info",
  "ipc",
  "temporary_directory",
]
```

Available names:

| Capability | Effect |
| --- | --- |
| `network` | Direct socket networking |
| `filesystem` | Write access to the required `allowed_paths` list |
| `exec` | Execute child programs and use their required runtime paths |
| `environment` | Inherit all eligible variables when `allowed_env` is empty, subject to protected names and global exclusions |
| `pty` | Allocate pseudoterminals and perform PTY ioctls |
| `process_info` | Same-sandbox inspection on macOS; full host-DAC `/proc` view on Linux |
| `ipc` | Use POSIX semaphores and shared memory |
| `temporary_directory` | Write and delete below the OS temporary directories |
| `gpu` | Open Metal/IOSurface clients on macOS or NVIDIA compute device nodes on Linux |

The named `gpu` capability has no legacy numeric equivalent. On macOS it
allows selected AGX, IOGPU and IOSurface user clients. Linux Landlock grants
read/write access to NVIDIA control, UVM and numbered GPU character devices
and permits device ioctls where supported. OS permissions and driver support
still apply. The capability does not reserve execution slots. A shared
[concurrency group](tool-concurrency.md) limits simultaneous calls separately.

Executable tools with `exec_context = true` and `video_transform = true`
receive a per-call input file and a fresh writable output directory after
the runtime checks the paths. See [video transform context](extension-development.md#video-transform-context).

The numeric `permissions` field remains accepted for compatibility:

| Bit | Value | Named replacement |
| --- | ---: | --- |
| `EXT_PERM_NETWORK` | 1 | `network` |
| `EXT_PERM_FILESYS` | 2 | `filesystem` |
| `EXT_PERM_EXEC` | 4 | `exec` |
| `EXT_PERM_ENV` | 8 | `environment` |
| `EXT_PERM_PTY` | 16 | `pty` |
| `EXT_PERM_PROCESS_INFO` | 32 | `process_info` |
| `EXT_PERM_IPC` | 64 | `ipc` |
| `EXT_PERM_TEMP` | 128 | `temporary_directory` |

New manifests should use names. Unknown names are rejected during manifest
loading instead of being silently ignored. A named `filesystem` capability
without `allowed_paths` is rejected. The numeric field remains accepted for
compatibility; executable writable roots are prepared from the declared paths
and any explicit temporary-directory capability.

On macOS, an extension may add exact Mach service names:

```toml
allowed_mach_services = [
  "com.apple.locationd.desktop.registration",
  "com.apple.locationd.desktop.synchronous",
]
```

Service names accept only ASCII letters, digits, `.`, `_`, and `-`. This field
does nothing on Linux.

## `exec` defaults

`exec` enables the capabilities needed by normal developer tools:

- child execution;
- PTY allocation;
- platform-scoped process inspection as described below;
- POSIX IPC.

System runtime paths are readable so toolchains can start. Business reads use
the original workspace, output directory and matching read grants. Writes and
deletion use the original workspace, output directory, active profile and
approved additional paths. Changing a command's cwd never grants it write access.
A read grant is independent from a write or delete grant.

In `read_only`, the project, metadata and shared temporary roots receive no
default write/delete rights. Each exec runtime retains isolated scratch space.
Additional write/delete authority can be requested explicitly. Ordinary workspace
grants are not reused as read-only upgrades. When the original workspace contains
a `.git` file (a linked worktree), its git metadata directory is added for writes
and deletions only outside read-only mode.

Preparing a tool context or a sandbox does not create directories for package
managers, SDKs, AI tools or XDG settings. Existing paths, environment overrides
and path lists such as `GOPATH` confer no authority. File tools and sandboxed
commands share the same directory policy. Runtime setup still registers the
configured `[skill].dir` when specified. Skill discovery alone does not grant
commands access to a user skill directory.

For transient packages use a cache under an allowed temporary root. For a
persistent cache outside the allowed roots, request its specific directory
with `request_permissions`. A write request may name a missing directory.
Approving it records the grant without creating any directory. The tool
initializes its cache when it runs. On macOS, Seatbelt can allow the exact
missing path if its parent exists. Linux Landlock requires an existing root
when the child starts. Choose a subdirectory of an existing writable root
for a new cache on Linux. Neither platform grants the parent implicitly.

Exec merges all matching scoped, persistent,
profile, and built-in grants dynamically for each operation; bounded compatibility APIs report
`NB_ERR_NO_SPACE` instead of silently dropping paths. Profile write/delete roots are
recognized by built-in file tools as well. File write and delete session grants are
separate. `request_permissions` grants read, write, and delete access to directories
and their descendants, shared by built-in tools and `exec` commands. Its
optional `command` provides context only. Grants expire at the end of the turn
(default) or session (`scope=session`); choosing Always persists the directory
grant for the current project. Write does not include deletion: installers and
atomic replacements can require both. Paths outside the approved roots,
including symlinks leading outside, remain restricted. Legacy executable-scoped
grants retain their original scope; request directory access again to share it
across tools. Command execution approvals remain separate from filesystem access.

`request_permissions` groups read/write/delete requests by canonical directory.
Repeated entries and symlink aliases produce one approval with the complete
requested Access and lifetime. Existing grants are reused; only missing access
or an explicit turn-to-session extension needs approval. Parent directories are
handled before children so a covering grant avoids redundant prompts without
extending child-only rights to its parent. Plan the workflow's required access
in one call rather than requesting each operation separately:

```json
{
  "scope": "session",
  "permissions": {
    "file_system": {
      "read": ["/path/to/project"],
      "write": ["/path/to/project"],
      "delete": ["/path/to/project"]
    }
  },
  "justification": "Update generated project files"
}
```

All paths and array entries are validated before the first prompt. A denial
stores no new permissions for that directory, and a persistence failure rolls
back the directory's whole batch. Read/write/delete remain independent grants:
the single approval grants exactly the access displayed. CLI structured events,
FastCGI interactions and embedded approval details carry the combined access.

Valid shell scripts may contain variable-expanded command names, substitutions,
functions, arrays, loops, and assignment-only statements. AST analysis still
collects known program names; runtime-expanded commands additionally require the
`shell` program permission outside trusted command scopes. The full script is
shown for approval. Workspace and temporary-directory commands retain their
existing automatic approval behavior; syntax errors remain rejected.

In `workspace`, the `/dev/tty` device receives read/write access without
deletion rights. `/tmp`,
`/var/tmp`, and an existing absolute `$TMPDIR` follow the temporary-directory
capability on both platforms. A custom TMPDIR resolving to HOME, its ancestors,
or `/` is ignored. macOS also grants its native per-user temporary directory.

Network, listener and privileged socket capabilities remain independent of
filesystem permissions.

Sandboxed `exec` calls request direct networking with the per-call `network`
boolean. The shared policy checks that request. The legacy `[exec].network`
setting is handled during configuration migration as described above.

Sandbox resource ceilings are applied by the sandbox layer rather than the
`[exec]` table. The memory value applies to `RLIMIT_DATA`. `RLIMIT_AS` is
skipped for executable workloads because modern runtimes reserve large virtual
address ranges. Core dumps remain disabled. CPU time follows the command
timeout. Resource limits are best-effort OS controls: unsupported limits are
logged, while failure of the filesystem or syscall sandbox remains fatal.

## Local development runtime

The exec frontend enables a built-in development runtime, independently of
extension capabilities. On macOS this permits IOKit operations for GPU/Metal
and IOSurface access, System V IPC, user preferences, distributed notification
posting, device ioctls and signals to processes accessible to the current user.
Filesystem paths and network policy continue to apply. Other sandbox callers
retain the baseline policy unless they explicitly enable this runtime.

Exec also enables IPC. Toolchain variables such as Android, Java, Xcode and
simulator settings survive the default environment policy when they do not
match secret filters. macOS privacy consent, code-signing entitlements,
Keychain authorization and administrator privileges remain OS decisions.

## Child environments

The shared filter in `src/permission/environment.c` runs before child code.
Filtering failures stop launch. Runtime service variables and configured
credential names stay in the parent. Explicit exclusions also apply across
targets. The development runtime no longer grants unrestricted inheritance.

| Child | Source of inherited names |
| --- | --- |
| Shell, background, monitor | Configured inheritance and name patterns. The secret heuristic applies outside Full, including approved host calls. |
| Dynamic JS runner | Same settings with the configured secret heuristic in every mode. Runner settings are installed after filtering. |
| Shell hook | Core environment plus the runtime hook marker. |
| Stdio MCP server | Core environment plus exact `env_vars` names, then literal `env` overrides. |
| Executable extension or guardrail | Core plus manifest `allowed_env` names, or all eligible names with `environment` and no list. |

The parent captures temporary roots before filtering. An inherited invalid
`TMPDIR` is omitted. Scoped scratch variables are installed after filtering.
Neither an included variable nor its value authorizes a filesystem path.
The filter covers inheritance only. Applications can read permitted files
or set their own variables after launch. See `morph.txt`, `*morph-environment*`.

Background exec sessions default to no timeout. An explicit `timeout_ms` still
limits them; foreground commands retain the configured default. Background
sessions remain owned by the process manager and stop when it shuts down.

## macOS policy

The Seatbelt profile grants only selected system runtime paths. In particular,
it does not grant the whole `/private/var` tree. Baseline Mach lookups and
read-only sysctls are allowed. File metadata reads are allowed so
processes can traverse parent directories and resolve an approved descendant;
file contents and directory enumeration remain controlled by the path rules.
The narrow `RootDomainUserClient` and `kern.grade_cputype` rules follow the
Chromium/Codex compatibility baseline used by Java and CPU detection.

PTY support consists of:

```scheme
(allow pseudo-tty)
(allow file-read* file-write* file-ioctl (literal "/dev/ptmx"))
(allow file-ioctl (regex #"^/dev/ttys[0-9]+"))
```

Slave read/write access additionally requires the sandbox-issued
`com.apple.sandbox.pty` extension.

`sandbox_init()` and `sandbox-exec` are deprecated Apple APIs, but they remain
the available fine-grained Seatbelt interface for a CLI. A process already
inside another Seatbelt sandbox generally cannot apply a second profile and
receives `EPERM`. An inner profile cannot relax an outer profile.

Consequences:

- run macOS sandbox end-to-end tests from an ordinary terminal or an approved
  unsandboxed test executor;
- do not treat nested `EPERM` as a product policy denial;
- do not skip sandboxing after nested initialization fails.

## Linux policy

Linux combines two layers:

- seccomp-BPF denylists escape-relevant system calls, with a default ALLOW
  action;
- Landlock limits filesystem paths and, on ABI 5 or newer, device ioctls.

The seccomp filter deliberately allows unknown syscalls. A syscall allowlist
cannot keep pace with the kernel and breaks runtimes such as Node.js, Python,
Go, and glibc whenever they issue a syscall that is not listed. Denied
operations return `EPERM` so callers degrade gracefully instead of being
killed. Only operations that would let the sandbox escape are denied.

The `ioctl` syscall remains available because terminals and common runtimes use
it, but Landlock ABI 5 denies ioctl on newly opened device files. With the
`pty` capability, only `/dev/ptmx` and `/dev/pts` receive device ioctl access.
Older Landlock ABIs still receive PTY read/write access but cannot scope device
ioctls; morph logs this kernel limitation. ABI-dependent filesystem rights are
masked before ruleset creation, so ABI 1 and 2 kernels do not receive the newer
`REFER` or `TRUNCATE` bits. The `ipc` capability grants the `/dev/shm` access
and seccomp calls needed by POSIX shared memory.

Linux Landlock only attaches device-ioctl restrictions when a device is newly
opened. Morph therefore starts a new terminal session and closes inherited
descriptors before applying Landlock; this also prevents accidental inheritance
of database, log, socket, or TTY handles from the parent process.

Executable workloads without `process_info` receive only `/proc/self`,
`/proc/thread-self`, and a small set of CPU, memory, mount, and kernel identity
files. Full `/proc` reads require the explicit capability. On kernels older
than Landlock ABI 6, Landlock cannot scope signals to the sandbox domain; this
kernel limitation does not expand filesystem access, but it remains a platform
constraint for executable workloads that need to signal child processes.

## Validation

Run normal tests:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The PTY regression test verifies `posix_openpt`, `grantpt`, and `unlockpt`
inside the sandbox. Linux-only tests also cover POSIX shared memory and both
sides of the `/proc` `process_info` policy. Session and inherited-descriptor
tests protect the pre-sandbox child setup. The filesystem tests separately
verify write and delete rights. Network tests cover denied and allowed loopback
connections. Manifest tests reject unknown named capabilities.

On macOS, if every sandbox test fails with exit 126 or
`sandbox_apply: Operation not permitted`, first check whether the test runner
is itself sandboxed. Run this control outside that runner:

```sh
python3 -c 'import pty,os; m,s=pty.openpty(); print(os.ttyname(s))'
```

References:

- [OpenAI Codex macOS Seatbelt base policy](https://github.com/openai/codex/blob/main/codex-rs/sandboxing/src/seatbelt_base_policy.sbpl)
- [Chromium macOS sandbox design](https://chromium.googlesource.com/chromium/src/+/main/sandbox/mac/README.md)
- [Linux Landlock userspace API](https://www.kernel.org/doc/html/latest/userspace-api/landlock.html)
- [Bubblewrap sandboxing notes](https://github.com/containers/bubblewrap#sandboxing)
- [seccomp(2)](https://man7.org/linux/man-pages/man2/seccomp.2.html)
