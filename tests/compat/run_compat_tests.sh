#!/bin/sh
# Compatibility corpus + migration diagnostic + manifest compiler-constraint
# checks. Usage: run_compat_tests.sh <aegir>
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
LANG_BIN=$(CDPATH= cd -- "$(dirname -- "$LANG_BIN")" && pwd)/$(basename "$LANG_BIN")
cd "$ROOT"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-compat.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
PASS=0
FAIL=0
pass() { PASS=$((PASS + 1)); echo "PASS compat/$1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL compat/$1${2:+: $2}"; }

directives() { # file prefix
    sed -n "s|^// $2: ||p" "$1"
}

run_expect_output() {
    rtag=$1; rbin=$2; rfile=$3
    exp="$TMP/$rtag.expected"
    out="$TMP/$rtag.out"
    err="$TMP/$rtag.err"
    directives "$rfile" expect > "$exp"
    set +e
    "$rbin" run "$rfile" > "$out" 2> "$err"
    rc=$?
    set -e
    if [ "$rc" != "0" ]; then
        fail "$rtag" "run exit $rc: $(head -1 "$err")"
        return 1
    fi
    if ! cmp -s "$exp" "$out"; then
        fail "$rtag" "stdout mismatch"
        return 1
    fi
    return 0
}

for f in $(find tests/compat -type f -name '*.agr' | LC_ALL=C sort); do
    rel=${f#tests/compat/}
    tag=$(printf '%s' "$rel" | tr '/' '_' | sed 's/\.agr$//')
    exp_err=$(directives "$f" expect-error | head -n1)
    exp_lint=$(directives "$f" expect-lint | head -n1)
    if [ -n "$exp_err" ]; then
        set +e
        "$LANG_BIN" check "$f" > "$TMP/$tag.out" 2> "$TMP/$tag.err"
        rc=$?
        set -e
        if [ "$rc" != "1" ] || ! grep -q "error\[$exp_err\]" "$TMP/$tag.err"; then
            fail "$tag" "expected error $exp_err (rc=$rc)"
        else
            hint_ok=1
            while IFS= read -r hint; do
                [ -z "$hint" ] && continue
                if ! grep -q "$hint" "$TMP/$tag.err"; then
                    hint_ok=0
                    fail "$tag" "missing migration hint '$hint'"
                fi
            done <<EOF
$(directives "$f" expect-hint)
EOF
            if [ "$hint_ok" = "1" ]; then pass "$tag"; fi
        fi
        continue
    fi
    if ! run_expect_output "$tag" "$LANG_BIN" "$f"; then
        continue
    fi
    pass "$tag"
    if [ -n "$exp_lint" ]; then
        set +e
        "$LANG_BIN" lint "$f" --json > "$TMP/$tag.lint.json" 2> "$TMP/$tag.lint.err"
        lrc=$?
        set -e
        if [ "$lrc" = "1" ] && grep -q "\"code\":\"$exp_lint\"" "$TMP/$tag.lint.json"; then
            pass "$tag-lint-$exp_lint"
        else
            fail "$tag-lint-$exp_lint" "rc=$lrc"
            continue
        fi
        cp "$f" "$TMP/$tag.fix.agr"
        if "$LANG_BIN" fix "$TMP/$tag.fix.agr" --json > "$TMP/$tag.fix.json" 2> "$TMP/$tag.fix.err" && \
           grep -q '"changed":true' "$TMP/$tag.fix.json"; then
            pass "$tag-fix-applied"
        else
            fail "$tag-fix-applied" "$(cat "$TMP/$tag.fix.err")"
            continue
        fi
        if ! run_expect_output "$tag-fixed" "$LANG_BIN" "$TMP/$tag.fix.agr"; then
            continue
        fi
        pass "$tag-fixed-runs"
        if "$LANG_BIN" lint "$TMP/$tag.fix.agr" >/dev/null 2>&1; then
            pass "$tag-fixed-lint-clean"
        else
            fail "$tag-fixed-lint-clean"
        fi
    fi
done

# Manifest compiler constraint compatibility checks.
mkdir -p "$TMP/pkg-ok" "$TMP/pkg-old"
cat > "$TMP/pkg-ok/main.agr" <<'AGR'
i32 main() { return 0; }
AGR
cat > "$TMP/pkg-ok/lang.toml" <<'TOML'
name = "compat_ok"
version = "0.1.0"
entry = "main.agr"
compiler = ">=0.6.0"
TOML
cat > "$TMP/pkg-old/lang.toml" <<'TOML'
name = "compat_old"
version = "0.1.0"
entry = "main.agr"
compiler = ">=9.0.0"
TOML
cp "$TMP/pkg-ok/main.agr" "$TMP/pkg-old/main.agr"
if (cd "$TMP/pkg-ok" && "$LANG_BIN" check --offline >/dev/null 2>&1); then
    pass manifest-compiler-ok
else
    fail manifest-compiler-ok
fi
set +e
(cd "$TMP/pkg-old" && "$LANG_BIN" check --offline > "$TMP/old.out" 2> "$TMP/old.err")
orc=$?
set -e
if [ "$orc" = "1" ] && grep -q "E0346" "$TMP/old.err" && grep -q "compiler" "$TMP/old.err"; then
    pass manifest-compiler-mismatch
else
    fail manifest-compiler-mismatch "rc=$orc err=$(head -2 "$TMP/old.err")"
fi

echo "compat: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
