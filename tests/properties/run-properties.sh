#!/bin/sh
# Deterministic property tests: generator -> reference vs VM vs native.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
PYTHON=${PYTHON:-python3}
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
COUNT=${PROPERTY_COUNT:-${PROP_SEEDS:-10}}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-prop.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
failed=0
seed=1
while [ "$seed" -le "$COUNT" ]; do
    prog="$TMP/p_$seed.agr"
    "$PYTHON" "$SCRIPT_DIR/gen.py" --seed "$seed" --out "$prog"
    set +e
    "$LANG_BIN" run "$prog" > "$TMP/vm.$seed" 2> "$TMP/vm.err.$seed"
    vmrc=$?
    "$PYTHON" "$ROOT/tools/reference/refinterp.py" run "$prog" > "$TMP/ref.$seed" 2> "$TMP/ref.err.$seed"
    refrc=$?
    "$LANG_BIN" build "$prog" -O2 -o "$TMP/native.$seed" > "$TMP/build.$seed" 2>&1
    brc=$?
    if [ "$brc" -eq 0 ]; then
        "$TMP/native.$seed" > "$TMP/nat.$seed" 2> "$TMP/nat.err.$seed"
        natrc=$?
    else
        natrc=999
    fi
    set -e
    if [ "$brc" -ne 0 ]; then
        echo "FAIL property seed=$seed: native build failed"
        sed -n '1,12p' "$TMP/build.$seed" | sed 's/^/  /'
        failed=$((failed + 1))
    elif [ "$vmrc" -ne "$refrc" ] || [ "$vmrc" -ne "$natrc" ] || \
         ! cmp -s "$TMP/vm.$seed" "$TMP/ref.$seed" || \
         ! cmp -s "$TMP/vm.$seed" "$TMP/nat.$seed" || \
         ! cmp -s "$TMP/vm.err.$seed" "$TMP/ref.err.$seed" || \
         ! cmp -s "$TMP/vm.err.$seed" "$TMP/nat.err.$seed"; then
        echo "FAIL property seed=$seed: vm=$vmrc ref=$refrc native=$natrc"
        failed=$((failed + 1))
    else
        echo "PASS property seed=$seed"
    fi
    seed=$((seed + 1))
done
if [ "$failed" -eq 0 ]; then
    echo "properties: OK ($COUNT seeds)"
    exit 0
fi
echo "properties: $failed failed"
exit 1
