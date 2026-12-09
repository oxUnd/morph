# Asynchronous commands

`exec` checks the command against the active permission policy. Workspace and
read-only calls use the OS sandbox by default. Full access runs on the host.
See [execution modes](sandbox.md#explicit-host-execution). Short commands return their
result directly. Commands still running after `yield_time_ms` return a process
session; `background=true` skips that initial wait. Returning from the tool does
not mean the command has finished.

Pipe-mode commands run in a separate OS session without the CLI's controlling
terminal. Interactive descendants such as `zsh -ic` cannot change the CLI's
foreground process group or suspend its input with `SIGTTIN`. Commands requiring
a terminal use `pty=true`, which provides a separate controlling terminal.
Both modes retain process-group interruption and termination.

## Task area and inspection

The interactive CLI summarizes running background commands in one live row:

```text
◉ 2 background jobs running · /jobs to view
```

While collecting a command's result, it expands only the command being waited on:

```text
◉ Waiting for background job (3m 10s · Esc to interrupt wait) · 2 running · /jobs to view
  └ cmake --build build -j8
```

The running marker pulses between normal and dim cyan every 500 ms, in sync
with the marker before `Working`. It keeps pulsing while the agent waits and
after a turn ends if background jobs remain, without changing line width or
repainting the composer.

The elapsed time is the command's running duration. Narrow terminals shorten the
hints while retaining `Esc` and `/jobs`. Commands are clipped to display width and
terminal controls are sanitized. Logs and the model-supplied `exec.description`
remain in `/jobs`; polling never creates another job. Completion removes the live
row immediately and leaves one history receipt, including the description and
exit status. Results remain available through `/jobs`.

In the interactive composer, `Esc` during an explicit `background` wait or the
runtime's final result collection ends the current wait/turn while retaining its
background commands. The draft remains editable. `Ctrl+C` still cancels the turn
and stops its commands. With queued prompts, `Esc` retains its existing behavior
of applying those prompts. Stop an individual job through `/jobs stop <id>` or the
job panel's `k` action.

`/jobs` opens the current conversation's live job list. Up/Down selects a command,
Enter opens its command, working directory, state, exit code, and output. Output
supports Up/Down, PageUp/PageDown, Home and End. `k` stops the selected process
group; `r` refreshes. Escape returns to the list, then closes the panel without a
close receipt. A pending permission/interaction dialog takes precedence over the
panel. The list refreshes once per second and preserves the selected process ID.

`/jobs <id>` opens a specific result. IDs may be complete `proc_...` IDs or unique
prefixes of their random suffix. `/jobs stop <id>` requests termination. These
commands are local actions available during an active turn. Non-interactive
queries return JSON; JSON command mode retains the command event envelope.

## Waiting and completion

The `background` tool replaces the former `process` tool. `process` is no longer
registered; historical transcript rows retain the original name and display
`process [deprecated]` so the old name cannot be mistaken for a current API.
A stale invocation fails with an explicit deprecation message pointing to
`background`. Update tool-name configuration to `background`; an existing
`disabled_tools = ["process"]` still disables `background` and logs a deprecation
notice, preserving the explicit restriction during migration.
Session IDs, result fields, storage and `process.started` / `process.completed`
events retain their existing contracts.

The `background` tool supports:

| Action | Behavior |
| --- | --- |
| `list` | List this conversation's current-runtime jobs; no process ID required |
| `poll` | Return on new output, exit, cancellation, or deadline |
| `wait` | Collect through intermediate output until exit, monitor event, cancellation, or deadline |
| `write` | Write stdin, then return the current snapshot |
| `interrupt` | Signal the process group, then return its current snapshot |
| `kill` | Request process-group termination, then return its current snapshot |

For `poll` and `wait`, the model chooses an integer `wait_ms` in the inclusive
range `0` to `[exec].max_wait_ms`. The configured maximum defaults to 600000 ms
(10 minutes); omitting `wait_ms` still uses 30000 ms, or the configured maximum
if it is smaller. The tool schema and description advertise the actual range.
Results report `wait_ms` and `max_wait_ms`. This is a collection budget, not the
command timeout: review any `monitor_events` before waiting again on a running
session. Invalid types, negative, fractional and out-of-range budgets are
rejected before any write or signal is applied. Explicit `wait_ms=0` performs a
nonblocking read. Pass the previous `next_cursor` as
`cursor` for replayable incremental output. UI inspection and completion notices
do not advance this cursor. Cancelling a wait leaves the process running;
stopping a process is a separate action.

For example, `[exec] max_wait_ms = 1200000` permits the model to choose waits up
to 20 minutes. The background tool's own timeout reserves time beyond that configured
maximum so it does not prematurely end a valid long wait. Waits remain cancellable.

Before each model request, the agent collects the output and exit states of
completed finite commands from the current turn whose results it has yet to read.
If commands are still running, it holds the draft response until it knows whether
the response needs more tool calls or is ready to become the final answer. When
the model is ready to finish, the runtime waits for remaining finite commands
and sends their results to the model for the final assessment. New user input or
cancellation interrupts this wait.

Use `service=true` for persistent servers/watchers. They remain tracked but do
not hold the final answer. `notify_only=true` also permits a finite command to
outlive the turn, and should be used only when the user explicitly requests
starting work and receiving a completion notice later. Neither flag means the
command succeeded. `background=true` alone does not waive result collection.

## Progress monitors

`monitor` runs an independent shell watcher for log, file or status changes:

```json
{"command":"python3 -u watch_download.py","description":"Detect download stalls","timeout_ms":300000}
```

The returned `session_id` is the watcher ID, managed by `background` or `/jobs`.
Its retained metadata has `monitor: true`. No target job is required or accepted.
Optional `workdir`, `host`, `network`
and `description` follow exec. The watcher reuses exec's AST authorization,
sandbox, cancellation and process group cleanup. Scoped children cannot start
persistent independent watches. Watchers are bounded services: default 5 minutes,
maximum 30 minutes, positive integer milliseconds. There are at most eight
running monitors per conversation, with no new configuration table.

For potentially long downloads and installations, start the work with
`background=true` and create a monitor before long waits. Use task-specific
signals for both stalled transfers and sustained low throughput; the runtime
does not infer download semantics from arbitrary shell commands. Choose sampling
windows and thresholds appropriate to the expected transfer, startup and phase
changes. For example, when a download writes incrementally to a known temporary
file, `watch_download.py` could contain:

```python
import os
import time

path = "download.part"
interval_seconds = 5.0
stall_seconds = 90.0
slow_window_seconds = 60.0
minimum_bytes_per_second = 16 * 1024
previous = None
window_size = 0
changed = window_started = time.monotonic()
while True:
    try:
        size = os.path.getsize(path)
    except FileNotFoundError:
        size = 0
    now = time.monotonic()
    if previous is None or size < previous:
        window_size, window_started = size, now
    if size != previous:
        changed = now
    elif now - changed >= stall_seconds:
        print(f"Transfer stalled: {path}, no growth for {now - changed:.1f}s, "
              f"{size} bytes", flush=True)
        break
    elapsed = now - window_started
    if elapsed >= slow_window_seconds:
        rate = (size - window_size) / elapsed
        if 0 < rate < minimum_bytes_per_second:
            print(f"Transfer too slow: {path}, {rate:.1f} bytes/s over "
                  f"{elapsed:.1f}s, {size} bytes", flush=True)
            break
        window_size, window_started = size, now
    previous = size
    time.sleep(interval_seconds)
```

This is task-specific evidence, not proof of a hung process. Preallocation,
buffering, retries or a later processing phase can require different signals.
Emit meaningful observations rather than periodic heartbeat noise. stdout lines
become observations; stderr remains diagnostic output. Partial lines accumulate
until newline or exit. Lines are capped at 4096 bytes on UTF-8 boundaries; each
collection returns at most 16 events. When a watcher's queue fills, newer records
replace the oldest, retaining recent evidence and its final `ended` record.
`omitted_events` on the first delivered record counts evictions since that
watcher's previous collection, including across reader updates. `output_gap`
reports omitted process output. Inspect retained output files when either reports
missing evidence; an arbitrary stream of observations is not lossless.

Monitor observations wake explicit `background.wait` and automatic turn-end
collection, without stopping the target. Explicit waits return `monitor_events`
and `wait_reason="monitor_event"`. Automatic collection inserts monitor records
into the next model request as untrusted reference data, distinct from completed
commands. The model diagnoses the target and decides whether to keep waiting,
stop, resume or change approach. For a confirmed problem, try an appropriate
alternative source, tool or resume strategy within the existing permissions,
using bounded retries. Stop the old writer and confirm its exit before starting
a replacement. Verify the downloaded artifact or installed version before
reporting success.

A watcher is independent of other processes: their completion does not stop it.
Its own exit, failure, stop or deadline produces an `ended` observation; it does
not terminate other work. If that work still needs monitoring, inspect the
watcher's status/stderr and renew the watch before waiting again. Stop obsolete
watches once the work completes. Renewal remains an ordinary authorized tool
call; watcher deadlines do not silently become unlimited.
Turn cancellation stops monitors created by that turn, and shutdown joins the
process manager before destroying watcher state. Watchers do not hold the final
answer. The process reader harvests events independently of tool waits into
bounded queues (16 events per watcher, 16 per model collection). `monitor.ready`
announces queued observations to the runtime; collection emits `monitor.output`
and `monitor.completed` as appropriate. A running turn collects observations at
model-request boundaries or while waiting. Connected, subscribed runtime-client
sessions can resume from idle on their ordinary worker, with normal permission
and cancellation handling. Controller loss, unsubscribe or a cancelled last turn
prevents automatic resumption; queued observations can be collected on a later
user turn. Read-only observers do not acquire execution authority. Synchronous
`runtime_execute_turn` embedders harvest on their next call instead of auto-starting.
Notification turns do not insert a fabricated user message or prepare/save a
memory request. Process lifecycle events and retained output keep their contracts.

## Ownership and retention

The runtime facade provides process list/read/stop operations; frontends do not
access tool internals. Process metadata is tagged with its conversation and turn.
Cross-conversation reads and controls are rejected. Completion callbacks run
outside the process-manager lock and are joined during shutdown. Final durations
are measured at process exit and do not increase on later reads.

The runtime retains state and a bounded, redacted completion snapshot in the
`process_jobs` table. Current-runtime details can read the memory output window
(`exec.max_session_output`, default 1 MiB per stream); model responses and saved
completion snapshots use `exec.max_inline_output` (default 32 KiB).

Independent spool files capture redacted output from offset zero under a shared
64 MiB quota. Read relevant file ranges to recover omitted inline bytes.
`*_path_bytes` and `*_path_truncated` report how much was captured. The gap from
`*_path_bytes` to `*_retained_from`, when `*_unrecoverable_bytes` is nonzero, is
unavailable in both storage paths and requires a narrower rerun. `next_cursor`
advances past inline omissions and cannot recover them. Spool files are temporary
and removed at shutdown; they are not unlimited log archival.

After restarting Morph, completed results remain inspectable. Records that were
still running in a different runtime show `unavailable`; Morph does not infer
that an old PID is alive or reattach it. Stored spool paths are not reused.
Reading a task list or refreshing its UI does not invoke the model.

The [terminal isolation review](archive/terminal-isolation-review.md) records the original incident and follow-up findings for other process launchers.
