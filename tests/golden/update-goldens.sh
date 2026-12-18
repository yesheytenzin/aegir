#!/bin/sh
# Regenerate deterministic IR/C golden snapshots. Usage: update-goldens.sh [lang]
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/lang}}
cd "$ROOT"
"$LANG_BIN" build --emit=ir examples/tour/hello.agr > tests/golden/ir/hello.ir
"$LANG_BIN" build --emit=c examples/tour/hello.agr > tests/golden/c/hello.c
"$LANG_BIN" build --emit=ir -O0 examples/tour/arithmetic.agr > tests/golden/ir/arithmetic_o0.ir
"$LANG_BIN" build --emit=c -O0 examples/tour/arithmetic.agr > tests/golden/c/arithmetic_o0.c
echo "goldens: updated"
