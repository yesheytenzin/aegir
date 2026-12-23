#!/bin/sh
# Regenerate deterministic IR/C golden snapshots. Usage: update-goldens.sh [aegir]
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
cd "$ROOT"
"$LANG_BIN" build --emit=ir examples/tour/hello.agr > tests/golden/ir/hello.ir
"$LANG_BIN" build --emit=c examples/tour/hello.agr > tests/golden/c/hello.c
"$LANG_BIN" build --emit=ir -O0 examples/tour/arithmetic.agr > tests/golden/ir/arithmetic_o0.ir
"$LANG_BIN" build --emit=c -O0 examples/tour/arithmetic.agr > tests/golden/c/arithmetic_o0.c
"$LANG_BIN" build --emit=ir -O2 tests/golden/inputs/optimizer_checks.agr > tests/golden/ir/optimizer_checks.ir
"$LANG_BIN" build --emit=c -O2 tests/golden/inputs/optimizer_checks.agr > tests/golden/c/optimizer_checks.c
"$LANG_BIN" build --emit=ir -O2 --no-check-elision tests/golden/inputs/optimizer_checks.agr > tests/golden/ir/optimizer_checks_noelide.ir
"$LANG_BIN" build --emit=c -O2 --no-check-elision tests/golden/inputs/optimizer_checks.agr > tests/golden/c/optimizer_checks_noelide.c
"$LANG_BIN" build --emit=ir -O0 tests/golden/inputs/optimizer_checks.agr > tests/golden/ir/optimizer_checks_o0.ir
"$LANG_BIN" build --emit=c -O0 tests/golden/inputs/optimizer_checks.agr > tests/golden/c/optimizer_checks_o0.c
mkdir -p tests/golden/cfg
"$LANG_BIN" build --emit=cfg -O0 tests/golden/inputs/cfg_ssa.agr > tests/golden/cfg/cfg_ssa_o0.cfg
"$LANG_BIN" build --emit=cfg -O2 tests/golden/inputs/cfg_ssa.agr > tests/golden/cfg/cfg_ssa_o2.cfg
"$LANG_BIN" build --emit=ir -O2 tests/golden/inputs/aggregate_array_access.agr > tests/golden/ir/aggregate_array_access.ir
"$LANG_BIN" build --emit=c -O2 tests/golden/inputs/aggregate_array_access.agr > tests/golden/c/aggregate_array_access.c
mkdir -p tests/golden/llvm
"$LANG_BIN" build --emit=llvm -O2 examples/tour/hello.agr > tests/golden/llvm/hello.ll
"$LANG_BIN" build --emit=llvm -O2 tests/golden/inputs/optimizer_checks.agr > tests/golden/llvm/optimizer_checks.ll
echo "goldens: updated"
