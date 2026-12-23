#!/bin/sh
# Lint every valid Aegir source in the repository.
#
# Skips intentionally invalid fixtures that expect a compile or lint error:
#   - files containing "// expect-error:" or "// expect-lint:" directives
#   - tests/conformance/lint/ fixtures (they assert lint warnings)
#   - tests/bootstrap/cases/bad_*.agr negative bootstrap cases
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
LANG_BIN=$(CDPATH= cd -- "$(dirname -- "$LANG_BIN")" && pwd)/$(basename "$LANG_BIN")
cd "$ROOT"

checked=0
failed=0
for f in $(find . -path ./build -prune -o -name '*.agr' -print | LC_ALL=C sort); do
    case "$f" in
        ./tests/conformance/lint/*) continue ;;
        ./tests/bootstrap/cases/bad_*) continue ;;
    esac
    if grep -q '// expect-error:' "$f" || grep -q '// expect-lint:' "$f"; then
        continue
    fi
    if ! "$LANG_BIN" lint "$f" >/dev/null 2>&1; then
        echo "check-lint: FAIL $f" >&2
        "$LANG_BIN" lint "$f" >&2 2>&1 || true
        failed=$((failed + 1))
        continue
    fi
    checked=$((checked + 1))
done
if [ "$failed" -ne 0 ]; then
    echo "check-lint: $failed failure(s) (checked $checked files)" >&2
    exit 1
fi
echo "check-lint: OK ($checked files)"
