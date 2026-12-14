# Tool concurrency and local video depth

## Scope and ownership

Chat owns the turn, including Canvas requests and delegated steps. The existing
ReAct workers run tools. Runtime controls admission immediately before execution,
after registry policy and argument checks. It owns no additional model loop,
persistent job queue or generation scheduler. Tools without a policy keep their
ordinary lifecycle. The feature does not change the provider's parallel-call
setting or the number of subagents.

~~~mermaid
flowchart TD
    Canvas[Canvas video selection] --> Chat[Owning Chat turn]
    CLI[CLI or Web prompt] --> Chat
    Chat --> Worker[ReAct tool worker]
    Worker --> Check{Arguments and permission}
    Check -->|Denied| End[Return tool result]
    Check -->|Allowed| Gate{Tool and group slots}
    Gate -->|Busy| Queue[Process queue]
    Queue -->|Wake and recheck| Gate
    Queue -->|Full, timeout or cancel| End
    Gate -->|Admitted| Exec[Sandboxed vid_depth subprocess]
    Exec --> Verify[Check MP4 and attach artifact]
    Verify --> Release[Release slots after process exit]
    Release --> End
    End -->|Canvas success| Record[Chat records asset and version]
~~~

The diagram follows the video transform. Native, MCP and built-in tools
use the same admission path and retain their own execution mechanisms.

## Declaration

An extension can declare a shared group and a per-tool ceiling in its manifest.

```toml
[execution]
concurrency_group = "gpu"
max_concurrency = 1
```

An operator can bind builtins, extensions and MCP tools by registered name and
set capacity in config.toml.

```toml
[concurrency.groups.gpu]
max_concurrency = 1
max_queue_size = 32
queue_timeout_seconds = 300
scope = "host"

[concurrency.groups.video_encode]
max_concurrency = 2
max_queue_size = 16
queue_timeout_seconds = 120
scope = "process"

[concurrency.tools.vid_depth]
group = "gpu"
max_concurrency = 1
```

The user selects the group, falling back to the manifest. A tool ceiling and
group capacity both apply. An operator can narrow a declared ceiling. A group
without configuration allows one running call, 32 waiters and 300 seconds of
waiting. Use host scope for GPU work. Counts are logical permits, with no
guarantee of physical GPU memory isolation.

| Operator intent | Configuration | Effective behavior |
| --- | --- | --- |
| Install vid_depth alone | Package defaults | One call at a time across cooperating processes |
| Serialize another tool with extraction | Bind its registered name to `gpu` | Both tools compete for the same slot |
| Allow two GPU jobs but only one depth extraction | Raise the GPU group limit to two on all hosts sharing the lock directory | Another GPU tool can occupy the second slot |
| Reject excess work immediately | Set `max_queue_size = 0` | A busy pool returns `queue_full` without spawning a process |

## Lifecycle and limits

1. Resolve the retained tool handle, validate arguments and authorize the call.
2. Admit immediately when both limits allow it. Otherwise enqueue in arrival
   order. An earlier waiter blocked by its tool ceiling may be skipped so
   another tool can use idle capacity. A full queue rejects excess work.
3. A waiting worker holds no model, child process or GPU allocation. Cancellation,
   shutdown and a monotonic deadline remove the waiter. The execution budget
   excludes queue wait, subject to the caller's total deadline.
4. Execute with a scoped permit. Keep it through actual completion even if
   the observer stops waiting. Reap subprocesses and release on all paths.
5. Publish tool.queued, tool.admitted, tool.queue_timeout and tool.queue_rejected
   as applicable. tool.running follows admission. Queue positions refer to
   local waiters. Preserve the existing terminal event and artifact lifecycle.

Process scope shares state within a service. Host scope coordinates processes
of the same OS user via a private directory of locked slots. Capacity conflicts
and unavailable coordination fail closed. Queue length and ordering are local.
There is no distributed ordering or durable replay of cancelled tasks.

## Video depth

The vid_depth executable transforms an authorized local video to relative
grayscale depth. An exec extension must explicitly opt into video_transform
and exec_context. Only the selected input and a private output location are
added to the invocation's sandbox. Validate the resulting MP4 before attaching
it as a video. Model weights and private runtime files stay outside Git.
See [the package](../exts/vid-depth/README.md).

A source video on Canvas supplies a single reference to a new depth step.
The owner conversation binds the source, resolution and optional time interval
to vid_depth. Its retained result is an ordinary video reference that can feed
vid_gen. Cancellation uses the owning Chat turn. No provider generation is
needed for the transformation itself.

The Canvas catalog reports `video_depth_available` from the registered and
enabled media tool. Opening the menu checks this field without loading
weights. A depth step retains exactly one video edge, the selected resolution
and optional interval. Its worker must match the claimed input path and
settings. The host validates the source and output permissions before admission
and checks them again before launch. The output contract requires a regular
`.mp4` file in the private directory, an MP4 header, positive integer dimensions,
positive duration and `video/mp4` MIME type.

The extension decodes by timestamp and runs Video Depth Anything Small in
bounded chunks. Eight common frames let it align scale and offset and blend
across chunk boundaries. It normalizes depth over the entire selected clip
before encoding. The output represents relative depth. It cannot recover
metric distances or guarantee that a downstream generator will reproduce
exact camera motion. A provider may receive the derived video if the user
later submits it as a generation reference.

## Acceptance

Exercise mixed tools, tool ceilings, shared groups, queue overflow, timeout,
denial, cancellation before and after admission, shutdown, failed subprocesses,
concurrent sessions, separate processes and restart. Check unchanged legacy
calls. Verify the installed package on a real GPU, validate the MP4 time base
and grayscale frames, and check the served Canvas flow and reference wiring.

## Local verification

With the package installed and FastCGI built, run the following from the
repository root with FFmpeg on PATH.

```sh
python3 tests/test_fastcgi_video_depth.py
```

The test uses a temporary workspace, database, Unix socket and loopback
model fixture. It checks the Canvas model catalog, submits a one-second
480p interval, drives a Chat child through claim, extraction, asset lookup
and result recording, then verifies the completed run. The extension and
inference are real. The model fixture keeps the test independent of paid APIs.

On an Apple M1 Pro with 32 GiB unified memory, three independent CLI processes
each extracted a 24-frame 480p clip with the same GPU group. Measured waits
were 4 ms, 14,998 ms and 30,014 ms. All returned silent grayscale H.264.
This includes cold process and model startup and should not be extrapolated
linearly to longer clips. Keep one GPU slot as the initial setting.
