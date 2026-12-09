# file_write

Mobile-focused file mutation tool for environments where shell execution is
not available. Android and iOS compile this source directly into the embedded
core and register it as the `file_write` tool.
The native `ext_run_v2` entrypoint also executes these operations with the
host's `authorize_path` and `check_cancelled` callbacks. It returns malloc-owned
JSON and validates the context and required callbacks before doing any work.

## Build And Test

```sh
make -C exts/file-write test
```

## Arguments

```json
{
  "op": "overwrite",
  "path": "notes/out.txt",
  "content": "hello\n",
  "encoding": "utf8",
  "create_parent_dirs": true,
  "overwrite": false
}
```

Supported operations:

- `write`: create a new file; fails if the target exists.
- `overwrite`: atomically replace full file content.
- `append`: append content, creating the file if needed.
- `patch`: atomically replace a byte range in an existing regular file.
- `mkdir`: create a directory and parents.
- `copy`: copy a regular file from `path` to `dst_path`.
- `rename`: move a regular file from `path` to `dst_path`.
- `delete`: delete a regular file or empty directory.

`encoding` may be `utf8` or `base64`. Decoded content is capped at 10 MiB.
Base64 accepts optional padding and ASCII space/tab/CR/LF, and rejects invalid
characters, misplaced padding and nonzero unused trailing bits. Native `nb_buf`
owns decoded bytes, including embedded NULs.
For `patch`, provide `offset` and optional `length`; `length` defaults to 0,
which inserts content at `offset`.

## Size Limits

- `write`, `overwrite`, `append`, and `patch` accept at most 10 MiB of decoded
  `content` per call.
- Larger files can be built with repeated `append` calls, subject to available
  disk space and frontend/tool-call limits.
- `copy` streams file data and does not apply the 10 MiB content cap.
- `patch` streams the existing file, but the replacement `content` is still
  capped at 10 MiB per call.

Native nbase atomic publication handles create/replace/copy. New files use mode
0600; copy and patch retain an existing destination's mode. Patch streams the
existing file through a native temporary file and publishes with atomic copy,
so its memory use does not grow with the existing file size.

## Safety

Relative write paths resolve under `output_dir`. The host `tool_context` checks each
path against the active policy and grants. Recursive delete, chmod,
chown, ACL, xattr, symlink mutation, and metadata preservation are intentionally
out of scope.
For native v2 calls, the runtime supplies the installed extension's trusted
authorization context; session permission modes do not change that authority.
