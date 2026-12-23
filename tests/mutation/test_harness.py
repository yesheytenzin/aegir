#!/usr/bin/env python3
"""Tests for the deterministic mutation harness itself."""
from __future__ import annotations

import os
import pathlib
import stat
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import run_mutation_tests as mh  # noqa: E402

PYTHON = os.environ.get("PYTHON", sys.executable)
LANG = pathlib.Path(
    sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].startswith("-")
    else os.environ.get("LANG_BIN", ROOT / "build/release/aegir")
).resolve()

passed = 0
failed = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS mutation-harness/{name}")
    else:
        failed += 1
        print(f"FAIL mutation-harness/{name}" + (f": {detail}" if detail else ""))


def run_cli(args: list[str], timeout: float = 120.0) -> subprocess.CompletedProcess:
    return subprocess.run(
        [PYTHON, str(HERE / "run_mutation_tests.py"), *args],
        cwd=str(ROOT),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        timeout=timeout,
    )


def write_fixtures(directory: pathlib.Path) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "pass.agr").write_text(
        "// expect: 7\n"
        "i32 main() {\n"
        "    print_i32(7); print_nl();\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    (directory / "pass_exit.agr").write_text(
        "// expect-exit: 0\n"
        "i32 main() { return 0; }\n",
        encoding="utf-8",
    )
    (directory / "trap.agr").write_text(
        "// expect: before\n"
        "// expect-exit: 101\n"
        "// expect-stderr: runtime error[R0001]: division by zero\n"
        "i32 main() {\n"
        "    i32 z = 0;\n"
        "    print_str(\"before\"); print_nl();\n"
        "    i32 x = 1 / z;\n"
        "    return x;\n"
        "}\n",
        encoding="utf-8",
    )
    (directory / "bad.agr").write_text(
        "// expect-error: E0304\n"
        "// expect-error-span: 4:13-4:14\n"
        "i32 main() {\n"
        "    i32 x = true;\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )


def fake_runner(directory: pathlib.Path, name: str, body: str) -> pathlib.Path:
    path = directory / name
    path.write_text("#!/bin/sh\n" + body, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return path


def main() -> int:
    if not LANG.is_file() or not os.access(LANG, os.X_OK):
        print(f"mutation-harness: aegir binary not executable: {LANG}",
              file=sys.stderr)
        return 2

    # 1. Structured default mutant set is unique, deterministic, and covers
    #    program mutants plus all conformance directive kinds used here.
    default = mh.build_mutants(mh.DEFAULT_CORPUS, focused=True,
                               include_curated=True)
    default_again = mh.build_mutants(mh.DEFAULT_CORPUS, focused=True,
                                     include_curated=True)
    ids = [m.id for m in default]
    kinds = {m.kind for m in default}
    required_kinds = {
        "expect-output", "expect-exit", "expect-error-code",
        "expect-error-span", "expect-stderr", "expect-trap-location",
        "source-output", "source-trap", "source-diagnostic-fix",
    }
    check("default-mutants", len(default) >= 50 and len(set(ids)) == len(ids),
          f"count={len(default)} unique={len(set(ids))}")
    check("deterministic-order", default == default_again)
    check("directive-and-source-kinds",
          required_kinds.issubset(kinds),
          f"missing={sorted(required_kinds - kinds)}")

    # 2. Mutants apply cleanly to current corpus text (guards against stale
    #    offsets/fragments and no-op mutations).
    apply_ok = True
    apply_detail = ""
    for m in default:
        text = (mh.DEFAULT_CORPUS / m.relpath).read_text(encoding="utf-8")
        mutated = m.apply(text)
        if mutated == text:
            apply_ok = False
            apply_detail = f"{m.id}: mutation was a no-op"
            break
        if not (0 <= m.start <= m.end <= len(text)):
            apply_ok = False
            apply_detail = f"{m.id}: invalid mutation span"
            break
    check("mutant-application", apply_ok, apply_detail)

    # 3. Full corpus selection is deterministic, a superset of the focused set,
    #    and mutates every test that declares a supported expectation.
    full = mh.build_mutants(mh.DEFAULT_CORPUS, focused=False,
                            include_curated=True)
    full_again = mh.build_mutants(mh.DEFAULT_CORPUS, focused=False,
                                  include_curated=True)
    full_ids = {m.id for m in full}
    check("full-corpus-deterministic",
          full == full_again and len(full) >= 300 and
          set(ids).issubset(full_ids),
          f"full={len(full)} default={len(default)}")
    missing_directive = []
    for path in sorted((mh.DEFAULT_CORPUS).rglob("*.agr")):
        rel = path.relative_to(mh.DEFAULT_CORPUS).as_posix()
        text = path.read_text(encoding="utf-8")
        if ("// expect-error:" in text or "// expect-exit:" in text or
                "// expect:" in text or "// expect-stderr:" in text):
            if not any(m.relpath == rel for m in full):
                missing_directive.append(rel)
    check("full-covers-directives", not missing_directive,
          f"missing={missing_directive[:5]}")

    # 4. Result classification: killed/survived/unexpected-failure.
    check("classify-killed",
          mh.classify_result(
              1, "FAIL /tmp/x.agr: stdout mismatch\n0 passed, 1 failed\n",
              "stdout mismatch") == "killed")
    check("classify-survived",
          mh.classify_result(0, "PASS /tmp/x.agr\n", "stdout mismatch") == "survived")
    check("classify-wrong-reason",
          mh.classify_result(
              1, "FAIL /tmp/x.agr: diagnostic mismatch\n",
              "stdout mismatch") == "unexpected-failure")
    check("classify-usage-error",
          mh.classify_result(2, "FAIL /tmp/x.agr: bogus\n",
                             "stdout mismatch") == "unexpected-failure")

    # 5. CLI list output is deterministic and reflects the mutant set.
    list1 = run_cli(["--list"])
    list2 = run_cli(["--list"])
    list_lines = [line for line in list1.stdout.splitlines() if line]
    check("cli-list-deterministic",
          list1.returncode == 0 and list1.stdout == list2.stdout and
          len(list_lines) == len(default),
          f"rc={list1.returncode} lines={len(list_lines)}")

    with tempfile.TemporaryDirectory(prefix="aegir-mutation-selftest-") as td:
        tmp = pathlib.Path(td)
        fixtures = tmp / "corpus"
        write_fixtures(fixtures)

        # 6. End-to-end on synthetic fixtures: baseline must pass and every
        #    program/diagnostic mutation must be detected by the real runner.
        r = run_cli(["--lang", str(LANG), "--corpus", str(fixtures)])
        base = mh.build_mutants(fixtures, focused=False, include_curated=False)
        check("fixture-mutations-generated", len(base) >= 6,
              f"count={len(base)}")
        check("fixture-mutations-killed",
              r.returncode == 0 and "survived=0" in r.stdout and
              f"killed={len(base)}" in r.stdout,
              f"rc={r.returncode} stdout={r.stdout[-240:]!r} "
              f"stderr={r.stderr[-240:]!r}")

        # 7. A runner that always reports success exposes surviving mutants
        #    and makes the harness fail (no silent pass).
        never_fail = fake_runner(
            tmp, "always-pass.sh",
            'echo "PASS $1"\n'
            'echo "1 passed, 0 failed, 0 skipped"\n'
            'exit 0\n')
        r = run_cli(["--lang", str(LANG), "--runner", str(never_fail),
                     "--corpus", str(fixtures)])
        check("survivor-detection",
              r.returncode == 1 and "survived" in r.stdout and
              "killed=0" in r.stdout,
              f"rc={r.returncode} stdout={r.stdout[-200:]!r}")

        # 8. A runner that fails the baseline is an environment/corpus error,
        #    not a set of killed mutants.
        always_fail = fake_runner(
            tmp, "always-fail.sh",
            'echo "FAIL $1: synthetic baseline failure" >&2\n'
            'exit 1\n')
        r = run_cli(["--lang", str(LANG), "--runner", str(always_fail),
                     "--corpus", str(fixtures)])
        check("baseline-failure-reported",
              r.returncode == 2 and "baseline" in r.stdout,
              f"rc={r.returncode} stdout={r.stdout[:200]!r}")

    # 9. Usage and environment errors.
    r = run_cli(["--help"])
    check("help", r.returncode == 0 and "mutation" in r.stdout)
    r = run_cli(["--lang", str(ROOT / "build/no-such-lang")])
    check("missing-lang", r.returncode == 2 and "aegir binary" in r.stderr,
          f"rc={r.returncode} stderr={r.stderr[:160]!r}")
    r = run_cli(["--bogus-option"])
    check("unknown-option", r.returncode == 2,
          f"rc={r.returncode}")
    r = run_cli(["--lang", str(LANG), "--corpus", str(ROOT / "tests/no-such-corpus")])
    check("missing-corpus", r.returncode == 2 and "corpus directory" in r.stderr,
          f"rc={r.returncode} stderr={r.stderr[:160]!r}")

    print(f"mutation-harness: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
