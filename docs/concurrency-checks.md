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
execution, MCP background management, process sessions, permission grant visits
and tool ownership. An empty match is an error. A skipped case is not passing
validation. Use `--filter '*'` to request all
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
with exit code 86. These probes run separately from production regressions.

This pass checks lock ordering and pthread misuse. `tests/helgrind-locks.supp`
defers all data-race reports to TSan, whose C/C++ atomic model is appropriate for
them. It additionally matches only known p11-kit exit finalization and glibc
internal timed-wait broadcast frames. It does not suppress project lock-order
violations. Raw `.helgrind` files remain alongside test logs.

Valgrind 3.22 cannot execute the Landlock setup used by five sandbox subprocess
cases. The default Helgrind selection records these exclusions as `native_only`
in its summary; native and TSan selections include them. An explicit `--filter`
overrides the default selection. Never disable application sandbox permissions
to make a diagnostic run pass. Native Linux sandbox checks require Landlock in
the guest kernel; `ENOSYS` is an environment validation gap, not passing coverage.
Test-only runtime-client waits, convergence deadlines, runtime entry waits,
the inherited deadline and MCP startup budgets use a tenfold scale under Helgrind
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
`concurrency_tsan_detector` additionally checks that an intentional data race
is reported, while an ordered synchronization probe remains clean.

`.github/workflows/concurrency.yml` runs native, Helgrind and TSan jobs separately
and uploads diagnostics even on failure.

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

The source boundary check rejects transaction ownership in these coordination
and compaction modules. Existing turn persistence, history repair, permission
grant updates, runtime session edits and memory preparation still contain legacy
application transaction scopes; they require their own typed model interfaces
before that ban can cover every application module. This audit does not label
those remaining scopes as eliminated or proven safe.

For other mutexes, preserve the explicit event-to-controller order used by child
subscription. Event serialization intentionally holds the per-agent event lock
across selected callbacks; callbacks must respect that order. Worker shutdown
must release state locks before joining workers that need those locks. Condition
waits must retain predicate loops and monotonic total deadlines. Test these
protocols with controlled barriers or promises, not sleeps alone.

## Helper process startup

The pinned nbase source receives `vendor/patches/nbase-posix-process-group-race.patch`.
The child alone creates its process group and signals readiness afterward. The
parent publishes the handle only after that handshake; it no longer races a
second `setpgid` against the child. Failed isolation still rejects startup. This
fixes intermittent Git diff and clipboard helper `I/O error` results without
retrying failed operations.
`ProcessTest.ConcurrentNewGroupsPreserveChildIsolation` checks concurrent startup
and verifies actual group isolation inside the child before exec.
