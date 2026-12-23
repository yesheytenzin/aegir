#!/bin/sh
# Run aegir verify contract annotation, soundness, solver, cache, and CLI tests.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
PYTHON=${PYTHON:-python3}
exec "$PYTHON" "$SCRIPT_DIR/run_verify_tests.py" "$LANG_BIN"
