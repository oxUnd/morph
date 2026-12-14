#!/bin/sh
# Prepare all dependencies before the first sandboxed call.
set -eu
cd "$(dirname "$0")"
uv venv --allow-existing --python "${PYTHON:-python3.12}" .venv
uv pip install --compile-bytecode --python .venv/bin/python -r requirements.txt
.venv/bin/python -IB setup_model.py
