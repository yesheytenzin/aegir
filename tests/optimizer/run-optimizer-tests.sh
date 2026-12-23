#!/bin/sh
# Optimizer equivalence and trap-preservation gate.
#
# Every fixture under tests/conformance/optimizer is executed through:
#   - dev VM (`aegir run`)
#   - Python reference interpreter
#   - native build with -O0 (front-end optimizer disabled, trap frames on)
#   - native build with -O2 (all optimizer passes, fast trap reports)
#   - native build with -O2 --no-check-elision
#   - native build with -O2 --trap-frames (elision on, inlining off, frames on)
# Stdout and exit status must match across all engines and modes. For traps,
# the full stderr (message and source frames) must match for VM, reference,
# -O0, and -O2 --trap-frames; fast optimized binaries must preserve the exact
# trap first line and exit 101.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
PYTHON=${PYTHON:-python3}
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
LANG_BIN=$(CDPATH= cd -- "$(dirname -- "$LANG_BIN")" && pwd)/$(basename "$LANG_BIN")
REF_CMD="$PYTHON $ROOT/tools/reference/refinterp.py"
cd "$ROOT"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-opt.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
failed=0
count=0

run_case() {
    # run_case <label> <out> <err> <command...>
    label=$1
    out=$2
    err=$3
    shift 3
    set +e
    "$@" > "$out" 2> "$err"
    rc=$?
    set -e
    eval "${label}_rc=$rc"
}

fixtures=$(find tests/conformance/optimizer -name '*.agr' | LC_ALL=C sort)
for f in $fixtures; do
    count=$((count + 1))
    base=$(basename "$f" .agr)
    d="$TMP/$base"
    mkdir -p "$d"

    run_case vm "$d/vm.out" "$d/vm.err" "$LANG_BIN" run "$f"
    run_case ref "$d/ref.out" "$d/ref.err" $REF_CMD run "$f"
    if ! "$LANG_BIN" build -O0 --no-cache "$f" -o "$d/o0" > "$d/build_o0.log" 2>&1; then
        echo "FAIL optimizer/$base: -O0 build failed"
        sed -n '1,8p' "$d/build_o0.log" | sed 's/^/  /'
        failed=$((failed + 1))
        continue
    fi
    if ! "$LANG_BIN" build -O2 --no-cache "$f" -o "$d/o2" > "$d/build_o2.log" 2>&1; then
        echo "FAIL optimizer/$base: -O2 build failed"
        sed -n '1,8p' "$d/build_o2.log" | sed 's/^/  /'
        failed=$((failed + 1))
        continue
    fi
    if ! "$LANG_BIN" build -O2 --no-check-elision --no-cache "$f" -o "$d/noelide" > "$d/build_noelide.log" 2>&1; then
        echo "FAIL optimizer/$base: -O2 --no-check-elision build failed"
        sed -n '1,8p' "$d/build_noelide.log" | sed 's/^/  /'
        failed=$((failed + 1))
        continue
    fi
    if ! "$LANG_BIN" build -O2 --trap-frames --no-cache "$f" -o "$d/frames" > "$d/build_frames.log" 2>&1; then
        echo "FAIL optimizer/$base: -O2 --trap-frames build failed"
        sed -n '1,8p' "$d/build_frames.log" | sed 's/^/  /'
        failed=$((failed + 1))
        continue
    fi

    run_case o0 "$d/o0.out" "$d/o0.err" "$d/o0"
    run_case o2 "$d/o2.out" "$d/o2.err" "$d/o2"
    run_case noelide "$d/noelide.out" "$d/noelide.err" "$d/noelide"
    run_case frames "$d/frames.out" "$d/frames.err" "$d/frames"

    reason=""
    if [ "$ref_rc" -ne "$vm_rc" ]; then
        reason="reference exit $ref_rc != VM exit $vm_rc"
    elif [ "$o0_rc" -ne "$vm_rc" ] || [ "$o2_rc" -ne "$vm_rc" ] || \
         [ "$noelide_rc" -ne "$vm_rc" ] || [ "$frames_rc" -ne "$vm_rc" ]; then
        reason="native exit mismatch (vm=$vm_rc o0=$o0_rc o2=$o2_rc noelide=$noelide_rc frames=$frames_rc)"
    elif ! cmp -s "$d/vm.out" "$d/ref.out"; then
        reason="reference stdout differs from VM"
    elif ! cmp -s "$d/vm.out" "$d/o0.out" || ! cmp -s "$d/vm.out" "$d/o2.out" || \
         ! cmp -s "$d/vm.out" "$d/noelide.out" || ! cmp -s "$d/vm.out" "$d/frames.out"; then
        reason="native stdout differs from VM"
    elif ! cmp -s "$d/vm.err" "$d/ref.err"; then
        reason="reference stderr differs from VM"
    elif [ "$vm_rc" -eq 101 ]; then
        if ! cmp -s "$d/vm.err" "$d/o0.err" || ! cmp -s "$d/vm.err" "$d/frames.err"; then
            reason="trap stderr frames differ for unoptimized/trap-frames native"
        elif [ "$(head -n 1 "$d/vm.err")" != "$(head -n 1 "$d/o2.err")" ] || \
             [ "$(wc -l < "$d/o2.err" | tr -d ' ')" -ne 1 ]; then
            reason="optimized native trap line differs or includes unexpected frames"
        elif [ "$(head -n 1 "$d/vm.err")" != "$(head -n 1 "$d/noelide.err")" ] || \
             [ "$(wc -l < "$d/noelide.err" | tr -d ' ')" -ne 1 ]; then
            reason="no-elision native trap line differs or includes unexpected frames"
        fi
    else
        if ! cmp -s "$d/vm.err" "$d/o0.err" || ! cmp -s "$d/vm.err" "$d/o2.err" || \
           ! cmp -s "$d/vm.err" "$d/noelide.err" || ! cmp -s "$d/vm.err" "$d/frames.err"; then
            reason="native stderr differs from VM"
        fi
    fi

    if [ -z "$reason" ]; then
        echo "PASS optimizer/$base"
    else
        echo "FAIL optimizer/$base: $reason"
        failed=$((failed + 1))
    fi
done

if [ "$failed" -eq 0 ]; then
    echo "optimizer: OK ($count fixtures across VM/ref/-O0/-O2/--no-check-elision/--trap-frames)"
    exit 0
fi
echo "optimizer: $failed failed"
exit 1
