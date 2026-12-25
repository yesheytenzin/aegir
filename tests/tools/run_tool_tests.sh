#!/bin/sh
# Tool/CLI contract tests: CLI flags/help/JSON/colors, fmt, lint, doc, test
# runner, package/cache, single-file native cache, stdlib DAG,
# tree-sitter/editors, and docs checks.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
LANG_BIN=${1:-${LANG_BIN:-$ROOT/build/release/aegir}}
PYTHON=${PYTHON:-python3}
cd "$ROOT"
LANG_BIN=$(CDPATH= cd -- "$(dirname -- "$LANG_BIN")" && pwd)/$(basename "$LANG_BIN")
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-tools.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
PASS=0
FAIL=0
pass() { PASS=$((PASS + 1)); echo "PASS tools/$1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL tools/$1${2:+: $2}"; }
check_rc() { # name expected_rc cmd...
    name=$1; want=$2; shift 2
    set +e
    "$@" >"$TMP/out" 2>"$TMP/err"
    rc=$?
    set -e
    if [ "$rc" = "$want" ]; then pass "$name"; else fail "$name" "rc=$rc want=$want out=$(head -c 200 "$TMP/out") err=$(head -c 300 "$TMP/err")"; fi
}

# ---------------- CLI contract ----------------
check_rc version 0 "$LANG_BIN" version
if [ "$(cat "$TMP/out")" = "aegir $(cat VERSION)" ]; then pass version-string; else fail version-string; fi
check_rc help 0 "$LANG_BIN" --help
if cmp -s "$TMP/out" tests/golden/cli_help.txt; then pass help-snapshot; else fail help-snapshot "help differs from tests/golden/cli_help.txt"; fi
check_rc no-args 2 "$LANG_BIN"
if grep -q "missing command" "$TMP/err"; then pass missing-command; else fail missing-command; fi
check_rc unknown-cmd 2 "$LANG_BIN" chek
if grep -q "did you mean 'check'" "$TMP/err"; then pass unknown-suggestion; else fail unknown-suggestion "$(cat "$TMP/err")"; fi
check_rc version-extra 2 "$LANG_BIN" version extra
for sub in fmt lint doc test bench lsp; do
    check_rc "help-$sub" 0 "$LANG_BIN" "$sub" --help
done
for sub in fmt lint doc test; do
    "$LANG_BIN" "$sub" --help > "$TMP/out" 2>/dev/null
    if grep -q "usage: aegir $sub" "$TMP/out"; then :; else fail "help-usage-$sub" "$(cat "$TMP/out")"; fi
done

check_rc audit-help 0 "$LANG_BIN" audit --help
if grep -q "usage: aegir audit" "$TMP/out"; then pass audit-help-usage; else fail audit-help-usage "$(cat "$TMP/out")"; fi
check_rc audit-stdlib 0 "$LANG_BIN" audit stdlib/collections/vec.agr --json
"$PYTHON" - "$TMP/out" <<'PY' && pass audit-stdlib-json || fail audit-stdlib-json "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["count"]==17 and d["waived"]==1
assert d["annotated"]==16 and d["invalid"]==0 and d["ok"] is True
assert all(s["path"].endswith("stdlib/collections/vec.agr") for s in d["sites"])
waived=[s for s in d["sites"] if s["kind"]=="waiver"]
assert [s["waiver"] for s in waived]==["stdlib-vec-free-001"]
PY
cat > "$TMP/audit_ok.agr" <<'AGR'
i32 main() {
    unchecked "proof: explicit audit test boundary" {
        return 0;
    }
}
AGR
check_rc audit-ok 0 "$LANG_BIN" audit "$TMP/audit_ok.agr" --json
"$PYTHON" - "$TMP/out" <<'PY' && pass audit-ok-json || fail audit-ok-json "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["ok"] is True and d["count"]==1 and d["annotated"]==1 and d["invalid"]==0
assert d["sites"][0]["kind"]=="annotation"
PY
check_rc audit-ok-text 0 "$LANG_BIN" audit "$TMP/audit_ok.agr"
if grep -q "unchecked report: sites=1 annotated=1 waived=0 invalid=0 ok=true" "$TMP/out"; then pass audit-ok-text-report; else fail audit-ok-text-report "$(cat "$TMP/out")"; fi
cat > "$TMP/audit_bad.agr" <<'AGR'
i32 main() {
    unchecked "waiver: missing-test-001" {
        return 0;
    }
}
AGR
check_rc audit-missing-waiver 1 "$LANG_BIN" audit "$TMP/audit_bad.agr" --json
"$PYTHON" - "$TMP/out" <<'PY' && pass audit-missing-waiver-json || fail audit-missing-waiver-json "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["ok"] is False and d["invalid"]==1 and d["sites"][0]["kind"]=="missing-waiver"
PY
cat > "$TMP/waivers.toml" <<EOF
schema = 1
[[waiver]]
id = "missing-test-001"
path = "$TMP/audit_bad.agr"
reason = "test waiver"
EOF
check_rc audit-waiver-approved 0 "$LANG_BIN" audit "$TMP/audit_bad.agr" --waivers "$TMP/waivers.toml" --json
"$PYTHON" - "$TMP/out" <<'PY' && pass audit-waiver-approved-json || fail audit-waiver-approved-json "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["ok"] is True and d["waived"]==1 and d["sites"][0]["kind"]=="waiver"
PY
check_rc audit-bad-registry 2 "$LANG_BIN" audit "$TMP/audit_bad.agr" --waivers "$TMP/no-such-registry.toml"
# Waiver paths must identify the exact file, not an arbitrary suffix.
mkdir -p "$TMP/evil/stdlib/collections"
cp stdlib/collections/vec.agr "$TMP/evil/stdlib/collections/vec.agr"
check_rc audit-fake-waiver-path 1 "$LANG_BIN" audit "$TMP/evil/stdlib/collections/vec.agr" --json
if grep -q '"kind":"missing-waiver"' "$TMP/out"; then pass audit-fake-waiver-path-json; else fail audit-fake-waiver-path-json "$(cat "$TMP/out")"; fi

# Full stdlib audit coverage and deterministic output.
check_rc audit-stdlib-all 0 "$LANG_BIN" audit stdlib --json
"$PYTHON" - "$TMP/out" <<'PY' && pass audit-stdlib-all-json || fail audit-stdlib-all-json "$(cat "$TMP/out")"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema_version"] == 1 and d["ok"] is True
assert d["count"] == 58 and d["annotated"] == 57 and d["waived"] == 1 and d["invalid"] == 0
sites = {(s["path"].split("stdlib/")[-1], s["kind"], s["waiver"]) for s in d["sites"]}
assert ("collections/arena.agr", "annotation", None) in sites
assert ("collections/vec.agr", "waiver", "stdlib-vec-free-001") in sites
assert ("collections/map.agr", "annotation", None) in sites
assert ("collections/key.agr", "annotation", None) in sites
assert not any(p == "collections/set.agr" for p, _, _ in sites)
assert ("collections/lockfree.agr", "annotation", None) in sites
PY
check_rc audit-stdlib-text 0 "$LANG_BIN" audit stdlib
if grep -q "unchecked report: sites=58 annotated=57 waived=1 invalid=0 ok=true" "$TMP/out"; then pass audit-stdlib-text-report; else fail audit-stdlib-text-report "$(cat "$TMP/out")"; fi
"$LANG_BIN" audit stdlib --json > "$TMP/audit1.json"
"$LANG_BIN" audit stdlib --json > "$TMP/audit2.json"
if cmp -s "$TMP/audit1.json" "$TMP/audit2.json"; then pass audit-stdlib-deterministic; else fail audit-stdlib-deterministic; fi
cat > "$TMP/audit_missing_path.toml" <<'EOF'
schema = 1
[[waiver]]
id = "missing-test-001"
reason = "incomplete waiver"
EOF
check_rc audit-bad-waiver-missing-path 2 "$LANG_BIN" audit "$TMP/audit_bad.agr" --waivers "$TMP/audit_missing_path.toml"
cat > "$TMP/audit_duplicate_id.toml" <<'EOF'
schema = 1
[[waiver]]
id = "missing-test-001"
path = "test.agr"
reason = "first"
[[waiver]]
id = "missing-test-001"
path = "test.agr"
reason = "second"
EOF
check_rc audit-bad-waiver-duplicate 2 "$LANG_BIN" audit "$TMP/audit_bad.agr" --waivers "$TMP/audit_duplicate_id.toml"
cat > "$TMP/audit_bad_schema.toml" <<'EOF'
schema = 2
[[waiver]]
id = "missing-test-001"
path = "test.agr"
reason = "bad schema"
EOF
check_rc audit-bad-waiver-schema 2 "$LANG_BIN" audit "$TMP/audit_bad.agr" --waivers "$TMP/audit_bad_schema.toml"

# Quoted in-process call arguments are not a property API failure.
cat > "$TMP/audit_control.agr" <<'AGR'
i32 main() {
    unchecked "proof:\n" {
        return 0;
    }
}
AGR
set +e
"$LANG_BIN" check "$TMP/audit_control.agr" > "$TMP/out" 2> "$TMP/err"
arc=$?
set -e
if [ "$arc" = "1" ]; then pass audit-control-check; else fail audit-control-check "rc=$arc"; fi
set +e
"$LANG_BIN" audit "$TMP/audit_control.agr" --json > "$TMP/out" 2>/dev/null
arc=$?
set -e
if [ "$arc" = "1" ] && "$PYTHON" - "$TMP/out" <<'PY'
import json,sys
d=json.load(open(sys.argv[1]))
assert d["ok"] is False and d["invalid"]==1 and d["sites"][0]["kind"]=="invalid"
PY
then pass audit-control-invalid; else fail audit-control-invalid "rc=$arc $(cat "$TMP/out")"; fi

# Every stdlib buf_free call must be inside an unchecked annotation.
"$PYTHON" - <<'PY' && pass audit-stdlib-buf-free-boundary || fail audit-stdlib-buf-free-boundary "buf_free outside unchecked boundary"
import pathlib, re
root = pathlib.Path("stdlib")
def scan(text):
    stack = []
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.split("//", 1)[0]
        if re.search(r"\bbuf_free\s*\(", line) and not any(stack):
            return lineno
        un = "unchecked" in line
        for ch in line:
            if ch == "{":
                stack.append(un)
            elif ch == "}" and stack:
                stack.pop()
    return None
for path in sorted(root.rglob("*.agr")):
    bad = scan(path.read_text())
    if bad is not None:
        raise SystemExit(f"{path}:{bad}: buf_free outside unchecked block")
PY
# Negative control for the boundary checker: uncovered buf_free must be rejected.
cat > "$TMP/buf_free_uncovered.agr" <<'AGR'
void release(buf b) {
    buf_free(b);
}
AGR
if "$PYTHON" - "$TMP/buf_free_uncovered.agr" <<'PY'
import pathlib, re, sys
stack = []
lines = pathlib.Path(sys.argv[1]).read_text().splitlines()
for lineno, raw in enumerate(lines, 1):
    line = raw.split("//", 1)[0]
    if re.search(r"\bbuf_free\s*\(", line) and not any(stack):
        raise SystemExit(0)
    un = "unchecked" in line
    for ch in line:
        if ch == "{":
            stack.append(un)
        elif ch == "}" and stack:
            stack.pop()
raise SystemExit(1)
PY
then pass audit-stdlib-buf-free-negative; else fail audit-stdlib-buf-free-negative; fi

cat > "$TMP/bad.agr" <<'AGR'
i32 main() {
    i32 x = true;
    return 0;
}
AGR
check_rc compile-error 1 "$LANG_BIN" check "$TMP/bad.agr"
if grep -q "error\[E0304\]" "$TMP/err"; then pass compile-error-code; else fail compile-error-code; fi
check_rc compile-json 1 "$LANG_BIN" check "$TMP/bad.agr" --json
"$PYTHON" - "$TMP/out" <<'PY' && pass compile-json-schema || fail compile-json-schema
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["diagnostics"][0]["code"]=="E0304"
assert d["diagnostics"][0]["severity"]=="error"
PY
check_rc color-always 1 "$LANG_BIN" --color=always check "$TMP/bad.agr"
if grep -q "$(printf '\033')\[31m" "$TMP/err"; then pass color-always; else fail color-always; fi
check_rc color-never 1 "$LANG_BIN" --color=never check "$TMP/bad.agr"
if grep -q "$(printf '\033')" "$TMP/err"; then fail color-never; else pass color-never; fi
check_rc no-color-flag 1 "$LANG_BIN" --no-color check "$TMP/bad.agr"
if grep -q "$(printf '\033')" "$TMP/err"; then fail no-color-flag; else pass no-color-flag; fi
set +e
NO_COLOR=1 "$LANG_BIN" check "$TMP/bad.agr" 2>"$TMP/nc.err"
set -e
if grep -q "$(printf '\033')" "$TMP/nc.err"; then fail no-color-env; else pass no-color-env; fi
check_rc color-invalid 2 "$LANG_BIN" --color=purple check "$TMP/bad.agr"
check_rc max-errors-ok 1 "$LANG_BIN" --max-errors 1 check "$TMP/bad.agr"
check_rc max-errors-bad 2 "$LANG_BIN" --max-errors 0 check "$TMP/bad.agr"

# ---------------- proof-carrying IR certificate (--emit=proof) ----------------
PROOF_SRC="$ROOT/tests/conformance/optimizer/check_elision.agr"
check_rc proof-o2 0 "$LANG_BIN" build --emit=proof -O2 "$PROOF_SRC"
cp "$TMP/out" "$TMP/proof_o2.json"
check_rc proof-o2-repeat 0 "$LANG_BIN" build --emit=proof -O2 "$PROOF_SRC"
if cmp -s "$TMP/out" "$TMP/proof_o2.json"; then pass proof-deterministic; else fail proof-deterministic; fi
"$PYTHON" - "$TMP/proof_o2.json" <<'PY' && pass proof-o2-schema || fail proof-o2-schema "$(head -c 400 "$TMP/proof_o2.json")"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema_version"] == 1
assert d["format"] == "aegir-proof-certificate"
assert d["compiler_version"] == open("VERSION").read().strip()
assert d["ir_version"] == 9
sha = d["ir_sha256"]
assert isinstance(sha, str) and len(sha) == 64
assert all(c in "0123456789abcdef" for c in sha)
assert d["verified"] is True
assert d["optimization"] == {"opt_level": 2, "check_elision": True}
assert d["module"]["functions"] >= 4
s = d["summary"]
assert s["elided_sites"] == s["overflow"] + s["div"] + s["bounds"]
assert s["elided_sites"] >= 4
assert s["overflow"] >= 1 and s["div"] >= 1 and s["bounds"] >= 2
assert s["functions_with_elisions"] == len(d["functions"])
idxs = [fn["index"] for fn in d["functions"]]
assert idxs == sorted(idxs) and len(set(idxs)) == len(idxs)
seen = {"overflow": 0, "div": 0, "bounds": 0}
names = set()
has_source_pos = False
for fn in d["functions"]:
    assert isinstance(fn["name"], str) and fn["name"]
    assert isinstance(fn["index"], int)
    names.add(fn["name"])
    pcs = [site["pc"] for site in fn["elided_sites"]]
    assert pcs and pcs == sorted(pcs) and len(set(pcs)) == len(pcs)
    for site in fn["elided_sites"]:
        assert site["proof"] in seen
        seen[site["proof"]] += 1
        assert isinstance(site["operand"], int)
        if site["proof"] == "bounds":
            assert site["elision"] == "unchecked_opcode"
            assert site["checked_opcode"] in ("array_get", "array_set_local")
            assert site["opcode"] == site["checked_opcode"] + "_nc"
        else:
            assert site["elision"] == "no_check_flag"
            assert site["checked_opcode"] == site["opcode"]
            assert site["operand"] & 1
        assert site["line"] is None or (isinstance(site["line"], int) and site["line"] > 0)
        assert site["col"] is None or (isinstance(site["col"], int) and site["col"] > 0)
        if isinstance(site["line"], int) and isinstance(site["col"], int):
            has_source_pos = True
assert seen == {"overflow": s["overflow"], "div": s["div"], "bounds": s["bounds"]}
assert all(v >= 1 for v in seen.values())
assert has_source_pos
assert {"div_pos", "bounded_inc", "main"} <= names
main_fn = [fn for fn in d["functions"] if fn["name"] == "main"][0]
assert {site["proof"] for site in main_fn["elided_sites"]} == {"bounds"}
assert len(main_fn["elided_sites"]) == 2
PY
check_rc proof-emit-space 0 "$LANG_BIN" build --emit proof -O2 "$PROOF_SRC"
if cmp -s "$TMP/out" "$TMP/proof_o2.json"; then pass proof-emit-space-same; else fail proof-emit-space-same; fi
if (cd "$TMP" && env CC=/bin/false "$LANG_BIN" build --emit=proof -O2 "$PROOF_SRC" > "$TMP/proof_nocc.json" 2>"$TMP/proof_nocc.err") && cmp -s "$TMP/proof_o2.json" "$TMP/proof_nocc.json" && [ ! -e "$TMP/build" ]; then pass proof-no-cc; else fail proof-no-cc "$(cat "$TMP/proof_nocc.err")"; fi
check_rc proof-o0 0 "$LANG_BIN" build --emit=proof -O0 "$PROOF_SRC"
"$PYTHON" - "$TMP/out" <<'PY' && pass proof-o0-empty || fail proof-o0-empty "$(cat "$TMP/out")"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema_version"] == 1 and d["verified"] is True
assert d["optimization"] == {"opt_level": 0, "check_elision": True}
assert d["summary"] == {"functions_with_elisions": 0, "elided_sites": 0,
                        "overflow": 0, "div": 0, "bounds": 0}
assert d["functions"] == []
PY
check_rc proof-no-elision 0 "$LANG_BIN" build --emit=proof -O2 --no-check-elision "$PROOF_SRC"
"$PYTHON" - "$TMP/out" <<'PY' && pass proof-no-elision-empty || fail proof-no-elision-empty "$(cat "$TMP/out")"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["optimization"] == {"opt_level": 2, "check_elision": False}
assert d["summary"]["elided_sites"] == 0 and d["functions"] == []
PY
check_rc proof-json-conflict 2 "$LANG_BIN" build --emit=proof --json "$PROOF_SRC"
check_rc proof-bad-mode 2 "$LANG_BIN" build --emit=proofs "$PROOF_SRC"

# ---------------- CFG/SSA dump (--emit=cfg) ----------------
CFG_SRC="$ROOT/tests/golden/inputs/cfg_ssa.agr"
check_rc cfg-o2 0 "$LANG_BIN" build --emit=cfg -O2 --no-cache "$CFG_SRC"
cp "$TMP/out" "$TMP/cfg_o2.txt"
check_rc cfg-o2-repeat 0 "$LANG_BIN" build --emit=cfg -O2 --no-cache "$CFG_SRC"
if cmp -s "$TMP/out" "$TMP/cfg_o2.txt"; then pass cfg-deterministic; else fail cfg-deterministic; fi
if head -n 1 "$TMP/cfg_o2.txt" | grep -q '^cfg version 1 ir_version 9 ' && \
   grep -q 'phi slot=' "$TMP/cfg_o2.txt" && \
   grep -q 'loop header=' "$TMP/cfg_o2.txt" && \
   grep -q 'ssa_entry slot=' "$TMP/cfg_o2.txt"; then
    pass cfg-schema
else
    fail cfg-schema "$(head -c 400 "$TMP/cfg_o2.txt")"
fi
check_rc cfg-emit-space 0 "$LANG_BIN" build --emit cfg -O2 --no-cache "$CFG_SRC"
if cmp -s "$TMP/out" "$TMP/cfg_o2.txt"; then pass cfg-emit-space-same; else fail cfg-emit-space-same; fi
check_rc cfg-o0 0 "$LANG_BIN" build --emit=cfg -O0 --no-cache "$CFG_SRC"
if cmp -s "$TMP/out" "$TMP/cfg_o2.txt"; then fail cfg-o0-differs; else pass cfg-o0-differs; fi
if (cd "$TMP" && env CC=/bin/false "$LANG_BIN" build --emit=cfg -O2 "$CFG_SRC" > "$TMP/cfg_nocc.txt" 2>"$TMP/cfg_nocc.err") && cmp -s "$TMP/cfg_o2.txt" "$TMP/cfg_nocc.txt" && [ ! -e "$TMP/build" ]; then pass cfg-no-cc; else fail cfg-no-cc "$(cat "$TMP/cfg_nocc.err")"; fi
check_rc cfg-json-conflict 2 "$LANG_BIN" build --emit=cfg --json "$CFG_SRC"
check_rc cfg-output-conflict 2 "$LANG_BIN" build --emit=cfg -o "$TMP/cfg_out" "$CFG_SRC"
check_rc cfg-bad-mode 2 "$LANG_BIN" build --emit=cfgs "$CFG_SRC"

# ---------------- optimizer statistics (-v and -v --json) ----------------
OPT_SRC="$ROOT/tests/conformance/optimizer/check_elision.agr"
check_rc optimizer-stats-v 0 "$LANG_BIN" build -v -O2 --no-cache "$OPT_SRC" -o "$TMP/opt_v_bin"
cp "$TMP/err" "$TMP/opt_v.err"
"$PYTHON" - "$TMP/opt_v.err" <<'PY' && pass optimizer-stats-v-schema || fail optimizer-stats-v-schema "$(head -c 400 "$TMP/opt_v.err")"
import sys
lines = [l.strip() for l in open(sys.argv[1]) if l.startswith("optimizer: ")]
assert len(lines) >= 3, lines
total = lines[0]
for field in ("overflow_elided=1", "overflow_retained=2",
              "div_elided=1", "div_retained=0",
              "bounds_elided=2", "bounds_retained=0",
              "const_propagated=3", "dead_stores=5"):
    assert field in total, (field, total)
assert any(l.startswith("optimizer: fn=main ") and "bounds_retained=0" in l for l in lines[1:]), lines
PY
check_rc optimizer-stats-json 0 "$LANG_BIN" build -v --json -O2 --no-cache "$OPT_SRC" -o "$TMP/opt_json_bin"
cp "$TMP/out" "$TMP/opt_json.out"
cp "$TMP/err" "$TMP/opt_json.err"
check_rc optimizer-stats-json-repeat 0 "$LANG_BIN" build -v --json -O2 --no-cache "$OPT_SRC" -o "$TMP/opt_json_bin2"
cp "$TMP/err" "$TMP/opt_json2.err"
"$PYTHON" - "$TMP/opt_json.out" "$TMP/opt_json.err" "$TMP/opt_json2.err" <<'PY' && pass optimizer-stats-json-schema || fail optimizer-stats-json-schema "$(head -c 400 "$TMP/opt_json.err")"
import json, sys
diag = json.load(open(sys.argv[1]))
assert diag["schema_version"] == 1 and diag["diagnostics"] == []
l1 = [l for l in open(sys.argv[2]).read().splitlines() if l.strip()]
l2 = [l for l in open(sys.argv[3]).read().splitlines() if l.strip()]
assert len(l1) == 2 and len(l2) == 2, (len(l1), len(l2))
assert l1[0] == l2[0], "optimizer statistics JSON is nondeterministic"
opt = json.loads(l1[0])
tmg = json.loads(l1[1])
assert opt["schema_version"] == 1 and "optimizer" in opt
assert tmg["schema_version"] == 1 and "timings" in tmg
o = opt["optimizer"]
tot = o["totals"]
assert (tot["overflow_elided"], tot["overflow_retained"]) == (1, 2)
assert (tot["div_elided"], tot["div_retained"]) == (1, 0)
assert (tot["bounds_elided"], tot["bounds_retained"]) == (2, 0)
assert tot["const_propagated"] >= 1 and tot["dead_stores"] >= 1
fns = o["functions"]
assert [f["index"] for f in fns] == sorted(f["index"] for f in fns)
assert {"main", "inc", "div_pos", "bounded_inc"} <= {f["name"] for f in fns}
for key in ("overflow_elided", "overflow_retained", "div_elided",
            "div_retained", "bounds_elided", "bounds_retained",
            "const_propagated", "dead_stores"):
    assert sum(f[key] for f in fns) == tot[key], key
main_fn = [f for f in fns if f["name"] == "main"][0]
assert main_fn["inlined"] >= 1 and main_fn["bounds_elided"] == 2
PY
check_rc optimizer-stats-o0 0 "$LANG_BIN" build -v --json -O0 --no-cache "$OPT_SRC" -o "$TMP/opt_o0_bin"
cp "$TMP/err" "$TMP/opt_o0.err"
"$PYTHON" - "$TMP/opt_o0.err" <<'PY' && pass optimizer-stats-o0-schema || fail optimizer-stats-o0-schema "$(head -c 400 "$TMP/opt_o0.err")"
import json, sys
lines = [l for l in open(sys.argv[1]).read().splitlines() if l.strip()]
assert len(lines) == 2, lines
o = json.loads(lines[0])["optimizer"]
tot = o["totals"]
assert tot["inlined"] == 0 and tot["bounds_elided"] == 0
assert tot["div_elided"] == 0 and tot["overflow_elided"] == 0
assert tot["bounds_retained"] >= 2 and tot["div_retained"] >= 1 and tot["overflow_retained"] >= 2
assert tot["const_propagated"] == 0 and tot["dead_stores"] == 0
for f in o["functions"]:
    assert f["bounds_elided"] == 0 and f["div_elided"] == 0 and f["overflow_elided"] == 0
    assert f["const_propagated"] == 0 and f["dead_stores"] == 0
PY
check_rc optimizer-stats-noelide 0 "$LANG_BIN" build -v --json -O2 --no-check-elision --no-cache "$OPT_SRC" -o "$TMP/opt_ne_bin"
cp "$TMP/err" "$TMP/opt_ne.err"
"$PYTHON" - "$TMP/opt_ne.err" <<'PY' && pass optimizer-stats-noelide-schema || fail optimizer-stats-noelide-schema "$(head -c 400 "$TMP/opt_ne.err")"
import json, sys
lines = [l for l in open(sys.argv[1]).read().splitlines() if l.strip()]
o = json.loads(lines[0])["optimizer"]
tot = o["totals"]
assert tot["overflow_elided"] == 0 and tot["div_elided"] == 0 and tot["bounds_elided"] == 0
assert tot["bounds_retained"] >= 2 and tot["div_retained"] >= 1 and tot["overflow_retained"] >= 2
assert tot["const_propagated"] >= 1 and tot["dead_stores"] >= 1
for f in o["functions"]:
    assert f["bounds_elided"] == 0 and f["div_elided"] == 0 and f["overflow_elided"] == 0
PY

# ---------------- fmt ----------------
cat > "$TMP/raw.agr" <<'AGR'
// header comment 😀
i32 main(){i32 x=1;if(x>0){print_i32(x);print_nl();}/* inline */
return 0;}
AGR
cp "$TMP/raw.agr" "$TMP/fmt.agr"
check_rc fmt-run 0 "$LANG_BIN" fmt "$TMP/fmt.agr"
cp "$TMP/fmt.agr" "$TMP/fmt1.agr"
check_rc fmt-idempotent 0 "$LANG_BIN" fmt "$TMP/fmt.agr"
if cmp -s "$TMP/fmt.agr" "$TMP/fmt1.agr"; then pass fmt-idempotent-same; else fail fmt-idempotent-same; fi
if grep -q "header comment 😀" "$TMP/fmt.agr" && grep -q "inline" "$TMP/fmt.agr"; then pass fmt-comments; else fail fmt-comments; fi
if grep -q "$(printf '\r')" "$TMP/fmt.agr"; then fail fmt-no-cr; else pass fmt-no-cr; fi
check_rc fmt-check-clean 0 "$LANG_BIN" fmt --check "$TMP/fmt.agr"
printf 'i32 main(){return 0;}\n' > "$TMP/unfmt.agr"
cp "$TMP/unfmt.agr" "$TMP/unfmt.bak"
check_rc fmt-check-dirty 1 "$LANG_BIN" fmt --check "$TMP/unfmt.agr"
if cmp -s "$TMP/unfmt.agr" "$TMP/unfmt.bak" && grep -q '^--- ' "$TMP/out" && grep -q '^+++ ' "$TMP/out"; then pass fmt-check-diff; else fail fmt-check-diff; fi
"$LANG_BIN" fmt --stdin < "$TMP/unfmt.agr" > "$TMP/stdin.out"
if "$LANG_BIN" fmt --check --stdin < "$TMP/stdin.out" >/dev/null 2>&1 && grep -q "i32 main() {" "$TMP/stdin.out"; then pass fmt-stdin; else fail fmt-stdin; fi
check_rc fmt-stdin-json-dirty 1 "$LANG_BIN" fmt --stdin --check --json < "$TMP/unfmt.agr"
"$PYTHON" - "$TMP/out" <<'PY' && pass fmt-stdin-json-schema || fail fmt-stdin-json-schema
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["changed"] is True and d["ok"] is True
assert d["files"][0]["line_width"] == 100
PY
check_rc fmt-stdin-json-clean 0 "$LANG_BIN" fmt --stdin --check --json < "$TMP/fmt.agr"
check_rc fmt-stdin-check-dirty 1 "$LANG_BIN" fmt --stdin --check < "$TMP/unfmt.agr"
check_rc fmt-stdin-check-clean 0 "$LANG_BIN" fmt --stdin --check < "$TMP/fmt.agr"
printf 'i32 main() {\r\n    // héllo\r\n    print_str("héllo");\r\n    print_nl();\r\n    return 0;\r\n}\r\n' > "$TMP/crlf.agr"
check_rc fmt-crlf 0 "$LANG_BIN" fmt "$TMP/crlf.agr"
if grep -q "$(printf '\r')" "$TMP/crlf.agr"; then fail fmt-crlf-normalized; else pass fmt-crlf-normalized; fi
if grep -q 'héllo' "$TMP/crlf.agr"; then pass fmt-unicode; else fail fmt-unicode; fi
printf 'i32 main() { print_i64(1); print_i64(2); print_i64(3); print_i64(4); print_i64(5); print_nl(); return 0; }\n' > "$TMP/long.agr"
check_rc fmt-width 0 "$LANG_BIN" fmt --line-width=40 "$TMP/long.agr"
"$PYTHON" - "$TMP/long.agr" <<'PY' && pass fmt-width-wraps || fail fmt-width-wraps
import sys
lines=open(sys.argv[1]).read().splitlines()
assert max(len(l) for l in lines) <= 48, lines
PY
printf 'i32 main() { i32 x = ; }\n' > "$TMP/parsebad.agr"
cp "$TMP/parsebad.agr" "$TMP/parsebad.bak"
check_rc fmt-parse-error 1 "$LANG_BIN" fmt "$TMP/parsebad.agr"
if cmp -s "$TMP/parsebad.agr" "$TMP/parsebad.bak"; then pass fmt-parse-no-write; else fail fmt-parse-no-write; fi
check_rc fmt-parse-json 1 "$LANG_BIN" fmt --json "$TMP/parsebad.agr"
"$PYTHON" - "$TMP/out" <<'PY' && pass fmt-parse-json-schema || fail fmt-parse-json-schema
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["diagnostics"][0]["code"]=="E0203"
PY
printf 'i32 main(){i32 a=6;i32 b=3;i32 x=a&b|~a^b<<1;x<<=2;x&=3;return x;}\n' > "$TMP/bitwise.agr"
check_rc fmt-bitwise 0 "$LANG_BIN" fmt "$TMP/bitwise.agr"
cp "$TMP/bitwise.agr" "$TMP/bitwise1.agr"
check_rc fmt-bitwise-idempotent 0 "$LANG_BIN" fmt "$TMP/bitwise.agr"
if cmp -s "$TMP/bitwise.agr" "$TMP/bitwise1.agr" && \
   grep -q 'a & b | ~a ^ b << 1' "$TMP/bitwise.agr" && \
   grep -q 'x <<= 2;' "$TMP/bitwise.agr" && \
   grep -q 'x &= 3;' "$TMP/bitwise.agr"; then
    pass fmt-bitwise-idempotent-same
else
    fail fmt-bitwise-idempotent-same "$(cat "$TMP/bitwise.agr")"
fi
check_rc fmt-bitwise-clean 0 "$LANG_BIN" fmt --check "$TMP/bitwise.agr"
printf 'struct Pair {\n    &mut i64 a;\n    // about b\n    &mut i64 b;\n    /* c */ &i64 c;\n}\n' > "$TMP/refcomment.agr"
check_rc fmt-reference-after-comment 0 "$LANG_BIN" fmt --check "$TMP/refcomment.agr"
printf 'i32 inc(i32 x){return x+1;}\nOption[i32] keep[T](Option[T] o,fn(T)->i32 f){return Option[i32]::None;}\ni32 main(){Option[i32] o=Option[i32]::Some(4);print_i32(option_unwrap_or[i32](option_map[i32,i32](o,inc),0));print_nl();try{throw Error::Code(7);}catch(e){print_i64(7);print_nl();}return 0;}\n' > "$TMP/errors.agr"
check_rc fmt-errors 0 "$LANG_BIN" fmt "$TMP/errors.agr"
cp "$TMP/errors.agr" "$TMP/errors1.agr"
check_rc fmt-errors-idempotent 0 "$LANG_BIN" fmt "$TMP/errors.agr"
if cmp -s "$TMP/errors.agr" "$TMP/errors1.agr" && \
   grep -q 'fn(T) -> i32 f' "$TMP/errors.agr" && \
   grep -q 'throw Error::Code(7);' "$TMP/errors.agr" && \
   grep -q 'catch (e)' "$TMP/errors.agr"; then
    pass fmt-errors-arrow
else
    fail fmt-errors-arrow "$(cat "$TMP/errors.agr")"
fi
check_rc fmt-errors-check-clean 0 "$LANG_BIN" fmt --check "$TMP/errors.agr"
check_rc fmt-errors-check-compiles 0 "$LANG_BIN" check "$TMP/errors.agr"
printf 'i32 main(){f32 a=1.5e2;f64 b=1_000.25;f64 c=-b/a;print_f64(c);print_nl();return 0;}\n' > "$TMP/float.agr"
check_rc fmt-float 0 "$LANG_BIN" fmt "$TMP/float.agr"
cp "$TMP/float.agr" "$TMP/float1.agr"
check_rc fmt-float-idempotent 0 "$LANG_BIN" fmt "$TMP/float.agr"
if cmp -s "$TMP/float.agr" "$TMP/float1.agr" && \
   grep -q 'f32 a = 1.5e2;' "$TMP/float.agr" && \
   grep -q 'f64 b = 1_000.25;' "$TMP/float.agr" && \
   grep -q 'f64 c = -b / a;' "$TMP/float.agr"; then
    pass fmt-float-idempotent-same
else
    fail fmt-float-idempotent-same "$(cat "$TMP/float.agr")"
fi
check_rc fmt-float-clean 0 "$LANG_BIN" fmt --check "$TMP/float.agr"
printf 'i32 main(){str s="ab";bool b=s[0]==97&&s[1]>=98&&s<"b";if(b){print_bool(b);print_nl();}return 0;}\n' > "$TMP/stringops.agr"
check_rc fmt-stringops 0 "$LANG_BIN" fmt "$TMP/stringops.agr"
cp "$TMP/stringops.agr" "$TMP/stringops1.agr"
check_rc fmt-stringops-idempotent 0 "$LANG_BIN" fmt "$TMP/stringops.agr"
if cmp -s "$TMP/stringops.agr" "$TMP/stringops1.agr" && \
   grep -q 's\[0\] == 97' "$TMP/stringops.agr" && \
   grep -q 's\[1\] >= 98' "$TMP/stringops.agr" && \
   grep -q 's < "b"' "$TMP/stringops.agr"; then
    pass fmt-stringops-idempotent-same
else
    fail fmt-stringops-idempotent-same "$(cat "$TMP/stringops.agr")"
fi
check_rc fmt-stringops-clean 0 "$LANG_BIN" fmt --check "$TMP/stringops.agr"
check_rc fmt-stringops-run 0 "$LANG_BIN" run "$TMP/stringops.agr"
if printf 'true\n' | cmp -s - "$TMP/out"; then pass fmt-stringops-roundtrip; else fail fmt-stringops-roundtrip "$(cat "$TMP/out")"; fi
cat > "$TMP/interpfmt.agr" <<'AGR'
i32 main(){i32 n=40;str s=$"value {n + 2} {{ok}}";print_str(s);print_nl();return 0;}
AGR
check_rc fmt-interp 0 "$LANG_BIN" fmt "$TMP/interpfmt.agr"
cp "$TMP/interpfmt.agr" "$TMP/interpfmt1.agr"
check_rc fmt-interp-idempotent 0 "$LANG_BIN" fmt "$TMP/interpfmt.agr"
if cmp -s "$TMP/interpfmt.agr" "$TMP/interpfmt1.agr" && \
   grep -F -q '$"value {n + 2} {{ok}}"' "$TMP/interpfmt.agr" && \
   "$LANG_BIN" fmt --check "$TMP/interpfmt.agr" >/dev/null 2>&1; then
    pass fmt-interp-roundtrip
else
    fail fmt-interp-roundtrip "$(cat "$TMP/interpfmt.agr")"
fi
check_rc fmt-interp-run 0 "$LANG_BIN" run "$TMP/interpfmt.agr"
if printf 'value 42 {ok}\n' | cmp -s - "$TMP/out"; then pass fmt-interp-output; else fail fmt-interp-output "$(cat "$TMP/out")"; fi
cat > "$TMP/interpopt.agr" <<'AGR'
i32 main() {
    print_str($"v={1 + 2} {true}"); print_nl();
    return 0;
}
AGR
check_rc interp-opt-ir 0 "$LANG_BIN" build --emit=ir -O2 --no-cache "$TMP/interpopt.agr"
if ! grep -q 'str_from' "$TMP/out" && ! grep -q 'call_builtin 26 ' "$TMP/out" && grep -q 'push_str' "$TMP/out"; then
    pass interp-opt-fold
else
    fail interp-opt-fold "$(grep -E 'str_from|call_builtin|push_str' "$TMP/out" | head -8)"
fi
check_rc interp-opt-run 0 "$LANG_BIN" run "$TMP/interpopt.agr"
if printf 'v=3 true\n' | cmp -s - "$TMP/out"; then pass interp-opt-output; else fail interp-opt-output "$(cat "$TMP/out")"; fi
cat > "$TMP/fmtspecfmt.agr" <<'AGR'
i32 main(){i32 n=40;str s=$"v={n + 2:04d} {true:>5}";print_str(s);print_nl();return 0;}
AGR
check_rc fmt-format-spec 0 "$LANG_BIN" fmt "$TMP/fmtspecfmt.agr"
cp "$TMP/fmtspecfmt.agr" "$TMP/fmtspecfmt1.agr"
check_rc fmt-format-spec-idempotent 0 "$LANG_BIN" fmt "$TMP/fmtspecfmt.agr"
if cmp -s "$TMP/fmtspecfmt.agr" "$TMP/fmtspecfmt1.agr" && \
   grep -F -q '$"v={n + 2:04d} {true:>5}"' "$TMP/fmtspecfmt.agr" && \
   "$LANG_BIN" fmt --check "$TMP/fmtspecfmt.agr" >/dev/null 2>&1; then
    pass fmt-format-spec-roundtrip
else
    fail fmt-format-spec-roundtrip "$(cat "$TMP/fmtspecfmt.agr")"
fi
check_rc fmt-format-spec-run 0 "$LANG_BIN" run "$TMP/fmtspecfmt.agr"
if printf 'v=0042  true\n' | cmp -s - "$TMP/out"; then pass fmt-format-spec-output; else fail fmt-format-spec-output "$(cat "$TMP/out")"; fi
cat > "$TMP/fmtspecopt.agr" <<'AGR'
i32 main() {
    print_str($"v={1 + 2:04d} {true:>5}"); print_nl();
    return 0;
}
AGR
check_rc fmtspec-opt-ir 0 "$LANG_BIN" build --emit=ir -O2 --no-cache "$TMP/fmtspecopt.agr"
if ! grep -q 'str_from' "$TMP/out" && ! grep -q 'call_builtin 26 ' "$TMP/out" && grep -q 'push_str' "$TMP/out"; then
    pass fmtspec-opt-fold
else
    fail fmtspec-opt-fold "$(grep -E 'str_from|call_builtin|push_str' "$TMP/out" | head -8)"
fi
check_rc fmtspec-opt-run 0 "$LANG_BIN" run "$TMP/fmtspecopt.agr"
if printf 'v=0003  true\n' | cmp -s - "$TMP/out"; then pass fmtspec-opt-output; else fail fmtspec-opt-output "$(cat "$TMP/out")"; fi
# Reference storage: formatting/idempotence, lint, and VM/native/ref parity.
cat > "$TMP/refstoragefmt.agr" <<'AGR'
struct RefBox { &i32[2] arr; &mut i32 r; }
enum RefEnum { A(&i32), B }
enum MutRefEnum { A(&mut i32), B }
struct Box[T] { T v; }
i32 read_box(&mut Box[&i32] b) { return *b.v; }
i32 main() {
    i32 x = 1;
    i32 y = 2;
    RefBox rb = RefBox { arr: [&x, &x], r: &mut y };
    *rb.r = 3;
    print_i32(*rb.arr[1]); print_nl();
    Box[&i32] b = Box[&i32] { v: &x };
    print_i32(read_box(&mut b)); print_nl();
    RefEnum e = RefEnum::A(&x);
    match (e) {
        RefEnum::A(v) => { print_i32(*v); print_nl(); }
        RefEnum::B => { return 1; }
    }
    return 0;
}
AGR
check_rc fmt-refstorage 0 "$LANG_BIN" fmt "$TMP/refstoragefmt.agr"
cp "$TMP/refstoragefmt.agr" "$TMP/refstoragefmt1.agr"
check_rc fmt-refstorage-idempotent 0 "$LANG_BIN" fmt "$TMP/refstoragefmt.agr"
if cmp -s "$TMP/refstoragefmt.agr" "$TMP/refstoragefmt1.agr" && \
   grep -q '&i32\[2\] arr;' "$TMP/refstoragefmt.agr" && \
   grep -q '&mut i32 r;' "$TMP/refstoragefmt.agr" && \
   grep -q 'A(&mut i32),' "$TMP/refstoragefmt.agr" && \
   grep -q 'RefBox rb = RefBox {' "$TMP/refstoragefmt.agr" && \
   grep -q 'Box\[&i32\] b = Box\[&i32\] {' "$TMP/refstoragefmt.agr" && \
   "$LANG_BIN" fmt --check "$TMP/refstoragefmt.agr" >/dev/null 2>&1; then
    pass fmt-refstorage-roundtrip
else
    fail fmt-refstorage-roundtrip "$(cat "$TMP/refstoragefmt.agr")"
fi
check_rc lint-refstorage 0 "$LANG_BIN" lint "$TMP/refstoragefmt.agr"
check_rc run-refstorage 0 "$LANG_BIN" run "$TMP/refstoragefmt.agr"
if printf '1\n1\n1\n' | cmp -s - "$TMP/out"; then pass refstorage-vm-output; else fail refstorage-vm-output "$(cat "$TMP/out")"; fi
check_rc build-refstorage 0 "$LANG_BIN" build -O2 --no-cache "$TMP/refstoragefmt.agr" -o "$TMP/refstoragefmt.bin"
"$TMP/refstoragefmt.bin" > "$TMP/refstoragefmt.native.out" 2>"$TMP/refstoragefmt.native.err" || true
if printf '1\n1\n1\n' | cmp -s - "$TMP/refstoragefmt.native.out"; then pass refstorage-native-output; else fail refstorage-native-output "$(cat "$TMP/refstoragefmt.native.out") $(cat "$TMP/refstoragefmt.native.err")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/refstoragefmt.agr" > "$TMP/refstoragefmt.ref.out" 2>/dev/null && printf '1\n1\n1\n' | cmp -s - "$TMP/refstoragefmt.ref.out"; then pass refstorage-ref-parity; else fail refstorage-ref-parity "$(cat "$TMP/refstoragefmt.ref.out" 2>/dev/null)"; fi
for f in $(find stdlib examples -name '*.agr' | LC_ALL=C sort); do
    if ! "$LANG_BIN" fmt --check "$f" >/dev/null 2>&1; then fail fmt-corpus-clean "$f"; fi
done
pass fmt-corpus-clean

# ---------------- fmt configuration ----------------
FMT_LONG='i32 main(){i32 very_long_name=111111+222222+333333+444444+555555+666666;return very_long_name;}\n'
mkdir -p "$TMP/fmtcfg/nested/deep"
cat > "$TMP/fmtcfg/lang.fmt.toml" <<'EOF'
# project formatter configuration
schema = 1
line_width = 40
EOF
printf "$FMT_LONG" > "$TMP/fmtcfg/input.agr"
cp "$TMP/fmtcfg/input.agr" "$TMP/fmtcfg/nested/deep/a.agr"
check_rc fmt-config-discovered 0 "$LANG_BIN" fmt "$TMP/fmtcfg/nested/deep/a.agr"
if [ "$(awk '{if(length>m)m=length}END{print m}' "$TMP/fmtcfg/nested/deep/a.agr")" -le 44 ] && \
   grep -q 'very_long_name = 111111 + 222222' "$TMP/fmtcfg/nested/deep/a.agr"; then
    pass fmt-config-discovered-width
else
    fail fmt-config-discovered-width "$(cat "$TMP/fmtcfg/nested/deep/a.agr")"
fi
cp "$TMP/fmtcfg/nested/deep/a.agr" "$TMP/fmtcfg/a1.agr"
check_rc fmt-config-idempotent 0 "$LANG_BIN" fmt "$TMP/fmtcfg/nested/deep/a.agr"
if cmp -s "$TMP/fmtcfg/nested/deep/a.agr" "$TMP/fmtcfg/a1.agr" && \
   "$LANG_BIN" fmt --check "$TMP/fmtcfg/nested/deep/a.agr" >/dev/null 2>&1; then
    pass fmt-config-idempotent-same
else
    fail fmt-config-idempotent-same
fi
check_rc fmt-config-json 0 "$LANG_BIN" fmt --check --json "$TMP/fmtcfg/nested/deep/a.agr"
"$PYTHON" - "$TMP/out" <<'PY' && pass fmt-config-json-schema || fail fmt-config-json-schema "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["ok"] is True
assert d["files"][0]["line_width"] == 40
PY
cp "$TMP/fmtcfg/input.agr" "$TMP/fmtcfg/input.bak"
check_rc fmt-config-check-dirty 1 "$LANG_BIN" fmt --check "$TMP/fmtcfg/input.agr"
if cmp -s "$TMP/fmtcfg/input.agr" "$TMP/fmtcfg/input.bak" && \
   grep -q '^--- ' "$TMP/out" && grep -q '^+++ ' "$TMP/out"; then
    pass fmt-config-check-no-write
else
    fail fmt-config-check-no-write
fi
check_rc fmt-config-check-dirty-json 1 "$LANG_BIN" fmt --check --json "$TMP/fmtcfg/input.agr"
"$PYTHON" - "$TMP/out" <<'PY' && pass fmt-config-check-dirty-json-schema || fail fmt-config-check-dirty-json-schema "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["changed"] is True and d["ok"] is True
assert d["files"][0]["line_width"] == 40 and d["files"][0]["changed"] is True
PY

# Precedence: config < LANG_FMT_LINE_WIDTH < --line-width; explicit --config.
printf "$FMT_LONG" > "$TMP/fmtcfg/cli.agr"
check_rc fmt-config-cli-override 0 "$LANG_BIN" fmt --line-width=200 "$TMP/fmtcfg/cli.agr"
if [ "$(awk '{if(length>m)m=length}END{print m}' "$TMP/fmtcfg/cli.agr")" -gt 60 ] && \
   grep -q '555555 + 666666;' "$TMP/fmtcfg/cli.agr"; then
    pass fmt-config-cli-override-width
else
    fail fmt-config-cli-override-width "$(cat "$TMP/fmtcfg/cli.agr")"
fi
printf "$FMT_LONG" > "$TMP/fmtcfg/env.agr"
check_rc fmt-config-env-override 0 env LANG_FMT_LINE_WIDTH=200 "$LANG_BIN" fmt "$TMP/fmtcfg/env.agr"
if [ "$(awk '{if(length>m)m=length}END{print m}' "$TMP/fmtcfg/env.agr")" -gt 60 ]; then
    pass fmt-config-env-override-width
else
    fail fmt-config-env-override-width "$(cat "$TMP/fmtcfg/env.agr")"
fi
printf "$FMT_LONG" > "$TMP/fmtcfg/envcli.agr"
check_rc fmt-config-cli-beats-env 0 env LANG_FMT_LINE_WIDTH=200 "$LANG_BIN" fmt --line-width=40 "$TMP/fmtcfg/envcli.agr"
if [ "$(awk '{if(length>m)m=length}END{print m}' "$TMP/fmtcfg/envcli.agr")" -le 44 ]; then
    pass fmt-config-cli-beats-env-width
else
    fail fmt-config-cli-beats-env-width "$(cat "$TMP/fmtcfg/envcli.agr")"
fi
mkdir -p "$TMP/fmtcfg_explicit"
printf 'schema = 1\nline_width = 200\n' > "$TMP/fmtcfg_explicit/wide.toml"
printf "$FMT_LONG" > "$TMP/fmtcfg/explicit.agr"
check_rc fmt-config-explicit 0 "$LANG_BIN" fmt --config "$TMP/fmtcfg_explicit/wide.toml" "$TMP/fmtcfg/explicit.agr"
if [ "$(awk '{if(length>m)m=length}END{print m}' "$TMP/fmtcfg/explicit.agr")" -gt 60 ]; then
    pass fmt-config-explicit-width
else
    fail fmt-config-explicit-width "$(cat "$TMP/fmtcfg/explicit.agr")"
fi
printf "$FMT_LONG" > "$TMP/fmtcfg/expliciteq.agr"
check_rc fmt-config-explicit-eq 0 "$LANG_BIN" fmt --config="$TMP/fmtcfg_explicit/wide.toml" "$TMP/fmtcfg/expliciteq.agr"
if [ "$(awk '{if(length>m)m=length}END{print m}' "$TMP/fmtcfg/expliciteq.agr")" -gt 60 ]; then
    pass fmt-config-explicit-eq-width
else
    fail fmt-config-explicit-eq-width "$(cat "$TMP/fmtcfg/expliciteq.agr")"
fi
printf "$FMT_LONG" > "$TMP/fmtcfg/envcfg.agr"
check_rc fmt-config-env-config 0 env LANG_FMT_CONFIG="$TMP/fmtcfg_explicit/wide.toml" "$LANG_BIN" fmt "$TMP/fmtcfg/envcfg.agr"
if [ "$(awk '{if(length>m)m=length}END{print m}' "$TMP/fmtcfg/envcfg.agr")" -gt 60 ]; then
    pass fmt-config-env-config-width
else
    fail fmt-config-env-config-width "$(cat "$TMP/fmtcfg/envcfg.agr")"
fi
check_rc fmt-config-stdin 0 sh -c "cd '$TMP/fmtcfg' && '$LANG_BIN' fmt --stdin --json < '$TMP/fmtcfg/input.agr'"
"$PYTHON" - "$TMP/out" <<'PY' && pass fmt-config-stdin-json || fail fmt-config-stdin-json "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["files"][0]["path"] == "<stdin>"
assert d["files"][0]["line_width"] == 40 and d["changed"] is True
PY

# Invalid/missing config fails clearly with exit 2 and never writes.
mkdir -p "$TMP/fmtbad"
printf 'schema = 2\n' > "$TMP/fmtbad/lang.fmt.toml"
printf 'i32 main(){return 0;}\n' > "$TMP/fmtbad/x.agr"
cp "$TMP/fmtbad/x.agr" "$TMP/fmtbad/x.bak"
check_rc fmt-config-bad-schema 2 "$LANG_BIN" fmt "$TMP/fmtbad/x.agr"
if cmp -s "$TMP/fmtbad/x.agr" "$TMP/fmtbad/x.bak" && \
   grep -q "unsupported schema 2 (expected 1)" "$TMP/err"; then
    pass fmt-config-bad-schema-no-write
else
    fail fmt-config-bad-schema-no-write "$(cat "$TMP/err")"
fi
check_rc fmt-config-no-config 0 "$LANG_BIN" fmt --no-config "$TMP/fmtbad/x.agr"
if grep -q 'i32 main() {' "$TMP/fmtbad/x.agr"; then pass fmt-config-no-config-writes; else fail fmt-config-no-config-writes "$(cat "$TMP/fmtbad/x.agr")"; fi
check_rc fmt-config-conflict 2 "$LANG_BIN" fmt --config "$TMP/fmtcfg_explicit/wide.toml" --no-config "$TMP/fmtbad/x.agr"
check_rc fmt-config-missing-path 2 "$LANG_BIN" fmt --config "$TMP/fmtcfg_explicit/nope.toml" "$TMP/fmtbad/x.agr"
check_rc fmt-config-missing-input 2 "$LANG_BIN" fmt "$TMP/no-such-dir/missing.agr"
ln -s "$TMP/fmtcfg_explicit/wide.toml" "$TMP/fmtbad/symlink.toml"
check_rc fmt-config-symlink 2 "$LANG_BIN" fmt --config "$TMP/fmtbad/symlink.toml" "$TMP/fmtbad/x.agr"
if grep -q "must not be a symlink" "$TMP/err"; then pass fmt-config-symlink-msg; else fail fmt-config-symlink-msg "$(cat "$TMP/err")"; fi
check_rc fmt-config-bad-env-width 2 env LANG_FMT_LINE_WIDTH=abc "$LANG_BIN" fmt --no-config "$TMP/fmtbad/x.agr"
if grep -q "invalid LANG_FMT_LINE_WIDTH" "$TMP/err"; then pass fmt-config-bad-env-width-msg; else fail fmt-config-bad-env-width-msg "$(cat "$TMP/err")"; fi

mkdir -p "$TMP/fmtcfgerr"
printf 'i32 main() { return 0; }\n' > "$TMP/fmtcfgerr/ok.agr"
fmt_bad_config() { # name content expected_message
    name=$1; content=$2; expected=$3
    printf '%s' "$content" > "$TMP/fmtcfgerr/$name.toml"
    set +e
    "$LANG_BIN" fmt --config "$TMP/fmtcfgerr/$name.toml" "$TMP/fmtcfgerr/ok.agr" >"$TMP/out" 2>"$TMP/err"
    brc=$?
    set -e
    if [ "$brc" = "2" ] && grep -q "$expected" "$TMP/err" && \
       ! grep -q '' "$TMP/out"; then
        pass "fmt-config-$name"
    else
        fail "fmt-config-$name" "rc=$brc err=$(cat "$TMP/err") out=$(cat "$TMP/out")"
    fi
}
fmt_bad_config unknown-key 'schema = 1
indent_width = 4
' "unknown key 'indent_width'"
fmt_bad_config unknown-key-suggest 'schema = 1
line_widht = 80
' "did you mean 'line_width'"
fmt_bad_config wrong-type-string 'schema = 1
line_width = "80"
' "got a string"
fmt_bad_config wrong-type-bool 'schema = 1
line_width = true
' "got a boolean"
fmt_bad_config wrong-type-array 'schema = 1
line_width = [80]
' "got an array"
fmt_bad_config missing-schema 'line_width = 80
' "missing required key 'schema'"
fmt_bad_config duplicate-key 'schema = 1
line_width = 80
line_width = 90
' "duplicate key 'line_width'"
fmt_bad_config missing-value 'schema = 1
line_width =
' "missing value for key 'line_width'"
fmt_bad_config malformed-line 'schema = 1
not a pair
' "expected key = value"
fmt_bad_config table 'schema = 1
[fmt]
' "tables are not supported"
fmt_bad_config width-zero 'schema = 1
line_width = 0
' "out of range"
fmt_bad_config width-overflow 'schema = 1
line_width = 999999999999999999999
' "out of range"
fmt_bad_config schema-overflow 'schema = 999999999999999999999
' "out of range"

# Config preflight is all-or-nothing across multiple files.
mkdir -p "$TMP/fmtmulti/good" "$TMP/fmtmulti/bad"
printf "$FMT_LONG" > "$TMP/fmtmulti/good/a.agr"
cp "$TMP/fmtmulti/good/a.agr" "$TMP/fmtmulti/good/a.bak"
printf 'schema = 1\n' > "$TMP/fmtmulti/good/lang.fmt.toml"
printf 'schema = 2\n' > "$TMP/fmtmulti/bad/lang.fmt.toml"
printf 'i32 main(){return 0;}\n' > "$TMP/fmtmulti/bad/b.agr"
cp "$TMP/fmtmulti/bad/b.agr" "$TMP/fmtmulti/bad/b.bak"
check_rc fmt-config-preflight 2 "$LANG_BIN" fmt "$TMP/fmtmulti/good/a.agr" "$TMP/fmtmulti/bad/b.agr"
if cmp -s "$TMP/fmtmulti/good/a.agr" "$TMP/fmtmulti/good/a.bak" && \
   cmp -s "$TMP/fmtmulti/bad/b.agr" "$TMP/fmtmulti/bad/b.bak"; then
    pass fmt-config-preflight-no-write
else
    fail fmt-config-preflight-no-write
fi

# Oversized config is rejected within a bounded read.
"$PYTHON" -c "open('$TMP/fmtcfgerr/huge.toml','w').write('schema = 1\\n' + '#'*70000 + '\\n')"
check_rc fmt-config-huge 2 "$LANG_BIN" fmt --config "$TMP/fmtcfgerr/huge.toml" "$TMP/fmtcfgerr/ok.agr"
if grep -q "exceeds" "$TMP/err"; then pass fmt-config-huge-msg; else fail fmt-config-huge-msg "$(cat "$TMP/err")"; fi

# ---------------- module constants: imports, parity, fmt ----------------
mkdir -p "$TMP/constmod"
cat > "$TMP/constmod/consts.agr" <<'AGR'
pub const MOD_VALUE: i32 = 5;
pub const MOD_TEXT: str = "mod";
pub bool mod_ok() {
    return MOD_VALUE == 5;
}
AGR
cat > "$TMP/constmod/main.agr" <<'AGR'
import consts;
const LOCAL: i32 = MOD_VALUE + 1;
i32 main() {
    const BUMP: i32 = MOD_VALUE + 2;
    print_i32(LOCAL); print_nl();
    print_i32(BUMP); print_nl();
    {
        const BUMP: i32 = MOD_VALUE + 10;
        print_i32(BUMP); print_nl();
    }
    print_i32(BUMP); print_nl();
    print_str(MOD_TEXT); print_nl();
    print_bool(mod_ok()); print_nl();
    return 0;
}
AGR
check_rc const-module-check 0 "$LANG_BIN" check "$TMP/constmod/main.agr"
check_rc const-module-run 0 "$LANG_BIN" run "$TMP/constmod/main.agr"
if printf '6\n7\n15\n7\nmod\ntrue\n' | cmp -s - "$TMP/out"; then pass const-module-output; else fail const-module-output "$(cat "$TMP/out")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/constmod/main.agr" > "$TMP/const_ref.out" 2>/dev/null && \
   printf '6\n7\n15\n7\nmod\ntrue\n' | cmp -s - "$TMP/const_ref.out"; then pass const-module-ref-parity; else fail const-module-ref-parity "$(cat "$TMP/const_ref.out" 2>/dev/null)"; fi
cat > "$TMP/constmod/dup.agr" <<'AGR'
import consts;
const MOD_VALUE: i32 = 6;
i32 main() { return 0; }
AGR
check_rc const-module-duplicate 1 "$LANG_BIN" check "$TMP/constmod/dup.agr"
if grep -q "error\[E0302\]" "$TMP/err"; then pass const-module-duplicate-code; else fail const-module-duplicate-code "$(cat "$TMP/err")"; fi
cat > "$TMP/constmod/forward.agr" <<'AGR'
const A: i32 = B + 1;
const B: i32 = C * 2;
const C: i32 = 21;
const BIG: u64 = (1 as u64) << 63;
i32 main() {
    print_i32(A); print_nl();
    print_u64(BIG); print_nl();
    return 0;
}
AGR
check_rc const-forward-run 0 "$LANG_BIN" run "$TMP/constmod/forward.agr"
if printf '43\n9223372036854775808\n' | cmp -s - "$TMP/out"; then pass const-forward-output; else fail const-forward-output "$(cat "$TMP/out")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/constmod/forward.agr" > "$TMP/const_fwd_ref.out" 2>/dev/null && \
   printf '43\n9223372036854775808\n' | cmp -s - "$TMP/const_fwd_ref.out"; then pass const-forward-ref-parity; else fail const-forward-ref-parity "$(cat "$TMP/const_fwd_ref.out" 2>/dev/null)"; fi
cat > "$TMP/constfmt.agr" <<'AGR'
const  MAX:i32=1+2;
i32 main(){const  STEP:i32=MAX+1;return STEP;}
AGR
check_rc fmt-const 0 "$LANG_BIN" fmt "$TMP/constfmt.agr"
if grep -q 'const MAX: i32 = 1 + 2;' "$TMP/constfmt.agr" && grep -q 'const STEP: i32 = MAX + 1;' "$TMP/constfmt.agr" && "$LANG_BIN" fmt --check "$TMP/constfmt.agr" >/dev/null 2>&1; then pass fmt-const-roundtrip; else fail fmt-const-roundtrip "$(cat "$TMP/constfmt.agr")"; fi
check_rc lint-block-const 0 "$LANG_BIN" lint tests/conformance/m5/block_constants_scope.agr

# ---------------- module globals/prototypes: imports, parity, fmt, lint ------
mkdir -p "$TMP/globmod"
cat > "$TMP/globmod/mod.agr" <<'AGR'
pub global MOD_COUNTER: i32 = 5;
pub i32 mod_bump(i32 x);
pub i32 mod_bump(i32 x) {
    MOD_COUNTER = MOD_COUNTER + x;
    return MOD_COUNTER;
}
pub i32 mod_read_entry() {
    return entry_flag;
}
AGR
cat > "$TMP/globmod/main.agr" <<'AGR'
import mod;
pub global entry_flag: i32 = 9;
i32 main() {
    print_i32(MOD_COUNTER); print_nl();
    print_i32(mod_bump(4)); print_nl();
    print_i32(mod_read_entry()); print_nl();
    return 0;
}
AGR
check_rc glob-module-check 0 "$LANG_BIN" check "$TMP/globmod/main.agr"
check_rc glob-module-run 0 "$LANG_BIN" run "$TMP/globmod/main.agr"
if printf '5\n9\n9\n' | cmp -s - "$TMP/out"; then pass glob-module-output; else fail glob-module-output "$(cat "$TMP/out")"; fi
check_rc glob-module-native 0 "$LANG_BIN" build -O2 --no-cache "$TMP/globmod/main.agr" -o "$TMP/globmod/main.bin"
"$TMP/globmod/main.bin" > "$TMP/globmod/native.out" 2>"$TMP/globmod/native.err" || true
if printf '5\n9\n9\n' | cmp -s - "$TMP/globmod/native.out"; then pass glob-module-native-output; else fail glob-module-native-output "$(cat "$TMP/globmod/native.out") $(cat "$TMP/globmod/native.err")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/globmod/main.agr" > "$TMP/globmod/ref.out" 2>/dev/null &&    printf '5\n9\n9\n' | cmp -s - "$TMP/globmod/ref.out"; then pass glob-module-ref-parity; else fail glob-module-ref-parity "$(cat "$TMP/globmod/ref.out" 2>/dev/null)"; fi
cat > "$TMP/globmod/dup.agr" <<'AGR'
import mod;
global MOD_COUNTER: i32 = 6;
i32 main() { return 0; }
AGR
check_rc glob-module-duplicate 1 "$LANG_BIN" check "$TMP/globmod/dup.agr"
if grep -q "error\[E0302\]" "$TMP/err"; then pass glob-module-duplicate-code; else fail glob-module-duplicate-code "$(cat "$TMP/err")"; fi
cat > "$TMP/globfmt.agr" <<'AGR'
global  counter:i32=1+2;
i32  add(i32 a,i32 b);
global flag:bool=true;
i32  add(i32 a,i32 b){counter+=a;flag=!flag;return counter;}
i32 main(){print_i32(add(1,2));print_nl();return 0;}
AGR
check_rc fmt-globals 0 "$LANG_BIN" fmt "$TMP/globfmt.agr"
cp "$TMP/globfmt.agr" "$TMP/globfmt1.agr"
check_rc fmt-globals-idempotent 0 "$LANG_BIN" fmt "$TMP/globfmt.agr"
if cmp -s "$TMP/globfmt.agr" "$TMP/globfmt1.agr" &&    grep -q 'global counter: i32 = 1 + 2;' "$TMP/globfmt.agr" &&    grep -q 'i32 add(i32 a, i32 b);' "$TMP/globfmt.agr" &&    grep -q 'global flag: bool = true;' "$TMP/globfmt.agr" &&    "$LANG_BIN" fmt --check "$TMP/globfmt.agr" >/dev/null 2>&1; then
    pass fmt-globals-roundtrip
else
    fail fmt-globals-roundtrip "$(cat "$TMP/globfmt.agr")"
fi
check_rc lint-globals 0 "$LANG_BIN" lint "$TMP/globfmt.agr"

# ---------------- extended globals: runtime init, borrows, generic/contract prototypes
mkdir -p "$TMP/extglob"
cat > "$TMP/extglob/mod.agr" <<'AGR'
pub global MOD_BASE: i32 = 5;
pub global MOD_TEXT: str = str_concat("mod", "-ok");
pub T keep[T](T x) requires true;;
pub U keep[U](U value) requires true; { return value; }
pub i32 mod_value() { return keep[i32](MOD_BASE + 1); }
AGR
cat > "$TMP/extglob/main.agr" <<'AGR'
import mod;
global ENTRY_VALUE: i32 = MOD_BASE + 2;
struct Box { i32 x; }
global BOX: Box = Box { x: 7 };
global BOX_REF: &mut Box = &mut BOX;
i32 bump(&mut i32 p) { *p = *p + 1; return *p; }
i32 read_entry() { return ENTRY_VALUE; }
i32 main() {
    print_i32(read_entry()); print_nl();
    print_str(MOD_TEXT); print_nl();
    print_i32(mod_value()); print_nl();
    BOX_REF.x = BOX_REF.x + 3;
    print_i32(BOX_REF.x); print_nl();
    return 0;
}
AGR
check_rc extglob-check 0 "$LANG_BIN" check "$TMP/extglob/main.agr"
check_rc extglob-run 0 "$LANG_BIN" run "$TMP/extglob/main.agr"
if printf '7\nmod-ok\n6\n10\n' | cmp -s - "$TMP/out"; then pass extglob-output; else fail extglob-output "$(cat "$TMP/out")"; fi
check_rc extglob-native 0 "$LANG_BIN" build -O2 --no-cache "$TMP/extglob/main.agr" -o "$TMP/extglob/main.bin"
"$TMP/extglob/main.bin" > "$TMP/extglob/native.out" 2>"$TMP/extglob/native.err" || true
if printf '7\nmod-ok\n6\n10\n' | cmp -s - "$TMP/extglob/native.out"; then pass extglob-native-output; else fail extglob-native-output "$(cat "$TMP/extglob/native.out") $(cat "$TMP/extglob/native.err")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/extglob/main.agr" > "$TMP/extglob/ref.out" 2>/dev/null &&    printf '7\nmod-ok\n6\n10\n' | cmp -s - "$TMP/extglob/ref.out"; then pass extglob-ref-parity; else fail extglob-ref-parity "$(cat "$TMP/extglob/ref.out" 2>/dev/null)"; fi
cat > "$TMP/extglobfmt.agr" <<'AGR'
global  label:str="hi";
struct  P{i32 x;}
global  p:P=P{x:1};
global  rp:&mut P=&mut p;
T  keep[T](T x) requires true;;
T  keep[T](T v) requires true;{return v;}
i32 main(){print_i32(keep[i32](rp.x));print_nl();return 0;}
AGR
check_rc fmt-extglobals 0 "$LANG_BIN" fmt "$TMP/extglobfmt.agr"
cp "$TMP/extglobfmt.agr" "$TMP/extglobfmt1.agr"
check_rc fmt-extglobals-idempotent 0 "$LANG_BIN" fmt "$TMP/extglobfmt.agr"
if cmp -s "$TMP/extglobfmt.agr" "$TMP/extglobfmt1.agr" &&    grep -q 'global label: str = "hi";' "$TMP/extglobfmt.agr" &&    grep -q 'global rp: &mut P = &mut p;' "$TMP/extglobfmt.agr" &&    grep -q 'T keep\[T\](T x) requires true;;' "$TMP/extglobfmt.agr" &&    "$LANG_BIN" fmt --check "$TMP/extglobfmt.agr" >/dev/null 2>&1; then
    pass fmt-extglobals-roundtrip
else
    fail fmt-extglobals-roundtrip "$(cat "$TMP/extglobfmt.agr")"
fi
check_rc lint-extglobals 0 "$LANG_BIN" lint "$TMP/extglobfmt.agr"

printf 'i32 main(){i32 n=0;outer:loop{n=n+1;if(n==2){continue outer;}if(n==3){break outer;}}do{n=n+1;}while(n<4);{n=n+1;}while(false){break;}print_i32(n);print_nl();return 0;}\n' > "$TMP/loopfmt.agr"
check_rc fmt-loop 0 "$LANG_BIN" fmt "$TMP/loopfmt.agr"
cp "$TMP/loopfmt.agr" "$TMP/loopfmt1.agr"
check_rc fmt-loop-idempotent 0 "$LANG_BIN" fmt "$TMP/loopfmt.agr"
if cmp -s "$TMP/loopfmt.agr" "$TMP/loopfmt1.agr" && \
   grep -q 'outer: loop {' "$TMP/loopfmt.agr" && \
   grep -q 'continue outer;' "$TMP/loopfmt.agr" && \
   grep -q 'break outer;' "$TMP/loopfmt.agr" && \
   grep -q '} while (n < 4);' "$TMP/loopfmt.agr" && \
   grep -q '^    }$' "$TMP/loopfmt.agr" && \
   grep -q '^    while (false) {$' "$TMP/loopfmt.agr"; then
    pass fmt-loop-roundtrip
else
    fail fmt-loop-roundtrip "$(cat "$TMP/loopfmt.agr")"
fi
check_rc fmt-loop-clean 0 "$LANG_BIN" fmt --check "$TMP/loopfmt.agr"

# defer statements and for loop contracts: formatting round-trip and lint.
cat > "$TMP/deferforfmt.agr" <<'AGR'
i32 main(){
i32 s=0;
for(i32 i=0;i<3;i+=1) invariant i<=3; decreases 3-i; {
defer {s=s+i;}
defer print_i32(s);
}
return s;
}
AGR
check_rc fmt-defer-for 0 "$LANG_BIN" fmt "$TMP/deferforfmt.agr"
cp "$TMP/deferforfmt.agr" "$TMP/deferforfmt1.agr"
check_rc fmt-defer-for-idempotent 0 "$LANG_BIN" fmt "$TMP/deferforfmt.agr"
if cmp -s "$TMP/deferforfmt.agr" "$TMP/deferforfmt1.agr" && \
   grep -q 'for (i32 i = 0; i < 3; i += 1) invariant i <= 3;' "$TMP/deferforfmt.agr" && \
   grep -q 'decreases 3 - i;' "$TMP/deferforfmt.agr" && \
   grep -q 'defer {' "$TMP/deferforfmt.agr" && \
   grep -q 'defer print_i32(s);' "$TMP/deferforfmt.agr" && \
   "$LANG_BIN" fmt --check "$TMP/deferforfmt.agr" >/dev/null 2>&1; then
    pass fmt-defer-for-roundtrip
else
    fail fmt-defer-for-roundtrip "$(cat "$TMP/deferforfmt.agr")"
fi
check_rc lint-defer-for 0 "$LANG_BIN" lint tests/conformance/semantics/defer_control_flow.agr
check_rc lint-for-contracts 0 "$LANG_BIN" lint tests/conformance/contracts/for_invariant_pass.agr


# goto statements and general statement labels: formatting round-trip and lint.
cat > "$TMP/gotofmt.agr" <<'AGR'
i32 main(){i32 n=0;goto skip;n=99;skip:n=n+1;again:n=n+1;if(n<3){goto again;}print_i32(n);print_nl();return 0;}
AGR
check_rc fmt-goto 0 "$LANG_BIN" fmt "$TMP/gotofmt.agr"
cp "$TMP/gotofmt.agr" "$TMP/gotofmt1.agr"
check_rc fmt-goto-idempotent 0 "$LANG_BIN" fmt "$TMP/gotofmt.agr"
if cmp -s "$TMP/gotofmt.agr" "$TMP/gotofmt1.agr" && \
   grep -q 'goto skip;' "$TMP/gotofmt.agr" && \
   grep -q 'skip: n = n + 1;' "$TMP/gotofmt.agr" && \
   grep -q 'again: n = n + 1;' "$TMP/gotofmt.agr" && \
   grep -q 'goto again;' "$TMP/gotofmt.agr" && \
   "$LANG_BIN" fmt --check "$TMP/gotofmt.agr" >/dev/null 2>&1; then
    pass fmt-goto-roundtrip
else
    fail fmt-goto-roundtrip "$(cat "$TMP/gotofmt.agr")"
fi
cat > "$TMP/gotolint.agr" <<'AGR'
i32 main() {
    i32 n = 0;
again:
    n = n + 1;
    if (n < 3) { goto again; }
    print_i32(n);
    print_nl();
    return 0;
}
AGR
check_rc lint-goto 0 "$LANG_BIN" lint "$TMP/gotolint.agr"

# match extensions: wildcard/bool/int patterns, guards, match expression round-trip
cat > "$TMP/matchfmt.agr" <<'AGR'
enum E{A,B(i32)}
i32 f(i32 n){return match(n){-1=>1,0 if n==0=>2,_=>3};}
i32 g(E e){match(e){E::A=>{return 0;}E::B(v) if v>0=>{return v;}_=>{return -1;}}return 0;}
i32 main(){print_i32(f(0)+g(E::B(2)));print_nl();return 0;}
AGR
check_rc fmt-match 0 "$LANG_BIN" fmt "$TMP/matchfmt.agr"
cp "$TMP/matchfmt.agr" "$TMP/matchfmt1.agr"
check_rc fmt-match-idempotent 0 "$LANG_BIN" fmt "$TMP/matchfmt.agr"
if cmp -s "$TMP/matchfmt.agr" "$TMP/matchfmt1.agr" && \
   grep -q 'match (n) {' "$TMP/matchfmt.agr" && \
   grep -q -- '-1 => 1,' "$TMP/matchfmt.agr" && \
   grep -q '0 if n == 0 => 2,' "$TMP/matchfmt.agr" && \
   grep -q 'E::B(v) if v > 0 => {' "$TMP/matchfmt.agr" && \
   "$LANG_BIN" fmt --check "$TMP/matchfmt.agr" >/dev/null 2>&1; then
    pass fmt-match-roundtrip
else
    fail fmt-match-roundtrip "$(cat "$TMP/matchfmt.agr")"
fi
check_rc fmt-match-run 0 "$LANG_BIN" run "$TMP/matchfmt.agr"
if printf '4\n' | cmp -s - "$TMP/out"; then pass fmt-match-output; else fail fmt-match-output "$(cat "$TMP/out")"; fi

# ---------------- lint ----------------
for spec in "w0101_unused W0101" "w0102_unreachable W0102" "w0103_ignored_result W0103" "w0104_redundant_cast W0104" "w0105_shadow W0105" "w0106_empty_block W0106" "w0199_bad_suppression W0199" "w0200_deprecated W0200"; do
    set -- $spec
    f="tests/conformance/lint/$1.agr"; code=$2
    set +e
    "$LANG_BIN" lint "$f" --json >"$TMP/lint.json" 2>"$TMP/lint.err"
    rc=$?
    set -e
    if [ "$rc" = "1" ] && "$PYTHON" - "$TMP/lint.json" "$code" <<'PY'
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["ok"] is False and d["count"]>=1
assert any(x["code"]==sys.argv[2] for x in d["diagnostics"]), d
PY
    then pass "lint-$code"; else fail "lint-$code" "rc=$rc $(cat "$TMP/lint.err")"; fi
done
cat > "$TMP/suppressed.agr" <<'AGR'
i32 main() {
    // lint: allow(W0101): intentional unused sentinel for test
    i32 unused = 1;
    return 0;
}
AGR
check_rc lint-suppressed 0 "$LANG_BIN" lint "$TMP/suppressed.agr"
cat > "$TMP/badsupp.agr" <<'AGR'
i32 main() {
    // lint: allow(W0101)
    i32 unused = 1;
    return 0;
}
AGR
check_rc lint-bad-suppression 1 "$LANG_BIN" lint "$TMP/badsupp.agr"
if grep -q "W0199" "$TMP/err"; then pass lint-bad-suppression-code; else fail lint-bad-suppression-code; fi
check_rc lint-allow 0 "$LANG_BIN" lint tests/conformance/lint/w0101_unused.agr --allow W0101
check_rc lint-deny 1 "$LANG_BIN" lint tests/conformance/lint/w0101_unused.agr --deny W0101
if grep -q "error\[W0101\]" "$TMP/err"; then pass lint-deny-severity; else fail lint-deny-severity "$(cat "$TMP/err")"; fi
check_rc lint-unknown-rule 2 "$LANG_BIN" lint tests/conformance/lint/w0101_unused.agr --allow W9999
cp tests/conformance/lint/w0104_redundant_cast.agr "$TMP/fix104.agr"
check_rc lint-fix104 0 "$LANG_BIN" lint "$TMP/fix104.agr" --fix
if "$LANG_BIN" lint "$TMP/fix104.agr" >/dev/null 2>&1 && "$LANG_BIN" run "$TMP/fix104.agr" >/dev/null 2>&1; then pass lint-fix104-compiles; else fail lint-fix104-compiles; fi
cp tests/conformance/lint/w0102_unreachable.agr "$TMP/fix102.agr"
check_rc lint-fix102 0 "$LANG_BIN" lint "$TMP/fix102.agr" --fix
if "$LANG_BIN" lint "$TMP/fix102.agr" >/dev/null 2>&1 && "$LANG_BIN" check "$TMP/fix102.agr" >/dev/null 2>&1; then pass lint-fix102-compiles; else fail lint-fix102-compiles; fi
if scripts/check-lint.sh "$LANG_BIN" >"$TMP/lint-corpus.log" 2>&1; then
    pass lint-corpus-clean
else
    fail lint-corpus-clean "$(cat "$TMP/lint-corpus.log")"
fi

# ---------------- recursive aggregates: fmt/lint/tool round-trip --------
cat > "$TMP/recfmt.agr" <<'AGR'
struct Node{i32 v;Option[Node] next;}
enum List{Nil,Cons(i32,List)}
i32 sum(Node n){i32 here=n.v;match(n.next){Option::None=>{return here;}Option::Some(c)=>{return here+sum(c);}}}
i32 main(){Node n=Node{v:3,next:Option[Node]::None};print_i32(sum(n));print_nl();return 0;}
AGR
check_rc fmt-recursive 0 "$LANG_BIN" fmt "$TMP/recfmt.agr"
cp "$TMP/recfmt.agr" "$TMP/recfmt1.agr"
check_rc fmt-recursive-idempotent 0 "$LANG_BIN" fmt "$TMP/recfmt.agr"
if cmp -s "$TMP/recfmt.agr" "$TMP/recfmt1.agr" && \
   grep -q 'Option\[Node\] next;' "$TMP/recfmt.agr" && \
   "$LANG_BIN" fmt --check "$TMP/recfmt.agr" >/dev/null 2>&1; then
    pass fmt-recursive-roundtrip
else
    fail fmt-recursive-roundtrip "$(cat "$TMP/recfmt.agr")"
fi
check_rc lint-recursive 0 "$LANG_BIN" lint "$TMP/recfmt.agr"
check_rc run-recursive 0 "$LANG_BIN" run "$TMP/recfmt.agr"
if printf '3\n' | cmp -s - "$TMP/out"; then pass recursive-run-output; else fail recursive-run-output "$(cat "$TMP/out")"; fi
# ---------------- slices/raw pointers formatter, audit, lint ----------------
cat > "$TMP/slices_ptrs.agr" <<'AGR'
// test: slices/pointers formatter round-trip
i32 main() {
    i32[3] a = [1, 2, 3];
    i32 total = 0;
    {
        &[i32] s = &a[0..2];
        total = s[0] + s[1];
    }
    unchecked "invariant: p points into a" {
        *mut i32 p = &mut a as *mut i32;
        p = p + 1;
        *p = total;
    }
    if (a[1] != 3) {
        return 1;
    }
    return 0;
}
AGR
check_rc slice-fmt 0 "$LANG_BIN" fmt "$TMP/slices_ptrs.agr"
if "$LANG_BIN" fmt --check "$TMP/slices_ptrs.agr" >/dev/null 2>&1 && \
   grep -q '&\[i32\] s = &a\[0\.\.2\];' "$TMP/slices_ptrs.agr" && \
   grep -q '\*mut i32 p = &mut a as \*mut i32;' "$TMP/slices_ptrs.agr"; then
    pass slice-fmt-roundtrip
else
    fail slice-fmt-roundtrip "$(cat "$TMP/slices_ptrs.agr")"
fi
check_rc slice-fmt-run 0 "$LANG_BIN" run "$TMP/slices_ptrs.agr"
check_rc slice-audit-json 0 "$LANG_BIN" audit "$TMP/slices_ptrs.agr" --json
"$PYTHON" - "$TMP/out" <<'PY' && pass slice-audit-json-report || fail slice-audit-json-report "$(cat "$TMP/out")"
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["count"]==1 and d["annotated"]==1
assert d["waived"]==0 and d["invalid"]==0 and d["ok"] is True
assert d["sites"][0]["kind"]=="annotation"
PY
check_rc slice-lint 0 "$LANG_BIN" lint "$TMP/slices_ptrs.agr"
check_rc slice-ir 0 "$LANG_BIN" build --emit=ir --no-cache "$TMP/slices_ptrs.agr"
if grep -q 'make_slice' "$TMP/out" && grep -q 'ptr_add' "$TMP/out" && \
   grep -q 'slice_range' "$TMP/out" && grep -q 'ptr_null\|deref_store' "$TMP/out"; then
    pass slice-ir-opcodes
else
    fail slice-ir-opcodes "$(grep -E 'make_slice|slice_|ptr_|deref' "$TMP/out" | head -20)"
fi

# ---------------- concurrency extension: fmt/lint/IR/run --------
cat > "$TMP/concfmt.agr" <<'AGR'
struct Msg{i64 a;i64 b;}
void bump(&mut i64 x){*x=*x+1;}
void sendv(chan[i64] c){chan_send(c,42);}
i32 main(){chan[Msg] cm=chan_create[Msg](1);chan_send(cm,Msg{a:1,b:2});Msg m=Msg{a:0,b:0};chan_recv(cm,&mut m);atomic[i64] a=atomic_create[i64](5);atomic_add_ord(a,2,"acq_rel");i64 x=0;scope{Thread _t=spawn bump(&mut x);}chan[i64] c=chan_create[i64](1);Thread t=async sendv(c);chan[i64] c2=chan_create[i64](1);chan_send(c2,3);i64 v=0;select{chan_recv(c2,&mut v)=>{v=v+1;}default=>{v=0;}}await(t);i64 tv=0;chan_recv(c,&mut tv);bool woke=false;unchecked "test invariant: wait on differing value returns immediately"{woke=atomic_wait(a,0,0);}print_bool(woke);print_nl();print_i64(m.a+m.b+atomic_load(a)+x+v+tv);print_nl();return 0;}
AGR
check_rc fmt-concurrency 0 "$LANG_BIN" fmt "$TMP/concfmt.agr"
cp "$TMP/concfmt.agr" "$TMP/concfmt1.agr"
check_rc fmt-concurrency-idempotent 0 "$LANG_BIN" fmt "$TMP/concfmt.agr"
if cmp -s "$TMP/concfmt.agr" "$TMP/concfmt1.agr" &&    grep -q 'chan\[Msg\] cm' "$TMP/concfmt.agr" &&    grep -q 'select {' "$TMP/concfmt.agr" &&    grep -q 'scope {' "$TMP/concfmt.agr" &&    grep -q 'async sendv' "$TMP/concfmt.agr" &&    "$LANG_BIN" fmt --check "$TMP/concfmt.agr" >/dev/null 2>&1; then
    pass fmt-concurrency-roundtrip
else
    fail fmt-concurrency-roundtrip "$(cat "$TMP/concfmt.agr")"
fi
check_rc lint-concurrency 0 "$LANG_BIN" lint "$TMP/concfmt.agr"
check_rc concurrency-ir 0 "$LANG_BIN" build --emit=ir --no-cache "$TMP/concfmt.agr"
if grep -q 'scope_enter' "$TMP/out" && grep -q 'select_begin' "$TMP/out" && grep -q 'spawn' "$TMP/out"; then
    pass concurrency-ir-opcodes
else
    fail concurrency-ir-opcodes
fi
check_rc run-concurrency 0 "$LANG_BIN" run "$TMP/concfmt.agr"
if printf 'true\n57\n' | cmp -s - "$TMP/out"; then pass concurrency-run-output; else fail concurrency-run-output "$(cat "$TMP/out")"; fi

# ---------------- doc ----------------
check_rc doc-check 0 "$LANG_BIN" doc --check
check_rc doc-json 0 "$LANG_BIN" doc --check --json
"$PYTHON" - "$TMP/out" <<'PY' && pass doc-json-schema || fail doc-json-schema
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["ok"] is True and d["modules"]==14
PY
check_rc doc-build-tmp 0 env AEGIR_DOCS_DIR="$TMP/docs" "$LANG_BIN" doc build
if diff -r "$TMP/docs" docs/reference/stdlib >/dev/null 2>&1; then pass doc-no-drift; else fail doc-no-drift; fi
mkdir -p "$TMP/badstdlib/foo"
cat > "$TMP/badstdlib/foo/mod.agr" <<'AGR'
// @module foo
// Missing example function.
i32 foo_value() {
    return 1;
}
AGR
check_rc doc-missing-tags 1 env AEGIR_STDLIB="$TMP/badstdlib" AEGIR_DOCS_DIR="$TMP/baddocs" "$LANG_BIN" doc check
if grep -q "missing @example" "$TMP/err"; then pass doc-missing-tags-msg; else fail doc-missing-tags-msg "$(cat "$TMP/err")"; fi

# ---------------- test runner ----------------
mkdir -p "$TMP/fixtures"
cat > "$TMP/fixtures/pass.agr" <<'AGR'
// expect: 7
i32 main() {
    print_i32(7); print_nl();
    return 0;
}
AGR
cat > "$TMP/fixtures/fail.agr" <<'AGR'
// expect: 9
i32 main() {
    print_i32(7); print_nl();
    return 0;
}
AGR
cat > "$TMP/fixtures/err.agr" <<'AGR'
// expect-error: E0304
i32 main() {
    i32 x = true;
    return 0;
}
AGR
cat > "$TMP/fixtures/lint.agr" <<'AGR'
// expect-lint: W0101
i32 main() {
    i32 unused = 5;
    return 0;
}
AGR
check_rc test-pass 0 "$LANG_BIN" test "$TMP/fixtures/pass.agr"
check_rc test-err 0 "$LANG_BIN" test "$TMP/fixtures/err.agr"
check_rc test-diagnostic-span 0 "$LANG_BIN" test tests/conformance/diagnostics/e0101_invalid_char.agr
check_rc test-cyclic-import 0 "$LANG_BIN" test tests/conformance/diagnostics/e0340_cyclic_import.agr
check_rc test-lint 0 "$LANG_BIN" test "$TMP/fixtures/lint.agr"
check_rc test-fail 1 "$LANG_BIN" test "$TMP/fixtures/fail.agr"
set +e
"$LANG_BIN" test "$TMP/fixtures" --json > "$TMP/tests.json" 2>/dev/null
trc=$?
set -e
if [ "$trc" = "1" ] && "$PYTHON" - "$TMP/tests.json" <<'PY'
import json,sys
d=json.load(open(sys.argv[1]))
assert d["schema_version"]==1 and d["failed"]==1 and d["passed"]==3
assert {t["status"] for t in d["tests"]} == {"pass","fail"}
PY
then pass test-runner-json; else fail test-runner-json "rc=$trc $(cat "$TMP/tests.json")"; fi
# Files in a directory are tests only if they say so, and they can import the
# modules beside them.
mkdir -p "$TMP/package"
printf 'pub i64 twice(i64 n) {\n    return n * 2;\n}\n' > "$TMP/package/maths.agr"
printf '// expect:   42\nimport maths;\n\ni32 main() {\n    print_str("  ");\n    print_i64(twice(21));\n    print_nl();\n    return 0;\n}\n' > "$TMP/package/maths_test.agr"
check_rc test-package 0 "$LANG_BIN" test "$TMP/package"
if grep -q "1 passed, 0 failed" "$TMP/out"; then pass test-package-count; else fail test-package-count "$(cat "$TMP/out")"; fi
check_rc test-filter 0 "$LANG_BIN" test "$TMP/fixtures" -run 'pass\.agr'
check_rc test-bad-regex 2 "$LANG_BIN" test "$TMP/fixtures" -run '['
cat > "$TMP/fixtures/hang.agr" <<'AGR'
i32 main() {
    while (true) {
        i32 x = 1;
    }
    return 0;
}
AGR
set +e
LANG_TEST_TIMEOUT_MS=100 "$LANG_BIN" test "$TMP/fixtures/hang.agr" --json > "$TMP/hang.json" 2>/dev/null
hrc=$?
set -e
if [ "$hrc" = "1" ] && grep -q '"reason":"timeout"' "$TMP/hang.json"; then pass test-timeout; else fail test-timeout "$(cat "$TMP/hang.json")"; fi

# ---------------- traits/impls/bounds/method calls: fmt/lint/parity ------
mkdir -p "$TMP/traitfmt"
cat > "$TMP/traitfmt/main.agr" <<'AGR'
trait Show{str show(Self v);}
impl Show for i32{str show(i32 v){return "ok";}}
struct Box[T:Show]{T value;}
impl[T:Show] Show for Box[T]{str show(Box[T] b){return b.value.show();}}
i32 main(){i32 x=1;print_str(x.show());print_nl();Box[i32] b=Box[i32]{value:2};print_str(b.show());print_nl();return 0;}
AGR
check_rc fmt-traits 0 "$LANG_BIN" fmt "$TMP/traitfmt/main.agr"
cp "$TMP/traitfmt/main.agr" "$TMP/traitfmt/main1.agr"
check_rc fmt-traits-idempotent 0 "$LANG_BIN" fmt "$TMP/traitfmt/main.agr"
if cmp -s "$TMP/traitfmt/main.agr" "$TMP/traitfmt/main1.agr" && \
   grep -q 'trait Show {' "$TMP/traitfmt/main.agr" && \
   grep -q 'impl Show for i32 {' "$TMP/traitfmt/main.agr" && \
   grep -q 'struct Box\[T: Show\] {' "$TMP/traitfmt/main.agr" && \
   grep -q 'impl\[T: Show\] Show for Box\[T\] {' "$TMP/traitfmt/main.agr" && \
   grep -q 'print_str(x.show());' "$TMP/traitfmt/main.agr" && \
   "$LANG_BIN" fmt --check "$TMP/traitfmt/main.agr" >/dev/null 2>&1; then
    pass fmt-traits-roundtrip
else
    fail fmt-traits-roundtrip "$(cat "$TMP/traitfmt/main.agr")"
fi
check_rc lint-traits 0 "$LANG_BIN" lint "$TMP/traitfmt/main.agr"
check_rc run-traits 0 "$LANG_BIN" run "$TMP/traitfmt/main.agr"
if printf 'ok\nok\n' | cmp -s - "$TMP/out"; then pass run-traits-output; else fail run-traits-output "$(cat "$TMP/out")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/traitfmt/main.agr" > "$TMP/trait_ref.out" 2>/dev/null && \
   printf 'ok\nok\n' | cmp -s - "$TMP/trait_ref.out"; then pass run-traits-ref-parity; else fail run-traits-ref-parity "$(cat "$TMP/trait_ref.out" 2>/dev/null)"; fi
check_rc build-traits 0 "$LANG_BIN" build --no-cache "$TMP/traitfmt/main.agr" -o "$TMP/traitfmt/main.bin"
"$TMP/traitfmt/main.bin" > "$TMP/trait_native.out" 2>"$TMP/trait_native.err" || true
if printf 'ok\nok\n' | cmp -s - "$TMP/trait_native.out"; then pass build-traits-native-output; else fail build-traits-native-output "$(cat "$TMP/trait_native.out") $(cat "$TMP/trait_native.err")"; fi

# ---------------- associated types/generic traits/HKT/inherent: fmt/lint/parity
mkdir -p "$TMP/genericconstraints"
cat > "$TMP/genericconstraints/main.agr" <<'AGR'
trait Iter{type Item;Self::Item next(Self s);}
struct Counter{i32 n;}
impl Iter for Counter{type Item=i32;Self::Item next(Counter c){return c.n;}}
impl Counter{i32 bump(Self c){return c.n+1;}}
trait Convert[U]{U conv(Self v);}
impl Convert[i64] for i32{i64 conv(i32 v){return v as i64;}}
struct Wrap[F[_],T]{F[T] value;}
i32 take[T:Iter](T v){return v.next();}
i64 use_conv[T:Convert[i64]](T v){return v.conv();}
i32 main(){Counter c=Counter{n:4};print_i32(take[Counter](c));print_nl();Counter d=Counter{n:5};print_i32(d.bump());print_nl();i32 x=6;print_i64(use_conv[i32](x));print_nl();Wrap[Option,i32] w=Wrap[Option,i32]{value:Option[i32]::Some(7)};match(w.value){Option::Some(v)=>{print_i32(v);print_nl();}Option::None=>{print_i32(0);print_nl();}}return 0;}
AGR
check_rc fmt-generic-constraints 0 "$LANG_BIN" fmt "$TMP/genericconstraints/main.agr"
cp "$TMP/genericconstraints/main.agr" "$TMP/genericconstraints/main1.agr"
check_rc fmt-generic-constraints-idempotent 0 "$LANG_BIN" fmt "$TMP/genericconstraints/main.agr"
if cmp -s "$TMP/genericconstraints/main.agr" "$TMP/genericconstraints/main1.agr" && \
   grep -q 'type Item;' "$TMP/genericconstraints/main.agr" && \
   grep -q 'type Item = i32;' "$TMP/genericconstraints/main.agr" && \
   grep -q 'impl Counter {' "$TMP/genericconstraints/main.agr" && \
   grep -q 'trait Convert\[U\] {' "$TMP/genericconstraints/main.agr" && \
   grep -q 'struct Wrap\[F\[_\], T\] {' "$TMP/genericconstraints/main.agr" && \
   "$LANG_BIN" fmt --check "$TMP/genericconstraints/main.agr" >/dev/null 2>&1; then
    pass fmt-generic-constraints-roundtrip
else
    fail fmt-generic-constraints-roundtrip "$(cat "$TMP/genericconstraints/main.agr")"
fi
check_rc lint-generic-constraints 0 "$LANG_BIN" lint "$TMP/genericconstraints/main.agr"
check_rc run-generic-constraints 0 "$LANG_BIN" run "$TMP/genericconstraints/main.agr"
if printf '4\n6\n6\n7\n' | cmp -s - "$TMP/out"; then pass run-generic-constraints-output; else fail run-generic-constraints-output "$(cat "$TMP/out")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/genericconstraints/main.agr" > "$TMP/gc_ref.out" 2>/dev/null && \
   printf '4\n6\n6\n7\n' | cmp -s - "$TMP/gc_ref.out"; then pass run-generic-constraints-ref-parity; else fail run-generic-constraints-ref-parity "$(cat "$TMP/gc_ref.out" 2>/dev/null)"; fi
check_rc build-generic-constraints 0 "$LANG_BIN" build --no-cache "$TMP/genericconstraints/main.agr" -o "$TMP/genericconstraints/main.bin"
"$TMP/genericconstraints/main.bin" > "$TMP/gc_native.out" 2>"$TMP/gc_native.err" || true
if printf '4\n6\n6\n7\n' | cmp -s - "$TMP/gc_native.out"; then pass build-generic-constraints-native-output; else fail build-generic-constraints-native-output "$(cat "$TMP/gc_native.out") $(cat "$TMP/gc_native.err")"; fi
# ---------------- function values/lambdas/From/option-try: fmt/lint/parity ------
mkdir -p "$TMP/errfmt"
cat > "$TMP/errfmt/main.agr" <<'AGR'
i32 inc(i32 x){return x+1;}
fn(i32)->i32 make_adder(i32 n){return fn(i32 x)->i32{return x+n;};}
enum Low{Code(i32),Flag(bool)}
enum High{Level(i32),Info(bool)}
impl From[Low] for High{High from(Low e){match(e){Low::Code(c)=>{return High::Level(c+10);} Low::Flag(b)=>{return High::Info(b);}}// lint: allow(W0102): exhaustive match fallback
return High::Level(0);}}
Option[i32] opt_inc(Option[i32] o){i32 v=o?;return Option[i32]::Some(v+1);}
Result[i32,High] up(Result[i32,Low] r){i32 v=r?;return Result[i32,High]::Ok(v);}
i32 main(){fn(i32)->i32 add5=make_adder(5);i32 a=option_unwrap_or[i32](opt_inc(Option[i32]::Some(4)),0);i32 b=add5(10);Result[i32,High] r=up(Result[i32,Low]::Err(Low::Code(7)));match(r){Result::Ok(_v)=>{print_i32(-1);print_nl();return 0;}Result::Err(e)=>{match(e){High::Level(n)=>{print_i32(a+b+n);print_nl();}High::Info(_b)=>{print_str("info");print_nl();}}}}return 0;}
AGR
check_rc fmt-errfmt 0 "$LANG_BIN" fmt "$TMP/errfmt/main.agr"
cp "$TMP/errfmt/main.agr" "$TMP/errfmt/main1.agr"
check_rc fmt-errfmt-idempotent 0 "$LANG_BIN" fmt "$TMP/errfmt/main.agr"
if cmp -s "$TMP/errfmt/main.agr" "$TMP/errfmt/main1.agr" && \
   grep -q 'fn(i32) -> i32 make_adder(i32 n) {' "$TMP/errfmt/main.agr" && \
   grep -q 'return fn(i32 x) -> i32 {' "$TMP/errfmt/main.agr" && \
   grep -q 'impl From\[Low\] for High {' "$TMP/errfmt/main.agr" && \
   grep -q 'i32 v = o?;' "$TMP/errfmt/main.agr" && \
   grep -q 'fn(i32) -> i32 add5 = make_adder(5);' "$TMP/errfmt/main.agr" && \
   "$LANG_BIN" fmt --check "$TMP/errfmt/main.agr" >/dev/null 2>&1; then
    pass fmt-errfmt-roundtrip
else
    fail fmt-errfmt-roundtrip "$(cat "$TMP/errfmt/main.agr")"
fi
check_rc lint-errfmt 0 "$LANG_BIN" lint "$TMP/errfmt/main.agr"
check_rc run-errfmt 0 "$LANG_BIN" run "$TMP/errfmt/main.agr"
if printf '37\n' | cmp -s - "$TMP/out"; then pass run-errfmt-output; else fail run-errfmt-output "$(cat "$TMP/out")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/errfmt/main.agr" > "$TMP/errfmt_ref.out" 2>/dev/null && \
   printf '37\n' | cmp -s - "$TMP/errfmt_ref.out"; then pass run-errfmt-ref-parity; else fail run-errfmt-ref-parity "$(cat "$TMP/errfmt_ref.out" 2>/dev/null)"; fi
check_rc build-errfmt 0 "$LANG_BIN" build --no-cache "$TMP/errfmt/main.agr" -o "$TMP/errfmt/main.bin"
"$TMP/errfmt/main.bin" > "$TMP/errfmt_native.out" 2>"$TMP/errfmt_native.err" || true
if printf '37\n' | cmp -s - "$TMP/errfmt_native.out"; then pass build-errfmt-native-output; else fail build-errfmt-native-output "$(cat "$TMP/errfmt_native.out") $(cat "$TMP/errfmt_native.err")"; fi

# ---------------- module privacy/exports (pub): fmt/lint roundtrip ----------
cat > "$TMP/pubfmt.agr" <<'AGR'
pub   const  LIMIT:i32=2;
pub  global  hits:i32=1;
i32 private_helper(i32 x){return x+LIMIT;}
pub  i32  add_hits(i32 x){hits=hits+private_helper(x);return hits;}
pub struct Pair{i32 left;i32 right;}
pub i32 main(){Pair p=Pair{left:add_hits(1),right:add_hits(2)};print_i32(p.left+p.right);print_nl();return 0;}
AGR
check_rc fmt-pub 0 "$LANG_BIN" fmt "$TMP/pubfmt.agr"
cp "$TMP/pubfmt.agr" "$TMP/pubfmt1.agr"
check_rc fmt-pub-idempotent 0 "$LANG_BIN" fmt "$TMP/pubfmt.agr"
if cmp -s "$TMP/pubfmt.agr" "$TMP/pubfmt1.agr" &&    grep -q '^pub const LIMIT: i32 = 2;' "$TMP/pubfmt.agr" &&    grep -q '^pub global hits: i32 = 1;' "$TMP/pubfmt.agr" &&    grep -q '^pub i32 add_hits(i32 x) {' "$TMP/pubfmt.agr" &&    grep -q '^pub struct Pair {' "$TMP/pubfmt.agr" &&    grep -q '^pub i32 main() {' "$TMP/pubfmt.agr" &&    "$LANG_BIN" fmt --check "$TMP/pubfmt.agr" >/dev/null 2>&1; then
    pass fmt-pub-roundtrip
else
    fail fmt-pub-roundtrip "$(cat "$TMP/pubfmt.agr")"
fi
check_rc lint-pub 0 "$LANG_BIN" lint "$TMP/pubfmt.agr"
check_rc run-pub 0 "$LANG_BIN" run "$TMP/pubfmt.agr"
if printf '12\n' | cmp -s - "$TMP/out"; then pass run-pub-output; else fail run-pub-output "$(cat "$TMP/out")"; fi
if "$PYTHON" tools/reference/refinterp.py run "$TMP/pubfmt.agr" > "$TMP/pub_ref.out" 2>/dev/null &&    printf '12\n' | cmp -s - "$TMP/pub_ref.out"; then pass run-pub-ref-parity; else fail run-pub-ref-parity "$(cat "$TMP/pub_ref.out" 2>/dev/null)"; fi

# ---------------- optional backend tiers, LTO/PGO flags, diagnostics ----
BACKEND_SRC="$ROOT/examples/tour/hello.agr"
check_rc backend-unknown 2 "$LANG_BIN" build --backend=wasm "$BACKEND_SRC"
check_rc backend-unknown-space 2 "$LANG_BIN" build --backend wasm "$BACKEND_SRC"
check_rc backend-missing 2 "$LANG_BIN" build --backend
check_rc emit-unknown 2 "$LANG_BIN" build --emit=wasm "$BACKEND_SRC"
check_rc emit-unknown-space 2 "$LANG_BIN" build --emit wasm "$BACKEND_SRC"
check_rc backend-c 0 "$LANG_BIN" build --emit=c --backend=c "$BACKEND_SRC"
check_rc backend-llvm-emit-c 0 "$LANG_BIN" build --emit=c --backend=llvm "$BACKEND_SRC"
check_rc emit-llvm 0 "$LANG_BIN" build --emit=llvm "$BACKEND_SRC"
if grep -q "target triple" "$TMP/out" && grep -q "define" "$TMP/out" &&
   grep -q "@rt_print_str" "$TMP/out" && grep -q "%ag_str" "$TMP/out" &&
   ! grep -q "#include" "$TMP/out" && ! grep -q "^#line" "$TMP/out"; then
    pass emit-llvm-direct-ir-shape
else
    fail emit-llvm-direct-ir-shape "$(head -c 200 "$TMP/out")"
fi
cp "$TMP/out" "$TMP/emit_llvm1.ll"
check_rc emit-llvm-repeat 0 "$LANG_BIN" build --emit=llvm "$BACKEND_SRC"
if cmp -s "$TMP/out" "$TMP/emit_llvm1.ll"; then pass emit-llvm-deterministic; else fail emit-llvm-deterministic; fi
if (cd "$TMP" && env CC=/bin/false LLVM_CC=/nonexistent/aegir-clang "$LANG_BIN" build --emit=llvm "$BACKEND_SRC" > "$TMP/emit_llvm_cc.ll" 2>"$TMP/emit_llvm_cc.err") && cmp -s "$TMP/emit_llvm_cc.ll" "$TMP/emit_llvm1.ll" && [ ! -e "$TMP/build" ]; then
    pass emit-llvm-no-toolchain
else
    fail emit-llvm-no-toolchain "$(cat "$TMP/emit_llvm_cc.err")"
fi
cat > "$TMP/fake_llvm.sh" <<EOF
#!/bin/sh
echo invoked > "$TMP/llvm_invoked"
exit 1
EOF
chmod +x "$TMP/fake_llvm.sh"
rm -f "$TMP/llvm_invoked"
check_rc emit-llvm-no-invocation 0 env CC="$TMP/fake_llvm.sh" LLVM_CC="$TMP/fake_llvm.sh" "$LANG_BIN" build --emit=llvm "$BACKEND_SRC"
if [ ! -e "$TMP/llvm_invoked" ] && cmp -s "$TMP/out" "$TMP/emit_llvm1.ll"; then
    pass emit-llvm-does-not-invoke-tools
else
    fail emit-llvm-does-not-invoke-tools "marker=$(test -e "$TMP/llvm_invoked" && echo yes || echo no)"
fi
check_rc emit-llvm-output-conflict 2 "$LANG_BIN" build --emit=llvm "$BACKEND_SRC" -o "$TMP/nope"
check_rc emit-llvm-json-conflict 2 "$LANG_BIN" build --emit=llvm --json "$BACKEND_SRC"
LLVM_COVERAGE_SRC="$ROOT/tests/conformance/backend/llvm_lowering.agr"
check_rc emit-llvm-coverage 0 "$LANG_BIN" build --emit=llvm --trap-frames "$LLVM_COVERAGE_SRC"
if grep -q "ag_frame_enter" "$TMP/out" && grep -q "ag_set_loc" "$TMP/out" &&
   grep -q "ag_chk_add_i32" "$TMP/out" && grep -q "ag_chk_mul_i32" "$TMP/out" &&
   grep -q "ag_shl_i64" "$TMP/out" && grep -q "ag_fdiv_f64" "$TMP/out" &&
   grep -q "rt_str_concat" "$TMP/out" && grep -q "rt_str_slice" "$TMP/out" &&
   grep -q "rt_chan_create_typed" "$TMP/out" && grep -q "rt_atomic_load_ord" "$TMP/out" &&
   grep -q "rt_mutex_lock" "$TMP/out" && grep -q "rt_exc_take" "$TMP/out" &&
   grep -q "ag_spawn_trampoline_" "$TMP/out" && grep -q "!llvm.dbg.cu" "$TMP/out"; then
    pass emit-llvm-opcode-coverage
else
    fail emit-llvm-opcode-coverage
fi
if command -v clang >/dev/null 2>&1; then
    REAL_CLANG=$(command -v clang)
    cat > "$TMP/clang_args_log.sh" <<EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$TMP/clang_args.log"
exec "$REAL_CLANG" "\$@"
EOF
    chmod +x "$TMP/clang_args_log.sh"
    rm -f "$TMP/clang_args.log"
    check_rc backend-llvm 0 env CC=/bin/false LLVM_CC="$TMP/clang_args_log.sh" "$LANG_BIN" build --no-cache --backend=llvm "$BACKEND_SRC" -o "$TMP/hello_llvm"
    "$TMP/hello_llvm" > "$TMP/hello_llvm.out" 2> "$TMP/hello_llvm.err" || true
    if printf 'hello, world!\n' | cmp -s - "$TMP/hello_llvm.out"; then pass backend-llvm-output; else fail backend-llvm-output "$(cat "$TMP/hello_llvm.out") $(cat "$TMP/hello_llvm.err")"; fi
    if grep -q -- "-c gen.ll" "$TMP/clang_args.log" && ! grep -q -- "gen.c" "$TMP/clang_args.log"; then
        pass backend-llvm-direct-unit-ir
    else
        fail backend-llvm-direct-unit-ir "$(cat "$TMP/clang_args.log")"
    fi
    rm -f "$TMP/clang_args.log"
    check_rc backend-llvm-lto 0 env CC=/bin/false LLVM_CC="$TMP/clang_args_log.sh" "$LANG_BIN" build --no-cache --backend=llvm --lto "$BACKEND_SRC" -o "$TMP/hello_llvm_lto"
    "$TMP/hello_llvm_lto" > "$TMP/hello_llvm_lto.out" 2>/dev/null || true
    if printf 'hello, world!\n' | cmp -s - "$TMP/hello_llvm_lto.out"; then pass backend-llvm-lto-output; else fail backend-llvm-lto-output; fi
    if grep -q -- "-flto" "$TMP/clang_args.log" && grep -q -- "-c gen.ll" "$TMP/clang_args.log"; then
        pass backend-llvm-lto-direct-ir
    else
        fail backend-llvm-lto-direct-ir "$(cat "$TMP/clang_args.log")"
    fi
    check_rc backend-llvm-coverage-build 0 "$LANG_BIN" build --no-cache --backend=llvm "$LLVM_COVERAGE_SRC" -o "$TMP/llvm_cov"
    grep '^// expect:' "$LLVM_COVERAGE_SRC" | sed 's#^// expect: ##' > "$TMP/llvm_cov.expect"
    "$TMP/llvm_cov" > "$TMP/llvm_cov.out" 2>/dev/null || true
    if cmp -s "$TMP/llvm_cov.expect" "$TMP/llvm_cov.out"; then pass backend-llvm-coverage-output; else fail backend-llvm-coverage-output "$(cat "$TMP/llvm_cov.out")"; fi
    check_rc backend-llvm-coverage-c-build 0 "$LANG_BIN" build --no-cache "$LLVM_COVERAGE_SRC" -o "$TMP/llvm_cov_c"
    "$TMP/llvm_cov_c" > "$TMP/llvm_cov_c.out" 2>/dev/null || true
    check_rc backend-llvm-coverage-vm 0 "$LANG_BIN" run "$LLVM_COVERAGE_SRC"
    cp "$TMP/out" "$TMP/llvm_cov_vm.out"
    if cmp -s "$TMP/llvm_cov.expect" "$TMP/llvm_cov_c.out" &&
       cmp -s "$TMP/llvm_cov.expect" "$TMP/llvm_cov_vm.out" &&
       cmp -s "$TMP/llvm_cov_c.out" "$TMP/llvm_cov.out" &&
       cmp -s "$TMP/llvm_cov_vm.out" "$TMP/llvm_cov.out"; then
        pass backend-llvm-vm-native-equivalence
    else
        fail backend-llvm-vm-native-equivalence "c=$(cat "$TMP/llvm_cov_c.out") vm=$(cat "$TMP/llvm_cov_vm.out") llvm=$(cat "$TMP/llvm_cov.out")"
    fi
    "$LANG_BIN" build --no-cache --trap-frames "$ROOT/tests/conformance/contracts/requires_fail.agr" -o "$TMP/trap_c" >/dev/null 2>&1 || true
    "$LANG_BIN" build --no-cache --trap-frames --backend=llvm "$ROOT/tests/conformance/contracts/requires_fail.agr" -o "$TMP/trap_llvm" >/dev/null 2>&1 || true
    set +e
    "$TMP/trap_c" > "$TMP/trap_c.out" 2> "$TMP/trap_c.err"; trap_c_rc=$?
    "$TMP/trap_llvm" > "$TMP/trap_llvm.out" 2> "$TMP/trap_llvm.err"; trap_llvm_rc=$?
    set -e
    if [ "$trap_c_rc" = "$trap_llvm_rc" ] && cmp -s "$TMP/trap_c.out" "$TMP/trap_llvm.out" && cmp -s "$TMP/trap_c.err" "$TMP/trap_llvm.err"; then
        pass backend-llvm-trap-frames-parity
    else
        fail backend-llvm-trap-frames-parity "rc=$trap_c_rc/$trap_llvm_rc err=$(cat "$TMP/trap_llvm.err")"
    fi
else
    pass backend-llvm-skipped-no-clang
fi
REAL_CC=$(command -v cc)
cat > "$TMP/cc_args_log.sh" <<EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$TMP/cc_args.log"
exec "$REAL_CC" "\$@"
EOF
chmod +x "$TMP/cc_args_log.sh"
rm -f "$TMP/cc_args.log"
check_rc lto-build1 0 env CC="$TMP/cc_args_log.sh" "$LANG_BIN" build --no-cache --lto "$BACKEND_SRC" -o "$TMP/lto1.bin"
check_rc lto-build2 0 env CC="$TMP/cc_args_log.sh" "$LANG_BIN" build --no-cache --lto "$BACKEND_SRC" -o "$TMP/lto2.bin"
if [ "$(grep -c -- " -flto " "$TMP/cc_args.log")" = "4" ]; then
    pass lto-host-flags
else
    fail lto-host-flags "$(cat "$TMP/cc_args.log")"
fi
if cmp -s "$TMP/lto1.bin" "$TMP/lto2.bin"; then pass lto-deterministic; else fail lto-deterministic; fi
"$TMP/lto1.bin" > "$TMP/lto1.out" 2>/dev/null || true
if printf 'hello, world!\n' | cmp -s - "$TMP/lto1.out"; then pass lto-output; else fail lto-output; fi
rm -f "$TMP/cc_args.log"
check_rc default-no-lto 0 env CC="$TMP/cc_args_log.sh" "$LANG_BIN" build --no-cache "$BACKEND_SRC" -o "$TMP/default_bin"
if grep -q -- "-flto" "$TMP/cc_args.log"; then fail default-no-lto-flag; else pass default-no-lto-flag; fi
mkdir -p "$TMP/pgo_profile"
rm -f "$TMP/cc_args.log" "$TMP/pgo_profile"/*
check_rc pgo-generate 0 env CC="$TMP/cc_args_log.sh" "$LANG_BIN" build --no-cache --pgo-generate "$TMP/pgo_profile" "$BACKEND_SRC" -o "$TMP/pgo_inst.bin"
if grep -q -- "-fprofile-generate=$TMP/pgo_profile" "$TMP/cc_args.log"; then pass pgo-generate-host-flag; else fail pgo-generate-host-flag "$(cat "$TMP/cc_args.log")"; fi
"$TMP/pgo_inst.bin" > "$TMP/pgo_inst.out" 2>/dev/null || true
if printf 'hello, world!\n' | cmp -s - "$TMP/pgo_inst.out" && [ -f "$TMP/pgo_profile/gen.gcda" ]; then
    pass pgo-generate-profile-output
else
    fail pgo-generate-profile-output "$(ls -la "$TMP/pgo_profile")"
fi
rm -f "$TMP/cc_args.log"
check_rc pgo-use1 0 env CC="$TMP/cc_args_log.sh" "$LANG_BIN" build --no-cache --pgo-use "$TMP/pgo_profile" "$BACKEND_SRC" -o "$TMP/pgo1.bin"
check_rc pgo-use2 0 env CC="$TMP/cc_args_log.sh" "$LANG_BIN" build --no-cache --pgo-use "$TMP/pgo_profile" "$BACKEND_SRC" -o "$TMP/pgo2.bin"
if grep -q -- "-fprofile-use=$TMP/pgo_profile" "$TMP/cc_args.log"; then pass pgo-use-host-flag; else fail pgo-use-host-flag "$(cat "$TMP/cc_args.log")"; fi
if cmp -s "$TMP/pgo1.bin" "$TMP/pgo2.bin"; then pass pgo-use-deterministic; else fail pgo-use-deterministic; fi
"$TMP/pgo1.bin" > "$TMP/pgo1.out" 2>/dev/null || true
if printf 'hello, world!\n' | cmp -s - "$TMP/pgo1.out"; then pass pgo-use-output; else fail pgo-use-output; fi
check_rc pgo-generate-missing 2 "$LANG_BIN" build --pgo-generate
check_rc pgo-use-missing 2 "$LANG_BIN" build --pgo-use
check_rc pgo-generate-bad-dir 2 "$LANG_BIN" build --pgo-generate "$TMP/no_such_pgo_dir" "$BACKEND_SRC"
check_rc pgo-use-bad-dir 2 "$LANG_BIN" build --pgo-use "$TMP/no_such_pgo_dir" "$BACKEND_SRC"
mkdir -p "$TMP/empty_pgo_dir"
check_rc pgo-use-no-profile 2 "$LANG_BIN" build --pgo-use "$TMP/empty_pgo_dir" "$BACKEND_SRC"
if grep -q "gen.gcda" "$TMP/err"; then pass pgo-use-missing-profile-diag; else fail pgo-use-missing-profile-diag "$(cat "$TMP/err")"; fi
check_rc pgo-conflict 2 "$LANG_BIN" build --pgo-generate "$TMP/pgo_profile" --pgo-use "$TMP/pgo_profile" "$BACKEND_SRC"
check_rc pgo-llvm-conflict 2 "$LANG_BIN" build --backend=llvm --pgo-generate "$TMP/pgo_profile" "$BACKEND_SRC"
check_rc lto-emit-conflict 2 "$LANG_BIN" build --emit=c --lto "$BACKEND_SRC"
check_rc pgo-emit-conflict 2 "$LANG_BIN" build --emit=proof --pgo-use "$TMP/pgo_profile" "$BACKEND_SRC"

# ---------------- FFI header determinism/shape ----------------
cat > "$TMP/ffi_header.agr" <<'AGR'
@repr(c) struct FfiBox {
    i32 id;
    *mut i32 out;
    &[i32] data;
    str label;
    fn(i32) -> i32 cb;
}
extern "C" i32 ffi_sum(&[i32] s);
extern "C" i32 ffi_apply(fn(i32) -> i32 cb, i32 x) {
    unchecked "proof: callback pointer is valid" { return cb(x); }
}
extern "C" i32 ffi_echo_ref(&i32 r) {
    unchecked "proof: reference points to a live value" { return *r; }
}
i32 main() { return 0; }
AGR
"$LANG_BIN" build "$TMP/ffi_header.agr" --emit=header > "$TMP/ffi1.h"
"$LANG_BIN" build "$TMP/ffi_header.agr" --emit=header > "$TMP/ffi2.h"
if cmp -s "$TMP/ffi1.h" "$TMP/ffi2.h" && \
   grep -q "typedef struct ag_slice" "$TMP/ffi1.h" && \
   grep -q "ag_str_from_cstr" "$TMP/ffi1.h" && \
   grep -q "ag_alloc" "$TMP/ffi1.h" && \
   grep -q "typedef int32_t (\*ag_cbtype_" "$TMP/ffi1.h" && \
   grep -q "_Static_assert(sizeof(FfiBox) ==" "$TMP/ffi1.h" && \
   grep -q "int32_t ffi_sum(ag_slice s);" "$TMP/ffi1.h" && \
   grep -q "int32_t ffi_apply(ag_cbtype_" "$TMP/ffi1.h" && \
   grep -q "int32_t ffi_echo_ref(const int32_t \* r);" "$TMP/ffi1.h"; then
    pass ffi-header-deterministic
else
    fail ffi-header-deterministic "$(head -5 "$TMP/ffi1.h")"
fi

# ---------------- proof-certificate verifier and Lean 4 exporters ----------------
check_rc proof-emit-o2 0 "$LANG_BIN" build --emit=proof -O2 tests/golden/inputs/optimizer_checks.agr
cp "$TMP/out" "$TMP/proof_cert.json"
check_rc proof-check-ok 0 "$LANG_BIN" build --check-proof "$TMP/proof_cert.json" -O2 tests/golden/inputs/optimizer_checks.agr
if grep -q "proof-certificate: OK" "$TMP/out"; then pass proof-check-text; else fail proof-check-text "$(cat "$TMP/out")"; fi
check_rc proof-check-json-ok 0 "$LANG_BIN" build --check-proof "$TMP/proof_cert.json" -O2 --json tests/golden/inputs/optimizer_checks.agr
"$PYTHON" - "$TMP/out" <<'PY' && pass proof-check-json || fail proof-check-json "$(cat "$TMP/out")"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["schema_version"] == 1 and d["ok"] is True and d["proof_verified"] is True
PY
"$PYTHON" - "$TMP/proof_cert.json" "$TMP/proof_cert_bad.json" <<'PY'
import sys
s = open(sys.argv[1]).read()
assert '"ir_sha256":"' in s
idx = s.index('"ir_sha256":"') + len('"ir_sha256":"')
rep = '1' if s[idx] == '0' else '0'
open(sys.argv[2], "w").write(s[:idx] + rep + s[idx+1:])
PY
check_rc proof-check-tampered 1 "$LANG_BIN" build --check-proof "$TMP/proof_cert_bad.json" -O2 tests/golden/inputs/optimizer_checks.agr
check_rc proof-check-bad-opt 1 "$LANG_BIN" build --check-proof "$TMP/proof_cert.json" -O0 tests/golden/inputs/optimizer_checks.agr
check_rc proof-check-emit-conflict 2 "$LANG_BIN" build --check-proof "$TMP/proof_cert.json" --emit=ir tests/golden/inputs/optimizer_checks.agr
check_rc proof-lean-emit-1 0 env CC=/bin/false "$LANG_BIN" build --emit=proof-lean -O2 tests/golden/inputs/optimizer_checks.agr
cp "$TMP/out" "$TMP/proof1.lean"
check_rc proof-lean-emit-2 0 env CC=/bin/false "$LANG_BIN" build --emit=proof-lean -O2 tests/golden/inputs/optimizer_checks.agr
if cmp -s "$TMP/proof1.lean" "$TMP/out" && \
   grep -q "namespace Aegir.Generated.ProofCert" "$TMP/proof1.lean" && \
   grep -q "theorem summary_total_ok" "$TMP/proof1.lean" && \
   ! grep -Eq '\b(sorry|admit|axiom)\b' "$TMP/proof1.lean"; then
    pass proof-lean-deterministic
else
    fail proof-lean-deterministic
fi
check_rc verify-lean-emit-1 0 "$LANG_BIN" verify --emit-lean examples/tour/m3_tour.agr
cp "$TMP/out" "$TMP/verify1.lean"
check_rc verify-lean-emit-2 0 "$LANG_BIN" verify --emit-lean examples/tour/m3_tour.agr
if cmp -s "$TMP/verify1.lean" "$TMP/out" && \
   grep -q "namespace Aegir.Generated.VerifyObligations" "$TMP/verify1.lean" && \
   grep -q "theorem obligations_length_ok" "$TMP/verify1.lean" && \
   ! grep -Eq '\b(sorry|admit|axiom)\b' "$TMP/verify1.lean"; then
    pass verify-lean-deterministic
else
    fail verify-lean-deterministic
fi
check_rc verify-lean-json-conflict 2 "$LANG_BIN" verify --emit-lean --json examples/tour/m3_tour.agr

# ---------------- native backend DWARF .debug_line check ----------------
check_rc native-dwarf-obj-1 0 "$LANG_BIN" build --emit=obj examples/tour/hello.agr
cp "$TMP/out" "$TMP/dwarf1.o"
check_rc native-dwarf-obj-2 0 "$LANG_BIN" build --emit=obj examples/tour/hello.agr
if cmp -s "$TMP/dwarf1.o" "$TMP/out" && \
   "$PYTHON" - "$TMP/dwarf1.o" <<'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2
e_shoff = struct.unpack_from("<Q", data, 40)[0]
e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 58)
def sh(i):
    return struct.unpack_from("<IIQQQQIIQQ", data, e_shoff + i * e_shentsize)
shstr_off = sh(e_shstrndx)[4]
names = set()
for i in range(e_shnum):
    no = sh(i)[0]
    end = data.index(b"\0", shstr_off + no)
    names.add(data[shstr_off + no:end].decode())
assert ".debug_line" in names, names
assert ".rela.debug_line" in names, names
PY
then
    pass native-dwarf-debug-line
else
    fail native-dwarf-debug-line
fi

# ---------------- package/cache, native cache, stdlib DAG, docs ----------------
if "$PYTHON" tests/tools/run_native_cache_tests.py "$LANG_BIN" > "$TMP/native_cache.log" 2>&1; then
    pass native-cache-suite
else
    fail native-cache-suite; cat "$TMP/native_cache.log"
fi
if tests/tools/run_native_backend_tests.sh "$LANG_BIN" > "$TMP/native_backend.log" 2>&1; then
    pass native-backend-suite
else
    fail native-backend-suite; cat "$TMP/native_backend.log"
fi
if "$PYTHON" tests/tools/run_pkg_cache_tests.py "$LANG_BIN" > "$TMP/pkg.log" 2>&1; then
    pass package-cache-suite
else
    fail package-cache-suite; cat "$TMP/pkg.log"
fi
if "$PYTHON" tests/tools/run_pkg_phase3_tests.py "$LANG_BIN" > "$TMP/pkg3.log" 2>&1; then
    pass package-phase3-suite
else
    fail package-phase3-suite; cat "$TMP/pkg3.log"
fi
if "$PYTHON" tests/tools/run_pkg_registry_tests.py "$LANG_BIN" > "$TMP/pkgreg.log" 2>&1; then
    pass package-registry-suite
else
    fail package-registry-suite; cat "$TMP/pkgreg.log"
fi
if "$PYTHON" tests/tools/run_pkg_lto_tests.py "$LANG_BIN" > "$TMP/pkglto.log" 2>&1; then
    pass package-lto-suite
else
    fail package-lto-suite; cat "$TMP/pkglto.log"
fi
if "$PYTHON" tests/tools/run_c_units_tests.py "$LANG_BIN" > "$TMP/cunits.log" 2>&1; then
    pass c-units-suite
else
    fail c-units-suite; cat "$TMP/cunits.log"
fi
if "$PYTHON" tools/docs/check_stdlib_dag.py > "$TMP/dag.log" 2>&1; then pass stdlib-dag; else fail stdlib-dag; cat "$TMP/dag.log"; fi
if "$PYTHON" tests/tools/check_bench_corpus.py "$LANG_BIN" > "$TMP/bench_corpus.log" 2>&1; then
    pass benchmark-corpus
else
    fail benchmark-corpus; cat "$TMP/bench_corpus.log"
fi
if "$PYTHON" tests/tools/check_corpus.py "$LANG_BIN" > "$TMP/corpus.log" 2>&1; then
    pass corpus-and-treesitter
else
    fail corpus-and-treesitter; cat "$TMP/corpus.log"
fi
scripts/check-docs.sh

echo "tools: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
