#!/usr/bin/env python3
"""Build, verify and measure the programs in benchmarks/realworld.

Every program exists in Aegir, C, Rust and Go and must print the same bytes.
`--check` runs small inputs through every Aegir engine and every installed
language, without timing. The default mode also times full-size inputs and
writes benchmarks/results/realworld.json and realworld.md.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import math
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCES = ROOT / "benchmarks" / "realworld"
RESULTS = ROOT / "benchmarks" / "results"

# Program argument: tiny input for the reference interpreter, which is far slower
# than the other engines, small input for --check, and full input for timing.
SIZES = {
    "checksum": (1, 4, 4096),
    "json": (5, 100, 60000),
    "logs": (200, 2000, 400000),
    "script": (3, 300, 16000),
    "lz": (1, 32, 8192),
    "roads": (12, 60, 1000),
    "kvstore": (200, 4000, 1500000),
    "exchange": (500, 5000, 5000000),
    "query": (100, 2000, 400000),
    "http": (100, 2000, 400000),
    "render": (16, 64, 1280),
    "pipeline": (100, 3000, 200000),
}
VARIANTS = ["aegir-c", "aegir-native", "c", "rust", "go"]
BUILD_TIMEOUT = 300
RUN_TIMEOUT = 300


class Failure(Exception):
    pass


def run(cmd, timeout=BUILD_TIMEOUT, env=None):
    result = subprocess.run([str(c) for c in cmd], stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, timeout=timeout, env=env)
    if result.returncode != 0:
        message = result.stderr.decode(errors="replace").strip()
        raise Failure(f"{' '.join(str(c) for c in cmd)}: exit "
                      f"{result.returncode}: {message[:400]}")
    return result.stdout


class Suite:
    def __init__(self, aegir, tmp):
        self.aegir = aegir
        self.tmp = tmp
        self.cc = os.environ.get("CC", "cc")
        self.tools = {
            "c": shutil.which(self.cc),
            "rust": shutil.which("rustc"),
            "go": shutil.which("go"),
        }
        self.go_env = dict(os.environ, GOFLAGS="-mod=mod", GO111MODULE="off")
        self.go_edits = 0

    def variants(self):
        return [v for v in VARIANTS if self.tools.get(v, "yes")]

    def build(self, name, variant):
        """Build one variant from scratch; returns (binary, seconds)."""
        source = SOURCES / name
        out = self.tmp / f"{name}-{variant}"
        env = None
        if variant == "aegir-c":
            cmd = [self.aegir, "build", "-O2", "--no-cache", source / "bench.agr", "-o", out]
        elif variant == "aegir-native":
            cmd = [self.aegir, "build", "--backend=native", "--no-cache",
                   source / "bench.agr", "-o", out]
        elif variant == "c":
            cmd = [self.tools["c"], "-std=c11", "-O2", "-ffp-contract=off", "-Wall",
                   "-Wextra", "-pthread", source / "bench.c", "-o", out]
        elif variant == "rust":
            cmd = [self.tools["rust"], "--edition", "2021", "-O", source / "bench.rs",
                   "-o", out]
        else:
            # A new trailing comment keeps `go build` from reusing the last
            # package; the standard library stays cached, as in daily use.
            self.go_edits += 1
            copy = self.tmp / f"{name}.go"
            copy.write_text((source / "bench.go").read_text() +
                            f"\n// build {os.getpid()} {self.go_edits}\n")
            cmd = [self.tools["go"], "build", "-o", out, copy]
            env = self.go_env
        begin = time.perf_counter()
        run(cmd, env=env)
        return out, time.perf_counter() - begin

    def expected(self, name, size):
        return SOURCES / name / f"expected_{size}.txt"


def compare(label, actual, expected):
    if actual == expected:
        return
    for number, (a, b) in enumerate(zip(actual.split(b"\n"), expected.split(b"\n")), 1):
        if a != b:
            raise Failure(f"{label}: line {number} is {a[:100]!r}, expected {b[:100]!r}")
    raise Failure(f"{label}: output has a different length")


def check_one(suite, name):
    source = SOURCES / name / "bench.agr"
    tiny, argument, _ = SIZES[name]
    expected = suite.expected(name, "small").read_bytes()
    done = []

    def verify(label, cmd):
        compare(f"{name} {label}", run(cmd, RUN_TIMEOUT), expected)
        done.append(label)

    run([suite.aegir, "fmt", "--check", source])
    run([suite.aegir, "lint", source])
    verify("vm", [suite.aegir, "run", source, "--", argument])
    compare(f"{name} reference",
            run([sys.executable, ROOT / "tools/reference/refinterp.py", "run", source,
                 "--", tiny], RUN_TIMEOUT),
            run([suite.aegir, "run", source, "--", tiny], RUN_TIMEOUT))
    done.append("reference")
    for variant in suite.variants():
        binary, _ = suite.build(name, variant)
        verify(variant, [binary, argument])
    if shutil.which("clang"):
        binary = suite.tmp / f"{name}-llvm"
        run([suite.aegir, "build", "--backend=llvm", "--no-cache", source, "-o", binary])
        verify("aegir-llvm", [binary, argument])
    return done


def check(suite, names, jobs):
    failures = 0
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        work = {name: pool.submit(check_one, suite, name) for name in names}
        for name, future in work.items():
            try:
                print(f"realworld: OK {name} ({', '.join(future.result())})")
            except (Failure, subprocess.TimeoutExpired, OSError) as error:
                print(f"realworld: FAIL {name}: {error}", file=sys.stderr)
                failures += 1
    return failures


def measure_once(suite, binary, argument):
    out = suite.tmp / "program.out"
    line = run([suite.tmp / "measure", out, binary, argument], RUN_TIMEOUT)
    status, cpu, wall, rss = (int(v) for v in line.split())
    if status != 0:
        raise Failure(f"{binary.name}: exit {status}")
    return out.read_bytes(), {"cpu": cpu / 1e6, "wall": wall / 1e9, "rss": rss}


def measure(suite, name, runs, builds):
    argument = SIZES[name][2]
    expected = suite.expected(name, "full").read_bytes()
    rows = {}
    for variant in suite.variants():
        times = []
        for _ in range(builds):
            binary, seconds = suite.build(name, variant)
            times.append(seconds)
        rows[variant] = {"compile_s": min(times), "binary_bytes": binary.stat().st_size,
                         "samples": [], "binary": binary}
    begin = time.perf_counter()
    for _ in range(builds):
        run([suite.aegir, "check", SOURCES / name / "bench.agr"])
    checked = (time.perf_counter() - begin) / builds
    # One run of every variant per round, so that drift hits all of them. A
    # variant stops early once it has used 20 s, but never before two runs.
    for turn in range(runs):
        for variant, row in rows.items():
            samples = row["samples"]
            if turn >= 2 and sum(s["cpu"] for s in samples) > 20:
                continue
            output, sample = measure_once(suite, row["binary"], argument)
            compare(f"{name} {variant}", output, expected)
            samples.append(sample)
    for row in rows.values():
        samples = row.pop("samples")
        del row["binary"]
        row.update(cpu_s=min(s["cpu"] for s in samples),
                   wall_s=min(s["wall"] for s in samples),
                   peak_rss_kib=max(s["rss"] for s in samples), runs=len(samples))
    return {"argument": argument, "aegir_check_s": checked, "variants": rows}


def first_line(cmd):
    try:
        return run(cmd, 20).decode(errors="replace").splitlines()[0]
    except (Failure, OSError, IndexError):
        return "not installed"


def environment(suite):
    model = platform.machine()
    try:
        for line in pathlib.Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                model = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass
    return {
        "cpu": model,
        "system": f"{platform.system()} {platform.machine()}",
        "aegir": first_line([suite.aegir, "version"]),
        "c": first_line([suite.cc, "--version"]),
        "rust": first_line(["rustc", "--version"]),
        "go": first_line(["go", "version"]),
    }


def geomean(values):
    return math.exp(sum(math.log(v) for v in values) / len(values)) if values else None


def table(title, results, variants, field, scale, digits, ratio):
    """One Markdown table: absolute values and, optionally, ratios to C."""
    lines = [f"## {title}", "",
             "| Program | " + " | ".join(variants) + " |",
             "|---|" + "---:|" * len(variants)]
    ratios = {v: [] for v in variants}
    for name, result in results.items():
        cells = []
        base = result["variants"].get("c", {}).get(field)
        for v in variants:
            value = result["variants"][v][field]
            cell = f"{value * scale:.{digits}f}"
            if ratio and base:
                ratios[v].append(value / base)
                if v != "c":
                    cell += f" ({value / base:.1f}x)"
            cells.append(cell)
        lines.append(f"| {name} | " + " | ".join(cells) + " |")
    if ratio and ratios.get("c"):
        cells = [f"{geomean(ratios[v]):.2f}x" for v in variants]
        lines.append("| **geometric mean vs C** | " + " | ".join(cells) + " |")
    return lines + [""]


def markdown(report):
    results = report["results"]
    variants = [v for v in VARIANTS if all(v in r["variants"] for r in results.values())]
    env = report["environment"]
    lines = ["# Real-world benchmark results", "",
             "Generated by `make bench-realworld`; do not edit. Programs, rules and",
             "limits are described in `benchmarks/realworld/README.md`. Values in",
             "parentheses are relative to C; lower is better everywhere.", "",
             f"- CPU: {env['cpu']} ({env['system']})",
             f"- {env['aegir']}; {env['c']}; {env['rust']}; {env['go']}",
             f"- Best of {report['runs']} interleaved runs (at least 2 for programs over 10 s); "
             f"best of {report['builds']} builds", ""]
    lines += table("CPU time, user + system (s)", results, variants, "cpu_s", 1, 3, True)
    lines += table("Wall time (s)", results, variants, "wall_s", 1, 3, True)
    lines += table("Peak memory (MB)", results, variants, "peak_rss_kib", 1 / 1024, 1, True)
    lines += table("Compile time (s)", results, variants, "compile_s", 1, 3, True)
    lines += table("Binary size (KB)", results, variants, "binary_bytes", 1 / 1024, 0, False)
    lines += ["## Aegir front end only (`aegir check`, s)", "", "| Program | Time |", "|---|---:|"]
    lines += [f"| {n} | {r['aegir_check_s']:.3f} |" for n, r in results.items()]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--aegir", default=str(ROOT / "build/release/aegir"))
    parser.add_argument("--check", action="store_true",
                        help="small inputs on every engine, no timing")
    parser.add_argument("--update-expected", action="store_true",
                        help="rewrite expected outputs from the C programs")
    parser.add_argument("--only", help="comma-separated program names")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--builds", type=int, default=3)
    parser.add_argument("--jobs", type=int, default=3, help="parallel programs for --check")
    parser.add_argument("--out", default=str(RESULTS / "realworld.json"),
                        help="JSON result path; the Markdown table is written beside it")
    args = parser.parse_args()
    names = args.only.split(",") if args.only else list(SIZES)
    unknown = [n for n in names if n not in SIZES]
    if unknown:
        parser.error(f"unknown program: {', '.join(unknown)}")
    if args.runs < 1 or args.builds < 1:
        parser.error("--runs and --builds must be at least 1")
    aegir = pathlib.Path(args.aegir).resolve()
    with tempfile.TemporaryDirectory(prefix="aegir-realworld.") as tmp:
        suite = Suite(aegir, pathlib.Path(tmp))
        for language, tool in suite.tools.items():
            if tool is None:
                print(f"realworld: SKIP {language}: compiler not installed")
        try:
            if args.update_expected:
                for name in names:
                    binary, _ = suite.build(name, "c")
                    for size, argument in zip(("small", "full"), SIZES[name][1:]):
                        suite.expected(name, size).write_bytes(run([binary, argument], RUN_TIMEOUT))
                return 0
            if args.check:
                return 1 if check(suite, names, args.jobs) else 0
            run([suite.cc, "-std=c11", "-O2", "-D_DEFAULT_SOURCE", ROOT / "tools/bench/measure.c",
                 "-o", suite.tmp / "measure"])
            results = {}
            for name in names:
                results[name] = measure(suite, name, args.runs, args.builds)
                cpu = ", ".join(f"{v} {r['cpu_s']:.3f}"
                                for v, r in results[name]["variants"].items())
                print(f"realworld: {name}: CPU s: {cpu}", flush=True)
        except (Failure, subprocess.TimeoutExpired) as error:
            print(f"realworld: FAIL {error}", file=sys.stderr)
            return 1
        report = {"schema": 1, "runs": args.runs, "builds": args.builds,
                  "environment": environment(suite), "results": results}
    out = pathlib.Path(args.out)
    out.write_text(json.dumps(report, indent=2) + "\n")
    out.with_suffix(".md").write_text(markdown(report))
    print(f"realworld: wrote {out} and {out.with_suffix('.md')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
