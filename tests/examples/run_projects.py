#!/usr/bin/env python3
"""Test the multi-file example projects in examples/projects.

Every project has lang.toml, main.agr, modules, optional *_test.agr unit tests
with `// expect:` lines, and golden cases in tests/:

    NAME.args   program arguments, one per line
    NAME.out    expected standard output
    NAME.exit   expected exit code when it is not 0

Cases run from the project directory on the VM, the reference interpreter and
the C, native and LLVM backends.
"""

import argparse
import concurrent.futures
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROJECTS = ROOT / "examples" / "projects"
TIMEOUT = 120


def run(cmd, cwd):
    result = subprocess.run([str(c) for c in cmd], cwd=cwd, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, timeout=TIMEOUT)
    return result.returncode, result.stdout, result.stderr.decode(errors="replace")


def check_sources(aegir, project):
    """Formatting, lint and unit tests; returns failure messages."""
    failures = []
    for source in sorted(project.glob("*.agr")):
        for command in (["fmt", "--check"], ["lint"]):
            code, _, err = run([aegir, *command, source.name], project)
            if code != 0:
                failures.append(f"{command[0]} {source.name}: {err.strip()[:400]}")
        if source.name.endswith("_test.agr"):
            code, out, _ = run([ROOT / "tests/run-tests.sh", "--ref", "--native", source, aegir], ROOT)
            if code != 0:
                failures.append(f"{source.name}: {out.decode(errors='replace').strip()[:800]}")
    return failures


def engines(aegir, project, tmp):
    """Commands that run the project, by engine name."""
    main = project / "main.agr"
    commands = {
        "vm": [aegir, "run", main, "--"],
        "reference": [sys.executable, ROOT / "tools/reference/refinterp.py", "run", main, "--"],
    }
    backends = ["c", "native"] + (["llvm"] if shutil.which("clang") else [])
    for backend in backends:
        binary = tmp / f"{project.name}-{backend}"
        code, _, err = run([aegir, "build", f"--backend={backend}", "--no-cache", main,
                            "-o", binary], tmp)
        if code != 0:
            raise RuntimeError(f"{backend} build failed: {err.strip()[:800]}")
        commands[backend] = [binary]
    return commands


def run_case(commands, project, case, update):
    arguments = case.read_text().splitlines()
    golden, exit_file = case.with_suffix(".out"), case.with_suffix(".exit")
    if update:
        code, out, _ = run(commands["vm"] + arguments, project)
        golden.write_bytes(out)
        exit_file.unlink(missing_ok=True)
        if code != 0:
            exit_file.write_text(f"{code}\n")
    want_code = int(exit_file.read_text()) if exit_file.exists() else 0
    failures = []
    for engine, command in commands.items():
        code, out, err = run(command + arguments, project)
        if code != want_code:
            failures.append(f"{case.stem} on {engine}: exit {code}, expected {want_code}: {err.strip()[:300]}")
        if out != golden.read_bytes():
            failures.append(f"{case.stem} on {engine}: output differs from {golden.name}: {out[:300]!r}")
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("aegir")
    parser.add_argument("--only", help="run one project")
    parser.add_argument("--update", action="store_true", help="rewrite golden files from the VM")
    parser.add_argument("--jobs", type=int, default=3)
    args = parser.parse_args()
    aegir = pathlib.Path(args.aegir).resolve()
    failed = 0
    for manifest in sorted(PROJECTS.glob("*/lang.toml")):
        project = manifest.parent
        if args.only and project.name != args.only:
            continue
        with tempfile.TemporaryDirectory(prefix="aegir-projects.") as tmp:
            failures = check_sources(aegir, project)
            cases = sorted((project / "tests").glob("*.args"))
            commands = engines(aegir, project, pathlib.Path(tmp))
            with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
                for result in pool.map(lambda c: run_case(commands, project, c, args.update), cases):
                    failures += result
        for failure in failures:
            print(f"projects: FAIL {project.name}: {failure}", file=sys.stderr)
        if failures:
            failed += 1
        else:
            print(f"projects: OK {project.name} ({len(cases)} cases on {', '.join(commands)})")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
