#!/bin/sh
# Native FFI interop tests. Usage: tests/ffi/run-ffi-tests.sh [aegir-binary]
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
CC_BIN=${CC:-cc}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-ffi.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
failed=0
check() {
    name=$1; shift
    if "$@"; then
        echo "PASS ffi/$name"
    else
        echo "FAIL ffi/$name"
        failed=$((failed + 1))
    fi
}

# 1. Check accepts extern declarations.
check check "$LANG_BIN" check "$SCRIPT_DIR/ffi_tour.agr"

# 2. Build helper object and link via aegir build --link.
"$CC_BIN" -std=c11 -O2 -Wall -Wextra -Werror -c "$SCRIPT_DIR/helper.c" -o "$TMP/helper.o"
"$LANG_BIN" build "$SCRIPT_DIR/ffi_tour.agr" --link "$TMP/helper.o" -o "$TMP/ffi_tour"
cat > "$TMP/expected" <<'EOT'
42
1000000000000
true
6
9
EOT
if "$TMP/ffi_tour" > "$TMP/out" 2> "$TMP/err" && cmp -s "$TMP/out" "$TMP/expected" && [ ! -s "$TMP/err" ]; then
    echo "PASS ffi/native_call"
else
    echo "FAIL ffi/native_call"
    failed=$((failed + 1))
fi

# 3. VM reports R0005 for an extern call (native-only capability).
set +e
"$LANG_BIN" run "$SCRIPT_DIR/ffi_tour.agr" > "$TMP/vm_out" 2> "$TMP/vm_err"
rc=$?
set -e
if [ "$rc" -eq 101 ] && [ ! -s "$TMP/vm_out" ] && \
   [ "$(head -n1 "$TMP/vm_err")" = "runtime error[R0005]: external call unavailable in VM" ] && \
   grep -q "  at $SCRIPT_DIR/ffi_tour.agr:" "$TMP/vm_err"; then
    echo "PASS ffi/vm_extern_trap"
else
    echo "FAIL ffi/vm_extern_trap (rc=$rc)"
    failed=$((failed + 1))
fi

# 4. Release run path uses native backend and matches (libc symbol).
printf '123\n' > "$TMP/libc_expected"
if "$LANG_BIN" run --release "$SCRIPT_DIR/libc_tour.agr" > "$TMP/rel_out" 2> "$TMP/rel_err" && cmp -s "$TMP/rel_out" "$TMP/libc_expected" && [ ! -s "$TMP/rel_err" ]; then
    echo "PASS ffi/run_release"
else
    echo "FAIL ffi/run_release"
    failed=$((failed + 1))
fi

# 5. C->Aegir exports: generated header, @repr(c) struct ABI, and callbacks.
"$LANG_BIN" build "$SCRIPT_DIR/export_tour.agr" --emit=header > "$TMP/export_tour.h"
if grep -q "Point add_point(Point a, Point b);" "$TMP/export_tour.h" && \
   grep -q "_Static_assert(sizeof(Point) == 8u" "$TMP/export_tour.h"; then
    echo "PASS ffi/header_generate"
else
    echo "FAIL ffi/header_generate"
    failed=$((failed + 1))
fi
if "$CC_BIN" -std=c11 -O2 -Wall -Wextra -Werror -I"$TMP" -c "$SCRIPT_DIR/export_helper.c" -o "$TMP/export_helper.o" && \
   "$LANG_BIN" build "$SCRIPT_DIR/export_tour.agr" --link "$TMP/export_helper.o" -o "$TMP/export_tour"; then
    cat > "$TMP/export_expected" <<'EOT'
17
10
EOT
    if "$TMP/export_tour" > "$TMP/export_out" 2> "$TMP/export_err" && \
       cmp -s "$TMP/export_out" "$TMP/export_expected" && [ ! -s "$TMP/export_err" ]; then
        echo "PASS ffi/c_to_aegir_export"
    else
        echo "FAIL ffi/c_to_aegir_export"
        failed=$((failed + 1))
    fi
else
    echo "FAIL ffi/c_to_aegir_export_build"
    failed=$((failed + 1))
fi

# 5b. Float ABI: float/double extern calls, @repr(c) float struct, C->Aegir
# export header/prototype, and VM/native parity checks.
"$LANG_BIN" check "$SCRIPT_DIR/float_ffi_tour.agr"
"$LANG_BIN" build "$SCRIPT_DIR/float_ffi_tour.agr" --emit=header > "$TMP/float_ffi_tour.h"
if grep -q "double ffi_export_mix(float x, double y);" "$TMP/float_ffi_tour.h" && \
   grep -q "float x;" "$TMP/float_ffi_tour.h" && \
   grep -q "double y;" "$TMP/float_ffi_tour.h" && \
   grep -q "_Static_assert(sizeof(FloatPair) == 16u" "$TMP/float_ffi_tour.h"; then
    echo "PASS ffi/float_header_generate"
else
    echo "FAIL ffi/float_header_generate"
    failed=$((failed + 1))
fi
if "$CC_BIN" -std=c11 -O2 -Wall -Wextra -Werror -I"$TMP" -c "$SCRIPT_DIR/float_helper.c" -o "$TMP/float_helper.o" && \
   "$LANG_BIN" build "$SCRIPT_DIR/float_ffi_tour.agr" --link "$TMP/float_helper.o" -o "$TMP/float_ffi_tour"; then
    cat > "$TMP/float_expected" <<'EOT'
3
0.75
3.5
4.25
10
10
EOT
    if "$TMP/float_ffi_tour" > "$TMP/float_out" 2> "$TMP/float_err" && \
       cmp -s "$TMP/float_out" "$TMP/float_expected" && [ ! -s "$TMP/float_err" ]; then
        echo "PASS ffi/float_native_call"
    else
        echo "FAIL ffi/float_native_call"
        failed=$((failed + 1))
    fi
else
    echo "FAIL ffi/float_native_build"
    failed=$((failed + 1))
fi

# 5c. Pointer/ref/slice/string/ownership ABI: generated header typedefs and
# layout assertions, helper compiled against the header, native outputs, and
# C->Aegir and Aegir->C calls in both directions.
"$LANG_BIN" check "$SCRIPT_DIR/ffi_abi_tour.agr"
"$LANG_BIN" build "$SCRIPT_DIR/ffi_abi_tour.agr" --emit=header > "$TMP/ffi_abi_tour.h"
if grep -q "typedef struct ag_slice" "$TMP/ffi_abi_tour.h" && \
   grep -q "typedef struct ag_str" "$TMP/ffi_abi_tour.h" && \
   grep -q "ag_str_from_cstr" "$TMP/ffi_abi_tour.h" && \
   grep -q "ag_str_to_cstr" "$TMP/ffi_abi_tour.h" && \
   grep -q "ag_alloc" "$TMP/ffi_abi_tour.h" && \
   grep -q "ag_free" "$TMP/ffi_abi_tour.h" && \
   grep -q "_Static_assert(sizeof(Packet) == 56u" "$TMP/ffi_abi_tour.h" && \
   grep -q "int32_t \* out;" "$TMP/ffi_abi_tour.h" && \
   grep -q "ag_slice data;" "$TMP/ffi_abi_tour.h" && \
   grep -q "ag_str label;" "$TMP/ffi_abi_tour.h" && \
   grep -q "int32_t aegir_sum(ag_slice s);" "$TMP/ffi_abi_tour.h" && \
   grep -q "int32_t aegir_str_len(ag_str s);" "$TMP/ffi_abi_tour.h"; then
    echo "PASS ffi/abi_header_generate"
else
    echo "FAIL ffi/abi_header_generate"
    failed=$((failed + 1))
fi
if "$CC_BIN" -std=c11 -O2 -Wall -Wextra -Werror -I"$TMP" -c "$SCRIPT_DIR/ffi_abi_helper.c" -o "$TMP/ffi_abi_helper.o" && \
   "$LANG_BIN" build "$SCRIPT_DIR/ffi_abi_tour.agr" --link "$TMP/ffi_abi_helper.o" -o "$TMP/ffi_abi_tour"; then
    cat > "$TMP/ffi_abi_expected" <<'EOT'
6
33
6
0
9
20
22
5
5
26
20
57
6
7
7
18
123
EOT
    if "$TMP/ffi_abi_tour" > "$TMP/ffi_abi_out" 2> "$TMP/ffi_abi_err" && \
       cmp -s "$TMP/ffi_abi_out" "$TMP/ffi_abi_expected" && [ ! -s "$TMP/ffi_abi_err" ]; then
        echo "PASS ffi/abi_native_call"
    else
        echo "FAIL ffi/abi_native_call"
        failed=$((failed + 1))
    fi
else
    echo "FAIL ffi/abi_native_build"
    failed=$((failed + 1))
fi

# 5d. C function-pointer callbacks in both directions: trampolines, C header
# typedefs, user data, reentrancy, and C-created thread entry.
"$LANG_BIN" check "$SCRIPT_DIR/callback_tour.agr"
"$LANG_BIN" build "$SCRIPT_DIR/callback_tour.agr" --emit=header > "$TMP/callback_tour.h"
if grep -q "typedef int32_t (\*ag_cbtype_" "$TMP/callback_tour.h" && \
   grep -q "aegir_apply_cb(ag_cbtype_" "$TMP/callback_tour.h" && \
   grep -q "c_apply(ag_cbtype_" "$TMP/callback_tour.h"; then
    echo "PASS ffi/callback_header_generate"
else
    echo "FAIL ffi/callback_header_generate"
    failed=$((failed + 1))
fi
if "$CC_BIN" -std=c11 -O2 -Wall -Wextra -Werror -I"$TMP" -c "$SCRIPT_DIR/callback_helper.c" -o "$TMP/callback_helper.o" && \
   "$LANG_BIN" build "$SCRIPT_DIR/callback_tour.agr" --link "$TMP/callback_helper.o" -o "$TMP/callback_tour"; then
    cat > "$TMP/callback_expected" <<'EOT'
5
8
4
8
6
42
42
10
18
12
3
10
106
16
EOT
    if "$TMP/callback_tour" > "$TMP/callback_out" 2> "$TMP/callback_err" && \
       cmp -s "$TMP/callback_out" "$TMP/callback_expected" && [ ! -s "$TMP/callback_err" ]; then
        echo "PASS ffi/callback_native_call"
    else
        echo "FAIL ffi/callback_native_call"
        failed=$((failed + 1))
    fi
else
    echo "FAIL ffi/callback_native_build"
    failed=$((failed + 1))
fi

# 6. Release binary contains no compiler/VM symbols.
if command -v nm >/dev/null 2>&1; then
    if nm "$TMP/ffi_tour" 2>/dev/null | grep -Eq ' (vm_run|bc_decode|lex_source|parse_source|sema_check)$'; then
        echo "FAIL ffi/no_vm_symbols"
        failed=$((failed + 1))
    else
        echo "PASS ffi/no_vm_symbols"
    fi
else
    echo "SKIP ffi/no_vm_symbols (nm unavailable)"
fi

if [ "$failed" -eq 0 ]; then
    exit 0
fi
exit 1
