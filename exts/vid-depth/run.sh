#!/bin/sh
set -eu
cd "${0%/*}"
exec .venv/bin/python -IB main.py
