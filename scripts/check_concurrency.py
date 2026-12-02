#!/usr/bin/env python3
"""Run isolated GoogleTests with deadlines, stack capture and concurrency tools."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import random
import re
import shutil
import signal
import subprocess
import sys
import time


DEFAULT_FILTER = (
    "AgentControlTest.*:AgentEventBatchingTest.*:AgentBudgetVerificationTest.*:"
    "AgentChildRuntimeTest.*:AgentPlanControlTest.*:RuntimeAgentsTest.*:"
    "RuntimeClientTest.*:RuntimeMcpBackgroundTest.*:RuntimeExecuteTest.*:"
    "AgentTurnTest.*:ReactAgentConvergenceTest.*:TestToolOwnership.*:ProcessTest.*:"
    "DatabaseTest.PermissionGrant*:MemoryTest.VisibilityCallbacksAllowConcurrentDatabaseWrites:"
    "MemoryTest.UserWritesRejectReplacedEvidenceWithoutChangingStoredData:"
    "RuntimeQueryTest.MemoryVisibilityAllowsConcurrentWritesAndRejectsStaleUserEvidence"
)

# Valgrind 3.22 cannot execute the Landlock sandbox setup. These cases remain
# mandatory in native and TSan runs; no sandbox policy is weakened for tools.
HELGRIND_NATIVE_ONLY = (
    "AgentControlTest.ChildPatchKeepsOwnershipWhileFullAccessShellUsesHost",
    "AgentBudgetVerificationTest.ScopedChildCompilesAndRunsCTestInPrivateScratchButCannotWriteSibling",
    "AgentBudgetVerificationTest.AncestorShellCannotRetainBroadLeaseWhileNestedWriterOwnsAFile",
    "ProcessTest.TempdirHonoringShellUsesPrivateScratchForLargeHereDocuments",
    "ProcessTest.PrivateScratchEnvironmentRetainsWritesWithoutGlobalTemporaryAccess",
)
EXTERNAL_TESTS = ("RuntimeMcpBackgroundTest.LiveServerPublishesToolsAndBecomesReady",)


def positive_seconds(value):
    number = float(value)
    if not math.isfinite(number) or number <= 0:
        raise argparse.ArgumentTypeError("must be a finite positive number")
    return number


def discover_tests(output):
    suite = None
    names = []
    for raw in output.splitlines():
        line = raw.split("#", 1)[0].rstrip()
        if not line:
            continue
        if not line[0].isspace():
            suite = line.strip() if line.endswith(".") else None
        elif suite:
            name = suite + line.strip()
            if not any(part.startswith("DISABLED_") for part in re.split(r"[./]", name)):
                names.append(name)
    return names


def descendant_pids(parent):
    result = subprocess.run(["ps", "-axo", "pid=,ppid="], capture_output=True,
                            text=True, timeout=2, check=True)
    children = {}
    for line in result.stdout.splitlines():
        pid, owner = map(int, line.split())
        children.setdefault(owner, []).append(pid)
    descendants, pending = [], [parent]
    while pending:
        family = children.get(pending.pop(), [])
        descendants.extend(family)
        pending.extend(family)
    return descendants


def stop_group(process):
    """Stop the process group and live descendants in separate sessions."""
    if os.name == "posix":
        descendants = []
        if process.poll() is None:
            try:
                descendants = descendant_pids(process.pid)
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                print(f"Descendant capture failed: {error}", file=sys.stderr)
        for pid in reversed(descendants):
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    elif process.poll() is None:
        process.kill()
    process.wait(timeout=5)


def capture_stacks(pid, destination):
    """Best effort diagnostics have their own deadline; failure stays visible."""
    with destination.open("w", encoding="utf-8") as stream:
        stream.write(f"Stack capture for pid {pid}\n")
        stream.flush()
        if sys.platform == "darwin" and shutil.which("sample"):
            command = ["sample", str(pid), "1", "-file", str(destination.with_suffix(".sample"))]
        elif shutil.which("gdb"):
            command = ["gdb", "--batch", "--nx", "-iex", "set auto-load off",
                       "-ex", "set pagination off", "-ex", "thread apply all bt",
                       "-ex", "source " + str(Path(__file__).with_name("concurrency_gdb.py")),
                       "-ex", "detach", "-p", str(pid)]
        else:
            command = None
            stream.write("No stack debugger available; install gdb or use macOS sample.\n")
        if command:
            try:
                subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, timeout=8,
                               check=False)
            except (OSError, subprocess.TimeoutExpired) as error:
                stream.write(f"Stack capture failed: {error}\n")
        tasks = Path(f"/proc/{pid}/task")
        if tasks.is_dir():
            for task in sorted(tasks.iterdir()):
                for entry in ("comm", "wchan", "stack", "syscall"):
                    try:
                        stream.write(f"\n{task.name}/{entry}:\n{(task / entry).read_text()}")
                    except OSError as error:
                        stream.write(f"\n{task.name}/{entry}: {error}\n")


def run_command(command, timeout, output, environment=None):
    started = time.monotonic()
    with output.open("w", encoding="utf-8") as stream:
        process = subprocess.Popen(command, stdout=stream, stderr=subprocess.STDOUT,
                                   env=environment, start_new_session=os.name == "posix")
        try:
            try:
                code = process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                capture_stacks(process.pid, output.with_suffix(".stacks"))
                return {"status": "timeout", "exit_code": None,
                        "duration": time.monotonic() - started}
            return {"status": "passed" if code == 0 else "failed", "exit_code": code,
                    "duration": time.monotonic() - started}
        finally:
            stop_group(process)


def tool_command(mode, binary, report):
    if mode == "helgrind":
        executable = shutil.which("valgrind")
        if not executable:
            raise ValueError("Helgrind requested but valgrind is not installed")
        return [executable, "--tool=helgrind", "--error-exitcode=86", "--track-lockorders=yes",
                "--history-level=approx",
                "--suppressions=" + str(Path(__file__).resolve().parents[1] /
                                        "tests/helgrind-locks.supp"),
                f"--log-file={report}", str(binary)]
    return [str(binary)]


def validate_tsan(binary):
    executable = shutil.which("nm")
    if not executable:
        raise ValueError("TSan validation requires nm")
    result = subprocess.run([executable, str(binary)], capture_output=True, text=True,
                            timeout=20, check=False)
    if result.returncode or not re.search(r"\b_?__tsan_init\b", result.stdout):
        raise ValueError("TSan requested but the binary has no __tsan_init; use ENABLE_TSAN=ON")


def binary_signature(binary):
    metadata = binary.stat()
    return (metadata.st_dev, metadata.st_ino, metadata.st_size,
            metadata.st_mtime_ns, metadata.st_mode)


def binary_digest(binary):
    digest = hashlib.sha256()
    with binary.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True, type=Path)
    parser.add_argument("--mode", choices=("native", "helgrind", "tsan"), default="native")
    parser.add_argument("--filter", help="GoogleTest filter; '*' explicitly selects all")
    parser.add_argument("--timeout", type=positive_seconds, default=60)
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--seed", type=int, default=0, help="reproducible test-order shuffle seed")
    parser.add_argument("--shard-count", type=int, default=1)
    parser.add_argument("--shard-index", type=int, default=0)
    destination = parser.add_mutually_exclusive_group(required=True)
    destination.add_argument("--output", type=Path,
                        help="new or empty artifact directory; never overwrites earlier evidence")
    destination.add_argument("--output-root", type=Path,
                             help="create a unique run directory beneath this root")
    args = parser.parse_args(argv)
    if args.repeat <= 0:
        parser.error("--repeat must be positive")
    if args.shard_count <= 0 or not 0 <= args.shard_index < args.shard_count:
        parser.error("require --shard-count > 0 and 0 <= --shard-index < --shard-count")
    binary = args.binary.resolve()
    excluded = HELGRIND_NATIVE_ONLY if args.mode == "helgrind" and args.filter is None else ()
    external = (EXTERNAL_TESTS if args.filter is None and
                not os.environ.get("MORPH_TEST_MCP_COMMAND") else ())
    selection_filter = args.filter if args.filter is not None else DEFAULT_FILTER
    if excluded or external:
        selection_filter += "-" + ":".join(excluded + external)
    output = (args.output if args.output else args.output_root / str(time.time_ns())).resolve()
    if output.exists() and any(output.iterdir()):
        parser.error("--output must be new or empty")
    output.mkdir(parents=True, exist_ok=True)
    summary = {"mode": args.mode, "binary": str(binary), "filter": selection_filter,
               "native_only": list(excluded), "external_integration": list(external),
               "shard": {"index": args.shard_index, "count": args.shard_count},
               "seed": args.seed, "results": [],
               "status": "incomplete"}
    environment = os.environ.copy()
    environment.pop("GTEST_OUTPUT", None)
    if args.mode in ("helgrind", "tsan"):
        environment["MORPH_TEST_TIMEOUT_SCALE"] = "10"
    if args.mode == "tsan":
        environment["TSAN_OPTIONS"] = (environment.get("TSAN_OPTIONS", "") +
                                       ":abort_on_error=0:halt_on_error=1:exitcode=86")
    try:
        if args.mode == "tsan":
            validate_tsan(binary)
        tool_command(args.mode, binary, output / "preflight.helgrind")
        signature = binary_signature(binary)
        summary["binary_sha256"] = binary_digest(binary)
        discovery = output / "discovery.log"
        result = run_command([str(binary), "--gtest_list_tests", f"--gtest_filter={selection_filter}"],
                             args.timeout, discovery, environment)
        if result["status"] != "passed":
            raise ValueError(f"test discovery {result['status']}; see {discovery}")
        names = discover_tests(discovery.read_text(errors="replace"))
        if not names:
            raise ValueError("filter selected no enabled tests")
        summary["discovered_tests"] = names.copy()
        names = names[args.shard_index::args.shard_count]
        if not names:
            raise ValueError("shard selected no enabled tests")
        summary["selected_tests"] = names.copy()
        randomizer = random.Random(args.seed)
        for iteration in range(args.repeat):
            randomizer.shuffle(names)
            for name in names:
                if binary_signature(binary) != signature:
                    raise ValueError("test binary changed during this run; finish rebuilding before rerunning")
                ordinal = len(summary["results"]) + 1
                safe_name = re.sub(r"[^A-Za-z0-9_.-]", "_", name)[:140]
                log = output / f"{ordinal:05d}-{safe_name}.log"
                command = tool_command(args.mode, binary, log.with_suffix(".helgrind"))
                command += [f"--gtest_filter={name}", "--gtest_color=no"]
                result = run_command(command, args.timeout, log, environment)
                if result["status"] == "passed" and not re.search(
                        r"\[==========\] Running 1 test from", log.read_text(errors="replace")):
                    result["status"] = "failed"
                    result["reason"] = "test did not report executing exactly one case"
                if result["status"] == "passed" and "[  SKIPPED ]" in log.read_text(errors="replace"):
                    result["status"] = "skipped"
                result.update(test=name, iteration=iteration + 1, log=log.name)
                summary["results"].append(result)
                print(f"{result['status']}: {name} ({result['duration']:.2f}s)", flush=True)
                summary["status"] = "running"
                (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
        summary["status"] = ("passed" if all(item["status"] == "passed"
                                           for item in summary["results"]) else "failed")
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        summary["status"] = "failed"
        summary["error"] = str(error)
        print(f"concurrency checks failed: {error}", file=sys.stderr)
    except KeyboardInterrupt:
        summary["status"] = "interrupted"
    finally:
        (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    return 0 if summary["status"] == "passed" else 1


if __name__ == "__main__":
    sys.exit(main())
