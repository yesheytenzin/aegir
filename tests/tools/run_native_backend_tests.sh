#!/bin/sh
# Direct machine-code native backend tests: conformance, determinism, no-CC
# toolchain checks, ELF output, runtime/FFI interop, and diagnostics.
# Usage: run_native_backend_tests.sh [aegir-binary]
set -u
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
case "$LANG_BIN" in
    /*) ;;
    *) LANG_BIN="$PWD/$LANG_BIN" ;;
esac
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-native-backend.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
PASS=0
FAIL=0
pass() { PASS=$((PASS + 1)); echo "PASS native-backend/$1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL native-backend/$1${2:+: $2}"; }

ARCH=$(uname -m 2>/dev/null || echo unknown)
OS=$(uname -s 2>/dev/null || echo unknown)

case "$ARCH" in
    x86_64|amd64) HOST_MACHINE="Advanced Micro Devices X86-64" ;;
    aarch64|arm64) HOST_MACHINE="AArch64" ;;
    *) HOST_MACHINE="" ;;
esac

if [ "$OS" != "Linux" ] || [ -z "$HOST_MACHINE" ]; then
    "$LANG_BIN" build --backend=native "$ROOT/examples/tour/hello.agr" -o "$TMP/unsupported" \
        > "$TMP/unsupported.out" 2> "$TMP/unsupported.err"
    rc=$?
    if [ "$rc" = "1" ] && grep -qi "x86-64 or AArch64 Linux host" "$TMP/unsupported.err"; then
        pass unsupported-host-diagnostic
    else
        fail unsupported-host-diagnostic "rc=$rc $(cat "$TMP/unsupported.err")"
    fi
    echo "native-backend: $PASS passed, $FAIL failed"
    [ "$FAIL" -eq 0 ]
    exit $?
fi

HELLO="$ROOT/examples/tour/hello.agr"

# 1. Basic host-CC-free build and run.
if (cd "$TMP" && env CC=/bin/false "$LANG_BIN" build --backend=native --no-cache "$HELLO" -o "$TMP/hello_native") \
    > "$TMP/hello_build.log" 2>&1 && \
   "$TMP/hello_native" > "$TMP/hello.out" 2> "$TMP/hello.err" && \
   [ ! -s "$TMP/hello.err" ] && grep -q "hello, world!" "$TMP/hello.out"; then
    pass build-run-cc-false
else
    fail build-run-cc-false "$(head -3 "$TMP/hello_build.log") $(head -2 "$TMP/hello.err" 2>/dev/null)"
fi

if (cd "$TMP" && env CC=/bin/false "$LANG_BIN" run --release --backend=native --no-cache "$HELLO") \
     > "$TMP/run_native.out" 2> "$TMP/run_native.err" && \
   grep -q "hello, world!" "$TMP/run_native.out" && [ ! -s "$TMP/run_native.err" ]; then
    pass run-release-native
else
    fail run-release-native "$(head -3 "$TMP/run_native.err")"
fi

# 2. No C compiler is invoked: fake cc/gcc/clang/LLVM_CC wrappers log anything
#    they are asked to do, and the build must leave the log empty.
mkdir -p "$TMP/fakebin"
cat > "$TMP/fakebin/compiler-shim.sh" <<SH
#!/bin/sh
printf '%s %s\n' "\${0##*/}" "\$*" >> "$TMP/compiler.log"
exit 99
SH
chmod +x "$TMP/fakebin/compiler-shim.sh"
for name in cc gcc clang; do
    ln -s compiler-shim.sh "$TMP/fakebin/$name"
done
: > "$TMP/compiler.log"
if env PATH="$TMP/fakebin:$PATH" CC="$TMP/fakebin/cc" LLVM_CC="$TMP/fakebin/clang" \
       "$LANG_BIN" build --backend=native --no-cache "$HELLO" -o "$TMP/hello_nocc" \
       > "$TMP/nocc.out" 2> "$TMP/nocc.err" && "$TMP/hello_nocc" > /dev/null && \
   [ ! -s "$TMP/compiler.log" ]; then
    pass no-c-compiler-invoked
else
    fail no-c-compiler-invoked "$(cat "$TMP/compiler.log" 2>/dev/null) $(head -2 "$TMP/nocc.err")"
fi

# 3. Build succeeds with no C compiler (or anything but ld) on PATH.
if [ -n "$(command -v ld 2>/dev/null || true)" ]; then
    mkdir -p "$TMP/onlyld"
    ln -s "$(command -v ld)" "$TMP/onlyld/ld"
    if env -i PATH="$TMP/onlyld" HOME="$TMP" TMPDIR="$TMP" CC=/bin/false \
         "$LANG_BIN" build --backend=native --no-cache "$HELLO" -o "$TMP/hello_onlyld" \
         > "$TMP/onlyld.out" 2> "$TMP/onlyld.err" && \
       "$TMP/hello_onlyld" > "$TMP/onlyld.run" 2> /dev/null && \
       grep -q "hello, world!" "$TMP/onlyld.run"; then
        pass no-cc-on-path
    else
        fail no-cc-on-path "$(head -3 "$TMP/onlyld.err")"
    fi
else
    pass no-cc-on-path-skipped-no-ld
fi

# 4. Deterministic machine code, object, asm listing, and cache-hit binaries.
"$LANG_BIN" build --backend=native --no-cache "$HELLO" -o "$TMP/det1" >/dev/null 2>&1
"$LANG_BIN" build --backend=native --no-cache "$HELLO" -o "$TMP/det2" >/dev/null 2>&1
if [ -x "$TMP/det1" ] && cmp -s "$TMP/det1" "$TMP/det2"; then
    pass executable-deterministic
else
    fail executable-deterministic
fi
"$LANG_BIN" build --backend=native --emit=obj "$HELLO" > "$TMP/obj1" 2> "$TMP/obj1.err"
"$LANG_BIN" build --backend=native --emit=obj "$HELLO" > "$TMP/obj2" 2> "$TMP/obj2.err"
if [ -s "$TMP/obj1" ] && cmp -s "$TMP/obj1" "$TMP/obj2"; then
    pass object-deterministic
else
    fail object-deterministic "$(cat "$TMP/obj1.err")"
fi
MAGIC=$(od -An -tx1 -N4 "$TMP/obj1" 2>/dev/null | tr -d ' \n')
if [ "$MAGIC" = "7f454c46" ]; then
    pass object-elf-magic
else
    fail object-elf-magic "magic=$MAGIC"
fi
if command -v readelf >/dev/null 2>&1; then
    if readelf -h "$TMP/obj1" 2>/dev/null | grep -q "REL (Relocatable file)" && \
       readelf -h "$TMP/obj1" 2>/dev/null | grep -q "$HOST_MACHINE"; then
        pass object-elf64-host-machine
    else
        fail object-elf64-host-machine
    fi
fi

# 4b. Either target can be emitted on any host, deterministically.
for spec in "x86_64-linux:3e00" "aarch64-linux:b700"; do
    target=${spec%%:*}
    machine=${spec##*:}
    "$LANG_BIN" build --target="$target" --emit=obj "$HELLO" > "$TMP/$target.1" 2> "$TMP/$target.err"
    "$LANG_BIN" build --target "$target" --backend=native --emit=obj "$HELLO" > "$TMP/$target.2" 2>/dev/null
    got=$(od -An -tx1 -j18 -N2 "$TMP/$target.1" 2>/dev/null | tr -d ' \n')
    if [ "$got" = "$machine" ] && cmp -s "$TMP/$target.1" "$TMP/$target.2"; then
        pass "target-object-$target"
    else
        fail "target-object-$target" "e_machine=$got $(head -1 "$TMP/$target.err")"
    fi
    "$LANG_BIN" build --target="$target" --emit=asm "$HELLO" > "$TMP/$target.asm1" 2>/dev/null
    "$LANG_BIN" build --target="$target" --emit=asm "$HELLO" > "$TMP/$target.asm2" 2>/dev/null
    if grep -q '^\.text' "$TMP/$target.asm1" && cmp -s "$TMP/$target.asm1" "$TMP/$target.asm2"; then
        pass "target-asm-$target"
    else
        fail "target-asm-$target"
    fi
    if command -v readelf >/dev/null 2>&1; then
        readelf --debug-dump=decodedline "$TMP/$target.1" > "$TMP/$target.lines" 2> "$TMP/$target.lerr"
        if grep -q "hello.agr" "$TMP/$target.lines" && [ ! -s "$TMP/$target.lerr" ]; then
            pass "target-debug-line-$target"
        else
            fail "target-debug-line-$target" "$(head -1 "$TMP/$target.lerr")"
        fi
    fi
done
"$LANG_BIN" build --target=riscv64-linux --emit=obj "$HELLO" > "$TMP/badt.out" 2> "$TMP/badt.err"
rc=$?
if [ "$rc" = "2" ] && [ ! -s "$TMP/badt.out" ] && grep -q "riscv64-linux" "$TMP/badt.err"; then
    pass target-unknown-diagnostic
else
    fail target-unknown-diagnostic "rc=$rc $(head -1 "$TMP/badt.err")"
fi
case "$HOST_MACHINE" in AArch64) OTHER=x86_64-linux ;; *) OTHER=aarch64-linux ;; esac
for backend in c native; do
    "$LANG_BIN" build --backend=$backend --target=$OTHER "$HELLO" -o "$TMP/cross" > /dev/null 2> "$TMP/cross.err"
    rc=$?
    if [ "$rc" = "1" ] && [ ! -e "$TMP/cross" ] && grep -q "cross-target native linking is not supported" "$TMP/cross.err"; then
        pass "target-cross-link-diagnostic-$backend"
    else
        fail "target-cross-link-diagnostic-$backend" "rc=$rc $(head -1 "$TMP/cross.err")"
    fi
done
"$LANG_BIN" build --emit=obj "$HELLO" > "$TMP/obj3" 2>/dev/null
if cmp -s "$TMP/obj1" "$TMP/obj3"; then pass object-emit-default-backend; else fail object-emit-default-backend; fi
"$LANG_BIN" build --backend=native --emit=c "$HELLO" > "$TMP/native_emit_c" 2>/dev/null
"$LANG_BIN" build --emit=c "$HELLO" > "$TMP/default_emit_c" 2>/dev/null
if cmp -s "$TMP/native_emit_c" "$TMP/default_emit_c" && grep -q "Generated by Aegir" "$TMP/native_emit_c"; then
    pass native-backend-emit-c-independent
else
    fail native-backend-emit-c-independent
fi
"$LANG_BIN" build --backend=native --emit=asm "$HELLO" > "$TMP/asm1" 2>/dev/null
"$LANG_BIN" build --backend=native --emit=asm "$HELLO" > "$TMP/asm2" 2>/dev/null
if [ -s "$TMP/asm1" ] && cmp -s "$TMP/asm1" "$TMP/asm2" && grep -q '^\.text' "$TMP/asm1"; then
    pass asm-deterministic
else
    fail asm-deterministic
fi
LANG_CACHE="$TMP/ncache" "$LANG_BIN" build --backend=native "$HELLO" -o "$TMP/cache1" >/dev/null 2>&1
LANG_CACHE="$TMP/ncache" "$LANG_BIN" build --backend=native "$HELLO" -o "$TMP/cache2" >/dev/null 2>&1
if [ -x "$TMP/cache1" ] && cmp -s "$TMP/cache1" "$TMP/cache2" && \
   [ "$(find "$TMP/ncache" -name '*.o' 2>/dev/null | wc -l)" -ge 1 ]; then
    pass cache-hit-deterministic
else
    fail cache-hit-deterministic
fi

# 5. Full bytecode feature coverage through the conformance suite.
if NATIVE_BACKEND= "$ROOT/tests/run-tests.sh" --native --backend native "$LANG_BIN" \
     > "$TMP/conformance.log" 2>&1; then
    pass conformance-full-suite
else
    fail conformance-full-suite "$(grep '^FAIL' "$TMP/conformance.log" | head -3)"
fi

# 6. Linked runtime/FFI interop and C->Aegir exported symbols.
if command -v cc >/dev/null 2>&1; then
    if cc -std=c11 -O2 -Wall -Wextra -Werror -c "$ROOT/tests/ffi/helper.c" -o "$TMP/helper.o" && \
       env CC=/bin/false "$LANG_BIN" build --backend=native --no-cache "$ROOT/tests/ffi/ffi_tour.agr" \
           --link "$TMP/helper.o" -o "$TMP/ffi_tour" && \
       "$TMP/ffi_tour" > "$TMP/ffi.out" 2> "$TMP/ffi.err" && \
       [ "$(wc -l < "$TMP/ffi.out")" = "5" ] && [ ! -s "$TMP/ffi.err" ]; then
        pass ffi-call-link
    else
        fail ffi-call-link "$(head -3 "$TMP/ffi.err" 2>/dev/null)"
    fi
    "$LANG_BIN" build --emit=header "$ROOT/tests/ffi/export_tour.agr" > "$TMP/export_tour.h" 2>/dev/null
    if cc -std=c11 -O2 -Wall -Wextra -Werror -I"$TMP" -c "$ROOT/tests/ffi/export_helper.c" \
           -o "$TMP/export_helper.o" && \
       env CC=/bin/false "$LANG_BIN" build --backend=native --no-cache "$ROOT/tests/ffi/export_tour.agr" \
           --link "$TMP/export_helper.o" -o "$TMP/export_tour" && \
       "$TMP/export_tour" > "$TMP/export.out" 2> "$TMP/export.err" && \
       [ "$(wc -l < "$TMP/export.out")" = "2" ]; then
        pass export-symbols-c-to-aegir
    else
        fail export-symbols-c-to-aegir "$(head -3 "$TMP/export.err" 2>/dev/null)"
    fi
else
    pass ffi-link-skipped-no-cc
fi

# 7. Error/usage diagnostics and unsupported combinations.
"$LANG_BIN" build --backend=native --lto "$HELLO" -o "$TMP/nope" > "$TMP/elto.out" 2> "$TMP/elto.err"
rc=$?
if [ "$rc" = "2" ] && grep -qi "lto" "$TMP/elto.err"; then pass lto-native-conflict
else fail lto-native-conflict "rc=$rc $(cat "$TMP/elto.err")"; fi
mkdir -p "$TMP/pgodir"
"$LANG_BIN" build --backend=native --pgo-generate "$TMP/pgodir" "$HELLO" -o "$TMP/nope" \
    > "$TMP/epgo.out" 2> "$TMP/epgo.err"
rc=$?
if [ "$rc" = "2" ] && grep -qi "pgo" "$TMP/epgo.err"; then pass pgo-native-conflict
else fail pgo-native-conflict "rc=$rc $(cat "$TMP/epgo.err")"; fi
"$LANG_BIN" build --backend=native --emit=obj -o "$TMP/nope" "$HELLO" > /dev/null 2> "$TMP/eobj.err"
rc=$?
if [ "$rc" = "2" ]; then pass emit-obj-output-conflict; else fail emit-obj-output-conflict "rc=$rc"; fi
"$LANG_BIN" build --backend=native --emit=asm --json "$HELLO" > /dev/null 2> "$TMP/easm.err"
rc=$?
if [ "$rc" = "2" ]; then pass emit-asm-json-conflict; else fail emit-asm-json-conflict "rc=$rc"; fi
env AEGIR_LD=/nonexistent/aegir-ld "$LANG_BIN" build --backend=native --no-cache "$HELLO" \
    -o "$TMP/nold" > "$TMP/nold.out" 2> "$TMP/nold.err"
rc=$?
if [ "$rc" = "1" ] && grep -qi "linker" "$TMP/nold.err"; then pass missing-linker-diagnostic
else fail missing-linker-diagnostic "rc=$rc $(cat "$TMP/nold.err")"; fi

# 8. Missing prebuilt librt.a diagnostic for the direct backend.
mkdir -p "$TMP/rtinc"
cp "$ROOT/src/runtime/rt.h" "$TMP/rtinc/rt.h"
cp "$ROOT/src/runtime/rt.c" "$TMP/rtinc/rt.c"
cp "$LANG_BIN" "$TMP/langcopy"
env AEGIR_RUNTIME_DIR="$TMP/rtinc" "$TMP/langcopy" build --backend=native --no-cache "$HELLO" \
    -o "$TMP/nolib" > "$TMP/nolib.out" 2> "$TMP/nolib.err"
rc=$?
if [ "$rc" = "1" ] && grep -qi "librt.a" "$TMP/nolib.err"; then pass missing-librt-diagnostic
else fail missing-librt-diagnostic "rc=$rc $(cat "$TMP/nolib.err")"; fi

# 9. Package build path with the direct backend and no host C compiler.
mkdir -p "$TMP/pkg"
cat > "$TMP/pkg/lang.toml" <<'TOML'
name = "nativepkg"
version = "0.1.0"
entry = "main.agr"
TOML
cat > "$TMP/pkg/main.agr" <<'AGR'
i32 main() {
    print_str("pkg-native");
    print_nl();
    return 0;
}
AGR
if (cd "$TMP/pkg" && env CC=/bin/false "$LANG_BIN" build --backend=native --no-cache --offline \
        > "$TMP/pkg.out" 2> "$TMP/pkg.err") && \
   "$TMP/pkg/build/release/main" > "$TMP/pkg.run" 2> /dev/null; then
    if printf 'pkg-native\n' | cmp -s - "$TMP/pkg.run"; then pass package-build-no-cc
    else fail package-build-no-cc "$(cat "$TMP/pkg.run")"; fi
else
    fail package-build-no-cc "$(cat "$TMP/pkg.err" 2>/dev/null)"
fi

echo "native-backend: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
