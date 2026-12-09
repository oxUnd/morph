# file_write Implementation Design

## Status

Implemented to a production-oriented v1 for embedded Android/iOS use.

Current implementation is complete for file-level operations:

- `write`
- `overwrite`
- `append`
- `patch`
- `mkdir`
- `copy`
- `rename`
- `delete`

Current implementation deliberately does not include line-number patching,
recursive delete, chmod/chown, xattr/ACL preservation, symlink mutation, or
metadata preservation.

## Purpose

`file_write` exists for mobile frontends where `exec` is unavailable or
intentionally disabled. It gives the agent a narrow, auditable way to mutate
files while preserving the existing morph path authorization model.

The source lives under `exts/file-write`, but Android and iOS do not load it
through the general ext loader. They compile `file_write.c` directly into the
embedded core and register it with a live `struct tool_context`.

The native `ext_run_v2` entrypoint uses the host's path authorization and
cancellation callbacks. Embedded registration continues to use its existing
`tool_context`; native calls receive the runtime's installed-extension trust.
The module still consumes Morph tool-result helpers when linked.

## Public Tool Interface

Tool name: `file_write`

Arguments:

```json
{
  "op": "overwrite",
  "path": "notes/out.txt",
  "dst_path": "notes/new.txt",
  "content": "hello\n",
  "encoding": "utf8",
  "offset": 0,
  "length": 5,
  "create_parent_dirs": true,
  "overwrite": false
}
```

Fields:

- `op`: required operation name.
- `path`: required source or target path.
- `dst_path`: required for `copy` and `rename`.
- `content`: required for `write`, `overwrite`, `append`, and `patch`.
  Decoded content is capped at 10 MiB per call.
- `encoding`: `utf8` or `base64`; defaults to `utf8`.
- `offset`: byte offset for `patch`.
- `length`: byte count to replace for `patch`; defaults to 0.
- `create_parent_dirs`: creates destination parents when true; defaults to true.
- `overwrite`: allows destination replacement for `copy` and `rename`.

All results are JSON. Success returns `ok: true` plus operation metadata.
Failure returns `ok: false`, `code`, and `error`.

## Operation Semantics

- `write`: uses `nb_file_write_all_atomic` with create-only publication and mode
  0600; fails if the target already exists.
- `overwrite`: uses the same native atomic writer with mode 0600.
- `append`: opens the target with `O_APPEND`, creating it if needed.
- `patch`: streams an existing regular file through a native same-directory
  temporary file, replacing `length` bytes at `offset` with decoded `content`.
  `nb_file_copy` owns final atomic publication and preserves the destination mode.
  Range selection and fixed-size copying remain patch-domain logic; all full fd
  writes use `nb_fd_write_until`. Typed cleanup closes fds and removes the staged
  file on success and failure.
- `mkdir`: creates the requested directory and parents; repeated calls are
  accepted.
- `copy`: `nb_file_copy` streams regular files from read-authorized `path` to
  write-authorized `dst_path`, rejects source links at open time, and publishes
  atomically. New destinations use mode 0600; existing modes remain unchanged.
- `rename`: moves only regular files from write-authorized `path` to
  write-authorized `dst_path`.
- `delete`: deletes regular files with `unlink` or empty directories with
  `rmdir`.

Decoded content uses native `nb_buf`; `nb_base64_valid` / `nb_base64_decode`
provide the standard alphabet, optional padding and ASCII whitespace policy.
Malformed padding, nonalphabet bytes and nonzero trailing bits are rejected
before writing the destination. Decoded `content` is capped at 10 MiB per call.
This cap applies to `write`, `overwrite`, `append`, and the replacement content
for `patch`. Larger files can be built with repeated `append` calls, while
`copy` and the existing-file portion of `patch` are streamed and are primarily
limited by filesystem capacity, platform file offsets, path authorization, and
available disk space.

## Authorization Model

All embedded writes use the host `struct tool_context`:

- Write targets call `tool_context_authorize_path(..., TOOL_PATH_WRITE, ...)`.
- `copy` source calls `TOOL_PATH_READ`.
- `copy` destination calls `TOOL_PATH_WRITE`.
- `rename` and `delete` treat `path` as a write target.

Relative write paths resolve under `output_dir`, because this is the existing
`tool_context` behavior for `TOOL_PATH_WRITE`. The active access policy and grants determine whether another path is already
authorized, needs review, or is denied.

When no `tool_context` is available, the tool should not be exposed to the
agent. The standalone ext entrypoint enforces this by returning `NB_ERR_UNSUPPORTED`.

## Safety Boundaries

The v1 safety boundaries are intentional:

- No recursive delete.
- No directory copy.
- No symlink creation, replacement, or mutation.
- No chmod/chown.
- No optional ACL, xattr, owner or timestamp cloning. Copy and patch preserve
  existing destination modes; new-file modes are internal policy.
- No shell command execution.
- No line-number patch operations.

The implementation uses resolved paths from `tool_context` and rejects special
files for `copy`, `rename`, and `delete`.

## Mobile Integration

Android integration status:

- `fronts/android/CMakeLists.txt` includes `exts/file-write/file_write.c`.
- `fronts/android/embed.c` includes `file_write.h`.
- `embed_init()` registers `file_write_tool_init(&ctx->tools, ctx->tctx)`.

iOS integration status:

- `fronts/ios/core/build_core.sh` includes the file-write include path.
- The same script compiles `exts/file-write/file_write.c` into `libmorphcore.a`.
- Registration is inherited through shared `fronts/android/embed.c`.

CLI integration status:

- Not registered as a default CLI tool.
- Standalone ext entrypoint returns an error to avoid bypassing path approval.

## Test Coverage

Plugin-local tests live in `exts/file-write/test_file_write.c` and are run with:

```sh
make -C exts/file-write test
```

Covered scenarios:

- create new file
- reject duplicate `write`
- overwrite content
- append content
- nested mkdir
- copy regular file
- rename regular file
- delete regular file
- delete empty directory
- padded/unpadded/whitespace Base64, embedded NUL bytes, malformed input rejection
  and unchanged destinations on invalid content
- byte-range patch replace, insert, and out-of-range rejection
- existing 0750/0640 modes and a 12 MiB sparse binary patch beyond the content cap
- deny write outside `output_dir` without approval

The core CMake target `morph-file-write-tests` compiles the extension-local
fixtures and is registered as the `file_write_extension` CTest. The Makefile
uses that same target and its transitive native dependencies.

## Known Gaps

Future versions may add:

- line-number patch operations for text editing
- non-empty directory copy with explicit recursive opt-in
- non-empty directory delete with explicit recursive opt-in
- file metadata preservation
- frontend-visible operation previews before approval
- richer error messages mapped from `nb_err_str`

These are excluded from v1 to keep the mobile file mutation surface small and
auditable.
