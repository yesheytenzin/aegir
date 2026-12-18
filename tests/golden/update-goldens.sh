#!/bin/sh
# Regenerate golden snapshots (review the diff before committing).
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/lang}}
(cd "$ROOT" && "$LANG_BIN" build --emit=ir examples/hello.agr) > "$SCRIPT_DIR/ir/hello.ir"
(cd "$ROOT" && "$LANG_BIN" build --emit=c examples/hello.agr) > "$SCRIPT_DIR/c/hello.c"
(cd "$ROOT" && "$LANG_BIN" build --emit=ir -O0 examples/arithmetic.agr) > "$SCRIPT_DIR/ir/arithmetic_o0.ir"
(cd "$ROOT" && "$LANG_BIN" build --emit=c -O0 examples/arithmetic.agr) > "$SCRIPT_DIR/c/arithmetic_o0.c"
git -C "$ROOT" --no-pager diff -- "$SCRIPT_DIR" || true
