#!/bin/sh
# Local mirror of the GitHub CI gates. CI calls the same make/test/script
# targets; keep this list in lockstep with .github/workflows/ci.yml.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$ROOT"
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}
echo "ci-local: jobs=$JOBS"

echo "ci-local: forbidden-call static check"
scripts/check-forbidden.sh
echo "ci-local: docs check"
scripts/check-docs.sh

for cfg in debug release asan; do
    echo "ci-local: build $cfg"
    make CONFIG="$cfg" -j"$JOBS"
    echo "ci-local: unit $cfg"
    make CONFIG="$cfg" unit
done
echo "ci-local: build tsan"
make CONFIG=tsan -j"$JOBS"

echo "ci-local: spec-check"
make spec-check

echo "ci-local: fmt --check and lint corpus"
for f in $(find stdlib examples -name '*.agr' | LC_ALL=C sort); do
    build/release/lang fmt --check "$f" >/dev/null
    build/release/lang lint "$f" >/dev/null
done
for f in $(find bootstrap -maxdepth 1 -name '*.agr' | LC_ALL=C sort); do
    build/release/lang fmt --check "$f" >/dev/null
    build/release/lang lint "$f" >/dev/null
done

echo "ci-local: docs test, tool/package/cache tests, LSP tests"
make CONFIG=release docs-test
make CONFIG=release tools-test
make CONFIG=release lsp-test

for cfg in debug release asan; do
    echo "ci-local: full test gate ($cfg)"
    make CONFIG="$cfg" test
done

echo "ci-local: compatibility, fix, agent, onboarding, complexity"
make CONFIG=release compat-test
make CONFIG=release fix-test
make CONFIG=release agent-test
make CONFIG=release onboarding-test
python3 tools/complexity-report.py --check
python3 tools/deprecations.py --json >/dev/null

echo "ci-local: bootstrap stage0 -> stage1 -> stage2 -> fixpoint + selfhost tests"
make CONFIG=release bootstrap
make CONFIG=release selfhost-test

echo "ci-local: TSan concurrency"
make CONFIG=tsan tsan-test

echo "ci-local: fuzz smoke"
make CONFIG=release fuzz

echo "ci-local: benchmark gate"
make CONFIG=release bench

echo "ci-local: release dry-run"
scripts/release.sh --dry-run

echo "ci-local: OK"
