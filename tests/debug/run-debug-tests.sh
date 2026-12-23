#!/bin/sh
# Debug-info/tooling tests: trap spans/frames, #line/DWARF, gdb .agr
# breakpoint mapping, stripped-binary trap frames, -v timing order/JSON,
# and JSON diagnostics schema.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
PYTHON=${PYTHON:-python3}
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-debug.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
failed=0
pass() { echo "PASS debug/$1"; }
fail() { echo "FAIL debug/$1${2:+: $2}"; failed=$((failed + 1)); }

cat > "$TMP/dbg.agr" <<'AGR'
i32 square(i32 x) {
    i32 y = x * x;
    return y;
}
i32 main() {
    i32 a = square(6);
    i32 b = a + 1;
    print_i32(b);
    print_nl();
    return 0;
}
AGR

# 1. -v stage timing stable order and JSON timings schema (stderr only).
"$LANG_BIN" check "$TMP/dbg.agr" -v > "$TMP/v.out" 2> "$TMP/v.err"
if [ ! -s "$TMP/v.out" ] && "$PYTHON" - "$TMP/v.err" <<'PY'
import sys
order = ["lex","parse","sema","ir","lower","opt","verify","emit","cc","link"]
lines = [l.strip() for l in open(sys.argv[1]) if l.strip()]
got = [l.split()[1] for l in lines if l.startswith("timing: ")]
assert got == order, got
PY
then pass timing-order; else fail timing-order; fi
"$LANG_BIN" check "$TMP/dbg.agr" -v --json > "$TMP/vj.out" 2> "$TMP/vj.err"
if "$PYTHON" - "$TMP/vj.out" "$TMP/vj.err" <<'PY'
import json, sys
out = json.load(open(sys.argv[1]))
err = json.load(open(sys.argv[2]))
order = ["lex_ms","parse_ms","sema_ms","ir_ms","lower_ms","opt_ms",
         "verify_ms","emit_ms","cc_ms","link_ms"]
assert out["schema_version"] == 1 and out["diagnostics"] == []
assert err["schema_version"] == 1
assert list(err["timings"].keys()) == order, list(err["timings"].keys())
PY
then pass timing-json; else fail timing-json; fi

# 2. Timings never alter emitted artifacts.
"$LANG_BIN" build --emit=c --trap-frames "$TMP/dbg.agr" > "$TMP/c1" 2>/dev/null
"$LANG_BIN" build --emit=c --trap-frames "$TMP/dbg.agr" -v > "$TMP/c2" 2> "$TMP/vc.err"
if cmp -s "$TMP/c1" "$TMP/c2" && grep -q '#line' "$TMP/c1" && grep -q 'rt_set_loc' "$TMP/c1"; then
    pass emit-line-directives
else
    fail emit-line-directives
fi
# Optimized default omits frame-store calls for runtime speed.
"$LANG_BIN" build --emit=c -O2 "$TMP/dbg.agr" > "$TMP/cfast" 2>/dev/null
if grep -q '#line' "$TMP/cfast" && ! grep -q 'rt_set_loc' "$TMP/cfast" && ! grep -q 'rt_frame_enter' "$TMP/cfast"; then
    pass emit-fast-no-frames
else
    fail emit-fast-no-frames
fi

# 3. JSON diagnostics on compile error (schema, fields, ordering, stdout only).
cat > "$TMP/bad.agr" <<'AGR'
i32 main() {
    i32 x = true;
    return 0;
}
AGR
set +e
"$LANG_BIN" check "$TMP/bad.agr" --json > "$TMP/bad.json" 2> "$TMP/bad.err"
brc=$?
set -e
if [ "$brc" -eq 1 ] && [ ! -s "$TMP/bad.err" ] && "$PYTHON" - "$TMP/bad.json" "$TMP/bad.agr" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema_version"] == 1
assert list(d.keys()) == ["schema_version", "diagnostics"]
diag = d["diagnostics"][0]
assert list(diag.keys())[:6] == ["severity","code","message","spans","notes","help"]
assert diag["severity"] == "error" and diag["code"] == "E0304"
assert diag["message"] == "type mismatch in initializer"
sp = diag["spans"][0]
assert sp["file"] == sys.argv[2]
assert sp["line"] == 2 and sp["col"] == 13 and sp["endLine"] == 2
assert diag["notes"] == [] and diag["help"].endswith("#E0304")
PY
then pass json-diagnostics; else fail json-diagnostics; fi

# 4. Native build with #line/DWARF: trap report carries .agr location and frames.
cat > "$TMP/trap.agr" <<'AGR'
i32 inner(i32 z) {
    return 10 / z;
}
i32 outer(i32 z) {
    return inner(z);
}
i32 main() {
    return outer(0);
}
AGR
"$LANG_BIN" build "$TMP/trap.agr" -O0 -o "$TMP/trapbin"
set +e
"$TMP/trapbin" > "$TMP/trap.out" 2> "$TMP/trap.err"
trc=$?
set -e
if [ "$trc" -eq 101 ] && "$PYTHON" - "$TMP/trap.agr" "$TMP/trap.err" <<'PY'
import sys
lines = open(sys.argv[2]).read().splitlines()
assert lines[0] == "runtime error[R0001]: division by zero", lines
assert lines[1] == f"  at {sys.argv[1]}:2:15 in inner", lines[1]
assert lines[2] == f"  at {sys.argv[1]}:5:12 in outer", lines[2]
assert lines[3] == f"  at {sys.argv[1]}:8:12 in main", lines[3]
PY
then pass native-trap-frames; else fail native-trap-frames; fi

# 5. Stripped binary still reports source-located frames (names/paths are embedded).
if command -v strip >/dev/null 2>&1; then
    cp "$TMP/trapbin" "$TMP/trapstrip"
    strip "$TMP/trapstrip"
    set +e
    "$TMP/trapstrip" > /dev/null 2> "$TMP/strip.err"
    src=$?
    set -e
    if [ "$src" -eq 101 ] && grep -q "  at $TMP/trap.agr:2:15 in inner" "$TMP/strip.err"; then
        pass stripped-trap-frames
    else
        fail stripped-trap-frames
    fi
else
    echo "SKIP debug/stripped-trap-frames (strip unavailable)"
fi

# 6. gdb breakpoint on .agr source line via #line/DWARF.
if command -v gdb >/dev/null 2>&1; then
    gdb -q -batch \
        -ex "set debuginfod enabled off" \
        -ex "break $TMP/trap.agr:2" \
        -ex "run" \
        -ex "info line" \
        -ex "bt 2" \
        "$TMP/trapbin" > "$TMP/gdb.out" 2>&1 || true
    if grep -q "Breakpoint 1.*file $TMP/trap.agr, line 2" "$TMP/gdb.out" && \
       grep -q "Line 2 of \"$TMP/trap.agr\"" "$TMP/gdb.out" && \
       grep -q "Breakpoint 1, ag_fn_0" "$TMP/gdb.out"; then
        pass gdb-line-mapping
    else
        fail gdb-line-mapping "gdb output did not map .agr:2"
        sed -n '1,20p' "$TMP/gdb.out" | sed 's/^/  /'
    fi
else
    echo "SKIP debug/gdb-line-mapping (gdb not installed; install gdb to run; CI installs it)"
fi

# 7. Compiler ICE context handler format (unit-level: context API via aegir version/help not enough).
# Exercise an internal E0000 path by malformed environment? No source path exists;
# verify the documented internal-error helper via unit tests instead.
echo "debug tests: $failed failure(s)"
[ "$failed" -eq 0 ]
