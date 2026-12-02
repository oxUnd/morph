# Concurrency checks

These checks find exercised lock-order inversions, data races and stalled
execution. Passing does not prove that every possible execution is deadlock-free.

## Native execution and deadlines

```sh
cmake -S . -B build
cmake --build build
cmake --build build --target check-concurrency
```

The runner discovers enabled GoogleTests, shuffles their order with a recorded
seed, and starts each case in a separate process. Its default filter includes
Agent control, events, budgets, child runtimes, turns, convergence, runtime-client
execution, MCP background management, process sessions, permission grant visits,
memory visibility/evidence and tool ownership. An empty match is an error.
A skipped case is not passing validation. Use `--filter '*'` to request all
enabled cases or an explicit GoogleTest filter for a narrower investigation:

```sh
python3 scripts/check_concurrency.py --binary build/bin/morph-tests \
  --filter 'AgentControlTest.*' --repeat 20 --seed 42 --timeout 60 \
  --output-root build/concurrency/repeated
```

The optional live MCP test is separated from the default hermetic selection
unless `MORPH_TEST_MCP_COMMAND` supplies a real stdio server. The summary lists
that separation as `external_integration`; an explicit filter can select it,
and a skip then fails the requested run.

Each invocation creates a unique directory beneath `--output-root`. `--output`
instead requires a new or empty directory, preventing earlier evidence from
being overwritten. `summary.json` records selections, repeats, durations,
failures, skipped cases and the binary SHA-256. A rebuild changing that binary
during execution invalidates the run. Each case retains its complete merged output.
`--shard-count N --shard-index I` partitions discovery order before shuffling
(`0 <= I < N`). Every summary retains the full discovery and selected cases;
the union of shards must cover discovery exactly once. An empty shard fails.

On timeout the watchdog captures stacks before killing and reaping the process
group and snapshots descendants of a still-running test to stop helpers that
created their own sessions. macOS uses `sample`; Linux uses `gdb` and also
records available `/proc` thread diagnostics. With nbase/glibc debug types it
also reports mutex waiters and owning Linux thread IDs; unavailable owner data
is explicitly marked. Stack capture has an independent
eight-second deadline. Missing tools or OS permission errors remain in the
diagnostic output. A timeout always fails, even if capture fails.

With CMake 3.29+ and Python available, CTest's discovered GoogleTests also use this
watchdog. `MORPH_TEST_TIMEOUT_SECONDS` defaults to 120; CTest allows an additional
20 seconds for diagnostics and cleanup. Earlier CMake versions retain the CTest
deadline but require this runner for automatic stack capture.

## Lock ordering on Linux

Install Valgrind and gdb, then configure a separate Debug build:

```sh
cmake -S . -B build-locks -DCMAKE_BUILD_TYPE=Debug -DENABLE_HELGRIND_TESTS=ON
cmake --build build-locks
ctest --test-dir build-locks -R '^concurrency_helgrind_detector$' --output-on-failure
ctest --test-dir build-locks -R '^concurrency_helgrind$' --output-on-failure
```

Helgrind observes the pthread operations behind nbase's public mutex API. It
records lock acquisition dependencies and reports cycles with both acquisition
stacks, even when the two paths execute at different times without hanging.
Its existing handling of recursive mutexes, condition-variable release/reacquire
and mutex destruction avoids introducing another application lock implementation
or mutable process-global diagnostic registry.

`concurrency_helgrind_detector` proves the detector accepts consistent ordering,
recursive acquisition and condition waits, then rejects an intentional inversion
and an application wait without its mutex with exit code 86. These probes run
separately from production regressions.

This pass checks lock ordering and pthread misuse. `tests/helgrind-locks.supp`
defers all data-race reports to TSan, whose C/C++ atomic model is appropriate for
them. It additionally matches only known p11-kit exit finalization and glibc
internal wait broadcast frames for both timed and untimed waits. Those rules
require `__pthread_cond_wait_common` immediately below the interceptor; direct
application signals and invalid waits remain checked. This is the library path
documented in [Valgrind bug 392331](https://bugs.kde.org/show_bug.cgi?id=392331).
It does not suppress project lock-order violations. Raw `.helgrind` files remain
alongside test logs, including the original diagnostic when a rule is corrected.

Valgrind 3.22 cannot execute the Landlock setup used by five sandbox subprocess
cases. The default Helgrind selection records these exclusions as `native_only`
in its summary; native and TSan selections include them. An explicit `--filter`
overrides the default selection. Never disable application sandbox permissions
to make a diagnostic run pass. Native Linux sandbox checks require Landlock in
the guest kernel; `ENOSYS` is an environment validation gap, not passing coverage.
Test-only runtime-client waits, convergence deadlines, runtime entry waits,
the inherited deadline, positive process readiness/exit waits and MCP startup
budgets use a tenfold scale under Helgrind and TSan
(`MORPH_TEST_TIMEOUT_SCALE=10`). Native runs retain their original limits;
production timeouts are unchanged. Convergence mock iteration caps scale with
their clocks. The MCP mock remains held until startup and
independent publication are checked.

## Data races with TSan

```sh
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DENABLE_TSAN=ON
cmake --build build-tsan
cmake --build build-tsan --target check-concurrency
```

TSan and ASan/UBSan require separate builds; configuring both is an error. The
runner verifies a TSan-instrumented binary before accepting this mode and makes
reports fail with exit code 86. Missing instrumentation is an error. TSan is a
data-race detector; a clean TSan run alone does not establish consistent lock
ordering or correct message, cancellation and shutdown protocols.
`concurrency_tsan_detector` requires the separate-field positive control to
report a real data race with exit code 86, and the ordered synchronization probe
to remain clean. The adjacent atomic/racy-field specimen is also retained and
measured. Its result is saved as `detected` or `not_validated` in a unique
`concurrency/tsan-selfcheck/` report; a missed adjacent race is a detector limit,
not validated coverage. Crashes, startup failures, timeouts or inconsistent
report/exit-code behavior still fail the self-check.
An ARM64 Linux comparison detected the adjacent race in 100/100 GCC runs, while
Clang 18 missed it in 29/100 runs. Hosted x86-64 GCC and repeated Apple TSan
probes also exposed misses. Compiler selection alone cannot establish coverage.
CI requires 20 consecutive positive-control passes. A failed positive control
invalidates that run; do not retry it until green and claim the original passed.
The [TSan algorithm](https://github.com/google/sanitizers/wiki/ThreadSanitizerAlgorithm)
documents finite shadow-access history and possible missed races.
The `check-concurrency` target runs the selected detector's self-check before
application cases; an instrumented binary alone cannot pass that preflight.
On a failed Linux process-exit wait, the case additionally records bounded
`/proc` process/thread states and child commands. These diagnostics do not retry
the assertion or convert the failed wait into a passing result.

`.github/workflows/concurrency.yml` runs native, Helgrind and TSan jobs separately
and uploads diagnostics even on failure. Helgrind uses four disjoint shards to
keep the complete selection within each job's deadline. The TSan artifact also
retains probe machine code and compiler commands for instrumentation audits.

## Transaction boundaries and reviewed paths

The ORM owns each database transaction and its connection lock. Application
code prepares owned inputs, calls an atomic model operation, and emits events
after it returns. A transaction must not call back into a controller, frontend,
model request, task manager, or other arbitrary application code.

The Agent delivery, completion and budget paths now call dedicated atomic ORM
operations. ReAct and Agent controllers do not acquire database locks.

Compaction freezes a storage selection, builds a proposed replay in memory, and
validates it outside a transaction. The ORM compares the complete saved history
snapshot before atomically committing the summary, retained rows and source
links. Concurrent appends or edits reject the stale proposal without undoing the
other writer's changes. Token-count callbacks likewise operate on materialized
rows outside the connection lock; their updates use checked atomic model writes.
Permission grant visitors consume a materialized snapshot after releasing the
connection lock, including when a visitor launches a concurrent grant update.
Memory visibility callbacks likewise run after the session selection lease is
released, with no outer application database lock. Memory updates recheck the
latest user evidence within the model write; a concurrent replacement input
rejects the stale write and preserves the stored record and version. Restoring
skills reads activation names before loading skill files. Hook batches,
directory grants and session edits use atomic ORM operations, with application
preparation and JSON rendering outside their database scopes.

The source boundary check rejects transaction ownership in these coordination
and compaction modules, memory/tool preparation, permission context, hook
management and runtime protocol dispatch. Turn begin/finish and history repair
also prepare typed records outside a database scope, then call atomic ORM model
interfaces. Repair and finish compare a full owned snapshot before applying
changes; a concurrent edit or append rejects the stale proposal without changing
messages, token totals or history. Assistant rendering, redaction, JSON work and
token counting precede the transaction. The source check permits no application
transaction owners.
Snapshot reads preserve cancellation and allocation errors through a typed
status API. Cancellation during preparation leaves its output owner empty and
stored history unchanged; it is not collapsed into a generic database error.

For other mutexes, preserve the explicit event-to-controller order used by child
subscription. Event serialization intentionally holds the per-agent event lock
across selected callbacks; callbacks must respect that order. Worker shutdown
must release state locks before joining workers that need those locks. Condition
waits must retain predicate loops and monotonic total deadlines. Test these
protocols with controlled barriers or promises, not sleeps alone.
Process waiters perform a bounded drain/reap pass themselves, so a blocked
asynchronous notification cannot stop output/exit collection. The regression
holds that callback until the waiter has checked output, exit code and frozen
duration; releasing the callback is not a prerequisite for those assertions.
Cancellation predicates also run outside the process-manager mutex. A separate
regression requires a predicate to inspect its own session before it returns,
covering spawn, poll and wait without relying on a recursive mutex.

## Helper process startup

The pinned nbase source receives `vendor/patches/nbase-posix-process-group-race.patch`.
The child alone creates its process group and signals readiness afterward. The
parent publishes the handle only after that handshake; it no longer races a
second `setpgid` against the child. Failed isolation still rejects startup. This
fixes intermittent Git diff and clipboard helper `I/O error` results without
retrying failed operations.
`ProcessTest.ConcurrentNewGroupsPreserveChildIsolation` checks concurrent startup
and verifies actual group isolation inside the child before exec.
