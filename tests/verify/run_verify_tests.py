#!/usr/bin/env python3
"""Verify-gate tests: contract annotations, soundness mutations, cache,
external solver protocol, waivers, JSON schemas, and CLI behavior."""
from __future__ import annotations

import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
LANG = pathlib.Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "build/release/aegir"
CONTRACT_DIR = ROOT / "tests/conformance/contracts"

passed = 0
failed = 0


def check(name, cond, detail=""):
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS verify/{name}")
    else:
        failed += 1
        print(f"FAIL verify/{name}" + (f": {detail}" if detail else ""))


def run_verify(args, cwd, timeout=20):
    return subprocess.run([str(LANG), "verify", *args], cwd=str(cwd),
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, timeout=timeout)


def directives(path):
    exp = None
    ids = []
    with path.open() as f:
        for line in f:
            if not line.startswith("//"):
                break
            m = re.match(r"//\s*verify:\s*(\w+)", line.strip())
            if m:
                exp = m.group(1)
            m = re.match(r"//\s*expect-verify:\s*(\S+)=(\w+)", line.strip())
            if m:
                ids.append((m.group(1), m.group(2)))
    return exp, ids


def parse_json(r):
    try:
        return json.loads(r.stdout)
    except Exception:
        return None


def main():
    with tempfile.TemporaryDirectory(prefix="aegir-verify-tests-") as td:
        work = pathlib.Path(td)
        # 1. Annotation-driven conformance corpus.
        for path in sorted(CONTRACT_DIR.glob("*.agr")):
            exp, ids = directives(path)
            if exp is None:
                continue
            r = run_verify([str(path), "--json", "--no-cache"], work)
            doc = parse_json(r)
            if doc is None:
                check(f"json/{path.name}", False, f"stdout={r.stdout[:120]!r} stderr={r.stderr[:120]!r}")
                continue
            s = doc.get("summary", {})
            ok = doc.get("ok")
            if exp == "proved":
                cond = r.returncode == 0 and ok is True and s.get("failed", 0) == 0 and \
                       s.get("unknown", 0) == 0 and s.get("proved", 0) > 0
            elif exp == "failed":
                cond = r.returncode == 1 and s.get("failed", 0) > 0 and ok is False
            elif exp == "unknown":
                cond = r.returncode == 1 and s.get("unknown", 0) > 0 and ok is False
            elif exp == "runtime":
                cond = r.returncode == 0 and s.get("runtime", 0) > 0 and ok is True
            else:
                cond = False
            check(f"annot/{path.name}", cond, f"expected={exp} rc={r.returncode} summary={s}")
            ob_by_id = {o["id"]: o for o in doc.get("obligations", [])}
            for oid, status in ids:
                o = ob_by_id.get(oid)
                check(f"id/{path.name}/{oid}",
                      o is not None and o.get("status") == status,
                      f"got={None if o is None else o.get('status')}")
            # Schema checks.
            req = {"schema_version", "tool", "compiler_version", "mode", "source",
                   "ok", "summary", "obligations", "waivers", "diagnostics"}
            check(f"schema/{path.name}", req.issubset(doc.keys()) and doc["schema_version"] == 1)
            for o in doc.get("obligations", []):
                okeys = {"id", "kind", "func", "callee", "file", "line", "col",
                         "status", "hash", "solver", "solver_time_ms", "note",
                         "counterexample"}
                if not okeys.issubset(o.keys()) or o["status"] not in (
                        "proved", "failed", "unknown", "runtime"):
                    check(f"obligation-schema/{path.name}", False)
                    break
            # Human --list output.
            r2 = run_verify([str(path), "--list", "--no-cache"], work)
            check(f"list/{path.name}",
                  "ID" in r2.stdout and "verify:" in r2.stdout and
                  r2.returncode == r.returncode)

        # 2. Deterministic obligation ordering/hashes with --no-cache.
        p = CONTRACT_DIR / "requires_pass.agr"
        r1 = run_verify([str(p), "--json", "--no-cache"], work)
        r2 = run_verify([str(p), "--json", "--no-cache"], work)
        d1, d2 = parse_json(r1), parse_json(r2)
        sig1 = [(o["id"], o["status"], o["hash"]) for o in d1["obligations"]]
        sig2 = [(o["id"], o["status"], o["hash"]) for o in d2["obligations"]]
        check("deterministic", r1.returncode == r2.returncode == 0 and sig1 == sig2)

        # 3. Report files and cache integrity.
        r = run_verify([str(p), "--json"], work)
        bdir = work / "build/verify"
        obl = bdir / "obligations.json"
        wav = bdir / "waivers.json"
        cache_dir = bdir / "cache"
        check("report-files", r.returncode == 0 and obl.is_file() and wav.is_file() and
              cache_dir.is_dir() and any(cache_dir.iterdir()))
        try:
            odoc = json.loads(obl.read_text())
            check("obligations-json", odoc.get("schema_version") == 1 and
                  len(odoc.get("obligations", [])) == 3)
        except Exception as e:
            check("obligations-json", False, str(e))
        # Corrupt every cache entry; verify must ignore corruption and re-solve.
        for cf in cache_dir.iterdir():
            cf.write_text("corrupted cache garbage\n")
        r = run_verify([str(p), "--json"], work)
        d = parse_json(r)
        check("cache-corruption-ignored", r.returncode == 0 and d is not None and
              d["summary"]["proved"] == 3 and d["ok"] is True)
        # --no-cache does not create/need cache.
        shutil.rmtree(bdir)
        r = run_verify([str(p), "--json", "--no-cache"], work)
        check("no-cache", r.returncode == 0 and (work / "build/verify/obligations.json").is_file())

        # 4. --allow-runtime downgrades unknown to runtime and succeeds.
        pu = CONTRACT_DIR / "verify_unknown.agr"
        r = run_verify([str(pu), "--json", "--allow-runtime", "--no-cache"], work)
        d = parse_json(r)
        check("allow-runtime", r.returncode == 0 and d is not None and
              d.get("ok") is True and d["summary"].get("runtime", 0) > 0)
        r = run_verify([str(pu), "--json", "--no-cache"], work)
        check("static-unknown-fails", r.returncode == 1)

        # 5. Soundness mutations must not report proved.
        orig = (CONTRACT_DIR / "requires_pass.agr").read_text()
        mut = orig.replace("requires x >= 0", "requires x >= 10")
        mp = work / "mut_requires.agr"
        mp.write_text(mut)
        r = run_verify([str(mp), "--json", "--no-cache"], work)
        d = parse_json(r)
        check("mutation-requires", d is not None and r.returncode != 0 and
              any(o["status"] != "proved" for o in d["obligations"]) and
              not d["ok"])
        orig = (CONTRACT_DIR / "ensures_pass.agr").read_text()
        mut = orig.replace("result == x + 1", "result == x + 2")
        mp = work / "mut_ensures.agr"
        mp.write_text(mut)
        r = run_verify([str(mp), "--json", "--no-cache"], work)
        d = parse_json(r)
        check("mutation-ensures", d is not None and r.returncode != 0 and
              any(o["kind"] == "ensures" and o["status"] == "failed"
                  for o in d["obligations"]))
        orig = (CONTRACT_DIR / "loop_invariant_pass.agr").read_text()
        mut = orig.replace("i <= n", "i < n")
        mp = work / "mut_invariant.agr"
        mp.write_text(mut)
        r = run_verify([str(mp), "--json", "--no-cache"], work)
        d = parse_json(r)
        check("mutation-invariant", d is not None and r.returncode != 0 and
              any(o["kind"] == "invariant" and o["status"] != "proved"
                  for o in d["obligations"]))

        # 5b. New safety-surface fragments must never be falsely proved:
        #     `?` early-return paths, compound field/index/deref assignment,
        #     and compound locals in loop invariants are either modeled
        #     soundly or reported unknown/failed.
        new_fragments = {
            "try_soundness.agr": (
                'Result[i32, str] half(i32 x) {\n'
                '    return Result[i32, str]::Ok(x);\n'
                '}\n'
                'Result[i32, str] f(i32 x) requires x >= 0; ensures x == old(x);\n'
                '{\n'
                '    x = x + 1;\n'
                '    i32 y = half(x)?;\n'
                '    return Result[i32, str]::Ok(y);\n'
                '}\n'
                'i32 main() { return 0; }\n',
                lambda o: o["status"] in ("unknown", "failed"),
            ),
            "try_false.agr": (
                'Result[i32, str] half(i32 x) {\n'
                '    return Result[i32, str]::Ok(x);\n'
                '}\n'
                'Result[i32, str] f(i32 x) requires x >= 0; ensures false;\n'
                '{\n'
                '    i32 y = half(x)?;\n'
                '    return Result[i32, str]::Ok(y);\n'
                '}\n'
                'i32 main() { return 0; }\n',
                lambda o: o["status"] in ("unknown", "failed"),
            ),
            "compound_field.agr": (
                'struct S { i32 x; }\n'
                'i32 f(i32 x) requires x >= 0; ensures result == x + 5;\n'
                '{\n'
                '    S s = S { x: x };\n'
                '    s.x += 5;\n'
                '    return s.x;\n'
                '}\n'
                'i32 main() { return 0; }\n',
                lambda o: o["status"] in ("unknown", "failed"),
            ),
            "compound_index.agr": (
                'i64 f(i64 x) requires x >= 0; ensures result == x + 1;\n'
                '{\n'
                '    i64[2] a = [x, 0];\n'
                '    a[0] += 1;\n'
                '    return a[0];\n'
                '}\n'
                'i32 main() { return 0; }\n',
                lambda o: o["status"] in ("unknown", "failed"),
            ),
            "compound_deref.agr": (
                'i32 f(&mut i32 r) requires true; ensures result == 1;\n'
                '{\n'
                '    *r += 1;\n'
                '    return 1;\n'
                '}\n'
                'i32 main() { return 0; }\n',
                lambda o: o["status"] in ("unknown", "failed"),
            ),
            "compound_local_loop.agr": (
                'i32 f(i32 n) requires n >= 0; ensures true;\n'
                '{\n'
                '    i32 i = 0;\n'
                '    i32 x = 0;\n'
                '    while (i < n) invariant i >= 0 && i <= n; decreases n - i;\n'
                '    {\n'
                '        x += 5;\n'
                '        i += 1;\n'
                '    }\n'
                '    return x;\n'
                '}\n'
                'i32 main() { return 0; }\n',
                lambda o: o["kind"] == "ensures" and o["status"] == "proved",
            ),
        }
        for fname, (src, pred) in new_fragments.items():
            fp = work / fname
            fp.write_text(src)
            r = run_verify([str(fp), "--json", "--no-cache"], work)
            d = parse_json(r)
            obs = d.get("obligations", []) if d else []
            if fname == "compound_local_loop.agr":
                # The loop invariant/decreases obligations must be proved for
                # the modeled compound local; ensures is vacuously true.
                ok = (d is not None and r.returncode == 0 and obs and
                      all(pred(o) or o["kind"] in ("invariant", "decreases")
                          and o["status"] == "proved" for o in obs) and
                      any(o["kind"] == "invariant" and o["status"] == "proved"
                          for o in obs))
                check("fragment-soundness/" + fname, ok, f"{r.returncode} {obs}")
            else:
                ok = (d is not None and r.returncode == 1 and obs and
                      all(pred(o) for o in obs) and d.get("ok") is False)
                check("fragment-soundness/" + fname, ok, f"{r.returncode} {obs}")
        # Compound local assignment soundness: wrong postcondition fails.
        comp = work / "compound_sound.agr"
        comp.write_text(
            'i32 f(i32 x) requires x >= 0; ensures result == x;\n'
            '{\n'
            '    i32 y = x;\n'
            '    y += 5;\n'
            '    return y;\n'
            '}\n'
            'i32 main() { return 0; }\n')
        r = run_verify([str(comp), "--json", "--no-cache"], work)
        d = parse_json(r)
        check("fragment-soundness/compound_local",
              d is not None and r.returncode == 1 and
              any(o["status"] == "failed" for o in d.get("obligations", [])),
              f"{r.returncode} {d}")

        # 6. Waivers for safe extern "C" and unjustified behavior.
        pffi = ROOT / "tests/ffi/ffi_tour.agr"
        r = run_verify([str(pffi), "--json", "--no-cache"], work)
        d = parse_json(r)
        check("extern-waiver", d is not None and r.returncode == 0 and
              len(d.get("waivers", [])) > 0 and
              all(w.get("justified") for w in d["waivers"]))
        wdoc = json.loads((work / "build/verify/waivers.json").read_text())
        check("waivers-json", wdoc.get("schema_version") == 1 and
              len(wdoc.get("waivers", [])) == len(d["waivers"]))
        pext = ROOT / "tests/ffi/ffi_abi_tour.agr"
        r = run_verify([str(pext), "--json", "--no-cache"], work)
        d = parse_json(r)
        check("extern-waiver-extended-ffi",
              d is not None and r.returncode == 0 and
              len(d.get("waivers", [])) >= 10 and
              all(w.get("justified") for w in d["waivers"]),
              f"{r.returncode} {d}")

        # 7. External solver protocol (argv, stdin SMT, sat/unsat/unknown/timeout).
        solver = work / "fake-solver"
        solver.write_text(
            "#!/bin/sh\n"
            "cat > \"$TMP_SMT_IN\"\n"
            "printf '%s\\n' \"$TMP_VERDICT\"\n"
        )
        solver.chmod(solver.stat().st_mode | stat.S_IXUSR)
        env = dict(os.environ)
        env["TMP_SMT_IN"] = str(work / "solver.smt")
        env["TMP_VERDICT"] = "unsat"
        r = subprocess.run([str(LANG), "verify", str(p), "--solver", str(solver),
                            "--no-cache", "--json"], cwd=str(work),
                           env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=20)
        smt = (work / "solver.smt").read_text() if (work / "solver.smt").is_file() else ""
        d = parse_json(r)
        check("external-unsat", r.returncode == 0 and d is not None and
              d["summary"]["proved"] == 3 and "(check-sat)" in smt and
              "(set-logic QF_LIA)" in smt)
        env["TMP_VERDICT"] = "unknown"
        r = subprocess.run([str(LANG), "verify", str(p), "--solver", str(solver),
                            "--no-cache", "--json"], cwd=str(work),
                           env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=20)
        d = parse_json(r)
        check("external-unknown", r.returncode == 1 and d is not None and
              d["summary"]["unknown"] == 3)
        env["TMP_VERDICT"] = "sat"
        r = subprocess.run([str(LANG), "verify", str(p), "--solver", str(solver),
                            "--no-cache", "--json"], cwd=str(work),
                           env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=20)
        d = parse_json(r)
        check("external-sat", r.returncode == 1 and d is not None and
              d["summary"]["failed"] == 3)
        # Timeout: script sleeps; verify must return promptly with unknown.
        slow = work / "slow-solver"
        slow.write_text("#!/bin/sh\ncat > /dev/null\nsleep 5\n")
        slow.chmod(slow.stat().st_mode | stat.S_IXUSR)
        r = subprocess.run([str(LANG), "verify", str(p), "--solver", str(slow),
                            "--timeout", "100", "--no-cache", "--json"],
                           cwd=str(work), stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True, timeout=10)
        d = parse_json(r)
        check("external-timeout", r.returncode == 1 and d is not None and
              d["summary"]["unknown"] == 3)

        # 8. Compile errors with --json use diagnostics schema; usage errors exit 2.
        bad = ROOT / "tests/conformance/diagnostics/e0333_contract_call.agr"
        r = run_verify([str(bad), "--json", "--no-cache"], work)
        d = parse_json(r)
        check("json-diagnostic", r.returncode == 1 and d is not None and
              d.get("schema_version") == 1 and d["diagnostics"][0]["code"] == "E0333")
        r = run_verify([str(p), "--timeout", "nope"], work)
        check("bad-timeout", r.returncode == 2 and r.stdout == "")
        r = run_verify(["missing.agr"], work)
        check("missing-file", r.returncode == 2)

    print(f"verify: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
