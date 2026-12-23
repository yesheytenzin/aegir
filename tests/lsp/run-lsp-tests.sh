#!/bin/sh
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
PYTHON=${PYTHON:-python3}
TIMEOUT_BIN=""
if command -v timeout >/dev/null 2>&1; then TIMEOUT_BIN="timeout 60s"; fi
$TIMEOUT_BIN "$PYTHON" "$SCRIPT_DIR/run_lsp_tests.py" "$LANG_BIN"
