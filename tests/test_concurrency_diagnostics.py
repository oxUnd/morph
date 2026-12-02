#!/usr/bin/env python3
"""Exercise detection, discovery and watchdog behavior, including real subprocesses."""

import argparse
import contextlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("check_concurrency", ROOT / "scripts/check_concurrency.py")
CHECKS = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CHECKS)


class DiagnosticsTest(unittest.TestCase):
    def test_shards_execute_every_discovered_case_once_without_overlap(self):
        expected = {f"Suite.Case{index}" for index in range(7)}
        completed = []
        with tempfile.TemporaryDirectory() as directory:
            for shard in range(3):
                def run(command, timeout, output, environment):
                    if "--gtest_list_tests" in command:
                        output.write_text("Suite.\n" + "".join(
                            f"  Case{index}\n" for index in range(7)))
                    else:
                        output.write_text("[==========] Running 1 test from 1 test suite.\n")
                    return {"status": "passed", "exit_code": 0, "duration": 0.01}
                output = Path(directory) / str(shard)
                with mock.patch.object(CHECKS, "run_command", side_effect=run):
                    self.assertEqual(CHECKS.main([
                        "--binary", str(PROBE), "--shard-count", "3",
                        "--shard-index", str(shard), "--output", str(output)]), 0)
                summary = json.loads((output / "summary.json").read_text())
                self.assertEqual(set(summary["discovered_tests"]), expected)
                executed = [result["test"] for result in summary["results"]]
                self.assertEqual(set(executed), set(summary["selected_tests"]))
                completed.extend(executed)
        self.assertEqual(set(completed), expected)
        self.assertEqual(len(completed), len(expected))

    def test_discovery_preserves_parameterized_names_and_rejects_disabled(self):
        self.assertEqual(CHECKS.discover_tests(
            "Running main()\nSuite.\n  First\n  DISABLED_Hidden\n"
            "Type/Suite/0. # TypeParam = int\n  Case/0 # GetParam() = 4\n"),
            ["Suite.First", "Type/Suite/0.Case/0"])
        self.assertEqual(CHECKS.discover_tests("[==========] Running 0 tests\n"), [])

    def test_seconds_reject_nan_infinity_and_nonpositive(self):
        for value in ("nan", "inf", "0", "-1"):
            with self.subTest(value=value), self.assertRaises(argparse.ArgumentTypeError):
                CHECKS.positive_seconds(value)

    def test_missing_helgrind_is_failure(self):
        with mock.patch.object(CHECKS.shutil, "which", return_value=None):
            with self.assertRaisesRegex(ValueError, "not installed"):
                CHECKS.tool_command("helgrind", Path("binary"), Path("report"))

    def test_uninstrumented_binary_is_not_a_tsan_pass(self):
        with mock.patch.object(CHECKS.shutil, "which", return_value="nm"), \
                mock.patch.object(CHECKS.subprocess, "run", return_value=
                                  subprocess.CompletedProcess([], 0, "main\n", "")):
            with self.assertRaisesRegex(ValueError, "no __tsan_init"):
                CHECKS.validate_tsan(Path("binary"))

    def test_empty_discovery_and_skipped_cases_cannot_pass(self):
        for listing, execution, expected in (
                ("", "", "failed"),
                ("Suite.\n  Case\n", "[==========] Running 1 test from 1 test suite.\n"
                 "[  SKIPPED ] Suite.Case\n", "failed"),
                ("Suite.\n  Case\n", "[==========] Running 0 tests\n", "failed"),
                ("Suite.\n  Case\n", "[==========] Running 1 test from 1 test suite.\n", "passed")):
            with self.subTest(listing=listing, execution=execution), \
                    tempfile.TemporaryDirectory() as directory:
                def run(command, timeout, output, environment):
                    output.write_text(listing if "--gtest_list_tests" in command else execution)
                    return {"status": "passed", "exit_code": 0, "duration": 0.01}
                output = Path(directory) / "reports"
                with mock.patch.object(CHECKS, "run_command", side_effect=run):
                    code = CHECKS.main(["--binary", str(PROBE), "--output", str(output)])
                self.assertEqual(code, 0 if expected == "passed" else 1)
                self.assertEqual(json.loads((output / "summary.json").read_text())["status"],
                                 expected)

    def test_clean_process_output_and_exit_are_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "probe.log"
            result = CHECKS.run_command([str(PROBE), "ordered"], 5, output)
            self.assertEqual(result["status"], "passed")

    def test_rebuild_during_execution_invalidates_the_run(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "probe"
            shutil.copy2(PROBE, binary)
            output = Path(directory) / "reports"
            def run(command, timeout, log, environment):
                if "--gtest_list_tests" in command:
                    log.write_text("Suite.\n  First\n  Second\n")
                else:
                    log.write_text("[==========] Running 1 test from 1 test suite.\n")
                    with binary.open("ab") as changed:
                        changed.write(b"rebuilt")
                return {"status": "passed", "exit_code": 0, "duration": 0.01}
            with mock.patch.object(CHECKS, "run_command", side_effect=run):
                self.assertEqual(CHECKS.main([
                    "--binary", str(binary), "--output", str(output)]), 1)
            summary = json.loads((output / "summary.json").read_text())
            self.assertEqual(summary["status"], "failed")
            self.assertEqual(len(summary["results"]), 1)
            self.assertIn("binary changed", summary["error"])
            self.assertEqual(len(summary["binary_sha256"]), 64)

    def test_deadline_captures_evidence_then_reaps_process(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "probe.log"
            result = CHECKS.run_command([str(PROBE), "stall"], 0.15, output)
            self.assertEqual(result["status"], "timeout")
            self.assertIn("Probe waiting", output.read_text())
            self.assertIn("Stack capture", output.with_suffix(".stacks").read_text())
            self.assertLess(result["duration"], 15)

    def test_watchdog_contains_a_real_mutex_cycle(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "cycle.log"
            result = CHECKS.run_command([str(PROBE), "deadlock"], 0.2, output)
            self.assertEqual(result["status"], "timeout", output.read_text())
            self.assertIn("two-thread mutex cycle", output.read_text())
            self.assertTrue(output.with_suffix(".stacks").is_file())

    def test_launcher_returns_timeout_and_keeps_original_output(self):
        with tempfile.TemporaryDirectory() as directory:
            result = subprocess.run(
                [sys.executable, str(ROOT / "scripts/test_watchdog.py"), "--timeout", "0.15",
                 "--output-root", directory, "--", str(PROBE), "stall"],
                capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 124)
            self.assertIn("Probe waiting", result.stdout)
            reports = list(Path(directory).glob("*/result.json"))
            self.assertEqual(len(reports), 1)
            self.assertEqual(json.loads(reports[0].read_text())["status"], "timeout")

    def test_process_tree_is_reaped_after_timeout(self):
        if os.name != "posix":
            self.skipTest("POSIX process groups required")
        with tempfile.TemporaryDirectory() as directory:
            marker = Path(directory) / "escaped"
            child = "import pathlib,time;time.sleep(1);pathlib.Path(%r).touch()" % str(marker)
            parent = ("import subprocess,sys,time;subprocess.Popen([sys.executable,'-c',%r],"
                      "start_new_session=True);"
                      "time.sleep(30)") % child
            with mock.patch.object(CHECKS, "capture_stacks"):
                result = CHECKS.run_command([sys.executable, "-c", parent], 0.2,
                                           Path(directory) / "tree.log")
            self.assertEqual(result["status"], "timeout")
            subprocess.run([sys.executable, "-c", "import time;time.sleep(1.2)"], check=True)
            self.assertFalse(marker.exists())


class HelgrindTest(unittest.TestCase):
    def test_observes_inversion_without_needing_an_actual_hang(self):
        with tempfile.TemporaryDirectory() as directory:
            for scenario, expected in (("ordered", 0), ("condition", 0),
                                       ("condition_untimed", 0), ("condition_unlocked_wait", 86),
                                       ("inversion", 86)):
                report = Path(directory) / f"{scenario}.helgrind"
                command = CHECKS.tool_command("helgrind", PROBE, report) + [scenario]
                result = CHECKS.run_command(command, 30, Path(directory) / f"{scenario}.log")
                self.assertEqual(result["exit_code"], expected, report.read_text())
                if scenario == "inversion":
                    self.assertIn("lock order", report.read_text())
                elif scenario == "condition_unlocked_wait":
                    self.assertIn("pthread_cond", report.read_text())


class TSanTest(unittest.TestCase):
    def test_positive_control_and_adjacent_race_observation(self):
        CHECKS.validate_tsan(PROBE)
        environment = os.environ.copy()
        environment["TSAN_OPTIONS"] = "abort_on_error=0:halt_on_error=1:exitcode=86:verbosity=1"
        if REPORT_ROOT:
            destination = REPORT_ROOT / str(time.time_ns())
            destination.mkdir(parents=True)
            reports = contextlib.nullcontext(str(destination))
        else:
            reports = tempfile.TemporaryDirectory()
        with reports as directory:
            summary = {"binary_sha256": CHECKS.binary_digest(PROBE),
                       "positive_control": "incomplete", "probes": {}}
            report = Path(directory) / "summary.json"
            for scenario, expected in (("ordered", 0), ("race_separate", 86)):
                output = Path(directory) / f"{scenario}.log"
                result = CHECKS.run_command([str(PROBE), scenario], 20, output, environment)
                summary["probes"][scenario] = result
                report.write_text(json.dumps(summary, indent=2) + "\n")
                self.assertEqual(result["exit_code"], expected, output.read_text())
                if scenario != "ordered":
                    self.assertIn("ThreadSanitizer: data race", output.read_text())
            summary["positive_control"] = "passed"
            output = Path(directory) / "race.log"
            result = CHECKS.run_command([str(PROBE), "race"], 20, output, environment)
            reported = "ThreadSanitizer: data race" in output.read_text()
            summary["probes"]["adjacent_race"] = dict(
                result, coverage="detected" if reported else "not_validated")
            report.write_text(json.dumps(summary, indent=2) + "\n")
            self.assertIn(result["exit_code"], (0, 86), output.read_text())
            self.assertEqual(result["exit_code"] == 86, reported, output.read_text())
            print("Adjacent atomic/racy-field observation: " +
                  ("detected" if reported else "missed; not validated coverage"), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--helgrind", action="store_true")
    parser.add_argument("--tsan", action="store_true")
    parser.add_argument("--output-root", type=Path)
    options = parser.parse_args()
    PROBE = options.probe.resolve()
    REPORT_ROOT = options.output_root.resolve() if options.output_root else None
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(
        HelgrindTest if options.helgrind else TSanTest if options.tsan else DiagnosticsTest)
    sys.exit(0 if unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful() else 1)
