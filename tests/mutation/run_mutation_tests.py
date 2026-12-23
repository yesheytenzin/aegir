#!/usr/bin/env python3
"""Deterministic mutation harness for the conformance/negative corpus.

Each mutant perturbs a corpus program or an expectation directive and must make
tests/run-tests.sh fail for the expected reason. Mutations are fixed and
ordered; no randomness is used. Default mode covers a focused representative
subset plus curated program mutants; --full mutates every conformance test.
Tests for this harness live in tests/mutation/test_harness.py.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass

ROOT = pathlib.Path(__file__).resolve().parents[2]
DEFAULT_CORPUS = ROOT / "tests/conformance"
DEFAULT_RUNNER = ROOT / "tests/run-tests.sh"
DEFAULT_LANG = ROOT / "build/release/aegir"


class MutationError(RuntimeError):
    """Raised when a mutation specification does not match the corpus."""


@dataclass(frozen=True)
class Mutant:
    id: str
    kind: str
    relpath: str
    description: str
    start: int
    end: int
    original: str
    replacement: str
    expected_failure: str

    def apply(self, text: str) -> str:
        if text[self.start:self.end] != self.original:
            raise MutationError(
                f"{self.id}: source fragment no longer matches at "
                f"{self.start}..{self.end}"
            )
        return text[:self.start] + self.replacement + text[self.end:]


@dataclass(frozen=True)
class CuratedSourceMutation:
    relpath: str
    kind: str
    old: str
    new: str
    expected_failure: str
    description: str


# Focused representative subset (one or more per conformance area, including
# output, exit-code, trap, stderr, negative diagnostic, and unchecked tests).
FOCUSED_FILES = [
    "syntax/hello.agr",
    "types/arithmetic.agr",
    "types/structs.agr",
    "semantics/assignment.agr",
    "semantics/exit_code_low8.agr",
    "memory/moves.agr",
    "concurrency/spawn_join_order.agr",
    "contracts/requires_pass.agr",
    "stdlib/vec.agr",
    "stdlib/io_testing.agr",
    "optimizer/check_elision.agr",
    "runtime/trap_div_zero.agr",
    "safety/unchecked_block.agr",
    "diagnostics/e0304_initializer_mismatch.agr",
    "diagnostics/e0307_non_bool_condition.agr",
    "diagnostics/e0312_missing_return.agr",
    "diagnostics/e0317_literal_out_of_range.agr",
    "diagnostics/e0325_non_exhaustive_match.agr",
    "diagnostics/e0350_unchecked_control.agr",
    "diagnostics/e0401_use_after_move.agr",
    "diagnostics/e0404_mutation_through_immutable_ref.agr",
    "ffi/e0330_bad_abi.agr",
]

# Curated program mutants: each replacement has a deterministic observable
# effect (stdout, trap/exit, or diagnostic) on the repository corpus.
CURATED_SOURCE_MUTATIONS = [
    CuratedSourceMutation(
        "syntax/hello.agr", "source-output",
        '"hello, world!"', '"mutated hello"',
        "stdout mismatch", "change printed greeting"),
    CuratedSourceMutation(
        "types/arithmetic.agr", "source-output",
        "print_i32(a + b);", "print_i32(a - b);",
        "stdout mismatch", "change addition to subtraction"),
    CuratedSourceMutation(
        "types/structs.agr", "source-output",
        "p.x = 10;", "p.x = 11;",
        "stdout mismatch", "change field assignment value"),
    CuratedSourceMutation(
        "semantics/assignment.agr", "source-output",
        "x = x + 1;", "x = x + 2;",
        "stdout mismatch", "change assignment increment"),
    CuratedSourceMutation(
        "semantics/compound_assignment.agr", "source-output",
        "p.x += d;", "p.x -= d;",
        "stdout mismatch", "flip compound assignment operator"),
    CuratedSourceMutation(
        "memory/moves.agr", "source-output",
        "Token a = Token { id: 1 };", "Token a = Token { id: 9 };",
        "stdout mismatch", "change moved token id"),
    CuratedSourceMutation(
        "concurrency/spawn_join_order.agr", "source-output",
        "chan_send(c, v);", "chan_send(c, v + 1);",
        "stdout mismatch", "change sent channel value"),
    CuratedSourceMutation(
        "contracts/requires_pass.agr", "source-output",
        "print_i32(add(3, 4));", "print_i32(add(5, 6));",
        "stdout mismatch", "change contract-test call arguments"),
    CuratedSourceMutation(
        "stdlib/vec.agr", "source-output",
        "for (i32 i = 0; i < 10; i = i + 1) {",
        "for (i32 i = 0; i < 9; i = i + 1) {",
        "stdout mismatch", "shorten vec push loop"),
    CuratedSourceMutation(
        "optimizer/check_elision.agr", "source-output",
        "print_i32(a[3]);", "print_i32(a[2]);",
        "stdout mismatch", "change optimized array index"),
    CuratedSourceMutation(
        "runtime/trap_div_zero.agr", "source-trap",
        "i32 x = 1 / z;", "i32 x = 1 + z;",
        "exit 1, expected 101", "remove division-by-zero trap"),
    CuratedSourceMutation(
        "safety/unchecked_block.agr", "source-output",
        "z = z + 12;", "z = z + 13;",
        "stdout mismatch", "change unchecked-block mutation"),
    CuratedSourceMutation(
        "diagnostics/e0304_initializer_mismatch.agr", "source-diagnostic-fix",
        "i32 x = true;", "i32 x = 1;",
        "check exit 0, expected 1", "fix initializer type mismatch"),
    CuratedSourceMutation(
        "diagnostics/e0307_non_bool_condition.agr", "source-diagnostic-fix",
        "if (x) { return 1; }", "if (x == 1) { return 1; }",
        "check exit 0, expected 1", "fix non-bool condition"),
    CuratedSourceMutation(
        "diagnostics/e0312_missing_return.agr", "source-diagnostic-fix",
        "i32 main() {\n}", "i32 main() {\n    return 0;\n}",
        "check exit 0, expected 1", "add missing return"),
    CuratedSourceMutation(
        "diagnostics/e0317_literal_out_of_range.agr", "source-diagnostic-fix",
        "2147483648", "2147483647",
        "check exit 0, expected 1", "bring literal into range"),
    CuratedSourceMutation(
        "diagnostics/e0325_non_exhaustive_match.agr", "source-diagnostic-fix",
        "E::A => { }\n    }", "E::A => { }\n        E::B => { }\n    }",
        "check exit 0, expected 1", "add missing match arm"),
    CuratedSourceMutation(
        "diagnostics/e0350_unchecked_control.agr", "source-diagnostic-fix",
        'unchecked "proof:\\n" {', 'unchecked "proof: fixed" {',
        "check exit 0, expected 1", "replace unprintable unchecked annotation"),
    CuratedSourceMutation(
        "diagnostics/e0401_use_after_move.agr", "source-diagnostic-fix",
        "Point q = p;", "Point q = Point { x: 1 };",
        "check exit 0, expected 1", "remove move of p"),
    CuratedSourceMutation(
        "diagnostics/e0404_mutation_through_immutable_ref.agr",
        "source-diagnostic-fix",
        "void f(&Point p) {", "void f(&mut Point p) {",
        "check exit 0, expected 1", "change immutable reference to mutable"),
    CuratedSourceMutation(
        "ffi/e0330_bad_abi.agr", "source-diagnostic-fix",
        'extern "Rust" i32 f(i32 x);', 'extern "C" i32 f(i32 x);',
        "check exit 0, expected 1", "replace unsupported FFI ABI with C"),
]

RE_DIAG = re.compile(r"^(\d+):(\d+)-(\d+):(\d+)$")
RE_TRAP_LOC = re.compile(r"^(\d+):(\d+)(.*)$")


def _split_line(raw: str) -> tuple[str, str]:
    if raw.endswith("\r\n"):
        return raw[:-2], "\r\n"
    if raw.endswith("\n"):
        return raw[:-1], "\n"
    return raw, ""


def header_directives(text: str) -> list[tuple[int, int, str]]:
    """Return (start, end, line) for comment/blank lines before the program."""
    out: list[tuple[int, int, str]] = []
    offset = 0
    first = True
    for raw in text.splitlines(keepends=True):
        content, _ = _split_line(raw)
        check = content
        if first:
            check = check.lstrip("\ufeff")
            first = False
        if check.strip() == "":
            offset += len(raw)
            continue
        if not check.startswith("//"):
            break
        out.append((offset, offset + len(content), content))
        offset += len(raw)
    return out


def _directive_rest(line: str, prefix: str) -> str | None:
    if not line.startswith(prefix):
        return None
    return line[len(prefix):]


def _replace_value(rest: str, new_value: str) -> str:
    lead = rest[: len(rest) - len(rest.lstrip(" \t"))]
    return lead + new_value


def _first_directive(hdr: list[tuple[int, int, str]], prefix: str):
    for start, end, line in hdr:
        rest = _directive_rest(line, prefix)
        if rest is not None:
            return start, end, line, rest
    return None


def _mutant_for_line(relpath: str, kind: str, description: str,
                     start: int, end: int, line: str,
                     new_line: str, expected: str) -> Mutant:
    if new_line == line:
        raise MutationError(f"{relpath}::{kind}: mutation did not change line")
    return Mutant(
        id=f"{relpath}::{kind}",
        kind=kind,
        relpath=relpath,
        description=description,
        start=start,
        end=end,
        original=line,
        replacement=new_line,
        expected_failure=expected,
    )


def directive_mutations(relpath: str, text: str) -> list[Mutant]:
    hdr = header_directives(text)
    if not hdr:
        return []
    out: list[Mutant] = []

    exit_directive = _first_directive(hdr, "// expect-exit:")
    is_trap = False
    if exit_directive is not None:
        is_trap = exit_directive[3].strip() == "101"

    entry = _first_directive(hdr, "// expect:")
    if entry is not None:
        start, end, line, rest = entry
        # Append to the expected value so the runner compares a different stdout.
        new_line = line + "MUTATED"
        out.append(_mutant_for_line(
            relpath, "expect-output", "mutate expected stdout",
            start, end, line, new_line, "stdout mismatch"))

    if exit_directive is not None:
        start, end, line, rest = exit_directive
        value = rest.strip()
        new_value = "1" if value == "0" else "0"
        new_line = line[: len("// expect-exit:")] + _replace_value(rest, new_value)
        out.append(_mutant_for_line(
            relpath, "expect-exit", "mutate expected exit code",
            start, end, line, new_line, "exit "))

    error_entry = _first_directive(hdr, "// expect-error:")
    if error_entry is not None:
        start, end, line, rest = error_entry
        code = rest.strip()
        new_code = "E0305" if code == "E0304" else "E0304"
        new_line = line[: len("// expect-error:")] + _replace_value(rest, new_code)
        out.append(_mutant_for_line(
            relpath, "expect-error-code", f"replace expected {code} with {new_code}",
            start, end, line, new_line, "diagnostic mismatch"))

    span_entry = _first_directive(hdr, "// expect-error-span:")
    if span_entry is not None:
        start, end, line, rest = span_entry
        value = rest.strip()
        match = RE_DIAG.match(value)
        if match is not None:
            line_no = int(match.group(1)) + 1
            new_value = f"{line_no}:{match.group(2)}-{match.group(3)}:{match.group(4)}"
            new_line = line[: len("// expect-error-span:")] + _replace_value(rest, new_value)
            out.append(_mutant_for_line(
                relpath, "expect-error-span", "shift expected diagnostic line",
                start, end, line, new_line, "diagnostic mismatch"))

    stderr_entry = _first_directive(hdr, "// expect-stderr:")
    if stderr_entry is not None:
        start, end, line, rest = stderr_entry
        new_line = line + "MUTATED"
        reason = "trap stderr mismatch" if is_trap else "stderr mismatch"
        out.append(_mutant_for_line(
            relpath, "expect-stderr", "mutate expected stderr",
            start, end, line, new_line, reason))

    loc_entry = _first_directive(hdr, "// expect-trap-location:")
    if loc_entry is not None:
        start, end, line, rest = loc_entry
        value = rest.strip()
        match = RE_TRAP_LOC.match(value)
        if match is not None:
            line_no = int(match.group(1)) + 1
            new_value = f"{line_no}:{match.group(2)}{match.group(3)}"
            new_line = line[: len("// expect-trap-location:")] + _replace_value(rest, new_value)
            out.append(_mutant_for_line(
                relpath, "expect-trap-location", "shift expected trap frame location",
                start, end, line, new_line, "trap stderr mismatch"))

    frames_entry = _first_directive(hdr, "// expect-trap-frames:")
    if frames_entry is not None:
        start, end, line, rest = frames_entry
        value = rest.strip()
        if value.isdigit():
            new_line = (line[: len("// expect-trap-frames:")]
                        + _replace_value(rest, str(int(value) + 1)))
            out.append(_mutant_for_line(
                relpath, "expect-trap-frames", "shift expected trap frame count",
                start, end, line, new_line, "trap stderr mismatch"))

    return out


def _all_corpus_files(corpus_dir: pathlib.Path) -> list[str]:
    return sorted(
        p.relative_to(corpus_dir).as_posix()
        for p in corpus_dir.rglob("*.agr") if p.is_file()
    )


def build_mutants(corpus_dir: pathlib.Path, *, focused: bool,
                  include_curated: bool) -> list[Mutant]:
    corpus_dir = corpus_dir.resolve()
    if focused:
        files = list(FOCUSED_FILES)
        for rel in files:
            if not (corpus_dir / rel).is_file():
                raise MutationError(f"focused mutation file missing: {corpus_dir / rel}")
    else:
        files = _all_corpus_files(corpus_dir)

    mutants: list[Mutant] = []
    seen: set[str] = set()
    for rel in files:
        path = corpus_dir / rel
        text = path.read_text(encoding="utf-8")
        for mutant in directive_mutations(rel, text):
            if mutant.id in seen:
                raise MutationError(f"duplicate mutant id: {mutant.id}")
            seen.add(mutant.id)
            mutants.append(mutant)

    if include_curated:
        for entry in CURATED_SOURCE_MUTATIONS:
            path = corpus_dir / entry.relpath
            if not path.is_file():
                raise MutationError(f"curated mutation file missing: {path}")
            text = path.read_text(encoding="utf-8")
            count = text.count(entry.old)
            if count != 1:
                raise MutationError(
                    f"{entry.relpath}::{entry.kind}: expected fragment once, "
                    f"found {count} occurrences of {entry.old!r}"
                )
            start = text.index(entry.old)
            end = start + len(entry.old)
            mutant = Mutant(
                id=f"{entry.relpath}::{entry.kind}",
                kind=entry.kind,
                relpath=entry.relpath,
                description=entry.description,
                start=start,
                end=end,
                original=entry.old,
                replacement=entry.new,
                expected_failure=entry.expected_failure,
            )
            if mutant.id in seen:
                raise MutationError(f"duplicate mutant id: {mutant.id}")
            seen.add(mutant.id)
            mutants.append(mutant)

    mutants.sort(key=lambda m: (m.relpath, m.kind, m.id))
    return mutants


def classify_result(rc: int, output: str, expected_failure: str) -> str:
    if rc == 0:
        return "survived"
    for line in output.splitlines():
        if line.startswith("FAIL ") and expected_failure in line:
            return "killed"
    return "unexpected-failure"


def run_runner(runner: pathlib.Path, lang_bin: pathlib.Path,
               test_path: pathlib.Path, timeout: float) -> subprocess.CompletedProcess:
    env = os.environ.copy()
    env.pop("LANG_BIN", None)
    env.pop("CONFIG", None)
    env["REF"] = "0"
    env["NATIVE"] = "0"
    return subprocess.run(
        [str(runner), str(test_path), str(lang_bin)],
        cwd=str(ROOT),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        timeout=timeout,
    )


def _runner_output(proc: subprocess.CompletedProcess) -> str:
    return (proc.stdout or "") + (proc.stderr or "")


def check_baseline(runner: pathlib.Path, lang_bin: pathlib.Path,
                   corpus_dir: pathlib.Path, relpath: str,
                   timeout: float) -> str | None:
    try:
        proc = run_runner(runner, lang_bin, corpus_dir / relpath, timeout)
    except subprocess.TimeoutExpired:
        return f"baseline timed out after {timeout}s"
    output = _runner_output(proc)
    if proc.returncode != 0:
        return (f"baseline exited {proc.returncode}: "
                f"{' | '.join(output.splitlines()[:3])}")
    if "1 passed, 0 failed" not in proc.stdout:
        return ("baseline did not report '1 passed, 0 failed': "
                f"{' | '.join(output.splitlines()[:3])}")
    return None


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Deterministic conformance/negative mutation harness")
    ap.add_argument("--lang", default=str(DEFAULT_LANG),
                    help="lang compiler binary (default: build/release/aegir)")
    ap.add_argument("--runner", default=str(DEFAULT_RUNNER),
                    help="conformance runner (default: tests/run-tests.sh)")
    ap.add_argument("--corpus", default=None,
                    help="alternate .agr corpus directory (directive mutants only)")
    ap.add_argument("--full", action="store_true",
                    help="mutate every conformance test instead of the focused subset")
    ap.add_argument("--list", action="store_true",
                    help="list deterministic mutants without running them")
    ap.add_argument("--timeout", type=float, default=30.0,
                    help="per-run timeout in seconds (default: 30)")
    args = ap.parse_args(argv)

    corpus_dir = pathlib.Path(args.corpus).resolve() if args.corpus else DEFAULT_CORPUS
    if not corpus_dir.is_dir():
        print(f"mutation: corpus directory not found: {corpus_dir}", file=sys.stderr)
        return 2
    include_curated = args.corpus is None
    focused = not args.full and args.corpus is None
    try:
        mutants = build_mutants(corpus_dir, focused=focused,
                                include_curated=include_curated)
    except MutationError as exc:
        print(f"mutation: {exc}", file=sys.stderr)
        return 2
    if not mutants:
        print("mutation: no mutants generated", file=sys.stderr)
        return 2

    if args.list:
        for m in mutants:
            print(f"{m.id}\t{m.kind}\t{m.relpath}\t{m.description}")
        return 0

    lang_bin = pathlib.Path(args.lang).resolve()
    runner = pathlib.Path(args.runner).resolve()
    if not lang_bin.is_file() or not os.access(lang_bin, os.X_OK):
        print(f"mutation: aegir binary not executable: {lang_bin}", file=sys.stderr)
        return 2
    if not runner.is_file() or not os.access(runner, os.X_OK):
        print(f"mutation: runner not executable: {runner}", file=sys.stderr)
        return 2

    relpaths = sorted({m.relpath for m in mutants})
    baseline_errors = 0
    for rel in relpaths:
        err = check_baseline(runner, lang_bin, corpus_dir, rel, args.timeout)
        if err is not None:
            baseline_errors += 1
            print(f"ERROR mutation-baseline/{rel}: {err}")
    if baseline_errors:
        print(f"mutation: {baseline_errors} baseline error(s)", file=sys.stderr)
        return 2

    killed = 0
    survived = 0
    errors = 0
    with tempfile.TemporaryDirectory(prefix="aegir-mutation-") as td:
        work = pathlib.Path(td)
        mutant_path = work / "mutant.agr"
        for m in mutants:
            source = (corpus_dir / m.relpath).read_text(encoding="utf-8")
            try:
                mutated = m.apply(source)
            except MutationError as exc:
                errors += 1
                print(f"ERROR mutation/{m.id}: {exc}")
                continue
            mutant_path.write_text(mutated, encoding="utf-8")
            try:
                proc = run_runner(runner, lang_bin, mutant_path, args.timeout)
            except subprocess.TimeoutExpired:
                errors += 1
                print(f"ERROR mutation/{m.id}: timed out after {args.timeout}s")
                continue
            output = _runner_output(proc)
            status = classify_result(proc.returncode, output, m.expected_failure)
            if status == "killed":
                killed += 1
                print(f"PASS mutation/{m.id}: {m.description} "
                      f"(detected: {m.expected_failure})")
            elif status == "survived":
                survived += 1
                print(f"FAIL mutation/{m.id}: survived "
                      f"({m.description}; expected {m.expected_failure!r})")
            else:
                errors += 1
                snippet = " | ".join(output.splitlines()[:4])
                print(f"ERROR mutation/{m.id}: unexpected failure "
                      f"rc={proc.returncode} ({snippet})")

    print(f"mutation-summary: corpus={corpus_dir} mutants={len(mutants)} "
          f"killed={killed} survived={survived} errors={errors}")
    if survived or errors:
        print(f"mutation: FAIL: {survived} survived, {errors} error(s)",
              file=sys.stderr)
        return 1
    print(f"mutation: OK ({killed} mutants killed)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
