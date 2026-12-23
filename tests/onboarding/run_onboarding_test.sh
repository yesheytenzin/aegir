#!/bin/sh
# Exercise the documented "first change" walkthrough on a clean temp copy:
# build, run a trivial test, add a conformance test + feature-matrix row,
# run spec-check and the test runner, then docs check.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-onboarding.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
mkdir -p "$TMP/repo"
tar -C "$ROOT" --exclude='./.git' --exclude='./build' --exclude='./dist' --exclude='./.pi' -cf - . | tar -C "$TMP/repo" -xf -
cd "$TMP/repo"
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}
echo "onboarding: build debug in clean copy"
make CONFIG=debug -j"$JOBS" >/dev/null
echo "onboarding: run trivial test"
build/debug/aegir test tests/conformance/syntax/hello.agr >/dev/null
echo "onboarding: add first-change conformance test and feature row"
mkdir -p tests/conformance/m5
cat > tests/conformance/m5/onboarding_hello.agr <<'AGR'
// test: onboarding first change
// expect: onboarding ok
i32 main() {
    print_str("onboarding ok");
    print_nl();
    return 0;
}
AGR
cat >> spec/features.toml <<'TOML'

[[feature]]
id = "walkthrough.onboarding"
summary = "Onboarding walkthrough fixture (documented first change)"
spec = ["00.8"]
grammar_rules = []
tests = ["tests/conformance/m5/onboarding_hello.agr"]
status = "accepted"
TOML
echo "onboarding: run the new test and spec-check"
build/debug/aegir test tests/conformance/m5/onboarding_hello.agr >/dev/null
make CONFIG=debug spec-check >/dev/null
scripts/check-docs.sh >/dev/null
echo "onboarding: OK (build, test, first change, spec-check, docs)"
