#!/bin/sh
# ARM64 direct-backend execution tests on an x86-64 Linux host.
#
# Every runnable conformance, example, and benchmark program is emitted for
# both targets; the ARM64 binary runs under QEMU and must match the x86-64
# binary in stdout, stderr, and exit status. The FFI tours and randomly
# generated C <-> Aegir signatures check AAPCS64.
#
# Usage: run_native_arm64_tests.sh [aegir-binary] [program.agr...]
# Needs QEMU user emulation and an ARM64 C toolchain; skips without them.
#   AEGIR_ARM64_CC   C compiler driver (default: aarch64-linux-gnu-gcc, then
#                    "zig cc -target aarch64-linux-musl")
#   AEGIR_ARM64_RUN  runner (default: qemu-aarch64-static, then qemu-aarch64)
#   ABI_SEEDS        number of generated signature programs (default 40)
#   JOBS             parallel jobs (default: half the processors)
set -u
ulimit -c 0 # emulated crashes would leave core files in the source tree
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)

arm_link() { # out obj [extra objects]
    out=$1
    shift
    $ARM_CC -static "$@" $RT_OBJS -pthread -o "$out"
}

# Compare one program at one optimization setting.
differ() { # name out-prefix
    timeout 20 "$2.x" < /dev/null > "$2.x1" 2> "$2.x2"
    xrc=$?
    timeout 60 $ARM_RUN "$2.a" < /dev/null > "$2.a1" 2> "$2.a2"
    arc=$?
    # The emulator reports fatal guest signals on its own.
    sed -i "/^qemu: uncaught target signal/d" "$2.a2"
    for f in "$2.x1" "$2.x2" "$2.a1" "$2.a2"; do
        sed -i "s#$2\\.[xa]#PROGRAM#g" "$f"
    done
    if [ "$xrc" = "$arc" ] && cmp -s "$2.x1" "$2.a1" &&
       cmp -s "$2.x2" "$2.a2"; then
        echo "PASS native-arm64/$1"
        rm -f "$2".*
    else
        echo "FAIL native-arm64/$1: exit $xrc vs $arc;" \
            "$(diff "$2.x1" "$2.a1" | head -3 | tr '\n' ' ')" \
            "$(diff "$2.x2" "$2.a2" | head -3 | tr '\n' ' ')"
    fi
}

one_program() {
    n=$(printf '%s' "$1" | tr '/ ' '__')
    for mode in -O2 -O0 "-O2 --trap-frames"; do
        t="$TMP/$n$(printf '%s' "$mode" | tr -d ' ')"
        # shellcheck disable=SC2086 # mode is a flag list
        if ! "$LANG_BIN" build --backend=native --no-cache $mode "$1" \
               -o "$t.x" > "$t.log" 2>&1; then
            # Rejected programs must be rejected for both targets.
            if "$LANG_BIN" build --target=aarch64-linux --emit=obj $mode "$1" \
                   > "$t.o" 2> /dev/null; then
                echo "FAIL native-arm64/$1: accepted for ARM64 only"
            else
                echo "SKIP $1"
            fi
            rm -f "$t".*
            return
        fi
        # shellcheck disable=SC2086
        if "$LANG_BIN" build --target=aarch64-linux --emit=obj $mode "$1" \
               > "$t.o" 2> "$t.log" &&
           arm_link "$t.a" "$t.o" > "$t.log" 2>&1; then
            differ "$1[$mode]" "$t"
        else
            echo "FAIL native-arm64/$1[$mode]: $(head -1 "$t.log")"
        fi
    done
}

one_ffi() { # tour helper
    t="$TMP/ffi_$1"
    src="$ROOT/tests/ffi"
    "$LANG_BIN" build --emit=header "$src/$1.agr" > "$TMP/$1.h" 2> /dev/null
    if cc -std=c11 -O2 -I"$TMP" -c "$src/$2.c" -o "$t.xh.o" &&
       $ARM_CC -std=c11 -O2 -I"$TMP" -c "$src/$2.c" -o "$t.ah.o" &&
       "$LANG_BIN" build --backend=native --no-cache "$src/$1.agr" \
           --link "$t.xh.o" -o "$t.x" > "$t.log" 2>&1 &&
       "$LANG_BIN" build --target=aarch64-linux --emit=obj "$src/$1.agr" \
           > "$t.o" 2> "$t.log" &&
       arm_link "$t.a" "$t.o" "$t.ah.o" > "$t.log" 2>&1; then
        differ "ffi/$1" "$t"
    else
        echo "FAIL native-arm64/ffi/$1: $(head -1 "$t.log" 2> /dev/null)"
    fi
}

one_abi() { # seed
    t="$TMP/abi_$1"
    python3 "$HERE/gen_abi.py" "$1" "$t" || return
    if $ARM_CC -std=c11 -O2 -c "$t.c" -o "$t.h.o" > "$t.log" 2>&1 &&
       "$LANG_BIN" build --target=aarch64-linux --emit=obj \
           "-O$((($1 % 2) * 2))" "$t.agr" > "$t.o" 2> "$t.log" &&
       arm_link "$t.a" "$t.o" "$t.h.o" > "$t.log" 2>&1 &&
       timeout 60 $ARM_RUN "$t.a" > "$t.out" 2>&1 &&
       cmp -s "$t.out" "$t.exp"; then
        echo "PASS native-arm64/abi-seed-$1"
        rm -f "$t".*
    else
        echo "FAIL native-arm64/abi-seed-$1: $(head -1 "$t.log")" \
            "$(diff "$t.out" "$t.exp" 2> /dev/null | head -2 | tr '\n' ' ')"
    fi
}

case "${1:-}" in
    --program) one_program "$2"; exit 0 ;;
    --abi) one_abi "$2"; exit 0 ;;
esac

LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
[ $# -gt 0 ] && shift
case "$LANG_BIN" in /*) ;; *) LANG_BIN="$PWD/$LANG_BIN" ;; esac
if [ "$(uname -s)-$(uname -m)" != "Linux-x86_64" ]; then
    echo "native-arm64: skipped (needs an x86-64 Linux host)"
    exit 0
fi
ARM_RUN=${AEGIR_ARM64_RUN:-$(command -v qemu-aarch64-static ||
    command -v qemu-aarch64 || true)}
ARM_CC=${AEGIR_ARM64_CC:-}
if [ -z "$ARM_CC" ]; then
    if command -v aarch64-linux-gnu-gcc > /dev/null 2>&1; then
        ARM_CC=aarch64-linux-gnu-gcc
    elif command -v zig > /dev/null 2>&1; then
        ARM_CC="zig cc -target aarch64-linux-musl"
    fi
fi
if [ -z "$ARM_RUN" ] || [ -z "$ARM_CC" ]; then
    echo "native-arm64: skipped (needs qemu-aarch64 and an ARM64 C compiler)"
    exit 0
fi

TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-native-arm64.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
RT_OBJS="$TMP/rt.o"
if ! $ARM_CC -std=c11 -O2 -DNDEBUG -D_POSIX_C_SOURCE=200809L \
        -D_DEFAULT_SOURCE=1 -I"$ROOT/src" -c "$ROOT/src/runtime/rt.c" \
        -o "$TMP/rt.o"; then
    echo "FAIL native-arm64/runtime-build"
    exit 1
fi
# musl declares the ucontext functions but does not implement them.
printf '#include <ucontext.h>\nint main(void){ucontext_t c;return getcontext(&c);}\n' \
    > "$TMP/uc.c"
if ! $ARM_CC -static "$TMP/uc.c" -o "$TMP/uc" > /dev/null 2>&1; then
    $ARM_CC -std=c11 -O2 -c "$HERE/ucontext_musl.c" -o "$TMP/uctx.o" || exit 1
    RT_OBJS="$RT_OBJS $TMP/uctx.o"
fi
export TMP LANG_BIN ARM_RUN ARM_CC RT_OBJS

JOBS=${JOBS:-$((($(getconf _NPROCESSORS_ONLN) + 1) / 2))}
cd "$ROOT" || exit 1
if [ $# -gt 0 ]; then
    printf '%s\n' "$@"
else
    find tests/conformance examples benchmarks -name '*.agr' \
        -not -path '*/support/*' | sort
fi | xargs -P "$JOBS" -I{} "$HERE/run_native_arm64_tests.sh" --program {} \
    > "$TMP/results"
if [ $# -eq 0 ]; then
    {
        one_ffi ffi_tour helper
        one_ffi callback_tour callback_helper
        one_ffi ffi_abi_tour ffi_abi_helper
        one_ffi float_ffi_tour float_helper
        one_ffi export_tour export_helper
        seq 1 "${ABI_SEEDS:-40}" |
            xargs -P "$JOBS" -I{} "$HERE/run_native_arm64_tests.sh" --abi {}
    } >> "$TMP/results"
fi
grep '^FAIL' "$TMP/results"
PASS=$(grep -c '^PASS' "$TMP/results")
FAIL=$(grep -c '^FAIL' "$TMP/results")
echo "native-arm64: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ] && [ "$PASS" -gt 0 ]
