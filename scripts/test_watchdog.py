#!/usr/bin/env python3
"""CTest launcher: preserve output, capture stalled threads, then stop the process tree."""

import argparse
import json
from pathlib import Path
import re
import sys
import time

from check_concurrency import positive_seconds, run_command


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=positive_seconds, default=120)
    parser.add_argument("--output-root", type=Path, required=True)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args(argv)
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        parser.error("a command is required after --")
    name = next((item.split("=", 1)[1] for item in command
                 if item.startswith("--gtest_filter=")), Path(command[0]).name)
    directory = args.output_root / (re.sub(r"[^A-Za-z0-9_.-]", "_", name)[:140] +
                                    f"-{time.time_ns()}")
    directory.mkdir(parents=True)
    log = directory / "output.log"
    result = run_command(command, args.timeout, log)
    sys.stdout.write(log.read_text(errors="replace"))
    (directory / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    if result["status"] != "passed":
        print(f"Watchdog {result['status']}; diagnostics: {directory}", file=sys.stderr)
    return 124 if result["status"] == "timeout" else result["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
