#!/bin/sh
# Self-hosting parity tests: host vs stage1 vs stage2 on the documented
# bootstrap subset, plus dual stdlib compilation (prelude, io, testing, os,
# core, math, and text::string) and generic collections over raw slots.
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
LANG_BIN=${LANG_BIN:-$ROOT/build/release/aegir}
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
run_case enums_match tests/bootstrap/cases/enums_match.agr
run_case contracts tests/bootstrap/cases/contracts.agr
run_case spawn tests/bootstrap/cases/spawn.agr
run_case compound_assignment tests/bootstrap/cases/compound_assignment.agr
run_case eval_order tests/bootstrap/cases/eval_order.agr
run_case drop_unchecked tests/bootstrap/cases/drop_unchecked.agr
run_case drop_moves tests/bootstrap/cases/drop_moves.agr
run_case deref_reference tests/bootstrap/cases/deref_reference.agr
run_case ref_locals_conformance tests/conformance/memory/ref_locals.agr
run_case borrows_conformance tests/conformance/memory/borrows.agr
run_case moves_conformance tests/conformance/memory/moves.agr
run_case field_move_conformance tests/conformance/memory/field_move.agr
run_case ref_locals tests/bootstrap/cases/ref_locals.agr
run_case ref_returns tests/bootstrap/cases/ref_returns.agr
run_case literals_range tests/bootstrap/cases/literals_range.agr
run_case generic_slot_syntax tests/bootstrap/cases/generic_slot_syntax.agr
run_case generics_prelude tests/bootstrap/cases/generics_prelude.agr
run_case stdlib_generics tests/bootstrap/cases/stdlib_generics.agr
run_case generics_option_result tests/conformance/m4/generics_option_result.agr
run_case traits_basic tests/conformance/semantics/traits_basic.agr
run_case trait_generic_bounds tests/conformance/semantics/trait_generic_bounds.agr
run_case trait_move_dispatch tests/conformance/semantics/trait_move_dispatch.agr
run_case drop_raii tests/conformance/memory/drop_raii.agr
run_case subset_vec tests/bootstrap/cases/subset_vec.agr
run_case subset_map_set tests/bootstrap/cases/subset_map_set.agr
run_case stdlib_string_math tests/conformance/stdlib/string_math.agr

# Native FFI parity: extern "C" calls through a C helper object. Host uses
# `aegir build --link`; stages emit C that links the same object.
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -c tests/bootstrap/cases/extern_helper.c -o "$TMP/extern_helper.o"
emit_expected tests/bootstrap/cases/extern_interop.agr > "$TMP/extern.expected"
if "$LANG_BIN" build tests/bootstrap/cases/extern_interop.agr --link "$TMP/extern_helper.o" -o "$TMP/extern.host.bin" >/dev/null 2>&1 && \
   "$TMP/extern.host.bin" > "$TMP/extern.host" 2>/dev/null && cmp -s "$TMP/extern.expected" "$TMP/extern.host"; then
    pass "extern_interop-host-native"
else
    fail "extern_interop-host-native" "host native build/run differs"
fi
for stage in 1 2; do
    if [ "$stage" = "1" ]; then compiler="$STAGE1"; else compiler="$STAGE2"; fi
    cfile="$TMP/extern.stage$stage.c"
    if "$compiler" tests/bootstrap/cases/extern_interop.agr stdlib > "$cfile" 2> "$TMP/extern.stage$stage.err" && \
       "$CC" -std=c11 -O0 -g -Wall -Wextra -Werror -Wno-infinite-recursion -I src/runtime \
          "$cfile" "$LIBRT" "$TMP/extern_helper.o" -pthread -o "$TMP/extern.stage$stage.bin" >/dev/null 2>&1 && \
       "$TMP/extern.stage$stage.bin" > "$TMP/extern.stage$stage.out" 2>/dev/null && \
       cmp -s "$TMP/extern.expected" "$TMP/extern.stage$stage.out"; then
        pass "extern_interop-stage$stage"
    else
        fail "extern_interop-stage$stage" "stage$stage compile/link/run differs"
    fi
done
if cmp -s "$TMP/extern.stage1.c" "$TMP/extern.stage2.c"; then
    pass "extern_interop-stage-parity-c"
else
    fail "extern_interop-stage-parity-c" "stage1/stage2 emitted C differs"
fi

# Runtime contract traps must match host exit status and trap code line.
for spec in "requires_fail tests/conformance/contracts/requires_fail.agr R0006" \
            "ensures_fail tests/conformance/contracts/ensures_fail.agr R0007" \
            "ensures_param_mutated tests/conformance/contracts/ensures_param_mutated.agr R0007" \
            "loop_invariant_fail tests/conformance/contracts/loop_invariant_fail.agr R0008" \
            "loop_decreases_fail tests/conformance/contracts/loop_decreases_fail.agr R0009"; do
    set -- $spec
    name=$1; file=$2; code=$3
    set +e
    "$LANG_BIN" run "$file" > /dev/null 2> "$TMP/$name.host.err"
    host_rc=$?
    set -e
    for stage in 1 2; do
        if [ "$stage" = "1" ]; then compiler="$STAGE1"; else compiler="$STAGE2"; fi
        if ! "$compiler" "$file" stdlib > "$TMP/$name.stage$stage.c" 2> "$TMP/$name.stage$stage.err"; then
            fail "trap-$name-stage$stage-compile"
            continue
        fi
        if ! "$CC" -std=c11 -O0 -g -Wall -Wextra -Werror -Wno-infinite-recursion \
              -I src/runtime "$TMP/$name.stage$stage.c" "$LIBRT" -pthread -o "$TMP/$name.stage$stage.bin" \
              >/dev/null 2>&1; then
            fail "trap-$name-stage$stage-cc"
            continue
        fi
        set +e
        "$TMP/$name.stage$stage.bin" > /dev/null 2> "$TMP/$name.stage$stage.runerr"
        rc=$?
        set -e
        if [ "$host_rc" -eq 101 ] && [ "$rc" -eq 101 ] && \
           head -n1 "$TMP/$name.stage$stage.runerr" | grep -q "runtime error\[$code\]"; then
            pass "trap-$name-stage$stage"
        else
            fail "trap-$name-stage$stage" "rc=$rc host_rc=$host_rc"
        fi
    done
done

# Negative subset behavior: both stages reject invalid input cleanly with the
# host diagnostic code, 1-based line:col span, and registered base message.
# This includes host-only diagnostic parity fixtures for E0312/E0316
# (missing return/function name as value), E0340 (cyclic import),
# E0342 (generic syntax), E0347 (removed syntax), E0348 (? propagation),
# and E0351 (attributes).
# Each bad_*.agr carries:
#   // bootstrap-expect-error: E####
#   // bootstrap-expect-span: L:C
#   // bootstrap-expect-message: <registered base message>
# and optionally // bootstrap-host-accepts for subset-only rejections (the
# host accepts the construct, e.g. generics, but the bootstrap subset does not).
for file in tests/bootstrap/cases/bad_*.agr; do
    name=$(basename "$file" .agr)
    code=$(sed -n 's|^// bootstrap-expect-error: ||p' "$file" | head -n1)
    span=$(sed -n 's|^// bootstrap-expect-span: ||p' "$file" | head -n1)
    base=$(sed -n 's|^// bootstrap-expect-message: ||p' "$file" | head -n1)
    if [ -z "$code" ] || [ -z "$span" ] || [ -z "$base" ]; then
        fail "$name-directives" "missing bootstrap-expect-* directives"
        continue
    fi
    prefix="$file:$span: error[$code]: $base"
    host_accepts=0
    if grep -q '^// bootstrap-host-accepts$' "$file"; then
        host_accepts=1
    fi
    set +e
    "$LANG_BIN" check "$file" > "$TMP/$name.host.out" 2> "$TMP/$name.host.err"
    host_rc=$?
    set -e
    if [ "$host_accepts" -eq 0 ]; then
        if [ "$host_rc" = "0" ]; then
            fail "$name-host-reject" "host accepted invalid subset case"
        elif [ -s "$TMP/$name.host.out" ]; then
            fail "$name-host-reject" "host wrote stdout on rejection"
        elif ! head -n1 "$TMP/$name.host.err" | grep -qF "$prefix"; then
            fail "$name-host-reject" "host diagnostic differs: $(head -n1 "$TMP/$name.host.err")"
        else
            pass "$name-host-diagnostic"
        fi
    else
        if [ "$host_rc" != "0" ]; then
            fail "$name-host-accepts" "host rejected subset-only case: $(head -n1 "$TMP/$name.host.err")"
        else
            pass "$name-host-accepts"
        fi
    fi
    for stage in 1 2; do
        if [ "$stage" = "1" ]; then compiler="$STAGE1"; else compiler="$STAGE2"; fi
        set +e
        "$compiler" "$file" stdlib > "$TMP/$name.stage$stage.c" 2> "$TMP/$name.stage$stage.err"
        rc=$?
        set -e
        if [ "$rc" = "0" ]; then
            fail "$name-stage$stage" "expected nonzero exit"
        elif [ -s "$TMP/$name.stage$stage.c" ]; then
            fail "$name-stage$stage" "emitted C on rejection"
        elif ! head -n1 "$TMP/$name.stage$stage.err" | grep -qF "$prefix"; then
            fail "$name-stage$stage" "diagnostic differs: $(head -n1 "$TMP/$name.stage$stage.err")"
        elif [ "$(wc -l < "$TMP/$name.stage$stage.err")" -ne 3 ]; then
            fail "$name-stage$stage" "expected 3-line diagnostic block"
        else
            pass "$name-stage$stage"
        fi
    done
    if [ -f "$TMP/$name.stage1.err" ] && [ -f "$TMP/$name.stage2.err" ] && cmp -s "$TMP/$name.stage1.err" "$TMP/$name.stage2.err"; then
        pass "$name-stage-diagnostic-parity"
    else
        fail "$name-stage-diagnostic-parity" "stage1/stage2 diagnostics differ"
    fi
done

# Dual stdlib compilation: supported stdlib modules format/lint/doc under the
# host toolchain and compile through both self-hosted stages above (the
# stdlib_subset case imports the actual stdlib/io, stdlib/testing, stdlib/os).
for f in stdlib/io/mod.agr stdlib/testing/mod.agr stdlib/os/mod.agr \
         stdlib/core/mod.agr stdlib/math/mod.agr stdlib/text/string.agr \
         stdlib/collections/vec.agr stdlib/collections/map.agr \
         stdlib/collections/set.agr stdlib/prelude.agr; do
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
    det_ok=1
    for detfile in tests/bootstrap/cases/stdlib_subset.agr tests/bootstrap/cases/enums_match.agr \
                   tests/bootstrap/cases/contracts.agr tests/bootstrap/cases/spawn.agr \
                   tests/bootstrap/cases/compound_assignment.agr \
                   tests/bootstrap/cases/eval_order.agr \
                   tests/bootstrap/cases/drop_unchecked.agr \
                   tests/bootstrap/cases/drop_moves.agr \
                   tests/bootstrap/cases/deref_reference.agr \
                   tests/bootstrap/cases/ref_locals.agr \
                   tests/bootstrap/cases/ref_returns.agr \
                   tests/bootstrap/cases/literals_range.agr \
                   tests/bootstrap/cases/generic_slot_syntax.agr \
                   tests/bootstrap/cases/generics_prelude.agr \
                   tests/bootstrap/cases/stdlib_generics.agr \
                   tests/conformance/m4/generics_option_result.agr \
                   tests/conformance/semantics/traits_basic.agr \
                   tests/conformance/semantics/trait_generic_bounds.agr \
                   tests/conformance/semantics/trait_move_dispatch.agr \
                   tests/conformance/memory/drop_raii.agr \
                   tests/bootstrap/cases/subset_vec.agr \
                   tests/bootstrap/cases/subset_map_set.agr \
                   tests/conformance/stdlib/string_math.agr; do
        "$compiler" "$detfile" stdlib > "$TMP/det$stage.a"
        "$compiler" "$detfile" stdlib > "$TMP/det$stage.b"
        if ! cmp -s "$TMP/det$stage.a" "$TMP/det$stage.b"; then
            det_ok=0
        fi
    done
    if [ "$det_ok" -eq 1 ]; then
        pass "deterministic-stage$stage"
    else
        fail "deterministic-stage$stage"
    fi
done

echo "selfhost: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
