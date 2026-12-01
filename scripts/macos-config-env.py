#!/usr/bin/env python3
"""Inspect a launcher config without returning credentials or config contents."""

import hashlib
import json
from pathlib import Path
import re
import sys
import tomllib


def inspect_config(path):
    with Path(path).open("rb") as stream:
        source = stream.read(8 * 1024 * 1024 + 1)
    if len(source) > 8 * 1024 * 1024:
        raise ValueError("Configuration is too large.")
    config = tomllib.loads(source.decode("utf-8"))
    names = set()

    def visit(value):
        if isinstance(value, dict):
            for key, child in value.items():
                if key == "api_key_env":
                    if not isinstance(child, str):
                        raise ValueError("api_key_env must be a string.")
                    if child:
                        if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", child) is None:
                            raise ValueError("api_key_env must name an environment variable.")
                        names.add(child)
                else:
                    visit(child)
        elif isinstance(value, list):
            for child in value:
                visit(child)

    visit(config)
    return {"names": sorted(names), "fingerprint": hashlib.sha256(source).hexdigest()}


def main():
    try:
        result = inspect_config(sys.argv[1])
    except (tomllib.TOMLDecodeError, UnicodeError):
        result = {"error": "Invalid TOML configuration. Fix the selected file and retry."}
    except OSError:
        result = {"error": "The selected configuration could not be read."}
    except ValueError as error:
        result = {"error": str(error)}
    print(json.dumps(result))
    return 1 if "error" in result else 0


if __name__ == "__main__":
    sys.exit(main())
