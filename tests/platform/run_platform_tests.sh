#!/bin/sh
# Platform matrix/toolchain/runtime checks for Tier 1 platforms (Linux x86-64
# and Linux ARM64). Fails clearly on unsupported hosts.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
cd "$ROOT"
LANG_BIN=${LANG_BIN:-$ROOT/build/release/aegir}
CC=${CC:-cc}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-platform.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
PASS=0
FAIL=0
pass() { PASS=$((PASS + 1)); echo "PASS platform/$1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL platform/$1${2:+: $2}"; }

OS=$(uname -s 2>/dev/null || echo unknown)
ARCH=$(uname -m 2>/dev/null || echo unknown)
case "$OS" in
    Linux) ;;
    *) echo "platform-test: unsupported OS '$OS' (supported: Linux x86-64/ARM64)" >&2; exit 2 ;;
esac
case "$ARCH" in
    x86_64|amd64) ARCH_TIER=x86_64 ;;
    aarch64|arm64) ARCH_TIER=arm64 ;;
    *) echo "platform-test: unsupported architecture '$ARCH' (supported: x86_64, aarch64/arm64)" >&2; exit 2 ;;
esac
pass "host-$OS-$ARCH_TIER"

if [ "$(getconf LONG_BIT 2>/dev/null || echo 0)" = "64" ]; then
    pass long-bits-64
else
    fail long-bits-64 "expected 64-bit LP64 process model"
fi

if python3 -c 'import tomllib' >/dev/null 2>&1; then
    pass python-tomllib
else
    fail python-tomllib "python3 with tomllib (3.11+) is required"
fi
for tool in make tar gzip sha256sum find sed awk git; do
    if command -v "$tool" >/dev/null 2>&1; then
        pass "tool-$tool"
    else
        fail "tool-$tool" "required tool missing"
    fi
done
if command -v "$CC" >/dev/null 2>&1; then
    pass "cc-$CC"
else
    fail "cc-$CC" "C11 compiler missing"
fi
[ -x "$LANG_BIN" ] || { fail compiler-binary "missing $LANG_BIN (run make CONFIG=release)"; echo "platform-test: $PASS passed, $FAIL failed"; exit 1; }

# Documentation/CI matrix must cover both Tier 1 Linux architectures.
if grep -q "Linux (glibc, Ubuntu 24.04 reference image)" docs/internals/platforms.md && \
   grep -q "x86-64" docs/internals/platforms.md && grep -q "ARM64" docs/internals/platforms.md && \
   grep -q "ubuntu-24.04-arm" .github/workflows/ci.yml && \
   grep -q "ubuntu-24.04" .github/workflows/ci.yml; then
    pass matrix-docs-ci
else
    fail matrix-docs-ci "platform docs/CI matrix missing Linux x86-64/ARM64 definitions"
fi

# Native and VM execution parity on the host platform, including exit code.
cat > "$TMP/probe.agr" <<'EOF'
i32 main() {
    i64 maxv = 9223372036854775807;
    u64 u = 18446744073709551615;
    i32[3] a = [3, 4, 5];
    print_i64(maxv);
    print_nl();
    print_u64(u + 1);
    print_nl();
    print_i32(a[0] + a[1] + a[2]);
    print_nl();
    return 7;
}
EOF
set +e
"$LANG_BIN" run "$TMP/probe.agr" > "$TMP/vm.out" 2> "$TMP/vm.err"
vm_rc=$?
"$LANG_BIN" run --release "$TMP/probe.agr" > "$TMP/rel.out" 2> "$TMP/rel.err"
rel_rc=$?
set -e
if [ "$vm_rc" -eq 7 ] && [ "$rel_rc" -eq 7 ] && cmp -s "$TMP/vm.out" "$TMP/rel.out" && \
   [ ! -s "$TMP/vm.err" ] && [ ! -s "$TMP/rel.err" ]; then
    pass vm-native-parity
else
    fail vm-native-parity "vm_rc=$vm_rc rel_rc=$rel_rc"
fi
if [ "$("$LANG_BIN" version --json)" = '{"schema_version":1,"version":"0.6.0-m5","compiler":"aegir 0.6.0-m5"}' ]; then
    pass version-json
else
    fail version-json "unexpected aegir version --json output"
fi

echo "platform-test: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
