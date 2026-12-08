# Runtime architecture

`morph-runtime` is the process-level owner of the agent system. CLI enters
through opaque runtime clients, submitting requests and receiving owned
responses, events and interaction requests. GUI and embedded hosts can use the
same interface. FastCGI uses authenticated clients and independent Web
storage, with runtime-owned per-user core stores. Runtime owns execution, models, tools, persistence,
permissions and worker teardown.

The [request/response protocol](runtime-request-response.md) defines the public
client contract. A client can address several sessions, and several clients can
observe one session. Every operation carries its target identity. Selected
tabs, windows, drafts, scrolling and presentation belong to the frontend.

Native tool extensions enter through the runtime-owned extension adapter.
`ext_run_v2` borrows an `ext_context` with a configuration snapshot, per-call
identity/paths and synchronous host services. Tool workers bind the current
agent's model clients, usage/budget sinks, cancellation and deadline before
execution. Extension services use request-local model views and a separate
per-call permission context with installed native trust (`full/never/user`).
Session permission modes and grants do not affect installed extensions.
The private runtime/database owner never crosses this ABI.
Legacy native and executable extension entrypoints retain their contracts.

```text
 CLI / GUI / FastCGI / mobile hosts
                 |
       runtime_client request / response
          events / interaction replies
                 |
 +--------------- public runtime service ----------------+
 | clients | sessions | turns | tasks | sync | snapshots |
 +--------------------------+----------------------------+
                            |
              runtime-owned session manager
                 /          |          \
       session actor A  session actor B  shared services
       engine + tools   engine + tools   storage/config
       models + history models + history scheduler/MCP
                 \          |          /
              runtime_close(), joined teardown
```

## Ownership rules

1. `runtime_open()` constructs the complete dependency graph or returns an
   error after cleaning the partial graph.
2. `runtime_close()` stops workers, drains memory work, disconnects MCP, and
   destroys tools, models, database state, and locks in reverse order.
3. A frontend owns its client handle and received message owners. It may keep
   copied DTOs and snapshots. Client protocol headers expose no mutable ReAct,
   model, database, tool-registry or frontend objects.
4. `turn.start` admits a named session turn and returns its initial identity.
   Runtime-owned session workers enter the existing execution engine. Each
   session has independent mutable bindings and one active primary turn;
   different sessions execute concurrently within runtime resource limits.
5. Steering, cancellation and interaction replies name their execution target.
   Runtime control remains available while workers wait for models or tools.
   Changing a frontend's selected session is a frontend navigation operation.
6. Client disconnect and unsubscribe do not cancel accepted turns. Runtime
   shutdown stops admissions, resolves waits and joins all session workers
   before releasing their dependencies.

The manager constructs session actors using the existing runtime dependency
graph with process-replica initialization. Actors capture their session's work
directory and settings and own their model clients, tool bindings, ReAct,
history and worker resources. The parent runtime owns all actors. Frontends
never open private runtime replicas or implement their lifecycle.
Turn execution uses a bounded runtime worker pool. Idle session actors can be
evicted from the resident cache and reconstructed from persisted state.

The legacy synchronous facade retains a current-session projection for older
queries and callers. It is a compatibility execution owner, not the selected
conversation of the asynchronous protocol. Its execution lock serializes that
owner's turns; it does not serialize all actors in the parent manager. The
engine-level descriptions below apply to a session actor or that compatibility
owner.

The private turn scope owns temporary callback, usage, tool-runtime, and hook
bindings together. Its finish operation restores completed bindings even when
preparation fails partway through. Request callbacks are closed before workers
are drained, and worker dependencies outlive every join. Isolated title, recap,
and approval requests clone model configuration without sharing mutable request
state; their usage is recorded through the runtime usage owner.

Business services consume typed storage records. `persistence/history_store`
owns history inspection/export queries, while the runtime services decide which
records to share and how to present them. `persistence/output_store` owns output
row mapping and insertion identity; `runtime/output` builds generation recipes
and emits events. Core session history persistence lives in `session_history`
and remains available through the compatible `session.h` interface. Memory
ingestion and presentation consume snapshots and repository operations instead
of embedding their SQL in the rendering path.

`persistence/runtime_store` owns typed turn records, instance ownership rows and
session-setting overrides. Runtime decides process liveness and recovery policy,
validates domain settings and serializes protocol DTOs. History requests use
bounded newest-first pages with stable sequence cursors.

ReAct keeps its decision loop explicit. Worker ownership, request preparation,
history replay, content normalization, compaction, and inspection are private
modules with separate responsibilities. Hooks similarly separate configuration,
protocol decoding, and process execution. These modules do not introduce another
runtime, service locator, or generic task framework.

## Request and result

`runtime_command` is the asynchronous client request envelope: request ID,
method and owned-at-submission domain parameters. `runtime_message` returns a
response, scoped event or interaction request. A successful operation response
does not mean that its turn has finished; `turn.completed` and `turn.get`
provide execution completion and copied results. Subscription snapshots carry
an event cursor and runtime epoch so clients can recover delivery gaps.

`runtime_request` remains the lower-level per-turn engine context for compatible
callers: session identity, model/stored input, callbacks, memory policy and turn
flags. `runtime_result` is its immediate execution result. Asynchronous workers
copy that result before publishing it. Durable and diagnostic state crosses the
client boundary through message owners and snapshots, never a borrowed ReAct
pointer.

## Source layout

```text
runtime/
  client.c          client channels, request admission, domain routing and shutdown
  client_turn.c     session actors, turn worker pool and event publication
  client_interaction.c questions, approvals, replies and controller handoff
  client_workspace.c cross-session workspace mutation coordination
  client.h          public asynchronous client lifecycle and message transport
  protocol.h        request, response and event envelopes
  protocol_dispatch.c domain operation validation and result mapping
  protocol_inspect.c copied model, context, memory and configuration inspection
  lifecycle.c       construction, shutdown, and turn entry point
  execute.c         per-engine serialized execution and compatibility entry
  engine.c          turn orchestration and per-turn state
  turn_scope.c      per-request binding and restoration
  context.c         private runtime context definition
  context_owner.c   private dependency graph ownership
  bootstrap.c       model and built-in tool construction
  extensions.c      desktop extension discovery
  mcp.c             MCP client lifecycle
  mcp_background.c  concurrent startup discovery and safe tool publication
  mcp_service.c     MCP DTO and operation facade
  registry_service.c platform tool and MCP registration facade
  session_service.c session ownership and selection facade
  session_title.c   isolated background title generation and conditional persistence
  recap.c           isolated catch-up requests and stale-result validation
  session.c         session lifecycle and switching
  permissions_service.c policy presets, transactional get/set, grant listing/revocation
  approval.c independent automatic reviewer and human/event adapters
  task_service.c    scheduled-task and notification facade
  task_controller.c scheduled-task execution and worker control
  task_runner.c     built-in headless task execution through the client protocol
  task_worker.c     background scheduled execution lifecycle
  scheduler.c       due-task scanning and claim loop
  tasks.h           public scheduled-task DTO/callback facade
  services.c        turn/session/tool/memory/credit snapshots and operations
  cancel.c          cancellation plumbing
  output.c          output and rendering callbacks
  usage.c           token and credit accounting
  lock.c            runtime lock helpers
  sync.c            sync worker facade
  runtime.h         public runtime facade
  runtime_internal.h private shared declarations
  request.h         runtime_request definition
  result.h          runtime_result definition
```

CLI and Android may render results differently and provide platform callbacks,
but neither frontend reimplements core initialization, execution, persistence,
credits, memory, tool registration, or shutdown.

Passing a null scheduled-task runner selects the runtime's built-in client
runner. Scheduled agent work therefore uses the same session, execution and
result protocol without requiring a CLI application or a frontend worker.

`morph-runtime` links `morph-agent`, `morph-config`, `morph-credits`,
`morph-event`, `morph-mcp`, `morph-session`, `morph-skill`, `morph-sync`, and
`morph-tools`. Frontends link `morph-runtime` and never reach into its private
context. See `src/runtime/CMakeLists.txt` and `src/runtime/sources.list` for the
authoritative file list. The `sources.cmake` wrapper exposes that list to CMake.

The agent, runtime, persistence and permission modules each own a `sources.list`
manifest. Desktop CMake, Android CMake, and the iOS core build read the same
manifests so splitting a core implementation into new files does not leave
mobile builds behind. Keep each manifest to one relative source path per line.
Platform adapters and optional tools remain selected by each frontend. Mobile frontends pin
a separate core revision; this change does not upgrade those release pins.

## Session backups and import

In the CLI, `/sync backups` lists snapshots. `/sync restore-db <snapshot-id> <destination>`
restores a database to a specified path. Embedded hosts can import conversations into the
active database through `runtime_session_import_file()`. Import remaps session IDs and
related history in one transaction, skips source revisions already imported, and keeps a
changed source revision as a separate conversation. Media files travel through the sync
folders. The earlier mobile incident, compatibility limits and device checks are recorded
in the [synchronization review](archive/session-sync-review.md).
[Core importer](../src/runtime/session_import.c) · [CLI sync commands](../src/sapi/cli/commands/sync.c)

## Context budgets

The agent supplies its tokenizer to `model_estimate_input_tokens()` through a
counter callback. The model layer reuses the selected adapter's message and tool
serializers, so budgeting follows Chat Completions or Responses input without a
dependency from models back to agent tokenization. Runtime/project prefixes use
the same preparation helper for estimates and actual requests. Fields absent
from the wire, including tool titles and output schemas, consume no budget.

These counts remain local estimates, not provider-reported usage. The trigger is
the smaller of the configured threshold and context capacity minus output and
protocol reserves. Tokenizer differences and provider framing still require that
protocol margin. Compaction logs fixed input overhead and the resulting history
budget. BPE splitting processes complete text in bounded batches; the batch size
does not cap the text counted.

Tool results are UTF-8 repaired and redacted before their complete stored text,
including any omission marker, is checked against the tokenizer limit. Retention
refreshes cached counts before selecting history, keeps request/answer pairs and
complete tool exchanges, and shares unused user retention capacity with recent
history. These rules apply to active in-turn compaction as well as persisted
history; original transcript storage remains separate.

Checkpoint generation and retries run outside the database transaction. The
DeepSeek adapter disables thinking for checkpoint requests without changing
normal turn settings. Truncated output, blank text, and tool protocol output are
rejected; protocol retries request a shorter checkpoint. Provider finish reasons,
reasoning usage, and content sizes are logged even when the checkpoint fails.
Only candidate retention, replay validation, and the active request budget check
run inside the commit savepoint. A rejected candidate rolls back without erasing
request usage. Turns that attempted in-turn compaction retain their active tool
history and earlier checkpoints on failure so a later continuation can recover
work already performed.

Retention is selected before checkpoint generation using the configured summary
reserve and recent-history budgets. Retained tool exchanges are excluded from
the summary input and from its source ancestry. User requests remain available
as exact objective references. Tool-call reasoning is retained for provider
replay but excluded from checkpoint input; visible narration, calls, arguments,
and tool outcomes remain evidence. The commit uses the frozen selection and
rejects history growth since the snapshot instead of consuming unrepresented
results. Default checkpoints require six non-empty JSON string fields:
`objective`, `constraints`, `completed_work`, `working_state`, `pending_work`,
and `verification`. Custom compaction prompts retain their own output format.
Over-budget checkpoints are rewritten within the bounded retry loop, never
byte-clipped. Redaction and omission notices are included in the token check.

Runtime tool registries advertise full schemas for every enabled tool, including
MCP, extension, dynamic, image and video tools. Disabled tools remain excluded.
Skill catalogs include the names and full descriptions of enabled skills;
`activate_skill` loads the selected skill's full instructions on demand.
Activated skill instructions remain intact across context compaction.

The dynamic request context refreshes process status and the latest eight
session output records independently of conversation summaries. Artifact paths
share an 8192-byte budget and remain whole. Plans retain their stored evidence,
artifacts and pending steps when re-injected. Recorded status and output paths
are reference evidence, not proof of verification or objective completion.

## Startup diagnostics

Hosts may provide caller-owned `runtime_options.startup_error` storage. On a
configuration failure, `runtime_open()` fills the actual source path and its
validation detail (line, column, key, and reason) before cleaning up the partial
runtime. The output remains valid when the runtime handle is null. It is cleared
on each valid open attempt, including successful retries. Secondary sources such
as global/project `hooks.json` and project TOML retain their own file names.

`startup.failed` events also carry `error_code`, and, when available, `file`,
`line`, `column`, and `key`; the event message contains the specific reason.
CLI diagnostics use this output rather than attributing every initialization
parse error to the selected main TOML file. JSON syntax errors include a position
without echoing configuration contents or secrets.

## Background MCP startup

`runtime_options.auto_connect_mcp` enables configured servers whose
`auto_connect` is true. Hosts can additionally set `background_connect_mcp = 1`
to return from `runtime_open()` without waiting for those servers. Each server
has its own worker, so an unavailable service does not delay another service.
Zero preserves synchronous startup for existing hosts, including FastCGI and
mobile integrations. The interactive CLI opts in; one-shot and event-stream
CLI modes retain synchronous startup so their first request has its MCP tools.

Asynchronous session engines share the parent runtime's MCP connections. They
copy published tool bindings at construction and between turns, preserving their
own permissions and context. A cold session does not repeat connection or
discovery, and MCP management requests address the process service even when
they include a session ID.

Workers discover tools, resources, and prompts in a private registry. They
publish capabilities under the runtime execution lock between turns. A turn
already in progress keeps its existing tool set; newly ready capabilities are
available to subsequent turns. Failed discovery publishes no partial tool set;
publication errors roll back additions. Waiting for a running turn to finish
is a separate `registering` state and does not consume the connection deadline.

`runtime_mcp_info()` and `runtime_mcp_find()` expose `state`, `error_code`, and
monotonic `elapsed_ms`, in addition to the existing connection metadata. States
are disconnected, connecting, discovering, registering, ready, and failed.
The interactive footer shows `MCP ready/total`, `...` while work is pending,
and `!` when a server failed. `/mcp` shows per-server state, elapsed time, and
errors. `/mcp connect NAME` retries failed initialization;
`/mcp disconnect NAME` also cancels an in-progress startup worker.

While a server is initializing, explicit connect, discovery, and list requests
return `-EAGAIN` rather than sharing its transport. `connect_timeout > 0`
bounds background connection plus discovery; zero retains the transport's
30-second per-request timeout without an overall startup deadline. This setting
does not shorten subsequent tool executions. Stdio reads use an absolute
request deadline, support responses up to 16 MiB, preserve buffered messages,
and skip notifications or responses for other request IDs.

With background startup enabled, MCP event callbacks run on worker threads and
can overlap. Hosts must marshal callbacks onto their UI/event queue and keep
callback data alive until `runtime_close()` returns. Events include
`data.background = true` and preserve `mcp.connecting`, `mcp.connected`,
`mcp.discovering`, `mcp.ready`, and `mcp.failed`; `mcp.registering` reports waiting
for safe publication. Do not close the runtime from its worker callback.
Android and iOS hosts can opt in and render the same states using their native
UI; they do not need to implement connection workers or tool registration.
`runtime_close()` cancels and joins all startup workers before releasing MCP
clients, tools, and event sinks. HTTP interruption uses the existing curl
progress callback and a transfer loop that checks cancellation every 50 ms;
stdio interruption is checked at most every 100 ms while
waiting for responses. Child-process termination is bounded and reaped.

## Background session titles

A frontend can set `runtime_request.generate_session_title` on the first user
turn of an automatically created session. Explicit names and resumed sessions
leave it unset. The CLI uses this instead of truncating the first prompt into
a session name.

The runtime snapshots the text model, session identity, original name, billing
configuration, and a UTF-8-safe prompt bounded to 960 bytes. An isolated worker
uses the same model/provider with no tools, no output callbacks, a 30-second
request timeout, and no retries. Only a valid JSON title is accepted; it is
normalized to one line and limited to 36 Unicode characters. Requests for the
same session are deduplicated while running, and at most four jobs run at once.

Each worker owns its model, owned request/response buffers, cancellation token, and database connection.
The result updates metadata only if both the original display ID and name still
match. A duplicate title receives a stable display-ID suffix within the length
limit. Title updates preserve activity timestamps and never enter model history
or the transcript. Usage is billed to the original session and user rather than
the foreground turn. Failures leave the original name intact and are silent.

Manual rename and deletion cancel pending work, including a rename to the same
name. Switching sessions does not redirect or cancel the original request.
Shutdown cancels and joins workers before releasing runtime resources. Session
snapshots and name accessors read persisted titles so hosts see background
updates without receiving extra chat messages.

`session.title` background events bracket each request with `begin` and `end`
phases, including failure and cancellation. They use the runtime's event sink
on the worker thread; hosts opting into naming must marshal events to their
UI thread. The CLI shows `Naming session...` in the footer while work is pending,
without replacing foreground activity or printing metadata in the conversation.

## Conversation recaps

Recap is independent of compaction. `runtime_recap_request()` snapshots the
selected session's recent user messages and final answers and starts an isolated
request using the configured text model. The prompt is bounded to 32 KiB,
including instructions. Long messages retain both their beginning and end.
Tools, reasoning, and previous recaps are excluded. Model output must contain
`summary` (up to 700 Unicode characters) and nullable `next_action` (up to 200).
An invented next step is explicitly forbidden by the prompt.

The runtime owns the worker, model, owned request buffers, cancellation, and billing resources.
Requests have no tools, a 30-second timeout, and no model-level retries. Only
one request runs at a time. `session.recap` events carry begin/end phases,
session identity, history position, request revision, trigger type, and either
the structured result or an error code. Hosts must marshal the runtime event
sink from the worker thread and call `runtime_recap_is_current()` before
displaying an end event. Foreground turns and session navigation cancel work
and advance the revision; history position also detects writes from another
database connection. A late event cannot replace a newer request or enter the
wrong session. Shutdown cancels and joins the worker. Recaps do not write chat
messages, model history, or compaction records.

The CLI exposes `/recap`, maintains a lower-priority pending indicator, and
renders a sanitized, width-aware `Recap` block in the conversation feed. It displays `Next`
only when the model supplies one. Manual failures are shown; automatic failures
retry once after 30 seconds and otherwise stay silent. The automatic scheduler
requires 3 completed turns, 2 new turns since the last displayed recap, and 30
minutes after both focus loss and the last finished turn. It uses terminal focus
reports, not guessed keyboard inactivity. Focus return cancels only automatic
requests. The UI retains recap progress for its 32 most recently recapped
sessions across navigation. Set `general.auto_recap=false` to disable automatic
requests. Terminals without focus reporting retain manual `/recap` support.

Runtime state and callback lifetimes are described in [State ownership](state-ownership.md).

## Permission ownership

Runtime owns one session `tool_context` backed by `morph-permission`. The independent
library owns access/approval/reviewer evaluation, grants and review routing;
it depends on nbase, the database and command analysis, with no model, config or
frontend dependency.
Copied child registries borrow this same authority. The tool-call gate handles
opaque tools; path-aware tools and exec describe concrete operations instead.
`TOOL_FLAG_INTERNAL_APPROVAL` selects the tool-owned authorization boundary.
Installed Ext packages use installation trust independently of session modes:
native services own a per-call trusted context and executable extensions retain
their manifest sandbox. These contexts never grant authority to session tools.
Hooks run under the same effective sandbox; rewritten arguments are checked
and mandatory-human decisions bypass cached approvals.
Model and permission reads use lane/default snapshots without reserving lane
management, including reads during a turn. CLI model/permission selectors submit
their chosen commands to the existing command worker, preserving the original
command group and draft while persistence completes.

`runtime_permission_get_policy()` and `runtime_permission_set_policy()` are the
application API. Preset helpers live beside these APIs. A setter validates the
three dimensions, rejects active turns/children/processes, merges into the active
configuration under a file lock and writes atomically before updating runtime
state and clearing transient grants. Global defaults apply to future runtimes;
other running processes retain their existing policy. See
[the implementation specification](permissions-design.md) and
[acceptance evidence](permissions-acceptance.md).

## Multi-agent collaboration

Runtime owns `agent_control`, which implements the Codex collaboration tools.
Agents retain independent histories, mailboxes, skill activation and configured
guardrails; executions own cloned models, mutable tool bindings, ReAct contexts
and database connections. Child billing owns its actor identity and uses the
runtime's persistent usage observer. The root request remains bound until
workers are joined; drain admission prevents idle restarts from racing callback
restoration. Viewer follow-ups enter the runtime facade with a short actor lock,
without reentering the serialized primary-turn entry point. Selected thread
events have an atomic replay frontier and independent CLI transcript model.
See [multi-agent collaboration](multi-agent.md) for tool semantics,
Ultra mode selection, persistence, cancellation and migration.
