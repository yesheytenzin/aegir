#!/bin/sh
# Compile/run example programs through the conformance harness and verify the
# M3 contracts example.
set -eu
LANG_BIN=${1:?usage: run-examples.sh <lang>}
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
cd "$ROOT"
for f in examples/*.agr; do
    echo "examples: $f"
    tests/run-tests.sh --ref --native "$f" "$LANG_BIN" >/dev/null
done
echo "examples: m3_tour verify"
"$LANG_BIN" verify examples/m3_tour.agr --json >/dev/null
echo "examples: OK"
