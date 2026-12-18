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


def web_credentials(path, stream):
    """Accept a private launcher handoff only for the inspected Web configuration."""
    raw = stream.read(65537)
    if len(raw) > 65536:
        raise ValueError("Web credential handoff is too large.")
    try:
        packet = json.loads(raw)
        values = packet["values"]
        fingerprint = packet["fingerprint"]
        expected = inspect_config(path) if path.exists() else {"names": ["OPENAI_API_KEY"], "fingerprint": ""}
    except (KeyError, TypeError, ValueError, UnicodeError):
        raise ValueError("Invalid Web configuration or credential handoff.") from None
    if fingerprint != expected["fingerprint"]:
        raise ValueError("Web configuration changed. Refresh API keys and retry.")
    if not isinstance(values, dict) or not values.keys() <= set(expected["names"]):
        raise ValueError("Unexpected Web credential names.")
    if any(not isinstance(v, str) or not v.strip() or "\0" in v for v in values.values()):
        raise ValueError("Invalid Web credential value.")
    return values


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
