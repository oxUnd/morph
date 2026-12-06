# morph

![demo](misc/demo.png)

A terminal-native multimodal AI agent written in pure C. Orchestrates text, image, and video generation and understanding through a ReAct loop.

[中文文档与使用指南](docs/README.md)

## Features

- **Multimodal**: text chat, image generation/editing, and video generation under one entry point
- **ReAct engine**: automatic Thought → Action → Observation orchestration
- **Skills**: instruction packs discovered at startup and activated on demand
- **Extensions**: executable subprocess tools and native shared-library extensions
- **Managed shell**: `exec` parses each command, checks its program set and requested access against the active permission policy, and hands long-running work to the `background` tool
- **Dynamic tools**: create session JavaScript tools on the fly with `tool_create`
- **Scheduled tasks**: recurring or one-shot agent runs deliver to a persistent inbox
- **Local-first**: sessions and artifacts persisted to SQLite, replayable offline

Sandbox, platform policy, extension manifests, and nested-macOS testing: [docs/sandbox.md](docs/sandbox.md).

Bounded file reads, pagination, and encoding handling: [docs/file-read.md](docs/file-read.md).

Sorted directory listing and bounded pagination: [docs/file-list.md](docs/file-list.md).

Unicode decoding, validation, and terminal widths use vendored [utf8proc](docs/unicode.md).

## Windows

Windows 10 version 2004 (build 19041) or later, and Windows 11, x64.
Download and extract the Windows ZIP from [Releases](https://github.com/oxUnd/morph/releases/latest).
The Cygwin runtime is included; no separate Cygwin installation is needed.
Run in Windows Terminal 1.22 or newer for native image previews:

```powershell
.\morph.cmd setup
.\morph.cmd
```

Optional desktop shortcut:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\install-desktop-shortcut.ps1
```

## Build

Build with CMake ≥ 3.20 and a GCC or Clang toolchain with C11, C++17 and
scope-cleanup support. Install pkg-config and the development files for SQLite3,
libcurl ≥ 7.85 with asynchronous DNS, libuv ≥ 1.44, GNU Readline ≥ 8, zlib, libffi, libwebp, libxml2,
FreeType, HarfBuzz, libvips, Cairo and PangoCairo. A fresh checkout also needs
the MathJax source tree at the path shown below.

FastCGI Web video clipping also needs `ffmpeg` and `ffprobe` on the server PATH,
with the `fd` protocol, libx264 and AAC. The FastCGI API integration test requires
them and validates real clip encoding/decoding. Original uploads and browser
frame capture work without these executables. On macOS, use `brew install ffmpeg`.

On macOS, install the dependencies with Homebrew:

```bash
brew install cmake pkgconf sqlite curl libuv readline zlib libffi webp libxml2 \
  freetype harfbuzz vips cairo pango
```

The JS runner uses only Homebrew's libvips, Cairo and PangoCairo on macOS.
CMake discovers the Homebrew prefix and libvips dependencies, including keg-only
packages such as libarchive; no manual `PKG_CONFIG_PATH` export is needed.
Media paths use stable Homebrew `opt` links. After upgrading dependencies, rerun
`cmake -S . -B build` before rebuilding to refresh cached package metadata.

CMake fetches a pinned post-v0.1.0 nothing-tui revision, including native
text selection, draggable split views, resize pointers, view-owned animations,
grouped, searchable shortcut help with bold key labels, source-preserving tab
alignment, bounded application updates, clean Cygwin console startup, Windows
Terminal Sixel cell geometry, selection preservation across modifier key events,
semantic command shortcuts, explicit default-shortcut overrides, terminal capability
evidence, an interactive input self-test, and iTerm2 committed-text fixes. Use
`-DMORPH_NOTHING_TUI_SOURCE_DIR=/path/to/nothing-tui` to build with a local checkout
of that revision. [nothing-tui source](https://codeberg.org/oxund/nothing-tui/src/commit/54273016f9e4414cfc1672935703f24fd19e4835)

CMake also fetches [nothing-orm](https://codeberg.org/oxund/nothing-orm/src/commit/46115ce4b1cae9e1a9b68f52b1f8ebd85c4779a3)
from Codeberg at a pinned revision. SQLite is enabled by default. PostgreSQL
support is optional (`-DENABLE_POSTGRESQL=ON`) and requires libpq development
files. The pinned ORM provides typed Unix-time defaults and controlled
PostgreSQL identity maintenance. Dependency tests and examples are
disabled; regression hooks are built only when `BUILD_TESTS` is enabled.
All persistent models, schema changes, queries, transactions, imports and online
backups live in `src/persistence/orm/`. Runtime, agents, sync and frontends call
these model APIs; they do not use driver handles or execute SQL. Production
models use structured CRUD, query, schema, index and trigger APIs. Raw SQL is
limited to test fixtures and native trigger/default metadata required by the ORM.
The offline
`scripts/audit_session_sync.py` diagnostic uses the built or installed
`morph-session-sync-audit` helper.

Morph, nothing-tui and nothing-orm share one `nbase::nbase` target built from a
pinned post-v0.1.0 nothing revision under the MIT license. Morph uses nbase's HTTP backend
for buffered requests, streaming, multipart uploads and downloads, and its SSE
parser for model and MCP events. Source builds apply the POSIX process-group race
fix in `vendor/patches`; Cygwin builds also apply the executable-path patch there.
[nothing source](https://codeberg.org/oxund/nothing/src/commit/93e57eeb4855b262f5f5f1c702570c2d55972504)

Instance ownership and the optional mutable-global AST check: [docs/state-ownership.md](docs/state-ownership.md).

CMake fetches [morph-markdown](https://github.com/oxUnd/morph-markdown/commit/ba72882ac8671be2a5fd91db89605b561d879954)
at a pinned revision, including OSC 8 terminal hyperlinks with host-supplied
base directories, inline math line layout and Windows Terminal cell-size fixes.
No checkout under `fronts/` is required. To develop against a local checkout,
configure with
`-DFETCHCONTENT_SOURCE_DIR_MORPH_MARKDOWN=/path/to/morph-markdown`.

```bash
git clone https://github.com/oxUnd/mathjax-c vendor/mathjax-c
cmake -S . -B build
cmake --build build
cmake --install build --prefix /usr/local   # optional
```

On macOS, create a clickable terminal launcher after building:

```bash
python3 scripts/create-macos-app.py --binary build/bin/morph --output ~/Applications/Morph.app
open ~/Applications/Morph.app
```

The Kitty instance uses a dedicated single-window profile: its tab bar is hidden,
window/tab creation and split shortcuts are disabled, and its title is Morph.
Copy/paste, scrolling, font zoom and close/quit shortcuts remain available. Your
Kitty font and theme are retained; the overrides do not change your configuration
files or other Kitty instances. Exiting Morph closes its window and quits that
Kitty instance. Dock identity remains Kitty. This limits shortcuts, not every
terminal menu or external control entry point. iTerm2 and Ghostty keep
their normal behavior.

The launcher bundles its Dock/Finder icon from `misc/macos/Morph.icns`.
Double-click `Morph.app` in Finder or drag it to the Dock. Its opaque launch
window scans `~/.morph/*.toml` and remembers your last selected configuration,
including files selected with Choose Configuration…. On first launch it selects `config.toml`
when available. Workspace defaults to `~/Work`; Choose… selects or creates a
folder. Start Session passes the selected file and folder as `-c` and `-w`; Cancel exits.

The Terminal dropdown lists installed Kitty, iTerm2 and Ghostty applications.
It remembers your selection as soon as you change it and restores it next time,
including after cancelling the window. With one installed terminal, its name is
shown without a choice. If the remembered terminal is unavailable, the launcher
falls back in Kitty → iTerm2 → Ghostty order. Ready shows the selected terminal's
path, and Start Session opens that terminal. Check Again refreshes the installed
terminal list.

The macOS launcher’s New Configuration… menu action (Cmd+N) creates a private `.toml` file from
its bundled template based on `dev.toml` (without the personal iOS permission
profile) and opens a built-in plain-text editor. Edit
`provider`, `model`, `api_base`, and `api_key_env`; the last field is an environment
variable name, not an API key. Edit Configuration… opens the selected configuration. The editor
supports undo, Cmd+S, and Save & Use (Cmd+Return), which selects and reloads the
saved configuration. Invalid TOML can be saved as a draft but cannot be used.
Closing edited text prompts to save or discard; an externally changed file is
not overwritten. Close the editor before starting a session.
The configuration menu’s Move Configuration to Trash… action confirms before moving the selected config to
Trash, then selects another available config. Saved Keychain credentials remain.
Close the editor before deleting a config.
The launcher displays each full credential variable name above its input; long
names wrap instead of being truncated. Overflowing forms reserve space for
focus rings and scroll focused inputs into view during keyboard navigation.

If no supported terminal is installed, the app offers to install Kitty with
Homebrew. Apple Terminal is used only for dependency installation. iTerm2 may require macOS automation permission.

Selecting a config parses all nonempty `api_key_env` entries in its TOML tables
and arrays. The app silently checks variable names in the metadata of one grouped
Keychain item, without reading secret values or allowing authentication dialogs.
Repeated names share one key. If all required names are stored, the credential
form starts collapsed; missing names automatically expand it. Click the heading
to toggle. The window shrinks/grows with the form while keeping its top edge
fixed. The scrollbar appears only when fields exceed the visible area. Existing
keys have optional replacement fields: leave blank to keep the saved value.

The app stores all of its API credentials together as an encrypted JSON value in
one Keychain generic-password item: service `morph.app.credentials.v1`, account
current username. Only variable names are kept as nonsecret item metadata.
**Upgrading from the previous per-key storage requires entering the API keys once
in the App.** It deliberately does not read, migrate, overwrite or delete old
`morphctl.*` entries, avoiding their separate access-confirmation prompts. Those
entries remain available to `morphctl`; changing a key in the App does not update
the old CLI entries.

On Start Session, the app validates all missing/replacement fields, reads the existing
credential bundle at most once (zero reads when creating it initially), and saves
one updated bundle if needed. A config with literal `api_key` and no `api_key_env`
requires no Keychain access. Parse, read or save failures keep Morph from starting.
The refresh button retries; successful saves are retained if terminal startup later fails.
Only credentials required by the selected config are sent to the Morph process.

Credentials are handed to the terminal helper through a one-use Unix socket in
a private directory, never through arguments or regular files. Both peers verify
the user, executable path and code-signing identity. The helper rechecks the config
fingerprint, sets the process environment and execs Morph without any Keychain
query. The handoff has a total timeout and is removed on success, failure or
cancellation. The App waits for acknowledgement before exiting. Saved secrets are
never displayed, printed, saved into TOML/App resources or stored in preferences;
preferences retain only the config path and selected terminal identifier.

Keychain may still require unlocking or app-access approval for the single bundle
after clicking Start Session, but the app no longer reads separate items per API key.
Stable signing retains the App's identity across updates. The builder selects a
unique Developer ID Application certificate, falling back to a unique Apple
Development certificate. Use `--sign-identity <identity>` to select explicitly.
It fails rather than silently changing to ad-hoc signing; `--sign-identity -` is
an explicit test-build option and can cause approval to recur after updates.

Creating the launcher requires Swift from Xcode Command Line Tools and Python
3.11+. Omit `--binary` to build a distributable launcher that finds Morph through
the user's initialized login-shell PATH. `--binary` optionally prefers a local
executable while it exists. Remove the existing App before rebuilding.

The launcher immediately shows a window and checks Homebrew, Morph and Python
in the background on the Quick Setup page.
Missing Homebrew opens an installation guide at https://brew.sh; install it and
click Check Again. Missing Morph offers Install Morph…, running
`brew tap oxund/morph`, trusting only `oxund/morph/morph` and
`oxund/morph/morph-editor` with `brew trust --formula`, then running
`brew install oxund/morph/morph`. Older Homebrew versions without `trust` skip
that step. Custom `--formula` values use `brew install` directly. Missing Python
offers `brew install python@3.14`. Finish installation and click Check Again;
Start Session stays disabled until all dependencies are found. Cancel installation
or installation failure leaves this check in place. Closing the window exits.
The launcher
uses a Python 3.11+ interpreter from the resolved PATH, with the recorded build
interpreter as a final fallback.

If Kitty, iTerm2 and Ghostty are all missing, Install Kitty… runs
`brew install --cask kitty`. Check Again must find a supported terminal before
Start Session becomes available. Existing supported terminals are reused.

Quick Setup and New Session are separate pages in one window. Quick Setup shows
an environment stepper for Homebrew, Morph, the detected terminal (Kitty by default)
and Python. Completed steps turn green; the next missing step provides its
installation action. Check Again refreshes the status asynchronously.

When ready, the completed steps remain visible briefly, then the page slides
left to New Session without closing or repositioning the window. Configuration
scanning and saved-key checks finish before the session form appears. The page
transition keeps the window size fixed; larger key forms and expanded details
resize it smoothly. With macOS Reduce Motion enabled, the pages crossfade.
Action buttons stay at the bottom of each page.
A compact Ready status appears beside the New Session heading.
Click Ready to expand or collapse the environment details. The panel shows the
selected Homebrew, Morph and Python executable paths, the selected terminal
application path, and the shell used for the latest check. Paths are selectable for copying; long
paths wrap. Check Again returns to Quick Setup and refreshes all paths
asynchronously; a successful check advances to New Session again. Preview mode
labels these paths Simulated instead of presenting them as detected installations.

Environment checks initialize the account's default shell in an interactive
login session on a worker, with a 10-second total deadline and bounded output.
Startup banners are separated from environment data. zsh reads its normal login
and interactive startup files; bash follows its login-file rules and reads
.bashrc only if the login profile sources it. Other shells use their own startup
rules. The launcher does not source individual dotfiles itself.
Each Check Again refreshes the environment snapshot. Executables follow PATH
order (including ~/.local/bin when configured); /opt/homebrew/bin and
/usr/local/bin are appended as fallbacks. An explicit --binary remains preferred.
Python must pass a Python 3.11+ compatibility probe. Shell failure or timeout is
shown as an environment error with retry, rather than as a missing installation.
Configuration inspection and session execution reuse the resolved environment
and selected paths. Terminal startup uses a minimal /bin/sh bootstrap without
reloading shell profiles; the private launch channel restores the snapshot while
preserving terminal-specific variables such as TERM. Credentials remain on the
private channel and are applied last. No environment dump is stored on disk.
Aliases and shell functions are not executable dependencies.

The stepper connects numbered circles at their centers; completed connections
turn green. A compact accent-tinted task strip presents the next installation
and Check Again actions. Command details appear in its tooltip. Missing terminal
setup offers Kitty; an installed iTerm2 or Ghostty is named in its step.
For a safe UI demonstration, run `open -n Morph.app --args --preview-setup`.
Preview buttons advance simulated states without opening websites or installing
anything; session launch stays disabled in preview mode.


The configuration row’s `•••` menu groups Choose Configuration…, New
Configuration…, Edit Configuration… and Move Configuration to Trash…. Workspace
keeps its Choose… button. The collapsed API Keys row shows the saved key count;
routine ready hints are hidden until expanded. Errors and missing-key guidance
remain visible.

The launcher uses native AppKit forms, a workspace path control, and a disclosure
triangle. Short key forms are inline with space for complete focus rings; large
forms scroll. The File/Edit/Window menus provide standard editing shortcuts,
Cmd+O to choose a config and Shift+Cmd+O to choose a workspace. File selection uses
an asynchronous system sheet and reuses the panel within a launcher window.
Cancelling a sheet preserves the current selection. Configuration scanning runs
in the background. Start Session becomes Save & Start when entering new keys.

CMake exports `build/compile_commands.json` by default. The project `.clangd`
points clangd-based Vim LSP clients at that database, including the actual nbase,
nothing-tui, nothing-orm and generated-header paths from each CMake target.
For an existing build configured with compilation commands disabled, regenerate it:

```bash
cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```

Restart clangd in the editor after regenerating the database. If you use a different
build directory, update `CompileFlags.CompilationDatabase` in `.clangd` to match.

Runtime data lives in `../share/morph` relative to the executable's directory:
`build/bin/morph` uses `build/share/morph`, and `<prefix>/bin/morph` uses
`<prefix>/share/morph`. The user manual is `morph.txt` in that data directory.
The bundled `skills/morph-usage` resolves `../../morph.txt` from its own directory;
in a source checkout, `skills/morph-usage` resolves `../../docs/morph.txt` instead.

Windows x86-64 builds through Cygwin, runtime bundling, and Wine validation:
[docs/windows-cygwin.md](docs/windows-cygwin.md).

Run tests:

```bash
cmake -S . -B build -DBUILD_TESTS=ON
cmake --build build
cd build && ctest --output-on-failure
```

The PTY regression needs `pexpect` and `pyte`; CTest skips it when unavailable:

```sh
python3 -m venv /tmp/morph-pty-venv
/tmp/morph-pty-venv/bin/pip install pexpect pyte
cmake -S . -B build -DPython3_EXECUTABLE=/tmp/morph-pty-venv/bin/python
cmake --build build
ctest --test-dir build -R cli_pty_integration --output-on-failure
```

Concurrency checks, lock-order detection, independent ThreadSanitizer builds and
automatic timeout stack reports: [docs/concurrency-checks.md](docs/concurrency-checks.md).
With CMake 3.29+ and Python available, each discovered GoogleTest runs through a
120-second watchdog. `-DMORPH_TEST_TIMEOUT_SECONDS=SECONDS` changes that build-time
deadline. Older CMake retains a CTest deadline; use the concurrency runner for
stack capture. Diagnostics are written beneath `build/concurrency/`.

## Configuration

Setup chooses model-specific token budgets and timeout values. See the
[setup model defaults](docs/setup-model-defaults.md) for the verified provider
limits, reasoning settings and media presets.

Run `morph` in a terminal with a missing config to start setup. Choose a role, review
its required models and any optional capabilities, then save. Setup exits after
saving. Start Morph again with the same config to begin a conversation. Use
`morph setup` to edit an existing configuration with a backup.
[Setup and reconfiguration](docs/setup.md)

API keys already in environment variables are detected; you can paste a key to
save in `api_key` or name an `api_key_env` instead. Non-interactive runs
(`-p`, JSON events) do not prompt — create the config first or copy the example:

```bash
mkdir -p ~/.morph
cp config.toml.example ~/.morph/config.toml
export OPENAI_API_KEY=sk-...
```

Setup offers OpenAI, Volcengine, DeepSeek and custom endpoints. Adapter support varies by model role. See [setup model defaults](docs/setup-model-defaults.md).

### PostgreSQL storage

Build with `cmake -S . -B build-postgresql -DENABLE_POSTGRESQL=ON`, then
`cmake --build build-postgresql`. SQLite remains available for local databases
and sync metadata. Configure the business database in the same TOML used by the
CLI or the independent FastCGI Web store:

```toml
[database]
driver = "postgresql"
url_env = "MORPH_DATABASE_URL"
tls_mode = "verify_full"
connect_timeout_ms = 5000
query_timeout_ms = 30000
```

FastCGI applies these settings to its independent Web store. Its per-user
runtime stores remain SQLite; see [FastCGI storage and isolation](src/sapi/fastcgi/README.md#storage-and-user-isolation).

Set `MORPH_DATABASE_URL` in the process environment to a PostgreSQL URL. Credentials
are resolved once and retained by an owned connection configuration; background
workers and child runtimes inherit that configuration. Database URLs are not
expanded as file paths or printed in logs. TLS modes are `verify_full` (default),
`verify_ca`, `require`, and `disable`; `ca_file`, `cert_file`, and `key_file` accept
certificate paths. Use `disable` only for a local isolated test server.

The configured database role must own its application schema or have the permissions
needed to create and migrate tables, indexes, trigger functions, and identity
sequences. Startup applies migrations transactionally. Each database owner retains
one serialized connection; PostgreSQL write transactions update a shared guard
row so existing read/modify/write operations retain their single-writer guarantees.
The execution runtime and workspaces currently belong to one host. Adding a second
execution host requires instance heartbeats and workspace routing.

File sync continues to synchronize configured files and attachments; it omits the
legacy `data.db` primary database entry when PostgreSQL is selected. PostgreSQL
backup and restore use database administration tools rather than the SQLite file
snapshot mechanism. Existing SQLite conversation snapshots can be imported into
PostgreSQL through the normal conversation import service, with ID mapping,
transactional rollback, and revision-based duplicate detection.

Run real PostgreSQL regressions against a dedicated disposable database:

```sh
cmake -S . -B build-postgresql -DENABLE_POSTGRESQL=ON \
  -DMORPH_TEST_POSTGRESQL_URL="$MORPH_TEST_POSTGRESQL_URL"
cmake --build build-postgresql
ctest --test-dir build-postgresql -R postgresql_integration --output-on-failure
```

The PostgreSQL suite is registered only when that URL is configured. It requires a
reachable test database and fails on connection errors; it does not skip tests.
Its local test connection disables TLS. The normal SQLite suite remains registered
in the same build.

## Usage

```bash
./build/bin/morph
```

- `-c <path>`: config file
- `-w <path>`: working directory
- `-p <prompt>`: run one prompt and exit
- `-s <name>`: select or create a named session (with `-p`, reuse the conversation)

Run `morph resume` to open the session list immediately, or `morph resume <name|id>`
to enter an existing session directly. `/resume` opens the same list during chat;
`/resume <name|id>` and `/switch <name|id>` also restore the conversation. Interactive
resumes (including `-s`) restore saved user messages, answers and tool summaries to
the interactive conversation feed, including messages removed from the active model context by
compression. Restoring history does not call the model or execute saved tools.
Sessions remember their working directory: `morph resume <name|id>` restores it
automatically, and an explicit `-w` overrides and rebinds it.
See [session history](docs/cli-history.md) for display and inspection details.

Use `/rewind` to restore code, conversation, or both to a saved turn checkpoint.
See [checkpointing](docs/checkpointing.md) for captured edits, conflict handling,
retention, and the explicit non-interactive commands.

Manage MCP servers and skills directly from the shell, without starting a chat
or configuring a model:

```bash
morph mcp add filesystem -- npx -y @modelcontextprotocol/server-filesystem /tmp
morph mcp add docs --transport http https://example.com/mcp
morph mcp list
morph mcp test docs

morph skills add owner/repo --list
morph skills add owner/repo --skill review
morph skills add git@github.com:owner/repo.git --skill review -g
morph skills update review
morph skills remove review
```

Skills install into the current working directory's `.agents/skills/` by default;
`-g` selects `~/.morph/skills/`, or the configured `[skill].dir`. Project skills
take precedence over user skills. Git sources support `--path` and `--ref`;
local directories also work. `morph skill` aliases `morph skills`.
See [the management command reference](docs/cli-management.md) for selection,
update protection, configuration scope, and all options.

The prompt stays editable while the agent runs. Enter submits a
requirement adjustment for the next loop boundary. Esc applies queued input immediately.
With no queue it interrupts a background wait or cancels the turn. Ctrl+C cancels the turn and stops its commands. Ctrl+J inserts a newline.
Ctrl+T opens the turn's full-screen tool transcript. Pasted and typed
image paths become `[IMAGE#1]` chips (Backspace removes one); `/render <path>`
previews, `/image <path>` attaches.

`/memory` opens the memory inspector: your preferences, saved facts, reusable
tips, past work, unapplied settings, memory updates and a reply memory preview.
Use Up/Down to select a section and Enter to open it. `/` searches; Esc returns
to the section list, then to chat.
The text model uses compact summaries and a memory directory, reading details
on demand; learning and summary updates run in two background stages.
`/memory retry` retries failed updates. `/memory show` retains the text view. See [memory and search](docs/memory.md).

`/copy` copies the current session's latest assistant answer as Markdown, including
code blocks and original whitespace. It also works after resuming a session.
macOS uses `pbcopy`; Linux uses `wl-copy`, `xclip` or `xsel`. Remote terminals can
receive an OSC 52 request, with an explicit unconfirmed-copy receipt.

## Extensions

Extensions install under `[ext].dir` (default `~/.morph/exts`):

```bash
/ext install github:owner/repo
/ext install github:owner/repo@v1.2.0
/ext install github:owner/repo//exts/foo
/ext install https://github.com/owner/repo/tree/main/exts/foo
```

Source format: `github:<owner>/<repo>[@ref][//subdir]`. A package contains
`manifest.toml` or `morph-ext.toml` with `name`, `version`, `type`, `entry`, and
optional `[build] command` (run only after confirmation unless `--yes`).

For implementation, manifests, nbase API discovery, native host-symbol linking,
standalone builds, and verification, see the
[extension development guide](docs/extension-development.md). The bundled
`morph-ext-development` skill follows this guide and includes an offline copy.

## Permissions

`/permissions` opens the permission picker in the input area, keeping the
conversation visible. Applications compose three independent settings; the
default is Ask for approval:

| Preset | access | approval | reviewer |
| --- | --- | --- | --- |
| Ask for approval | workspace | on_request | user |
| Approve for me | workspace | on_request | model |
| Full Access | full | never | user |
| Read Only | read_only | on_request | user |

`/permissions mode auto` selects a preset. `/permissions set read_only never user`
selects a custom policy. Changes save to the active configuration and update the
idle runtime; active turns, subagents or process sessions must finish first.

The status bar shows the applied mode as `perm: ask`, `auto`, `full`, or
`read_only`; custom policies include their three dimensions at standard widths.
`/permissions status` reports the effective policy, and `list`, `revoke`, `clear`
retain persistent grant management. Read Only can request explicit upgrades;
`approval=never` rejects requests outside existing authority. Automatic review
uses an isolated model client and falls back to human review on failure or defer.

See [the design](docs/permissions-design.md) and
[acceptance evidence](docs/permissions-acceptance.md) for integration and migration.

[Guardrails and task evidence](docs/guardrails.md) describes final-answer validation,
artifact checks, optional completion verification and contextual action monitoring.

## Layout

```
src/
  permission/   Shared access/approval/reviewer policy, grants and review routing
  agent/        ReAct loop, context compression, tool dispatch
  agent/tools/  Built-in tools (credits, memory, img_gen, vid_gen, ...)
  runtime/      Process-level owner: lifecycle, sessions, turns, tasks, MCP
  exec/         Managed process sessions behind the exec and background tools
  event/        Unified event sink shared by all frontends
  js_runner/    Embedded QuickJS runtime for dynamic tools
  persistence/orm/  All persistent models, queries, schema and database maintenance
  models/       LLM / image / video backends
  skill/        Skill discovery, parsing, and activation
  sync/         Session synchronisation
  sapi/         Front-ends: CLI and FastCGI
  ext/          Ext loading and management
  sandbox/      Sandboxed ext execution
  ipc/          JSON-RPC
  render/       Markdown / image / video terminal rendering
build/_deps/    CMake-managed dependency sources and builds (including morph-markdown)
exts/           Example exts (manifest.toml + entry script)
vendor/         Third-party sources, assets and downstream patches (cJSON, stb, MathJax)
```

See the [documentation index](docs/README.md) for feature guides and [AGENTS.md](AGENTS.md) for development conventions.

Lifecycle command hooks and review/trust configuration: [Hooks](docs/hooks.md).
