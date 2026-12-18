#!/bin/sh
# Deterministic source pin for stage0 (the host C compiler built from src/).
# Usage: stage0-hash.sh print|verify|update
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$ROOT"
PIN="bootstrap/stage0/SOURCES.sha256"
compute() {
    {
        printf 'stage0-version %s\n' "$(tr -d '\r\n' < VERSION)"
        find src -type f \( -name '*.c' -o -name '*.h' \) | LC_ALL=C sort | while IFS= read -r f; do
            printf 'file %s\n' "$f"
            cat "$f"
        done
    } | sha256sum | awk '{print $1}'
}
want=$(compute)
case "${1:-print}" in
    print) printf '%s\n' "$want" ;;
    update)
        printf '%s  src-tree\n' "$want" > "$PIN"
        echo "stage0-hash: updated $PIN ($want)"
        ;;
    verify)
        if [ ! -f "$PIN" ]; then
            echo "stage0-hash: missing $PIN (run scripts/stage0-hash.sh update)" >&2
            exit 1
        fi
        pinned=$(awk '{print $1}' "$PIN")
        if [ "$pinned" != "$want" ]; then
            echo "stage0-hash: source pin mismatch: pinned=$pinned current=$want" >&2
            echo "stage0-hash: deliberate stage0 bumps run scripts/stage0-hash.sh update" >&2
            exit 1
        fi
        echo "stage0-hash: OK ($want)"
        ;;
    *) echo "usage: stage0-hash.sh print|verify|update" >&2; exit 2 ;;
esac
