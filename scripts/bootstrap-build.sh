#!/bin/sh
# Build the self-hosting bootstrap lane in isolated per-stage directories.
# Stage1 uses the direct native backend (--backend=native, no C compiler) by
# default; set BOOT_BACKEND=c to use the legacy host-C path. Stage2/fixpoint
# still compile the bootstrap compiler's emitted C with the host CC.
# Usage: scripts/bootstrap-build.sh stage1|stage2|fixpoint|all
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$ROOT"
CFG=${BOOT_CONFIG:-release}
DIR="$ROOT/build/$CFG"
CC=${CC:-cc}
BOOT_BACKEND=${BOOT_BACKEND:-native}
STEP=${1:-all}
BOOT_CFLAGS="-std=c11 -O2 -DNDEBUG -D_POSIX_C_SOURCE=200809L -fno-ident -Wall -Wextra -Werror -Wno-infinite-recursion"
export LC_ALL=C

compile_c() {
    src=$1
    out=$2
    "$CC" $BOOT_CFLAGS -I "$ROOT/src/runtime" "$src" "$DIR/librt.a" -pthread -o "$out"
}

need_stage0() {
    if [ ! -x "$DIR/stage0/aegir" ] || [ ! -f "$DIR/librt.a" ]; then
        echo "bootstrap-build: stage0 missing; run 'make stage0'" >&2
        exit 1
    fi
}

do_stage1() {
    need_stage0
    mkdir -p "$DIR/stage1"
    if [ "$BOOT_BACKEND" = "c" ]; then
        echo "bootstrap-build: stage1 (stage0 compiles bootstrap/ via C backend)"
        "$DIR/stage0/aegir" build bootstrap/main.agr -o "$DIR/stage1/langc"
    else
        echo "bootstrap-build: stage1 (stage0 compiles bootstrap/ via --backend=$BOOT_BACKEND; no host C compiler)"
        "$DIR/stage0/aegir" build --backend="$BOOT_BACKEND" bootstrap/main.agr -o "$DIR/stage1/langc"
    fi
    echo "bootstrap-build: stage1 -> $DIR/stage1/langc"
}

need_stage1() {
    if [ ! -x "$DIR/stage1/langc" ]; then
        echo "bootstrap-build: stage1 missing; run 'make stage1'" >&2
        exit 1
    fi
}

do_stage2() {
    need_stage1
    mkdir -p "$DIR/stage2"
    echo "bootstrap-build: stage2 (stage1 compiles bootstrap/ -> C -> cc)"
    "$DIR/stage1/langc" bootstrap/main.agr stdlib > "$DIR/stage2/bootstrap.c"
    compile_c "$DIR/stage2/bootstrap.c" "$DIR/stage2/langc"
    echo "bootstrap-build: stage2 -> $DIR/stage2/langc (C $(wc -l < "$DIR/stage2/bootstrap.c") lines)"
}

need_stage2() {
    if [ ! -x "$DIR/stage2/langc" ] || [ ! -f "$DIR/stage2/bootstrap.c" ]; then
        echo "bootstrap-build: stage2 missing; run 'make stage2'" >&2
        exit 1
    fi
}

do_fixpoint() {
    need_stage2
    mkdir -p "$DIR/fixpoint"
    echo "bootstrap-build: fixpoint (stage2 compiles bootstrap/ -> stage3)"
    "$DIR/stage2/langc" bootstrap/main.agr stdlib > "$DIR/fixpoint/bootstrap.c"
    # Re-run stage1 to prove its emission is deterministic and stage1==stage2==stage3.
    "$DIR/stage1/langc" bootstrap/main.agr stdlib > "$DIR/fixpoint/stage1-bootstrap.c"
    if ! cmp -s "$DIR/fixpoint/stage1-bootstrap.c" "$DIR/stage2/bootstrap.c"; then
        echo "bootstrap-build: FAIL stage1 vs stage2 emitted C differs" >&2
        diff -u "$DIR/fixpoint/stage1-bootstrap.c" "$DIR/stage2/bootstrap.c" | head -60 >&2 || true
        exit 1
    fi
    if ! cmp -s "$DIR/fixpoint/bootstrap.c" "$DIR/stage2/bootstrap.c"; then
        echo "bootstrap-build: FAIL stage2 vs stage3 emitted C differs" >&2
        diff -u "$DIR/stage2/bootstrap.c" "$DIR/fixpoint/bootstrap.c" | head -60 >&2 || true
        exit 1
    fi
    rm -f "$DIR/fixpoint/stage1-bootstrap.c"
    echo "bootstrap-build: fixpoint C emission stage1 == stage2 == stage3 (byte-identical)"
    compile_c "$DIR/fixpoint/bootstrap.c" "$DIR/fixpoint/langc_stage3"
    if ! cmp -s "$DIR/stage2/langc" "$DIR/fixpoint/langc_stage3"; then
        echo "bootstrap-build: FAIL stage2 binary != stage3 binary" >&2
        exit 1
    fi
    echo "bootstrap-build: fixpoint binaries stage2 == stage3 (byte-identical)"
    sha256sum "$DIR/stage2/langc" | awk '{print "bootstrap-build: stage2 sha256="$1}'
}

case "$STEP" in
    stage1) do_stage1 ;;
    stage2) do_stage2 ;;
    fixpoint) do_fixpoint ;;
    all) do_stage1; do_stage2; do_fixpoint ;;
    *) echo "usage: bootstrap-build.sh stage1|stage2|fixpoint|all" >&2; exit 2 ;;
esac
