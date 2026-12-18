#!/bin/sh
# Self-hosting parity tests: host vs stage1 vs stage2 on the documented
# bootstrap subset, plus dual stdlib compilation (io, testing, os).
# Usage: run_selfhost_tests.sh [--cfg release]
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
cd "$ROOT"
CFG=release
while [ $# -gt 0 ]; do
    case "$1" in
        --cfg) CFG=$2; shift 2 ;;
        *) echo "usage: run_selfhost_tests.sh [--cfg release]" >&2; exit 2 ;;
    esac
done
LANG_BIN=${LANG_BIN:-$ROOT/build/release/lang}
STAGE1=${STAGE1:-$ROOT/build/$CFG/stage1/langc}
STAGE2=${STAGE2:-$ROOT/build/$CFG/stage2/langc}
LIBRT=${LIBRT:-$ROOT/build/release/librt.a}
CC=${CC:-cc}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-selfhost.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
PASS=0
FAIL=0
pass() { PASS=$((PASS + 1)); echo "PASS selfhost/$1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL selfhost/$1${2:+: $2}"; }

for bin in "$LANG_BIN" "$STAGE1" "$STAGE2"; do
    if [ ! -x "$bin" ]; then
        echo "selfhost: missing binary $bin (run make bootstrap)" >&2
        exit 2
    fi
done

emit_expected() {
    sed -n 's|^// expect: ||p' "$1"
}

run_case() {
    name=$1
    file=$2
    exp="$TMP/$name.expected"
    host_out="$TMP/$name.host"
    emit_expected "$file" > "$exp"
    if ! "$LANG_BIN" run "$file" > "$host_out" 2> "$TMP/$name.hosterr"; then
        fail "$name-host-run" "exit nonzero"
        return
    fi
    if ! cmp -s "$exp" "$host_out"; then
        fail "$name-host-output" "host output differs from // expect directives"
        return
    fi
    pass "$name-host-run"
    for stage in 1 2; do
        if [ "$stage" = "1" ]; then compiler="$STAGE1"; else compiler="$STAGE2"; fi
        cfile="$TMP/$name.stage$stage.c"
        if ! "$compiler" "$file" stdlib > "$cfile" 2> "$TMP/$name.stage$stage.err"; then
            fail "$name-stage$stage-compile" "$(head -1 "$TMP/$name.stage$stage.err")"
            continue
        fi
        if ! "$CC" -std=c11 -O0 -g -Wall -Wextra -Werror -Wno-infinite-recursion \
              -I src/runtime "$cfile" "$LIBRT" -pthread -o "$TMP/$name.stage$stage.bin" \
              > "$TMP/$name.stage$stage.ccout" 2>&1; then
            fail "$name-stage$stage-cc" "$(head -3 "$TMP/$name.stage$stage.ccout")"
            continue
        fi
        if ! "$TMP/$name.stage$stage.bin" > "$TMP/$name.stage$stage.out" 2> "$TMP/$name.stage$stage.runerr"; then
            fail "$name-stage$stage-run" "exit nonzero"
            continue
        fi
        if ! cmp -s "$exp" "$TMP/$name.stage$stage.out"; then
            fail "$name-stage$stage-output" "output differs"
            continue
        fi
        pass "$name-stage$stage"
    done
    if cmp -s "$TMP/$name.stage1.c" "$TMP/$name.stage2.c"; then
        pass "$name-stage-parity-c"
    else
        fail "$name-stage-parity-c" "stage1/stage2 emitted C differs"
    fi
}

run_case hello tests/conformance/syntax/hello.agr
run_case arithmetic examples/tour/arithmetic.agr
run_case arrays_for tests/conformance/m4/arrays_for.agr
run_case strings tests/conformance/m4/strings.agr
run_case struct_nested tests/conformance/m4/struct_nested.agr
run_case structs tests/conformance/types/structs.agr
run_case os_channels tests/conformance/stdlib/os_channels.agr
run_case stdlib_subset tests/bootstrap/cases/stdlib_subset.agr

# Negative subset behavior: both stages reject invalid input cleanly.
for bad in bad_type bad_feature; do
    for stage in 1 2; do
        if [ "$stage" = "1" ]; then compiler="$STAGE1"; else compiler="$STAGE2"; fi
        set +e
        "$compiler" "tests/bootstrap/cases/$bad.agr" stdlib > "$TMP/$bad.stage$stage.c" 2> "$TMP/$bad.stage$stage.err"
        rc=$?
        set -e
        if [ "$rc" != "0" ] && [ ! -s "$TMP/$bad.stage$stage.c" ] && grep -q "error" "$TMP/$bad.stage$stage.err"; then
            pass "$bad-stage$stage"
        else
            fail "$bad-stage$stage" "rc=$rc err=$(head -1 "$TMP/$bad.stage$stage.err")"
        fi
    done
done

# Dual stdlib compilation: supported stdlib modules format/lint/doc under the
# host toolchain and compile through both self-hosted stages above (the
# stdlib_subset case imports the actual stdlib/io, stdlib/testing, stdlib/os).
for f in stdlib/io/mod.agr stdlib/testing/mod.agr stdlib/os/mod.agr; do
    if "$LANG_BIN" fmt --check "$f" >/dev/null 2>&1 && "$LANG_BIN" lint "$f" >/dev/null 2>&1; then
        pass "dual-stdlib-host-$(basename "$(dirname "$f")")"
    else
        fail "dual-stdlib-host-$(basename "$(dirname "$f")")"
    fi
done
if "$LANG_BIN" doc --check >/dev/null 2>&1; then
    pass dual-stdlib-doc
else
    fail dual-stdlib-doc
fi

# Determinism: repeated emission from the same compiler must be byte-identical.
for stage in 1 2; do
    if [ "$stage" = "1" ]; then compiler="$STAGE1"; else compiler="$STAGE2"; fi
    "$compiler" tests/bootstrap/cases/stdlib_subset.agr stdlib > "$TMP/det$stage.a"
    "$compiler" tests/bootstrap/cases/stdlib_subset.agr stdlib > "$TMP/det$stage.b"
    if cmp -s "$TMP/det$stage.a" "$TMP/det$stage.b"; then
        pass "deterministic-stage$stage"
    else
        fail "deterministic-stage$stage"
    fi
done

echo "selfhost: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
