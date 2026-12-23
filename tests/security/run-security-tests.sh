#!/bin/sh
# Security regression suite. Usage: run-security-tests.sh <aegir> [harness]
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
HARNESS=$2
PYTHON=${PYTHON:-python3}
TIMEOUT_BIN=""
if command -v timeout >/dev/null 2>&1; then
    TIMEOUT_BIN="timeout 90s"
fi
if [ -n "$HARNESS" ]; then
    exec $TIMEOUT_BIN "$PYTHON" "$SCRIPT_DIR/run_security_tests.py" "$LANG_BIN" "$HARNESS"
else
    exec $TIMEOUT_BIN "$PYTHON" "$SCRIPT_DIR/run_security_tests.py" "$LANG_BIN"
fi
