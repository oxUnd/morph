# morph-fastcgi

A FastCGI HTTP/SSE adapter over the public Morph runtime client protocol.
For browser workflows and the shipped user manual, see
[morph-fastcgi.txt](../../../docs/morph-fastcgi.txt).
It speaks FastCGI, not HTTP: put nginx, Apache or another FastCGI gateway in
front of it. The supplied Web application consumes this API.

On macOS, `brew install oxund/morph/morph-fastcgi` installs the standalone
console. Use `morph-web start` or click **Start Web** in Morph.app.
See `*morph-web-macos*` in the [Web manual](../../../docs/morph-fastcgi.txt)
for setup, status checks and existing deployments.

## Build and verification

Install libfcgi, libuv 1.44 or newer and the prerequisites in the root [build guide](../../../README.md#build).

```sh
cmake -S . -B build -DBUILD_FASTCGI=ON
cmake --build build --parallel
ctest --test-dir build -N -R '[Ff]ast[Cc][Gg][Ii]'
ctest --test-dir build -R '[Ff]ast[Cc][Gg][Ii]' --output-on-failure
```

For a dedicated disposable PostgreSQL Web database, build with
`-DENABLE_POSTGRESQL=ON` and run the registered control integration test with
`MORPH_FCGI_TEST_DATABASE_URL=postgresql://...` in its environment. That test
covers login token persistence/revocation, quota, session mappings, execution,
approvals, replay and process restart through the real API. Use a fresh database
for each integration run.

The SSE integration test runs the real executable with a local mock model.
To test a larger number of subscribers, give the test and its child process
enough file descriptors. For example, in a shell that permits this soft limit:

```sh
(ulimit -n 16384 && python3 tests/test_fastcgi_streams.py build/bin/morph-fastcgi --connections 10000 --workers 8)
```

This opens Unix sockets in bursts against one session, checks heartbeats,
broadcasts a turn and exercises recovery and slow readers. It overrides
capacity only for its disposable server. Measure API throughput and reverse
proxy capacity separately.

With nginx on `PATH`, `fastcgi_api_integration` also exercises a paused video
reader through a temporary Unix-socket gateway. It checks the entire range
after a six-second pause, beyond the FastCGI socket write timeout.

On macOS, the system libcurl 8.7.1 can fail in `curl_multi_poll` with high
descriptor numbers. Symptoms include a received `turn_start` followed by an
OS error before the model receives a request. Use a poll-capable build such
as Homebrew curl (tested with 8.23.0). For a fresh build directory:

```sh
curl_prefix="$(brew --prefix curl)"
PKG_CONFIG_PATH="$curl_prefix/lib/pkgconfig:$PKG_CONFIG_PATH" cmake -S . -B build-web -DBUILD_FASTCGI=ON -DCURL_ROOT="$curl_prefix"
cmake --build build-web --target morph-fastcgi
otool -L build-web/bin/morph-fastcgi
```

## Runtime boundary

FastCGI uses `runtime_client_request_copy`, `runtime_client_receive` and
`runtime_client_reply_copy`. Session CRUD, model selection, history, execution,
steering, cancellation and human interactions belong to runtime. The frontend
never calls `runtime_execute_turn` or constructs per-turn runtime replicas.
Administrator token statistics have one explicit exception: the ORM usage
projection reads only `credit_events` through a read-only connection, without
initializing runtime or changing core tables. An authenticated session retains its
runtime client after completion so background and child events remain observable.

Runtime events are translated into Web SSE events. Unmapped events retain the
complete runtime envelope in `runtime_event`; primary and child agent identities
are preserved. Web media URLs are presentation data: they are not written back
into core conversation history.

The independent Web store contains users, hashed login tokens, session ownership
mappings, quotas, artifact registrations and Canvas data. All database operations,
transactions and database locking live in `src/persistence/orm/fcgi_*` and use
structured ORM APIs. Frontend mutexes protect only in-memory clients, requests
and replay state.

The Web New chat action omits `name` from `POST /api/sessions`, letting runtime
generate a unique name. The sidebar and conversation header present these as
New chat. Repeated and concurrent creation therefore support multiple sessions;
each has its own history and event stream. Different sessions may execute
concurrently within the user's turn quota. Explicit API names remain unique;
creating another session with the same explicit `name` returns 409.

## Storage and user isolation

`MORPH_FCGI_DB` is the Web database, default `/var/lib/morph/web.db`. It must not
be a CLI/core database. Startup rejects a database containing the core session
schema. `[database]` configures this Web store, including PostgreSQL when built
with `-DENABLE_POSTGRESQL=ON`. Use an independent PostgreSQL database/schema.

The runtime public client contract leaves host visibility checks to the adapter.
FastCGI checks its own ownership mapping on every session endpoint and binds an
explicit authenticated identity/capability mask to each runtime client. Each user
has a separate runtime owner, SQLite core store and workspace under:

```
<MORPH_FCGI_RUNTIME_DIR>/<user-id>/core.db
<MORPH_FCGI_RUNTIME_DIR>/<user-id>/workspace/
```

Runtime owns initialization and writes in these core stores. Administrator token
statistics use a separate read-only ORM projection of the credit ledger; other
core persistence stays behind the runtime protocol. Runtime owns session execution engines and
worker scheduling. Per-user stores prevent history and memory queries from
crossing Web identities without changing core. FastCGI makes a private 0600
runtime configuration snapshot with `database.driver = "sqlite"`; this does not
change the original config. Consequently a PostgreSQL Web store still uses
isolated SQLite runtime stores. Model, skill, extension, MCP and permission
settings otherwise come from the selected config. Supplied session working directories must stay within that user's workspace.
Explicit session model IDs
are honored within the configured text connection; after a service restart,
runtime uses its configured model according to its normal model-selection policy.

Generated files use `<MORPH_FCGI_OUTPUT_DIR>/<user-id>/`. Artifact registration
accepts only the authenticated user's subtree. Downloads check artifact ownership
and canonical paths. The process retains at most 64 user runtime owners and 256
session controller clients; saturation returns 503. Deleting a session retires
its controller. Deploy one process per Web/runtime state tree; replay and live
controllers are process-local.

Before moving an existing deployment, follow the
[Web maintenance guide](../../../docs/web-maintenance.md). Move each session's
working directory and its existing memory project binding together. Verify a
new turn in a previously bound session before accepting the migration.

## Run

```sh
export MORPH_FCGI_LISTEN=unix:/tmp/morph-fastcgi.sock
export MORPH_FCGI_DB="$HOME/.morph/web.db"
export MORPH_FCGI_RUNTIME_DIR="$HOME/.morph/web-runtime"
export MORPH_FCGI_CONFIG="$HOME/.morph/config.toml"
export MORPH_FCGI_OUTPUT_DIR="$HOME/.morph/output/fastcgi"
export MORPH_FCGI_LOG_FILE="$HOME/.morph/log/fastcgi.log"
# Match api_key_env in the config:
export OPENAI_API_KEY="..."
./build/bin/morph-fastcgi
```

Use environment-based API keys. The runtime directory is private (0700); the
service user must be able to create its Web database, runtime and output roots.
SIGINT/SIGTERM stops accepting requests and wakes frontend waits. Runtime closes
its own workers and active operations before dependent state is released.
Accepted sockets have five-second read/write timeouts, including stalled SSE
clients. The HTTP gateway should also enforce body and request time limits.

### Environment

| Variable | Default | Meaning |
|---|---|---|
| `MORPH_FCGI_LISTEN` | `unix:/run/morph-fastcgi.sock` | `unix:/path`, `:port`, `host:port` |
| `MORPH_FCGI_DB` | `/var/lib/morph/web.db` | Independent Web SQLite path; `[database]` can select PostgreSQL |
| `MORPH_FCGI_RUNTIME_DIR` | `<MORPH_FCGI_DB>.runtime` | Private runtime state root |
| `MORPH_FCGI_CONFIG` | `~/.morph/config.toml` | Selected config |
| `MORPH_FCGI_OUTPUT_DIR` | `~/.morph/output/fastcgi` | Parent of per-user output directories |
| `MORPH_FCGI_LOG_FILE` | `/tmp/morph-fastcgi.log` for runtime logging | Log file |
| `MORPH_FCGI_WORKERS` | `128` | Short request workers, clamped to 1–512 |
| `MORPH_FCGI_STREAM_THREADS` | `32` | SSE workers, clamped to 1–256 |
| `MORPH_FCGI_STREAM_QUEUE` | `256` | Additional SSE connection slots beyond the worker count, clamped to 1–65536 |
| `MORPH_FCGI_TRUST_HDR` | unset | Trusted proxy identity header |
| `MORPH_FCGI_ALLOW_SIGNUP` | unset | Invitation-only signup enabled; set `0` to close registration |
| `MORPH_FCGI_TURN_STALE_SECONDS` | `120` | Stale Web quota reservation expiry |

The former `MORPH_FCGI_RUNTIME_WORKERS`, `MORPH_FCGI_RUNTIME_MIN_WORKERS`,
`MORPH_FCGI_RUNTIME_MAX_WORKERS`, `MORPH_FCGI_RUNTIME_QUEUE_MAX`,
`MORPH_FCGI_RUNTIME_WAIT_SECONDS`, `MORPH_FCGI_RUNTIME_IDLE_SECONDS`,
`MORPH_FCGI_EVENT_RETENTION_DAYS` and `MORPH_FCGI_ACTION_RETENTION_DAYS` no longer
control this adapter. Runtime owns execution scheduling; events/actions have no
SQL transport or retention table.

## Authentication

Initially only `GET /api/health` and `POST /api/install` are available. Install
creates the first administrator. Later registrations require a valid ORM-managed
invitation. Set `MORPH_FCGI_ALLOW_SIGNUP=0` to close registration; unset or `1`
enables invitation-only registration. Legacy `MORPH_FCGI_SIGNUP_CODE` values no
longer authorize registration.
Usernames accept 3–63 ASCII letters, digits, underscores, hyphens or dots.
Passwords must contain at least eight UTF-8 bytes. The account form checks these
requirements before submission and displays server explanations for rejected
requests.
The public homepage at `/` uses the supplied pencil illustration; **Sign in**
and **Open workspace** open `/signin`. Protected deep links still request
authentication at their original destination. The compact account form supports
sign-in, first installation and invitation-based registration, with the existing
`misc/morph-logo.png` brand asset. An information icon accompanies the sign-in
reminder. The browser keeps
the raw token in `localStorage`; the Web database keeps its hash and validation
metadata as described below.

The Morph icon and wordmark link to `/` when signed out and `/workspace` when
signed in, including the mobile header and sidebar. Brand navigation closes an
open mobile sidebar. `/workspace` stays on the workspace homepage even with
existing sessions; the signed-in `/` entry retains recent-session restoration.

Homepage and workspace light styles share the semantic tokens in
`web/src/styles.css`: off-white pages, white input/popover surfaces, mist-gray
sidebar/code surfaces, deep teal primary/hover/focus states, and distinct error
and warning colors with text or icon cues. Existing dark-theme tokens and the
sidebar theme switch are retained.

Authentication uses, in order, a configured trusted proxy header, Bearer token,
or HTTP Basic authentication. A trusted proxy must strip incoming identity
headers before injecting its own. It resolves to an existing enabled Web user.

`POST /api/login` with Basic authentication returns a random token valid for
24 hours. Only its SHA-256 hash and identity/expiry metadata are stored through
ORM. `POST /api/logout` revokes it in the Web store. Every authenticated request validates the stored
credential and current enabled account/role; no stale role/token cache is used. Tokens
survive ordinary restarts. No login token files are created under `/tmp`.

## API surface

| Method | Path | Contract |
|---|---|---|
| GET | `/api/health` | Setup, request metrics, `runtime.users` / `runtime.sessions` |
| POST | `/api/install` | `{username,password}`; setup only |
| POST | `/api/signup` | `{username,password,invitation_code}`; invitation required (`signup_code` accepted as a compatibility field) |
| POST | `/api/login` | Basic credentials → Bearer token |
| POST | `/api/logout` | Revoke Bearer token |
| GET | `/api/me` | Current enabled account identity and authoritative `role` |
| GET | `/api/admin/users` | Administrator-only paginated user list |
| GET | `/api/admin/usage` | Administrator-only total/per-user token usage, daily series and yearly heatmap; `limit`, `offset`, `from`, `until`, `year` |
| PATCH | `/api/admin/users/:user` | Administrator-only `{role?,disabled?}`; last enabled admin protected |
| GET / POST | `/api/admin/invitations` | Administrator-only list / batch generation |
| PATCH | `/api/admin/invitations/:invite` | Administrator-only `{enabled}` |
| GET | `/api/admin/invitations/:invite/uses` | Administrator-only registration history |
| GET | `/api/me/quota` | Web quotas; core billing is not queried (`credits.available=false`) |
| POST | `/api/sessions` | `{name?,model?,workdir?}` → session metadata with Web `id` |
| GET | `/api/sessions` | Owned metadata, optional `q` for literal current name search, `limit` (1–200), `offset`, `has_more` |
| GET / PATCH / DELETE | `/api/sessions/:id` | Runtime metadata/lifecycle; mutation while active returns 409 |
| GET | `/api/sessions/:id/messages` | Runtime history; `limit` (1–500), `before` sequence cursor |
| GET | `/api/sessions/:id/jobs` | Current conversation's live and retained process metadata |
| GET | `/api/sessions/:id/jobs/:job` | One process with retained stdout/stderr and exit state |
| GET | `/api/sessions/:id/agents` | Current conversation's sub-agent roster and activity |
| GET | `/api/sessions/:id/agents/events?agent_id=<encoded-path>` | Child event snapshot and atomic sequence frontier |
| POST | `/api/sessions/:id/turns` | Nonempty string `{prompt}` → 202 `{accepted,turn_id,status,...}` |
| POST | `/api/sessions/:id/actions` | Targeted execution controls and interaction replies |
| GET | `/api/sessions/:id/events` | SSE with optional `Last-Event-ID` |
| GET | `/api/sessions/:id/files` | File manager directory page with `root?`, `path?`, `offset?`, `limit?`, `snapshot?`, `newest?` |
| POST | `/api/sessions/:id/files?name=...` | Raw `application/octet-stream` upload (64 MiB), returns file metadata (201) |
| GET, POST | `/api/sessions/:id/files/tags` | Read or conditionally replace the owner's tag catalog |
| GET | `/api/sessions/:id/files/state` | Revisions, pending uploads, background job and Trash |
| POST | `/api/sessions/:id/files/commands` | Submit a versioned file command |
| GET | `/api/sessions/:id/files/jobs/:item` | Poll progress and results |
| POST | `/api/sessions/:id/files/jobs/:item/cancel` | Request cancellation |
| POST | `/api/sessions/:id/files/uploads` | Start or resume a chunked upload |
| POST | `/api/sessions/:id/files/uploads/:item` | Append a chunk, finish or cancel |
| POST | `/api/sessions/:id/files/transfer` | Copy or move versioned entries, returning ordered per-item outcomes |
| GET | `/api/sessions/:id/files/mentions` | Registered Chat uploads and artifacts with `uploads?`, `artifacts?` and `limit?` |
| GET | `/api/sessions/:id/files/meta` | File metadata by `root?` + `path`, or `artifact` ID |
| GET | `/api/sessions/:id/files/media` | Actual image/video dimensions and video stream details; optional exact `version` |
| GET | `/api/sessions/:id/files/content` | Authenticated binary download using the same reference |
| GET | `/api/sessions/:id/artifacts` | Owned registered artifacts |
| GET | `/api/artifacts/:artifact/meta` | Owned artifact metadata |
| GET | `/api/artifacts/:artifact` | Owned artifact binary |
| GET | `/api/canvas/:id` | Document, revision, role, members, comments |
| PUT | `/api/canvas/:id` | Transactional full write; If-Match required |
| POST | `/api/canvas/:id/members` | Owner grants viewer/editor/remove |
| POST | `/api/canvas/:id/comments` | Attributed board/item comment |
| GET | `/api/canvas/:id/files/:item` | Confined exact shared file card |
| GET | `/api/canvases/shared` | Boards shared with signed-in account |
| GET | `/api/sessions/:id/canvas` | Canvas nodes |
| POST | `/api/sessions/:id/canvas/nodes` | Add a node |
| PATCH | `/api/sessions/:id/canvas/nodes/:node` | Patch a node |

History pages use `order="newest_first"`, `sequence_no` / `id` and
`next_before_sequence`; these are runtime history sequences, not SQL message row
IDs. Core history remains authoritative across restarts. The model `"default"`
in session creation is a compatibility alias for the configured model.

There is one primary turn per session. Another start while active returns 409;
there is no second FastCGI FIFO or runtime pool. To steer, submit `prompt` as an
action with the expected `turn_id`. An accepted start reserves Web quota;
rejected admission releases its reservation and refunds its daily charge.
Cancellation does not undo completed side effects or model usage.

### Actions

```json
{"type":"cancel","payload":{"turn_id":"turn_..."}}
{"type":"prompt","payload":{"turn_id":"turn_...","text":"Use another approach"}}
{"type":"answer","payload":{"request_id":"interaction_...","answers":["A"]}}
{"type":"progress","payload":{"request_id":"interaction_..."}}
{"type":"approve","payload":{"request_id":"interaction_..."}}
{"type":"always","payload":{"request_id":"interaction_..."}}
{"type":"reject","payload":{"request_id":"interaction_..."}}
```

Questions and approvals expose their runtime interaction ID as `data.request_id`.
Replies use that exact ID. Stale, repeated or wrong-session replies are rejected;
they are never stored for a future operation. Every cancel/steer names its
expected turn, so delayed controls cannot affect a replacement. Optional question
progress disables its runtime idle timeout. Required questions still require an
answer; preselection and timeout are not human approval.

Malformed JSON/types return 400, oversized JSON bodies return 413 (4 MiB limit),
quota exhaustion returns 429, busy/stale controls return 409, capacity/shutdown
returns 503 and bounded request waits expire with 504. A 202 reports runtime
admission; completion/result/persistence status arrives in `turn_end`.

## Streaming and recovery

Live delta events are never written to a Web database. A process-wide memory
ring retains at most 4096 records / 16 MiB. SSE reads directly from this ring,
sends heartbeats every 15 seconds, and reconnects after a one-hour lifetime.
After the adapter authenticates a subscription, a dedicated libuv loop
owns the socket, disconnect detection, writes and timers. A session index wakes
only the affected subscribers. Workers prepare snapshots, recheck identity and
read up to 32 events per pass, yielding after reaching 256 KiB. An individual
event or snapshot can exceed this threshold. Each connection writes one FastCGI
record at a time. A write that fails to finish in five seconds closes the stream.
The proxy must close the upstream socket on client abort.

Open streams are capped at the sum of the stream thread and queue settings.
Excess requests get a retryable 503. Size proxy connections and file descriptor
limits for both sides of each proxied stream, with room for other requests.
Large records and eviction produce an explicit replay gap.

Initial connections receive `ready` and `snapshot`. The snapshot includes runtime
turn state, stream preview, history and pending interactions. Both `snapshot`
and `canvas.updated` report `canvas_has_content` for the saved board. FastCGI
stores the flag with the document and backfills existing boards on upgrade.
The header needs no separate workspace request. FastCGI attaches
registered artifacts to their originating tool-result history messages. The file
inventory is not appended to the transcript. The browser renders this association
and deduplicates live artifact deliveries by artifact ID; it does not infer file
ownership from the current turn. Artifacts without a recorded origin remain in
the file manager. Both the messages API and snapshot use this backend association.
Only runtime artifact events register new outputs; mentioning an existing image
in final Markdown does not register or announce another generated artifact.
Reconnections with a retained `Last-Event-ID` replay subsequent records. An
expired cursor or service restart emits `resync_required` and a fresh snapshot.
Clients deduplicate by runtime sequence and recover history from the runtime API;
they must not assume token-by-token replay survives restart. Runtime client
queue overflow similarly resubscribes and obtains a snapshot.

Common SSE names are `turn_start`, `thought`, `reasoning`, `tool_call`,
`tool_stream`, `tool_result`, `reflection`, `final`, `turn_end`, `artifact_ready`,
`ask_user`, `approval_required`, `operation_approval_required`,
`interaction.resolved`, `auth_required`, `runtime_event`, `snapshot`,
`resync_required` and `error`. Payloads preserve turn/agent identity and sequence.

## Upgrade from the shared database implementation

Stop the old service and keep its database backup. Select a new Web database and
private runtime root before starting this version. A legacy shared database is
rejected; the adapter does not rewrite, delete or automatically migrate core
history. Old `/tmp/morph-sess` credentials are not imported: sign in again.
Web user/ownership data and runtime stores must be backed up together for this
version. Keep credentials private. Do not point `MORPH_FCGI_DB` at a CLI database
to share history; such integration must use runtime APIs.

## Deployment files

`web/deploy/nginx.conf`, `morph-fastcgi.service` and `Dockerfile` provide examples.
Disable FastCGI buffering for SSE and pass Authorization/Last-Event-ID through.
Install the runtime data tree and `morph-js-runner` alongside the server for
bundled prompts, skills, dynamic tools and authenticated image thumbnails.
The runner needs libvips with WebP encoding. See the Web manual for the
`files/content?thumbnail=256` option and cache limits. Native installation:

```sh
cmake --install build --prefix /usr/local
```

### Web conversation workflow

**Create** and **Create from selection** send a regular turn with the optional
boolean `canvas_create: true`. Chat is instructed to inspect the board, honor
requested output types and quantities, and infer missing details from the
brief, conversation and canvas without expanding the scope unnecessarily.
Chat then identifies required inputs. A shared theme alone implies no edge.
Chat batches cards and their connections through `canvas_create`, immediately
queues them through the same execution service as Generate via `canvas_run`
and binds ready steps to Chat workers or handles one output directly.
History shows the original brief. The Create menu opens typed generation
settings. Only recorded edges gate claims. A
dependent video receives the resolved image in `reference_images` when
claimed. Independent steps can run in parallel.
A step exposes its prompt, references, current
result and run/stop controls directly. **Revise** includes the selected previous
result as input. **Versions** compares any two text/media results and source
prompts; current selection invalidates downstream completed steps. **Finals**
provides original-file preview/download, text copy and use-in-message. Final
choices persist independently of subsequent runs. Full-canvas owner views link
back to chat for execution/approvals; shared members cannot execute models.

Generation `versions` store `id`, `prompt`, `created_at`, optional `turn_id`, and
one `file_id` or `text`; `active_version`/`final_version` reference retained IDs.
Results remain confined file items for authorization/history, grouped inside the
owning creation step by board/raster presentation. Legacy outputs derive versions
without writes on opening. Artifact/root/path aliases consolidate visually;
distinct paths are retained. Ordinary chat artifact collection is opt-in
(`autoCollect` defaults false); workflow results always belong to their step.
The 300-visible-object/3,000-file/8-MiB limits and a 300-version-per-step limit apply. Completed
files remain in the conversation if layout persistence or a limit rejects them.

After upgrading, refresh existing browser tabs before editing versioned steps.
The server rejects outdated clients that omit retained version arrays, preventing
silent history loss. Current clients use an explicit empty array for a deliberate
history reset (including undo); deleting a step remains an explicit board edit.

Conversation, agent-feed, Canvas and Files top bars share `PanelHeader`, with a
fixed 60 CSS px height, single-row layout, matching padding and bottom borders.
Long titles truncate; title-edit failures appear below the bar without resizing it.
On compact canvases, batch run and sharing remain available in Canvas options;
Create, Finals and Close stay on the single-row top bar.
Generation cards keep a compact status/action row; its chevron folds the prompt,
references, revision and final-choice controls. Existing results start collapsed
and new steps start expanded; explicit choices persist while mounted. Folding
does not save transient state, remount previews or cancel generation. Image cards
fit the loaded image's aspect ratio plus visible controls. Folding, expansion and
image-version changes update the displayed height, connections, selection bounds,
minimap and Fit. Measurement preserves stored positions/widths; image resize
handles scale the width proportionally.
Errors and Stop remain visible, with version review and Generate in the compact
row. Canvas buttons, notes, menus, properties and creation forms share a denser
type/spacing scale with smaller corners and tighter padding. Version review uses
a compact two-column layout with proportionate images and scrollable long text;
X or Escape closes it without starting a canvas selection or drag.
The selection toolbar stays on one row, uses icon actions
when narrow and never wraps its selection count. Coarse pointers keep larger
hit targets; shared permissions and the common 60 px panel header are retained.
The first view fits the board up to 100%. The browser remembers zoom and
pan separately for each conversation. These preferences stay local and do
not change the shared board. Adding, duplicating and editing cards preserve
the view. Locating a card pans only as needed, keeping the current zoom.
Tidy layout can zoom out to contain the board. Use Fit all or Fit selection
to deliberately refit the view, including zooming in on small boards.

Zoom buttons select the next fixed level (15%, 25%, 50%, 100%, 200%, 300%).
The editable percentage accepts decimals and an optional % sign; Enter or blur
applies it, Escape cancels, and invalid/empty text restores the current value.
Values are bounded to 15%-300%. Numeric/button zoom preserves the viewport
center, while Control/Command-scroll retains cursor-centered zoom and Fit all
continues to fit the board.

All card kinds use `CanvasCard`: the same 24-world-pixel title bar, 10-pixel
text, type icons, hover titles, contextual drag grips and selection/resize frame.
Card moves use the final pointer release position even when the browser
coalesces intermediate move events. Images omit the redundant badge; exports share the title dimensions. File clicks
(**Open file** for HTML cards) open the existing file manager on the right, in conversation and full-canvas views.
Owners keep normal file browsing/actions; shared viewers/editors use the same
panel with only board references and exact-card reads. Shared HTML/Markdown shows
source without resolving other files; revocation clears an open preview.
Card/background context menus expose selection or creation/view commands, with
world-position creation, nearby duplication retaining inputs, keyboard navigation,
Control/Command-D duplication, Shift-F10/Menu-key access and Shift-right-click
browser-menu bypass. Text editors
keep native menus and viewer mutations remain disabled.

The compact header's **Add** menu groups creation and references; **Templates**
is a tab within it. Selection commands appear only after selecting items, and
properties open beside the board (a dismissible bottom sheet on narrow screens).
New nodes focus their prompt; their Inputs picker supplies the connection target
implicitly. **Canvas options** groups view settings, import/export and undo/redo.
**Use in message** attaches named typed resources instead of inserting model JSON
into draft text. Cards retain exact selected result versions; frames stay one
attachment and expand on the server at Chat submission. Empty frames and unfinished
steps can supply structure/direction, while missing retained files reject. Drafts,
quotes and existing attachments remain intact; selection does not send or grant
implicit editing authority. The shared limits are 64 references, 16 distinct files
and 2 MiB resolved resource context.

Resource identity is shared with the runtime URI parser: managed files use
`morph-file://workspace/path` or `morph-file://output/path`; cards and Frames use
`morph-canvas://session-id/item-id`, and a whole board omits `/item-id`.
`morph-canvas://item-id` resolves against the current conversation. A retained
result can include `?version=version-id`. Synced template references use
`morph-canvas://session-id/templates/template-id`, optionally with `/item-id`.
Segments are percent encoded; `files://` and `canvas://` are accepted aliases.
The UI emits the canonical Morph schemes.

`POST /api/sessions/:id/resources/resolve` with `{"uri":"…"}` returns the
authorized resource's name, kind and optional card count/file metadata without
starting a turn or exposing resolved note/prompt content. New-turn requests and
running-turn prompt payloads accept `resources: [{"uri":"…"}]` alongside the
existing file attachments. Resolution expands the selected scope, preserves raw
Markdown and exact result versions, validates managed paths, and materializes
shared media in the consuming user's workspace. Access denial, missing results,
unsupported URIs and quota/size limits reject submission without clearing the
draft. The usual owning Chat executes the resulting input.

**Run selected** expands nested frames into generation targets; a selected
note/file or empty frame disables primary Run rather than running everything.
With no selection, Run targets the board. Its menu previews exact targets and
connected dependencies; Chat reuses only matching completed inputs. Full-board
execution remains an explicit menu command.

**Find card** searches names/IDs, note text and generation directions/results,
then selects a match and pans if needed. **Focus selected branch** shows selected cards with
upstream inputs/downstream results and containing frames, excluding siblings
through shared ancestors. This filter changes the view only; data, exports and
run scope remain intact. Connections have direction arrows and pointer/keyboard
selection (Enter/Space); details show endpoint navigation, role and intent strength.
Disconnect is blocked for viewers, locked endpoints and unfinished planned steps.
Escape closes details.

The header's **Canvas** opens a persistent board with notes/files, frames/groups,
locks, snap/alignment, minimap, undo and draft context. Follow results collects
artifacts only when enabled; variants retain available prompts and parent/turn
IDs. JSON import assigns fresh IDs; exports offer JSON/PNG/SVG/PDF and media ZIP.
Twenty browser templates coexist with synced personal/board templates. Original
files survive card removal.

Typed text/image/video/audio graphs run selected dependencies or all nodes through
the owning conversation's Chat turn, approvals and quotas. A single output can run directly in Chat.
Delegate parallel branches and additional variants to fresh workers. There is no Canvas model loop or generation scheduler.
Claims bind required tools, configured model keys, selected hard parameters and
exact references/masks to the worker/turn. The inherited ordinary tool guard
rejects mismatches before provider calls; media result recording verifies the
approved tool-call ID and actual hard-parameter provenance. Duplicate JSON keys
and mixed-case hard arguments reject, including nested duplicates. Text claims
verify the actual full configured connection even for Default. Media contracts
pass `model_key:""` for the original configured default; omission outside Canvas
preserves the current session binding. Result publication and run progress commit
atomically, so cancellation that wins the claim revision check prevents late
output publication. Input fingerprints
reuse unchanged dependencies; content/results invalidate downstream nodes.
Only owners run models. **Stop this branch** interrupts its exact child turn and
cancels unfinished descendants using the accepted run's frozen dependency plan.
Readiness uses the same plan; later board-edge edits cannot change cancellation
scope. Independent branches continue.
**Stop entire workflow** cancels the owning turn/descendants; legacy root-owned
steps use this explicit action. Completed effects remain. Unrelated properties
stay editable while unfinished planned steps are protected. **Retry incomplete
steps** targets only noncompleted/nonreused steps through Chat. Reload recovers
durable run state without stopping Chat; restart never independently executes
pending steps. Identical request IDs replay accepted runs.
Legacy runs without frozen dependency metadata cannot claim additional steps or
use branch Stop. Already-owned results may finish; stop the entire workflow and
start a new run for remaining steps.

The image editor keeps Chat interactive and provides tool-specific settings, image
zoom/pan, movable/resizable selections, adjustable Add/Subtract brushes with undo,
crop ratios/output dimensions and asymmetric expansion previews. It projects the
same Chat run and retained results for comparison and continued editing; closing
the editor does not cancel the turn.
The independent **Annotations** toolbar tool supports 1–8 numbered rectangles
with required directions and optional common guidance. Draw a box, click to place
an adjustable 10% × 10% box, or use **Add annotation** for keyboard-friendly
placement. Region-list titles select and center boxes; direction-field focus
selects without moving the view. Geometry, per-region instruction edits and deletion
enter local undo/redo, with instruction edits grouped by focus. Display/submission
numbers follow list order after deletion. Overlap and
nesting are allowed; contradictory instructions have no implicit priority.
One submission runs one existing Chat-owned edit step and one provider request
for one retained result.

Image edits fix the displayed source file/version and preserve its configured
model choice when supported. The editor displays one frozen source download and
binds the edit to its SHA-256 digest. A changed source fails before provider work;
provider input and compositing use private copies of those same bytes. The editor offers only configured entries with
catalog edit/mask/background capabilities; unsupported inherited choices require
explicit replacement. Rectangle edits normalize the provider candidate to source
dimensions once and composite only the bounded selected rectangle union.
Brush/expansion masks must match source dimensions: opaque pixels retain exact decoded source RGBA,
transparent pixels use generated content, and partial alpha blends the boundary.
These outputs are lossless PNGs at source dimensions, preserving protected pixels
and the protected expansion source. Unsupported capabilities/masks fail before provider
calls. Rectangle and brush-mask edits also reject rotated/mirrored or malformed
EXIF orientation with guidance to export a normalized PNG copy first. Browser
crop/expansion already render normalized PNGs; background removal has no
region-coordinate restriction. Original files remain. Brush/expansion preparation is bounded to 32
megapixels; local crop retains its 4096-pixel capture limit.
Numbered steps retain percentage `settings.edits` entries `{id,region,label}`
with sequential string IDs `"1"`…`"8"` and nonblank labels up to 2,000 UTF-16 units.
They require image `operation:"inpaint"`, one frozen source and one result; legacy
single-region settings and mask inputs cannot be mixed with them. The server
creates `img_gen` arguments with ordered `reference_images` and a `regions` array.
Image#1 is the frozen source. The selected model limits the remaining image guides.
The claim guard binds each pixel bbox, prompt and reference, and passes source
dimensions and digest privately to the executing tool.
One full-frame provider request supplies the candidate. Morph restores every
decoded source RGBA pixel outside the rectangle union.

Version-1 board JSON and membership/comments use the existing ORM canvas table;
no schema/configuration migration. Canonical writes require If-Match (0 for
creation, SHA256 revision afterward), checked transactionally. Stale writes return
409, missing revisions 428; legacy routes cannot bypass CAS. Open boards poll
every 1.5 seconds and on focus. Saves debounce 500 ms; errors retain changes.
Independent edits merge with rebased undo; conflicting fields require explicit
resolution. IndexedDB retains account/session/tab drafts for up to 30 days,
including offline initial-load recovery; reconnect reconciles before saving.
Project history retains 20 saved snapshots. Selection, viewport and the 50-step
undo history remain tab-local.

Owners invite existing editor/viewer accounts. Shared pages expose exact card
files through confined owner roots, without chat/file browsing/runtime authority.
Editors cannot introduce new file references or manage members; viewers comment
and export. Revocation is checked per request. Comments use server authors.
Limits: 300 visible objects, 3,000 file records, 8 MiB JSON,
300 versions/step, 20,000 characters per note, 64 MiB uploads,
64 invited accounts and 500 comments. FastCGI registers the session-bound
`canvas_inspect`, `canvas_create`, `canvas_apply`, `canvas_plan`,
`canvas_run`, `canvas_cancel` and `canvas_result`
tools through its runtime platform callback;
other frontends omit them and no legacy aliases are registered. The trusted
runtime/root conversation resolves through the independent Web-session mapping.

`canvas_create` creates cards without starting a run. Pass a fresh `request_id`,
the inspected `revision` and 1–50 `operations`. Start with `add_generation`,
`add_note`, `add_frame`, `add_file` or `add_html`. In the same batch, `configure.node_id`
and `connect.target` must use an earlier new card's `@ref`. A connection
source may also be an existing card ID. Use `canvas_apply` for edits or
mixed batches. Both tools commit atomically and replay identical requests.

`canvas_inspect` pages items, connections, registered generated assets or retained
versions, returning revision plus bounded previews rather than an editable
internal document. `canvas_apply` takes that revision, a unique request ID and
1-50 closed-schema operations: add file/HTML/note/frame/generation, rename, move,
resize, change note text/generation prompt, configure generation settings, assign
groups, set reference intent, connect/disconnect, remove,
select version, mark final, dependency layout, or standalone undo. File metadata, IDs and default
layout are supplied by the server. `add_file` uses assets from the owner/conversation.
`add_html` takes an existing .html or .htm `path` relative to the owner's workspace.
It creates a file card. See `*morph-web-canvas-html*` in the Web manual for interaction,
sandbox and dependency limits.
Creation refs allow later actions to use `@ref` in the same batch. Existing assets
and connections are reused. Names persist for all card kinds and exports.
The first unfiltered items page includes up to eight model_options. The empty
model_key identifies the configured default (is_default=true). Use
canvas_inspect with view=models to page through the current model keys,
sizes, ratios and duration limits. Omit unrequested settings so defaults
and reference-based sizing can apply. For a requested image format, use
a listed size without ratio. For video, size is a listed preset such as
1080p. Use a separate ratio only when supported and requested.

A run summary includes first_failure when a step has an error code. Check its
node_id, error_code, provider_code and retry policy when present. A closed
endpoint ends the old assignment. The owning Chat can use canvas_apply to
configure a different compatible model on the same card, preserving inputs
and other settings. Start a fresh canvas_run with the new revision and a new
request_id for failed cards only. Keep successful outputs. See
|morph-tool-recovery| in morph.txt.
Use wait_agent for dispatched workers. After two first-page run checks with
the current run still running, Chat blocks further first-page polls and exec
until a worker wait, read, dispatch or Canvas run transition. Other pages and
asset inspection remain available.

To set options on a new card, add_generation with ref "poster", then
configure node_id "@poster" in the same creation or edit batch. Unsupported
settings reject the entire batch. For an existing card that fails plan
or run, inspect the named field and correct it with canvas_apply.
Until a successful creation, edit, plan or run in this turn, Chat blocks memory
lookups and repeats of the failed request even with a new request_id.
The third blocked attempt ends the turn. Report any unresolved constraint.

Use `canvas_run` with `request_id`, `revision` and all target `node_ids`
together. For a new run use a fresh ID and the latest revision. After
`canvas_create`, use the returned revision and the actual IDs in `changes`.
For a run started on the board, copy the saved `request` unchanged, including
any `retry_of` or paired `revision_node` and `revision_version`. The server
reuses that run. One ready output with a matching model starts automatically.
Follow the returned `input` once. For parallel branches or variants, pass
`canvas_run_id` and `canvas_node_id` to `spawn_agent` for each ready step.
On explicit user request, the owning Chat turn can use `canvas_cancel` with
`run_id` and `node_id` to stop a branch and its unfinished dependents.
Independent steps continue. The tool cannot stop its own turn or the last
active branch. Use the page controls to stop the whole run. Never cancel
to recover from an argument error.
Chat binds inputs, verifies media provenance and saves the generated asset
or final text. Manual `canvas_result` remains available for explicit selection.

A single pending media output with one variant uses `dispatch=direct`.
Chat executes it in the owning turn. A second generation call for the same
run, node and variant returns `duplicate_submission` even with a new call ID.
A new run is a separate submission. Check the provider job before retrying.
The existing run observer checks delayed assets for 60 additional seconds
using the original turn, agent, tool call and generation contract. It never
starts a generation. Approval cards identify the requester and matching
node when known. A missing association does not change approval policy.

Expand progress to retry one failed branch. POST `/api/canvas/:session/runs`
with a fresh request ID, current revision, `retry_of` set to the failed or
cancelled run ID and `node_ids` selecting unfinished targets. Verified
dependencies are reused. Changed completed dependencies require a fresh
plan. Partially completed variants resume at the saved index if their
inputs still match. Poll the individual run by ID while active.
Pending video steps follow the closest supported aspect ratio. Format edits
are validated before dispatch and do not change frozen dependencies. POST
`/api/canvas/:session/runs/:run/cancel` accepts optional `{node_id:...}` for branch
cancellation; without it, the entire owning Chat turn is stopped. Invalid or
unknown selectors return 400 instead of broadening the cancellation scope.
`layout` takes optional `node_ids` (1-300 IDs/`@ref`) and `direction` (`right` or
`down`, default `right`). One operation arranges the whole visible dependency
graph or selected groups with Dagre 3.1.5, reporting moved/skipped counts.
Locked/running groups remain fixed; content, versions and edges are preserved.
Equivalent siblings retain document order; node_ids can specify reading order
within each dependency layer.
The pure policy in `src/canvas/layout.js` is shared with Web workers; the native
QuickJS adapter has a 5-second deadline, 128 MiB heap, JSON-only structuredClone,
and no OS/network bindings. No npm/Node installation is needed for native builds.

No raw document, arbitrary patch or caller-supplied file metadata is accepted.
Unrelated fields/history remain intact; dependency-changing edits invalidate
completed downstream steps while layout/name changes do not. Locked/running
nodes reject other edits; layout skips their groups. Operations never modify files,
execute models, describe media content
or alter membership. All steps validate/commit atomically under the shared
permission policy and revision CAS.
Layout optionally probes bounded regular-image headers under the authenticated
owner's roots, with a separate 5-second probe budget. It reserves image aspect
ratio plus controls without storing measured card heights.

The separate ORM command table retains the latest 16 request/result/preimage
records per board. Identical requests replay without duplicate effects, including
after restart; different arguments under the same ID fail. Undo must be alone
and requires the target batch's committed revision to still match, protecting
later edits. Conversation deletion cleans command records. See
[requirements and verification](../../../docs/web-canvas.md) and
`*morph-web-canvas*` in the Web manual for exact arguments and failure recovery.

The conversation and composer are centered in the space next to navigation;
user prompts and assistant replies share the same left text edge. User messages
use regular-weight body text and a borderless, lightly tinted background with
padding outside that shared edge.
Code fences and source readers share Sugar High highlighting, with light/dark
token colors and explicit language selection from fences or filenames/MIME types.
The lazy chunk includes C/C++, CSS, Diff, Go, HTML/XML, JavaScript/JSX, JSON/JSONC,
Lua, Markdown, Python, Rust, Shell, SQL, TOML, TypeScript/TSX and YAML presets.
Job commands select Shell; approval arguments select JSON. Unknown languages and
plain logs stay uncolored. Text renders immediately; highlighting is debounced by
80 ms and retains existing prefix colors during appended stream output. Stale
loads are discarded. Chat blocks over 64,000 UTF-16 code units or 10,000 tokens stay
plain text, and rendering failures retain the original text. React renders token
strings as text nodes. Copy, chat folding and full-height source readers retain
their existing behavior.
The header pencil renames the conversation
through `PATCH /api/sessions/:id`; failed saves retain the proposed name.
On desktop, **Hide conversations** beside the Morph brand collapses the session
list to a narrow rail; **Show conversations** restores it. This browser remembers
the choice without clearing drafts or interrupting sessions. **Open navigation**
still opens the drawer on narrow screens.
On narrow screens, Tab skips the navigation drawer while it is closed.
Desktop dividers use the release position even during a quick drag. Minimum
widths are 200 px for the expanded conversation list, 340 px for Chat, 420 px
for Canvas and 330 px for Files. Each can use the remaining space without a
fixed or percentage cap. Below 760 px of combined Chat and Canvas space,
Canvas takes that area while open. Widen it to show Chat alongside it again.
Drag the conversation list's right edge, the chat/Canvas divider, or the Files
panel's left edge to resize it. The chat/Canvas divider is available when both
panes fit side by side and defaults to 40% for chat. Each width is remembered
independently in this browser. Double-click or Enter
resets a divider; arrows adjust by 16 px (Shift: 64), Home/End reach its limits,
and Escape cancels dragging. Narrow screens
keep their drawer/full-width file layout. Resizing retains drafts and playback.
Chat spacing and composer controls adapt to the pane's actual width. File cards
and expanded previews fit their available space; actions wrap and use icons in
narrow cards or file previews, retaining accessible names and hover labels.
Each tool invocation uses one `ToolCallCard`, anchored to its first received
record. The presentation model groups by turn, tool-call ID and tool name;
request, process and result events update that card even across intervening
messages or parallel invocations. Separate calls of the same tool never merge;
records without a call ID remain independent. Execution records default to a
collapsed Working/Took elapsed-time disclosure. Opening it shows one borderless
row per invocation; opening a row shows its output/result and generated-file links.
While active and collapsed, the preview shows the two most recent tool
invocations in start order, excluding Plan tools. The quieter upper row shows
the preceding call and its latest output or operation. The lower row shows the
latest call, its operation and its latest output. Icons indicate running,
completed, failed and stopped calls. Times use recorded call timestamps.
A count shows other running calls outside the preview. Later output updates
its own row in place and cannot override a terminal result or reorder calls.
Only a new invocation fades in with a slight upward motion. Reduced motion
disables this transition. Hover for truncated text. Click either row to open
details. Collapsing restores both rows without replaying the transition.
The preview disappears at turn end.
A tiny braces icon next to each tool row's
disclosure arrow exposes original request parameters as formatted JSON on hover;
missing requests are marked unavailable. Arguments remain hidden inline, and
clicking the row still expands/collapses results. Duplicate raw responses are hidden. Stable call keys preserve
expanded state when history recovers a missing request or a result arrives.
Localized labels and type icons identify built-ins and known Exa/DeepSeek
tools; unmapped tools retain their identifiers. Start agent rows show complete
server-returned agent IDs without truncation. Other messages and invocations keep
their relative server delivery
order; restored history uses `sequence_no`. Turn IDs never collect or sort
messages. Only adjacent
chunks of the same text stream extend a row. Different sources and intervening
messages remain boundaries. Distinct events with identical content remain distinct;
replayed event IDs/runtime sequences are deduplicated. Final completion replaces
the current answer preview without moving other rows. The legacy `thought` SSE
event carries model reply content separately from `reasoning`. Unanchored reply
content renders immediately as Markdown outside the collapsed process, without
a frontend delay or simulated typing. Final confirmation reuses that reply's row
identity, including when the server normalizes media links. Tool-bound prefaces
and model reasoning remain inside the process presentation; partial replies remain
visible if execution stops. Live questions and approvals
remain at their arrival positions. **Load earlier messages** fetches previous
100-record history pages without moving existing live rows. Generated files are
compact, indented links inside the owning tool block, visible when the call is
expanded. Ownership comes from backend attachments/call identities,
never neighboring tool names. Late files join the identified invocation card;
unmatched files stay at their delivery point with an owner label. They remain
available in Files. Each tool card expands independently.
Inside the expanded process, model-provided reasoning, tool prefaces and
reflections appear in order alongside tool calls. A leading icon identifies
the type, followed directly by the text.
Each entry shows one line. Click a truncated or multiline entry to expand it
in place. Use the arrow to collapse it. History restores available saved text,
including reasoning attached to the final response.
Opening a process or tool row pauses
conversation following; expanded output has a bounded, independently scrollable reader.
Pending questions and approvals remain actionable outside the collapsed process,
and disclosure changes or parallel results preserve an entered answer.
The current session's Plan panel overlays the lower-right transcript area above
the composer, with a floating surface, collapse control and a bounded task reader.
It does not reserve a full-width footer row or reduce transcript height. The
overlay wrapper passes pointer events through outside the panel; the panel alone
accepts interaction. The panel sits immediately above the composer; collapsing
it leaves a compact, content-width progress strip at that same lower-right anchor.
Latest messages has an independent bottom anchor beside Plan/Jobs. A ResizeObserver
measures the feed, button and visible panels: keep the button centered where it
fits, shift it left when needed, and place it above the panels only if their actual
widths cannot fit side by side. Panel height changes never lift it on wide feeds.
Main and child feeds share this layout; it adds no transcript height or pointer
blocking outside the controls.
It shows completed/total and individual completed check marks; pending, running,
failed and skipped tasks retain their actual states. Multiple plans are selectable.
The browser consumes root `plan.updated` runtime events and structured
`plan_state` results from `plan`. For `update_plan` history acknowledgements,
the successful result is matched to its full request by turn and tool-call ID.
Native create/update results immediately update the panel. Live result envelopes
may promote `kind: plan_state` and other summary fields onto their outer object;
the browser reads the complete registry from `data` before considering that summary.
The feed retains one active Working disclosure from turn start to turn end, even
before execution records arrive or when they contain only Plan calls. Hiding Plan
invocations never hides the active summary or restarts its elapsed-time counter.
Failed/unconfirmed calls never update the checklist, and turn completion does
not complete tasks. Snapshots replay plan events; history restores confirmed
tool state. Completed plans stay in the same floating Plan panel, retaining the
user's expanded/collapsed preference. Questions and approvals do not collapse it.
Plan invocation rows and completion records are hidden only in the feed; execution,
interfaces and persisted state remain intact. Child feeds have independent Plan
panels. Failed/skipped/empty plans are not completed implicitly. No extra model
calls or frontend-owned execution are involved.
The header's **Jobs** entry opens the current conversation's process list.
Running jobs also show a compact floating strip in the same small dock as Plan.
Opening Jobs temporarily compacts Plan, and opening Plan closes the Jobs reader.
Expand it to select a job and inspect its command, description, working directory,
duration, actual status, exit code/signal and retained stdout/stderr. The reader
uses full retained output rather than chat output folding; omissions are labeled.
Services/monitors keep their process state after turn completion. Visible lists
and selected running output refresh every two seconds, and process lifecycle
SSE events/turn boundaries invalidate inspection immediately. Selection remains
bound to the process ID. **Back to jobs** returns to the list. Refresh retries
read failures. A collapsed strip hides
once no processes run; the header keeps access to completed results. An already
open output reader remains open when its job completes. Old-runtime records use
the runtime's Unavailable state when live inspection is no longer possible.
The GET jobs endpoints pass through `fcgi_bridge_session_request` to
`process.list`/`process.read`, preserving user/conversation ownership. Inspection
is read-only, does not consume output cursors or mark model collection complete,
and creates no model turn. The Web adapter adds no core or CLI lifecycle logic.

The header's **Agents** entry opens a compact roster with canonical paths,
assignments, current activity and actual execution status. Counts include queued
and running agents. Selecting one opens its independent read-only feed with
Assignment, reasoning, tool Request/Process/Result and answers, reusing the main
transcript components. Returning preserves the main draft, scroll and expanded
details; visited children keep their own scroll/details while switching. The
roster polls every two seconds while visible or work is active and refreshes on
agent lifecycle events. Feed failures retain visible output and offer refresh.
Opening Agents closes Jobs and temporarily compacts Plan.

Both GET agent endpoints use `fcgi_bridge_session_request` with `agent.list` or
`agent.subscribe`, bound to the authenticated user's owned runtime session.
No global `agent.select` is performed. The child snapshot includes an atomic
per-agent sequence frontier; each child reducer buffers live events during the
read, replays the snapshot and applies only events after its frontier. Parent
recovery snapshots trigger selected-child recovery. The adapter preserves the
inner event's `data.agent_id`; live and restored child execution never becomes
main-feed tool/output content. Delivered mailbox reports still belong to the
main feed. Inspection starts no model calls and provides no follow-up or
interruption controls. Existing `[agents]` settings remain authoritative.

New text preserves a deliberate reading pause. Scrolling up also pauses conversation
following; **Latest messages** resumes it. The overlay hides at the bottom or
when content fits (also after resize/collapse), without adding scrollable space.
It can hide while an explicit reading pause remains active. Active work displays
**Working** and elapsed time with a text shimmer until turn end, including while
awaiting feedback. Reduced-motion and forced-color settings disable animation;
completed turns stay still. The global header retains its compact activity indicator.
The conversation follows visible
layout changes, coalesced to animation frames, instead of every hidden token.
Draft edits and stream updates retain mounted Markdown media and links, preserving
previews, playback and focus. Input resizing occurs before paint. Manually opened
tool output stays open on completion. Temporary network/server errors during
background account verification keep an already verified conversation mounted;
initial verification and access rejection still block entry. Backend authorization
remains authoritative for every request.
Tool output is decoded for reading as text/Markdown or structured JSON; request
arguments are not displayed in the feed.

Each response has a footer for copying its original Markdown, quoting the entire
response, sharing, and helpful/unhelpful feedback. Quotes are removable and
expandable at the top of the composer, preserve the draft/files, and enter the existing
turn/feedback request as text. They remain session-local across navigation and
failed sends; reload clears them. Helpful/unhelpful ratings use authenticated
`PUT /api/sessions/:id/responses/:response/feedback` with
`{"rating":"up"}`, `{"rating":"down"}` or `{"rating":null}` to cancel.
The separate Web table `fcgi_response_feedback` stores user/session/response IDs,
message sequence, turn ID, rating, and creation/update timestamps. History returns
`feedback_id` and `feedback_rating` for saved assistant responses. IDs bind sequence,
turn and original content, so pagination and replaced answers cannot reassign a
rating. Each user/session/response has at most one rating, restored across reloads
and devices. Session deletion cleans its feedback; failed saves retain the prior
state for retry. Live answers enable ratings after history persistence. Earlier
browser-only ratings are not imported because their IDs cannot reliably identify
persisted responses. This uses the Web ORM and public history API, without changing
core data or sending ratings to the model.
Sharing publishes a fixed, read-only snapshot of one persisted response and its
selected referenced files. It excludes other messages and execution details.
The owner explicitly clicks Create link; no public link is created just by
opening the dialog. Copy/Open/Revoke replace HTML export. Reopening the dialog
restores the existing link. Files are included initially, with a text-only
option before creation. Copy/create/revoke errors remain visible.

`GET/POST/DELETE /api/sessions/:id/responses/:response/share` require the active
owner's normal authentication. The response ID binds sequence, turn and content;
POST ignores client-provided response text and reads the persisted answer through
runtime. Each account/session/response has one immutable share. POST accepts
`{files?: FileReference[]}` and uses descriptor-confined, no-symlink regular-file
reads within that owner's mounts. File bytes are copied as base64 into the Web
store snapshot: at most 16 files, 8 MiB each and 16 MiB total, plus 1 MiB answer
text. The whole serialized document is capped at 24 MiB and charged to storage
quota. The public view never resolves live workspace paths or external images.
Hard links and special files are refused. Snapshot creation and public reads
share a two-request per-process admission limit to bound memory; excess requests
return 429 with Retry-After: 1. Owner link lookups read metadata only, and public
responses stream the stored JSON without parsing/serializing the base64 again.

Links use `/share#shr_<64 lowercase hex characters>`. A 256-bit CSPRNG capability
lives in the fragment so HTTP URLs and access logs do not contain it. The client
calls `GET /api/public/share` with `Authorization: Share <capability>`, credentials
omitted and no login token. The public route validates the capability and returns
only response content, copied file descriptors/bytes and creation time. It grants
no session, account, execution or editing access. Invalid/revoked capabilities
return 404; inactive owners and deleted sessions are unavailable. Revocation and
session deletion delete the snapshot and refund quota transactionally. New links
after revocation get new secrets; saved recipient copies cannot be recalled.

The anonymous `/share` page bypasses the sign-in gate and private application
shell. It sanitizes Markdown, permits only copied raster images for inline
preview, blocks external images/raw HTML and downloads other files as opaque
bytes. File/fragment navigation does not overwrite the capability fragment.
Public responses use no-store, no-referrer, nosniff and noindex/nofollow/noarchive;
the page also sets no-referrer and noindex metadata. Use HTTPS and a hostname
recipients can reach. Localhost links are local, and link-preview crawlers cannot
read fragment capabilities. Custom gateways must forward Authorization. The
store retains shares until the owner revokes them or deletes the session.

Managed image/video/audio links in replies, including workspace files and ordinary
Markdown links, use the same compact file card as generated output, with a title
and metadata outside Markdown tables. Table headers and cells retain named file
links that open the file viewer; embedded images also become named links (alt
text or managed filename). No cards, players or preview requests are created for
table media, and stored Markdown remains unchanged.
Cards expose actual dimensions and display aspect ratio; videos
also expose available duration, average FPS, codec and audio presence/codec.
Rotation and pixel aspect ratio affect the displayed ratio. Unknown details are
omitted. The file-manager viewer uses a compact toolbar grouping passive ratio,
dimensions and size, plus video duration/FPS. **Media information** groups
codec/audio details and offers failed-probe retry, sharing the version-keyed
metadata cache. Narrow actions consistently collapse to named icons, including
Download. Images support fit/100%/zoom, bounded drag/keyboard pan, pinch or
Control-scroll zoom and a focused modal view with Escape and restored focus.
100% describes decoded preview pixels (including converted HEIC previews).
Failed previews offer Retry preview without losing the original download.
Native preview measurements
can supply missing dimensions/duration; shared Canvas measurements are isolated
from private managed-file cache entries. Converted HEIC dimensions never stand in
for original pixels. Expanding
**Preview** loads its full media. Nearby cards may load image thumbnails up to
2 MiB (PNG/JPEG/GIF/WebP). Larger images and videos stay unloaded until preview,
without autoplay. A separate `/files/media` request uses the same confined reader
and authorization as file metadata/content. It requires ffprobe, accepts an exact
version (409 on change), and probes only inherited descriptors with fd-only input
protocols, allowlisted formats, a five-second deadline and 32 KiB output bound.
No model execution or media encoding occurs. The client fetches at most two detail
requests at once, cancels unmounted requests and caches by file version. Probe
failure leaves the card's preview and reuse actions available.
Audio cards (including ordinary Markdown and morph-file:// audio links) expose
a compact circular play/pause control, seek slider, elapsed/total time, speed and
mute over a native audio element. `preload="none"` prevents eager Chat audio reads
and autoplay stays off. Known duration comes from the header cache. Open file,
Add to canvas and Use in message sit under the player. On generated audio cards,
select Generation prompt to view the recorded text in the same popover as images.
The information icon opens audio details. Bounded nonstreaming content retains Preview.
The file manager uses the same player in a centered audio preview and requests
metadata only on open. Duration, sample rate and channels are externally visible;
Media information retains codec, bitrate and bit depth when readable. The same
`/files/media` endpoint probes audio descriptors, ignores cover-art dimensions and
never infers missing audio properties. Native metadata supplies duration as a
fallback; Retry audio reloads failed playback while retaining file actions and
downloads. The browser still determines supported codecs.
Generated image/video/audio/file viewers expose a question-mark control that opens the
exact recorded generation prompt. The popover stays within the viewport and
scrolls long prompts beneath its Copy/Retry toolbar; close it with Escape, the
close control or an outside click. Copy writes the exact prompt. Retry submits
a new generation message in the same session through the session stream,
preserving the composer draft, quote and attachments. It requires an idle turn,
rejects concurrent sends and leaves errors visible for retry. Missing prompts
disable Copy/Retry; images without generation metadata omit the prompt control.
**Use in message** attaches the file to the current composer.
The composer groups the quote, attachment row, message and controls together.
**Attach files** and **Mention a resource** sit below the editor, across from the
send arrow. The latter picker also opens by typing `@`. Opening it with the
button preserves the draft and uses the caret as the insertion point.
Chat keeps draft attachments first and uses `files/mentions` for ordinary files.
The endpoint merges `fcgi_session_uploads` with `fcgi_artifacts` by creation
time. Pass the returned `uploads` and `artifacts` offsets back while `has_more`
is true. Both start at zero. The page limit defaults to 20 and accepts 1–50.
Copies and message links do not register uploads. Separate uploads remain
distinct. Canvas references, direct directory browsing, and the Files panel
retain their own sources.
Media attachments reuse lazy file thumbnails, including HEIC/HEIF conversion,
video posters and available audio covers. Files show a single-line name, format
and size. Multiple images alone use compact thumbnails. Hover for the full name
or click the name or preview to open the file. ResizeObserver measures the row,
preview and count widths. When the row overflows, **+N** shows the hidden count
and opens a scrollable list or image grid with preview and removal controls.
The count toggles it closed. Escape, its close control and outside clicks also
dismiss it. The panel closes automatically once all attachments fit.
Attachments retain the text draft, support removal and stay
session-local across navigation. The limit is 16; attachment-only messages are
supported. Failure preserves the draft and selected files. Success clears only
submitted files and preserves concurrent edits. Reload clears unsent drafts/files.

Pasting an image or screenshot into the composer (Cmd+V on macOS, Ctrl+V
elsewhere) uploads the clipboard's image files through the same session upload
API and adds them directly to the draft, without opening the crop editor or
submitting a turn. Plain text retains native pasting, even beside image bytes;
HTML/image URLs alone do not trigger image uploads. Failed images remain in the
composer's retry until retried or discarded; partial batches retry only remaining
files. Attachment/storage limits, upload progress and send blocking are shared
with other uploads. Unuploaded clipboard selections clear on navigation/reload;
completed uploads retain the existing session draft and Files behavior.

The paperclip and drops anywhere in the main conversation share one attachment
queue. Chat preserves the draft and opens images and videos in selection order.
Other files upload directly, including those in mixed selections. Canvas, Files
and pasted images keep their own upload paths. **Attach original** uploads the
current file unchanged. With multiple media files left, **Attach all originals**
uploads the current and remaining files unchanged. **Skip attachment** or Escape
advances past one file. Uploading never submits a turn.

Attachment limits, storage quotas and queued feedback apply. **Retry upload**
retries only unfinished uploads. **Discard failed attachments** clears the retry.
Folders are unsupported. Text and URL drags retain normal behavior. Read-only
agent feeds and offline idle conversations do not accept uploads. Completed
and in-flight uploads stay with their original session. Navigation or reload
clears pending previews and unuploaded retry selections.

For images, drag a selection or enter numeric percentage bounds, then choose
**Attach selected region**.
For videos, use playback/seek controls and the frame-position slider, then
**Add current frame** at each desired moment. Optional percentage bounds crop
each frame. Remove unwanted thumbnails and attach the selected frames in capture
order. Only those PNGs are sent when choosing a crop or frames; the original is
uploaded only when explicitly selected. Captures retain native pixels up to a
4096-pixel longest edge. Unsupported browser media can still be attached as an
original. No document parser runs in the browser or upload handler: the model
uses the existing file/media tools to read or extract the needed text/content.

Videos also offer a **Trim video** timeline. Drag either boundary to choose an
arbitrary start/end, or drag the highlighted range to move the selection while
keeping its length. Arrow keys move a focused boundary/range by 0.05 seconds;
Shift uses one second, Home/End move to the available limits. **Preview selected
clip** plays that range. **Attach selected clip** exports a real H.264/AAC MP4
with the selected time range and percentage crop; audio is retained when present.
The clip joins the draft as one video attachment for the model's media tools.
The source is transferred temporarily for encoding, then removed; only the
result is retained. Failed exports preserve the selected range for retry.

Clip uploads use the same raw endpoint with `clip_start` and `clip_end` in
seconds and optional `crop_x`, `crop_y`, `crop_width`, `crop_height` percentages
(defaults 0, 0, 100, 100). The requested name must end in `.mp4`. Ranges must be
at least 0.05 seconds, end no later than 24 hours, and fit the decoded source.
Sources and outputs each have a 64 MiB limit. The server needs `ffmpeg` and
`ffprobe` on PATH with the `fd` protocol, libx264 and AAC. Media processes receive
only inherited upload/output descriptors; file/network input protocols and
playlist demuxers are unavailable. Probe/encode share a 120-second monotonic
deadline and stop on shutdown or output-size overflow. Unsupported/invalid media
returns 400; missing executables return 501. The FastCGI API integration test
requires these executables and decodes a nonzero-range clip to verify its content,
duration, audio, crop dimensions and cleanup on failure.

Uploads are authenticated and session-owned, streamed into fresh private
`workspace/uploads/upload_<random-id>/<filename>` directories. They accept any
file type, including empty and binary files, up to 64 MiB per uploaded file;
filenames are limited to 240 UTF-8 bytes and cannot contain path separators or
control characters. JSON endpoints retain their 4 MiB limit. The nginx example
allows 64 MiB request bodies; custom proxies must allow that size too. No
destination path is accepted, symlinks are refused, duplicate names do not
overwrite files, and incomplete uploads are removed. Uploads atomically reserve
the user's remaining storage before receiving bytes, shared with artifact usage
and concurrent uploads. Exhaustion returns 429 `storage_quota_exceeded`. Video
clipping reserves space for both its temporary source and bounded output, then
keeps only the final clip's byte charge. Failed uploads release their reservation
after file cleanup; successful uploads retain their charge across restarts.
Existing uploads from before this accounting change are not retroactively charged.
Abrupt termination or failed cleanup may conservatively retain reserved bytes.
Uploading does not start a model turn. Completed uploads join the session draft;
send waits for uploads to finish. Failures keep completed attachments and the selection for retry; a
partial multi-frame retry uploads only remaining frames. Removing an attachment
or skipping a selection does not delete already uploaded workspace files. Those
files survive reload/restart and remain accessible through **Files**, while
unsubmitted local selections clear on navigation or reload.

`POST /turns` and a `prompt` action accept an optional `attachments` array of
file-manager references (`root`, `path`, or the current session's `artifact`).
The server reuses the confined file reader to authorize regular files and adds
their paths to runtime model input. Display text is submitted separately through
`stored_user_input` / `display_text`; Web history renders the readable references
without showing the appended model-only path context. No execution or persistence is reimplemented
in the frontend. Running-turn attachments use the ordinary runtime input queue.
Tool-result prompts and originating turn/call/agent identities are correlated
with artifact events and stored
atomically with artifact registration in Web ORM `generation_json`. Old stores
receive that nullable column through ORM schema operations. Missing legacy
provenance is recovered from matching artifact/call identities in up to 500 public
runtime history records; unrecorded prompts are explicitly unavailable.

The composer remains editable during execution. **Send feedback** posts a
`prompt` action with the current `turn_id`, `text`, and `expedite: false`, using
runtime's existing input queue without interrupting the current step. Acceptance shows **Queued for this turn**;
`react.user.steer` (in `runtime_event`) or runtime history confirms consumption.
Rejected/stale sends preserve the draft instead of silently starting a new turn.
**Stop** sends a targeted `cancel` and waits for the terminal event. It preserves
the draft and completed work. The matching `turn_end` or an inactive snapshot
clears **Stopping** and restores normal **Send**. Failed/interrupted completion
projects to both `error` and `turn_end` with the same runtime sequence. Browser
deduplication includes the SSE event type so neither projection suppresses the
other, while repeated delivery of either remains idempotent.

Different sessions can execute concurrently within the user's quota. Navigation
does not cancel running turns: the browser retains each active session stream,
its draft, and pending interactions. The sidebar shows Running, Waiting for you,
and New response. Unobserved idle streams close automatically. Drafts and these
activity indicators live only in the current browser tab's memory; after reload,
opening a session reconnects and restores its runtime snapshot. No new storage or
frontend action queue is introduced.

Session list/get responses project the runtime session name as `title`. Automatically
named sessions opt into the existing runtime `generate_session_title` job on turn
submission. This reuses the configured text model, 36-character model summary,
isolated billing, bounded request, cancellation and rename-race protection. No
FastCGI model call or prompt-truncation fallback exists. Optional POST `/turns`
`title_input` becomes runtime `session_title_input`: naming-only task intent,
without replacing model input or stored history. Canvas uses selected creative
prompts and region instructions; selected reference metadata stays out of the
naming input. The browser refreshes metadata on `session.title` completion and
retains an unobserved stream until an observed naming job finishes.

Explicit names and completed model names are not automatically renamed. Existing
Web-store titles are read-only compatibility fallbacks while the core name is
still automatic (`session_<16 hex>` or legacy `New chat`). The next accepted task
can supply the core model title; it then takes precedence. Naming failures leave
the current display unchanged and can retry on a later task. Reading a session
never generates a title or scans history to invent one.

The sidebar issues `GET /api/sessions?q=poster&limit=50` after 250 ms without
edits and cancels superseded requests. The runtime filters `sessions.name`
by substring (ASCII case insensitive). Only named sessions mapped to the
current Web user count toward the offset and limit, newest update first.
Generated identifiers, legacy Web labels and message bodies are excluded.
Clearing the field restores the ordinary list and its loaded pages.

Agent mailbox deliveries are a separate Web transcript category. History
`payload_json.source=agent_mail` and live `react.agent.mail` events produce
collapsible reports labeled by sender and message type. They never appear as
You messages. Markdown renders in the expanded report; the original transport
text remains in details. Ordinary human text that quotes a mailbox header stays
a human message. Mailbox batches can contain multiple reports.

## File manager protocol

Preview contents stay inside the resizable panel. Image/video players are centered
and fit its available width and height without stretching; audio controls stay
bounded. Code/text and HTML/Markdown source readers use the full available height
and show the complete file, with no chat-output folding or fixed height cap.
Large source readers highlight nearby sections independently while retaining
all text for search and copy. Long source lines scroll horizontally. Rendered
Markdown wraps fenced code and text to the panel width, preserves original
line breaks on copy and scrolls as a document. HTML fills and scrolls inside
its sandboxed frame. Headers and actions stay visible, and resizing preserves
media playback.

Dragging managed files onto the owner's conversation canvas references the
existing files in a single canvas edit. The client converts the drop position
to board coordinates, skips folders and reuses existing cards. This uses the
normal canvas save path without uploading or moving files.

The Web Files panel and all local message links/images/artifacts share the
session-scoped `/files` protocol. Every operation authenticates the caller and
checks Web session ownership through ORM. `root=workspace|output` selects a
user-owned mount; `path` is a UTF-8 mount-relative path. Without `root`, relative
paths resolve against the session workdir obtained through public `session.get`.
Absolute legacy paths are canonicalized and must stay within these mounts.
Core databases and runtime configuration are outside the mounts. Existing
artifact downloads use the same confined descriptor-relative content reader.
Directory listings read the filesystem. The Web ORM stores user tag catalogs.

Single-request uploads and resumed transfers register the final path and file
identity against the originating session. Repeated finish requests are idempotent.
Deleting a session removes the index entries without deleting workspace files.
New sessions start with `fcgi_web_sessions.uploads_before=0`. Older sessions start
with NULL. Each mention request imports at most 100 historical entries using
the runtime history API until the cursor reaches zero. Import accepts explicit
user attachments with matching resolved file metadata and either the original
single-upload layout or a retained legacy upload receipt with matching identity.
Ordinary Markdown links, inline mentions and Canvas clipboard copies are excluded.

GET /api/sessions/:id/files/tags reads the owner's shared catalog. POST to
the same route replaces it with {revision,tags}. Each tag contains a unique
name (up to 96 UTF-8 bytes), color (#RRGGBB) and members (file_id values).
The server accepts up to 64 tags and 1 MiB of serialized tags. A conflicting
revision returns 409. Reload before editing again. Membership follows file
identity within the mount filesystem. Layout preferences stay in the browser.

POST /api/sessions/:id/files/transfer accepts operation "copy" or "move",
destination {root,path} and 1–256 items with {root,path,version} from listing
or metadata. Paths are mount relative. Empty destination path denotes the mount
root. An optional restore_name on a move specifies one basename for undo.
The response array follows request order. Each item has either the published
path or an error (conflict, missing, invalid, limit, quota or failed). A 200
response can contain partial success. A competing transfer may return 409.
Copies inherit tags, including nested entries. If a concurrent tag edit or
size limit prevents inheritance, tags_failed indicates a successful copy with
incomplete tags. The server never replaces an existing destination. Moves require same-filesystem
exclusive rename. Copies stage each top-level item, reject symlinks and special
files and check quota before writing. Synchronous requests have a 15-second cooperative
budget, up to 256 MiB of copy data, 2048 copied entries and depth 24.

POST /api/sessions/:id/files/commands submits a background command with a
request_id of 32 lowercase hex digits. Copy and move use the transfer body.
Use mkdir with destination and items [{name}], rename with versioned items
and restore_name, trash with versioned items, restore with items [{token}],
or reverse with original set to the previous request_id. Retry identical
payloads with the same ID. The server retains the latest 32 command receipts.
GET files/jobs/:item returns bytes, completed, done and final ordered results.
POST files/jobs/:item/cancel requests cooperative cancellation. The background
budget is one hour and 64 GiB, with one active command per user and four
worker slots per process. GET files/state returns revisions, trash keyed by
token, active job and pending uploads for the authenticated owner.

POST files/uploads with {request_id,root,path,name,size} starts or resumes
one upload. Reserve the full size (up to 64 GiB, 16 pending uploads per user).
POST files/uploads/:item?offset=N&sha256=HEX with exactly 4 MiB of raw bytes
or the shorter final chunk. Resume from the returned byte offset. The prefix
starts empty and becomes SHA-256 of the previous prefix followed by the
chunk digest, both encoded as lowercase ASCII hex. POST the same route with
?finish=1 to publish, including empty files. final_name includes any numeric
suffix. Use ?cancel=1 to discard a pending upload. The latest 32 completed
upload receipts support retries. All relative routes use /api/sessions/:id/.


Metadata contains `root`, `path`, `name`, `type`, `mime`, `size_bytes`,
`created_at` and `modified_at`. Times are Unix seconds. `created_at` is the
filesystem birth time (macOS stat / Linux statx where available), or null when
unsupported. POSIX ctime is never used as creation time. The server also returns
`file_id` and `version`. Thumbnail rows display modification time. Hover for full dates.
Pass the directory version as `snapshot` on subsequent pages to detect changes (409).
Directory responses add `items`, `total`, `offset`, `limit`, `has_more`;
entries sort directories first then by name. The Web browser requests
`newest=1` to stat entries before paging and sort each group by descending
modification time with names breaking ties. Pages default to 200, maximum 500;
directories exceeding 10000 entries return 413. Symlink
entries and special files are excluded. Descriptor-relative opens reject symlink
traversal and avoid FIFO/device blocking. Unknown/unowned files return 404;
malformed references return 400. Buffered source previews pass `preview=1`; the
server rejects files over 8 MiB before streaming. Native media and downloads
omit that flag. Content GET supports single byte ranges (`206`, `Content-Range`,
`Accept-Ranges`); unsatisfiable ranges return `416`. Unknown units and multiple
ranges are ignored. Without a matching validator, If-Range requests receive the
complete file. HEAD returns full-file headers without a body. Responses retain
private/no-store, nosniff, attachment disposition with UTF-8 filenames and a
sandbox CSP.

Audio and video responses set `X-Accel-Buffering: yes`. A native player can
stop reading for longer than the five-second FastCGI write timeout when its
buffer fills. Let nginx drain the response into its buffers and temporary
files during these pauses. Keep the FastCGI temporary directory writable and
allow enough space for concurrent media requests. Other file responses and
session events keep `X-Accel-Buffering: no`.

HEIC/HEIF decoding and audio/video cover parsing run in browser workers. File
access never invokes FFmpeg/ffprobe; the content endpoint serves original bytes
with the same authentication, confinement and range rules. A lazily imported
libheif WASM build assembles the primary image, including tiled HEIC files,
instead of treating tile/depth streams as whole images.
HEIC sources are bounded to 64 MiB and 64 million pixels; output fits within
256 pixels for thumbnails or 2048 for previews. Artwork uses music-metadata with
bounded authenticated byte-range reads (8 MiB metadata, 64 requests). A transient
native video element captures a frame when no embedded cover is available.
The client queue permits two jobs, at most one HEIC decoder, with a thirty-second
total deadline and cancellation. Worker heaps, video sources and blob URLs are
released. Unavailable covers retain icons; HEIC failures retain original download.

Canonical frontend references use `morph-file://workspace/<encoded-path>` or
`morph-file://output/<encoded-path>`. The browser also resolves existing relative,
absolute and local `file:` Markdown references without changing core history.
Bearer-authenticated metadata responses also include a `stream_url` without a
login token and establish an HttpOnly, SameSite=Strict `morph_file` cookie scoped
to `/api/sessions/:id/files/content` (Secure when CGI `HTTPS=on|1`). Only content
GET/HEAD accepts this cookie; every read validates current login/account state
and session ownership, and invalid explicit Authorization cannot fall back to
cookies. Logout or account disablement revokes subsequent media reads. Other
API routes retain header authentication. Serve Web/API on the same origin and
forward `HTTP_COOKIE`, `HTTP_RANGE`, `HTTP_IF_RANGE` and `HTTPS` in FastCGI gateways
(see `web/deploy/nginx.conf`). Clients without a stream URL retain buffered
previews. HTML previews use a sandboxed
iframe without same-origin access; local static src/href/CSS url() resources
are fetched through the protocol and converted to scoped blob URLs. Relative
links in HTML/Markdown open the same manager. Images/audio/video use native
browser reads without an 8 MiB preview cap; audio/video preload metadata and
request ranges on demand, including seeking. Actual codec support follows the
browser; unsupported files offer download. Text/HTML/Markdown previews retain
the 8 MiB cap, with 64 HTML dependencies / 32 MiB total and bounded recursion.
Dynamic JavaScript fetch/module imports are not rewritten. Downloads use the
native content URL to avoid buffering the whole file in JavaScript.

## User administration and invitation-only registration

Open `/admin` or the administrator-only **Administration** navigation entry.
The default **Usage** tab shows total/input/output tokens and paginated
per-user figures, including administrators and disabled accounts. Totals cover
all users regardless of the current page. Input includes cached tokens once;
total is input plus output. The visible page refreshes every 30 seconds, with
**Refresh usage** for an immediate reload.
It defaults to the last 30 UTC days, with 7-day, current-month, all-time and
custom presets. Custom dates cover at most 366 inclusive days. The daily
input/output trend exposes exact counts through hover or its keyboard slider.
The GitHub-style annual heatmap shows one square per UTC day, with intensity
based on token consumption, hover/focus counts and keyboard day/week navigation.
Clicking a square filters totals, trend and user rows to that day; choosing a
year filters to the full year (through today for the current year). All-time
totals stay lifetime counts while charts show the selected year.

`GET /api/admin/usage` returns `totals`, `items`, `user_count`, `complete`,
`unavailable_users`, `as_of`, `limit`, `offset` and `has_more`. Each item contains
identity/role/status and `usage` (input/output/total), or `null` when unavailable.
Optional `from` and `until` are inclusive/exclusive UTC-midnight Unix seconds,
supplied together, at most 366 days. Omit both for lifetime totals. `year` selects
the annual calendar (1970–2100, default current UTC year). Responses include
`year`, `timezone: "UTC"`, `daily` and `activity` arrays of `{date,usage}`, with
zero-filled empty days and 366 entries in leap-year activity. All-time daily
series cover the calendar year; otherwise they cover the selected date interval.
Malformed/duplicated/incomplete filters return 400. Each account's aggregate and
day groups use one read-only snapshot so a concurrent usage write cannot split them.
Counts are decimal strings so JavaScript can preserve exact 64-bit integers.
Figures read all `credit_events` rows in each account's isolated SQLite store,
including child/compression/vision usage and deleted sessions, independently of
SSE, session mapping and ledger actor IDs. Active calls appear when usage is
recorded; unrecorded usage cannot be reconstructed. New users with no runtime
directory show zero; an existing directory with a missing/unreadable ledger is
unavailable. A ten-second read budget bounds collection; unread accounts are
marked unavailable and global figures explicitly partial. Read-only connections
do not create runtime directories, initialize/migrate schemas, modify accounting
or expose prompts, database paths and credentials. Wallets and billing enforcement
remain unchanged, including `credits.available=false` on `/api/me/quota`.

Accounts have `admin` or `user` roles. Administrators can change roles and
account enabled state; disabled accounts cannot sign in or use existing tokens.
Disabling an account deletes its tokens atomically; enabling it requires a new
sign-in. A role change takes effect on the next request, including for tokens
issued before the change. Existing SSE connections revalidate within 15 seconds.
Already accepted runtime work is not automatically undone by disabling an account.
Concurrent role/status updates cannot remove the last enabled administrator.
Privileged mutations recheck the actor's role inside the ORM write transaction.
The first installation remains the only unauthenticated way to create an admin;
ordinary signup always creates `user`, regardless of extra request fields.

Invitation creation accepts `count` (1–100, default 1), `max_uses` (1–1000,
default 1), `expires_at` (Unix seconds; default seven days, null for no expiry),
and `label` (at most 120 UTF-8 bytes). Full random 128-bit codes are returned
only by creation; the Web panel keeps them until dismissed. Only SHA-256 hashes
and short hints are persisted. List responses contain active/disabled/used/
expired status, usage limits, timestamps and creator identity; the uses endpoint
returns registered users and redemption times. Disabling a code preserves its
history; enabling it never resets expiry or the usage counter.

User creation, default quota rows, invitation redemption and usage history share
one ORM transaction/write guard. Invalid, expired, disabled and exhausted codes
return 403 without creating an account. Duplicate usernames return 409 without
consuming the code. Pagination uses `limit` (1–200, default 50), `offset`,
`has_more`. Passwords contain 8–255 UTF-8 bytes and usernames 3–63 permitted ASCII
characters. There are no credit wallet, recharge or billing changes in this release.
