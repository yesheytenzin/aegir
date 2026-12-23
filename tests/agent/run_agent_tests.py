#!/usr/bin/env python3
"""Deterministic agent-ergonomics evaluation harness (offline, no LLM calls).

Each scenario encodes a workflow or failure mode agents hit in this repository,
tracks lesson categories from .agents/skills/learn-from-mistakes/lessons.md,
and asserts machine-readable output, determinism, and safe non-mutating checks.
"""
from __future__ import annotations
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
LANG = pathlib.Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "build/release/aegir"
VERSION = (ROOT / "VERSION").read_text().strip()
PASS = 0
FAIL = 0
COVERED: set[str] = set()


def check(name, cond, detail="", lessons=()):
    global PASS, FAIL
    COVERED.update(lessons)
    if cond:
        PASS += 1
        print(f"PASS agent/{name}")
    else:
        FAIL += 1
        print(f"FAIL agent/{name}" + (f": {detail}" if detail else ""))


def run(args, cwd=None, env=None, timeout=30, inp=None):
    e = os.environ.copy()
    e.setdefault("NO_COLOR", "1")
    if env:
        e.update(env)
    return subprocess.run([str(LANG), *args], cwd=str(cwd) if cwd else None,
                          input=inp, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=timeout, env=e)


def parse_json(data):
    try:
        return json.loads(data.decode("utf-8"))
    except Exception:
        return None


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    with tempfile.TemporaryDirectory(prefix="aegir-agent-") as td:
        work = pathlib.Path(td)
        # 1. One documented gate command mirrored across docs/CI/Makefile.
        makefile = (ROOT / "Makefile").read_text()
        ci = (ROOT / "scripts/ci-local.sh").read_text()
        readme = (ROOT / "README.md").read_text()
        contrib = (ROOT / "CONTRIBUTING.md").read_text()
        gate_ok = ("gate:" in makefile and "scripts/ci-local.sh" in makefile and
                   os.access(ROOT / "scripts/ci-local.sh", os.X_OK) and
                   "make gate" in readme and "make gate" in contrib and
                   "make spec-check" in ci and "ci-local: OK" in ci)
        check("gate-command", gate_ok, "make gate/scripts/ci-local.sh not mirrored",
              lessons=("L001", "L007"))

        # 2. version --json is stable and versioned.
        r1 = run(["version", "--json"])
        r2 = run(["version", "--json"])
        d = parse_json(r1.stdout)
        check("version-json-schema", r1.returncode == 0 and d is not None and
              d.get("schema_version") == 1 and d.get("version") == VERSION and
              d.get("compiler") == f"aegir {VERSION}" and r1.stdout == r2.stdout,
              r1.stdout.decode(errors="replace"), lessons=("L004", "L007"))

        # 3. Uniform diagnostics JSON: check --json exact fields/spans/help.
        bad = work / "bad.agr"
        bad.write_text("i32 main() {\n    i32 x = true;\n    return 0;\n}\n")
        c1 = run(["check", str(bad), "--json"])
        c2 = run(["check", str(bad), "--json"])
        cd = parse_json(c1.stdout)
        ok = (c1.returncode == 1 and cd is not None and cd.get("schema_version") == 1 and
              len(cd.get("diagnostics", [])) == 1 and c1.stdout == c2.stdout)
        if ok:
            diag = cd["diagnostics"][0]
            ok = ({"severity", "code", "message", "spans", "notes", "help"} <= set(diag) and
                  diag["code"] == "E0304" and diag["severity"] == "error" and
                  diag["help"] == "see docs/reference/errors.md#E0304")
            sp = diag["spans"][0]
            ok = ok and {"file", "start", "end", "line", "col", "endLine", "endCol"} <= set(sp)
            if ok:
                src = bad.read_bytes()
                ok = sp["start"] <= sp["end"] <= len(src) and sp["line"] == 2
                ok = ok and sp["col"] == 13 and src[sp["start"]:sp["end"]] == b"t"
        check("uniform-diagnostics", ok, c1.stdout.decode(errors="replace"),
              lessons=("L003", "L007", "L014"))

        # 4. run --json captures program output deterministically (VM + native).
        hello = work / "hello.agr"
        hello.write_text('i32 main() {\n    print_str("hi");\n    print_nl();\n    return 0;\n}\n')
        rj1 = run(["run", "--json", str(hello)])
        rj2 = run(["run", "--json", str(hello)])
        rjd = parse_json(rj1.stdout)
        ok = (rj1.returncode == 0 and rjd is not None and rjd.get("schema_version") == 1 and
              rjd.get("ok") is True and rjd.get("exit_code") == 0 and
              rjd.get("stdout") == "hi\n" and rjd.get("stderr") == "" and
              rjd.get("diagnostics") == [] and rj1.stdout == rj2.stdout)
        rn = run(["run", "--release", "--json", str(hello)])
        rnd = parse_json(rn.stdout)
        ok = ok and rn.returncode == 0 and rnd == rjd
        check("run-json-deterministic", ok, rj1.stdout.decode(errors="replace") + rn.stderr.decode(errors="replace"),
              lessons=("L002", "L007"))

        # 5. Structured fixes shared by lint and fix; idempotent + compile-clean.
        mig = work / "mig.agr"
        mig.write_text('import os;\n\ni32 main() {\n'
                       '    i32 x = 1;\n'
                       '    i32 y = x as i32;\n'
                       '    chan c = os_channel_create(1);\n'
                       '    os_channel_close(c);\n'
                       '    print_i32(y); print_nl();\n'
                       '    return 0;\n'
                       '}\n')
        l1 = run(["lint", str(mig), "--json"])
        l2 = run(["lint", str(mig), "--json"])
        ld = parse_json(l1.stdout)
        ok = (l1.returncode == 1 and ld is not None and ld.get("schema_version") == 1 and
              l1.stdout == l2.stdout and
              all({"severity", "code", "message", "spans", "notes", "help"} <= set(x)
                  for x in ld.get("diagnostics", [])) and
              any(x["code"] == "W0200" and "fix" in x for x in ld.get("diagnostics", [])))
        check("lint-json-uniform", ok, l1.stdout.decode(errors="replace"),
              lessons=("L014",))
        before = sha(mig)
        f1 = run(["fix", str(mig), "--check", "--json"])
        f2 = run(["fix", str(mig), "--check", "--json"])
        fd = parse_json(f1.stdout)
        ok = (f1.returncode == 1 and sha(mig) == before and f1.stdout == f2.stdout and
              fd is not None and fd.get("schema_version") == 1 and fd.get("changed") is True and
              fd["files"][0]["changed"] is True and fd["files"][0]["fixes"] >= 2)
        check("fix-check-nonmutating", ok, f1.stdout.decode(errors="replace"),
              lessons=("L002", "L007"))
        f3 = run(["fix", str(mig), "--json"])
        fd3 = parse_json(f3.stdout)
        ok = (f3.returncode == 0 and fd3 is not None and fd3.get("changed") is True and
              "os_channel_" not in mig.read_text() and " as i32" not in mig.read_text())
        check("fix-applies", ok, f3.stdout.decode(errors="replace"), lessons=("L001",))
        lint_after = run(["lint", str(mig)])
        run_after = run(["run", str(mig)])
        f4 = run(["fix", str(mig), "--json"])
        fd4 = parse_json(f4.stdout)
        ok = (lint_after.returncode == 0 and run_after.returncode == 0 and
              "1\n" in run_after.stdout.decode() and f4.returncode == 0 and
              fd4 is not None and fd4.get("changed") is False)
        check("fix-idempotent-compiles", ok, lint_after.stderr.decode(errors="replace"),
              lessons=("L001", "L009"))

        # 6. Preflight failure: parse/type errors skip safely with no partial writes.
        pbad = work / "parse.agr"
        pbad.write_text("i32 main() { i32 x = ; }\n")
        keep = work / "keep.agr"
        keep.write_text('import os;\ni32 main() { chan c = os_channel_create(1); os_channel_close(c); return 0; }\n')
        h = sha(keep)
        pf = run(["fix", str(keep), str(pbad), "--json"])
        pd = parse_json(pf.stdout)
        ok = (pf.returncode == 1 and sha(keep) == h and pd is not None and
              pd.get("schema_version") == 1 and pd["diagnostics"][0]["code"] == "E0203")
        check("fix-preflight-safe", ok, pf.stdout.decode(errors="replace"),
              lessons=("L003", "L007"))

        # 7. Check modes never mutate; suggestion behavior for near-miss commands/flags.
        h = sha(hello)
        run(["check", str(hello)])
        run(["fmt", "--check", str(hello)])
        run(["lint", str(hello)])
        run(["fix", "--check", str(hello)])
        check("check-modes-nonmutating", sha(hello) == h, lessons=("L002",))
        u1 = run(["chek"])
        u2 = run(["check", str(hello), "--jsn"])
        ok = (u1.returncode == 2 and "did you mean 'check'" in u1.stderr.decode() and
              u2.returncode == 2 and "did you mean '--json'" in u2.stderr.decode())
        check("unknown-suggestions", ok, u1.stderr.decode() + u2.stderr.decode(),
              lessons=("L004",))

        # 8. Deterministic emission and cache/--no-cache equivalence.
        ec1 = run(["build", "--emit=c", str(hello)])
        ec2 = run(["build", "--emit=c", str(hello)])
        ei1 = run(["build", "--emit=ir", str(hello)])
        ei2 = run(["build", "--emit=ir", str(hello)])
        ok = (ec1.returncode == 0 and ec1.stdout == ec2.stdout and ec1.stdout and
              ei1.returncode == 0 and ei1.stdout == ei2.stdout and ei1.stdout and
              b"ir version 9" in ei1.stdout)
        check("emit-deterministic", ok, lessons=("L009", "L012"))
        pkg = work / "pkg"
        pkg.mkdir()
        (pkg / "main.agr").write_text('i32 main() { print_str("pkg"); print_nl(); return 0; }\n')
        (pkg / "lang.toml").write_text('name = "agent_pkg"\nversion = "0.1.0"\nentry = "main.agr"\n')
        cdir = work / "cache"
        env = {"LANG_CACHE": str(cdir)}
        b1 = run(["build", "-o", str(work / "b1")], cwd=pkg, env=env)
        b2 = run(["build", "-o", str(work / "b2")], cwd=pkg, env=env)
        b3 = run(["build", "--no-cache", "-o", str(work / "b3")], cwd=pkg, env=env)
        ok = (b1.returncode == b2.returncode == b3.returncode == 0 and
              sha(work / "b1") == sha(work / "b2") == sha(work / "b3"))
        check("cache-no-cache-equivalence", ok, b1.stderr.decode() + b3.stderr.decode(),
              lessons=("L006", "L013"))

        # 9. Bounded failure: per-test timeout kills the child and reports JSON.
        hang = work / "hang.agr"
        hang.write_text("i32 main() { while (true) { i32 x = 1; } return 0; }\n")
        tr = run(["test", str(hang), "--json"], env={"LANG_TEST_TIMEOUT_MS": "100"}, timeout=10)
        td_json = parse_json(tr.stdout)
        check("bounded-test-timeout", tr.returncode == 1 and td_json is not None and
              td_json["tests"][0]["reason"] == "timeout",
              tr.stdout.decode(errors="replace"), lessons=("L003", "L007"))

        # 10. Complexity inventory is machine-readable and within budgets.
        cr = subprocess.run([sys.executable, str(ROOT / "tools/complexity-report.py"),
                             "--json", "--check"], cwd=ROOT,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            cdoc = json.loads(cr.stdout.strip().splitlines()[-1])
        except Exception:
            cdoc = None
        check("complexity-report", cr.returncode == 0 and cdoc is not None and
              cdoc.get("schema_version") == 1 and
              cdoc["metrics"]["keywords"] <= cdoc["metrics"]["budgets"]["max_keywords"] and
              cdoc["metrics"]["prelude_items"] <= cdoc["metrics"]["budgets"]["max_prelude_items"],
              cr.stderr, lessons=("L010", "L014"))

        # 11. Lessons registry coverage: every active lesson category is mapped to
        # a scenario or an explicit process check.
        lessons_text = (ROOT / ".agents/skills/learn-from-mistakes/lessons.md").read_text()
        active = re.findall(r"^### (L\d{3}) ", lessons_text, re.M)
        process_mapped = {"L005", "L008", "L011", "L013"}
        missing = [lid for lid in active if lid not in COVERED and lid not in process_mapped]
        check("lessons-coverage", not missing and bool(active), f"unmapped={missing}",
              lessons=tuple(active))

    print(f"agent: {PASS} passed, {FAIL} failed")
    return 1 if FAIL else 0


if __name__ == "__main__":
    raise SystemExit(main())
