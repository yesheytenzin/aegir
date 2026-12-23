#!/bin/sh
# Verify deterministic IR/C golden snapshots.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-golden.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
failed=0
check() {
    name=$1; shift
    out=$1; shift
    if (cd "$ROOT" && "$LANG_BIN" build "$@") > "$TMP/a" 2> "$TMP/err" && \
       cmp -s "$TMP/a" "$out"; then
        if ! (cd "$ROOT" && "$LANG_BIN" build "$@") > "$TMP/b" 2>/dev/null || ! cmp -s "$TMP/a" "$TMP/b"; then
            echo "FAIL golden/$name (nondeterministic output)"
            failed=$((failed + 1))
        else
            echo "PASS golden/$name"
        fi
    else
        echo "FAIL golden/$name"
        diff -u "$out" "$TMP/a" | sed -n '1,30p' || true
        failed=$((failed + 1))
    fi
}
check ir/hello.ir "$SCRIPT_DIR/ir/hello.ir" --emit=ir examples/tour/hello.agr
check c/hello.c "$SCRIPT_DIR/c/hello.c" --emit=c examples/tour/hello.agr
check ir/arithmetic_o0.ir "$SCRIPT_DIR/ir/arithmetic_o0.ir" --emit=ir -O0 examples/tour/arithmetic.agr
check c/arithmetic_o0.c "$SCRIPT_DIR/c/arithmetic_o0.c" --emit=c -O0 examples/tour/arithmetic.agr
check ir/optimizer_checks.ir "$SCRIPT_DIR/ir/optimizer_checks.ir" --emit=ir -O2 tests/golden/inputs/optimizer_checks.agr
check c/optimizer_checks.c "$SCRIPT_DIR/c/optimizer_checks.c" --emit=c -O2 tests/golden/inputs/optimizer_checks.agr
check ir/optimizer_checks_noelide.ir "$SCRIPT_DIR/ir/optimizer_checks_noelide.ir" --emit=ir -O2 --no-check-elision tests/golden/inputs/optimizer_checks.agr
check c/optimizer_checks_noelide.c "$SCRIPT_DIR/c/optimizer_checks_noelide.c" --emit=c -O2 --no-check-elision tests/golden/inputs/optimizer_checks.agr
check ir/optimizer_checks_o0.ir "$SCRIPT_DIR/ir/optimizer_checks_o0.ir" --emit=ir -O0 tests/golden/inputs/optimizer_checks.agr
check c/optimizer_checks_o0.c "$SCRIPT_DIR/c/optimizer_checks_o0.c" --emit=c -O0 tests/golden/inputs/optimizer_checks.agr
check cfg/cfg_ssa_o0.cfg "$SCRIPT_DIR/cfg/cfg_ssa_o0.cfg" --emit=cfg -O0 tests/golden/inputs/cfg_ssa.agr
check cfg/cfg_ssa_o2.cfg "$SCRIPT_DIR/cfg/cfg_ssa_o2.cfg" --emit=cfg -O2 tests/golden/inputs/cfg_ssa.agr
check ir/aggregate_array_access.ir "$SCRIPT_DIR/ir/aggregate_array_access.ir" --emit=ir -O2 tests/golden/inputs/aggregate_array_access.agr
check c/aggregate_array_access.c "$SCRIPT_DIR/c/aggregate_array_access.c" --emit=c -O2 tests/golden/inputs/aggregate_array_access.agr
check llvm/hello.ll "$SCRIPT_DIR/llvm/hello.ll" --emit=llvm -O2 examples/tour/hello.agr
check llvm/optimizer_checks.ll "$SCRIPT_DIR/llvm/optimizer_checks.ll" --emit=llvm -O2 tests/golden/inputs/optimizer_checks.agr
if [ "$failed" -eq 0 ]; then
    exit 0
fi
exit 1
