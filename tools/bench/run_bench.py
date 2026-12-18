#!/usr/bin/env python3
"""Aegir M5 runtime benchmark and compile-time budget runner."""

from __future__ import annotations

import argparse
import json
import pathlib
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

try:
    import tomllib
except Exception:  # pragma: no cover
    tomllib = None

ROOT = pathlib.Path(__file__).resolve().parents[2]
BENCHMARKS = ["arith", "fib", "struct", "threads", "vec", "strings", "generics"]


def run(cmd, timeout=60):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=timeout)


def timed_median(cmd, expected, timeout=60, iters=5):
    # Warm up once, then take the median of repeated runs.
    first = run(cmd, timeout=timeout)
    if first.returncode != 0 or first.stdout != expected:
        raise RuntimeError(
            f"benchmark output mismatch for {cmd}: rc={first.returncode} "
            f"stdout={first.stdout[:80]!r} stderr={first.stderr[:120]!r}"
        )
    times = []
    for _ in range(iters):
        t0 = time.perf_counter()
        r = run(cmd, timeout=timeout)
        dt = time.perf_counter() - t0
        if r.returncode != 0 or r.stdout != expected:
            raise RuntimeError(f"benchmark failed during timing: {cmd}")
        times.append(dt)
    return statistics.median(times)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--lang", default=str(ROOT / "build/release/lang"))
    ap.add_argument("--check", action="store_true",
                    help="fail on runtime tolerance or compile budget breach")
    ap.add_argument("--compile", action="store_true",
                    help="also measure and report compile-time budgets")
    ap.add_argument("--iterations", type=int, default=5)
    ap.add_argument("--out", default=str(ROOT / "benchmarks/results/summary.json"))
    ap.add_argument("--json", action="store_true",
                    help="print one JSON summary object on stdout")
    args = ap.parse_args()

    lang = str(pathlib.Path(args.lang).resolve())
    if not pathlib.Path(lang).is_file():
        print(f"bench: missing compiler binary {lang}", file=sys.stderr)
        return 2
    cc = shutil.which("cc")
    rustc = shutil.which("rustc")
    if cc is None:
        print("bench: cc not found", file=sys.stderr)
        return 2
    budgets = {}
    if tomllib is not None:
        with (ROOT / "spec/budgets.toml").open("rb") as f:
            budgets = tomllib.load(f)
    max_build_ms = int(budgets.get("max_hello_build_ms", 5000))
    max_check_ms = int(budgets.get("max_hello_check_ms", 500))
    max_startup_ms = int(budgets.get("max_native_startup_ms", 200))
    max_binary_bytes = int(budgets.get("max_native_binary_bytes", 1000000))

    failures = []
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip() if (ROOT / "VERSION").exists() else "0.6.0-m5"
    summary = {"version": version, "benchmarks": {}, "compile": {}}
    if not args.json:
        print(f"{'benchmark':<10} {'lang ms':>10} {'C ms':>10} "
              f"{'Rust ms':>10} {'L/C':>7} {'L/Rust':>7}")
    with tempfile.TemporaryDirectory(prefix="aegir-bench-") as td:
        td_path = pathlib.Path(td)
        for name in BENCHMARKS:
            bdir = ROOT / "benchmarks" / name
            expected = (bdir / "expected.txt").read_bytes()
            lang_src = bdir / "bench.agr"
            c_src = bdir / "bench.c"
            rs_src = bdir / "bench.rs"
            lang_bin = td_path / f"{name}_agr"
            c_bin = td_path / f"{name}_c"
            rs_bin = td_path / f"{name}_rust"
            r = run([lang, "build", str(lang_src), "-O2", "-o", str(lang_bin)])
            if r.returncode != 0:
                failures.append(f"{name}: lang build failed: {r.stderr.decode(errors='replace')[:200]}")
                continue
            r = run([cc, "-std=c11", "-O2", "-pthread", str(c_src), "-o", str(c_bin)])
            if r.returncode != 0:
                failures.append(f"{name}: C baseline build failed")
                continue
            rust_time = None
            if rustc is not None:
                r = run([rustc, "-O", str(rs_src), "-o", str(rs_bin)])
                if r.returncode != 0:
                    failures.append(f"{name}: Rust baseline build failed")
                    continue
            try:
                lang_t = timed_median([str(lang_bin)], expected,
                                      iters=args.iterations)
                c_t = timed_median([str(c_bin)], expected,
                                   iters=args.iterations)
                if rustc is not None:
                    rust_time = timed_median([str(rs_bin)], expected,
                                             iters=args.iterations)
            except Exception as e:
                failures.append(f"{name}: {e}")
                continue
            ratio_c = lang_t / c_t if c_t > 0 else 1.0
            ratio_rust = (lang_t / rust_time) if rust_time and rust_time > 0 else 1.0
            row = {
                "lang_s": lang_t,
                "c_s": c_t,
                "rust_s": rust_time,
                "ratio_c": ratio_c,
                "ratio_rust": ratio_rust,
            }
            summary["benchmarks"][name] = row
            rs_disp = f"{rust_time * 1000:.2f}" if rust_time is not None else "n/a"
            rr_disp = f"{ratio_rust:.2f}" if rust_time is not None else "n/a"
            if not args.json:
                print(f"{name:<10} {lang_t * 1000:>10.2f} "
                      f"{c_t * 1000:>10.2f} {rs_disp:>10} "
                      f"{ratio_c:>7.2f} {rr_disp:>7}")
            floor = 0.010
            if args.check:
                if lang_t > max(c_t * 1.10, c_t + floor):
                    failures.append(
                        f"{name}: {ratio_c:.2f}x C baseline exceeds 10% tolerance")
                if rust_time is not None and lang_t > max(rust_time * 1.15,
                                                           rust_time + floor):
                    failures.append(
                        f"{name}: {ratio_rust:.2f}x Rust baseline exceeds 15% tolerance")

        if args.compile:
            hello = ROOT / "examples/tour/hello.agr"
            out_bin = td_path / "hello_native"
            t0 = time.perf_counter()
            r = run([lang, "check", str(hello)])
            check_ms = (time.perf_counter() - t0) * 1000.0
            if r.returncode != 0:
                failures.append("compile: lang check hello failed")
            t0 = time.perf_counter()
            r = run([lang, "build", str(hello), "-o", str(out_bin)])
            build_ms = (time.perf_counter() - t0) * 1000.0
            if r.returncode != 0:
                failures.append("compile: lang build hello failed")
            binary_bytes = out_bin.stat().st_size if out_bin.exists() else 0
            startup_ms = 0.0
            if out_bin.exists():
                try:
                    startup_ms = timed_median(
                        [str(out_bin)], b"hello, world!\n",
                        iters=max(3, min(args.iterations, 5))) * 1000.0
                except Exception as e:
                    failures.append(f"compile: hello startup check failed: {e}")
            summary["compile"] = {
                "hello_check_ms": check_ms,
                "hello_build_ms": build_ms,
                "hello_binary_bytes": binary_bytes,
                "hello_startup_ms": startup_ms,
                "max_hello_check_ms": max_check_ms,
                "max_hello_build_ms": max_build_ms,
                "max_native_binary_bytes": max_binary_bytes,
                "max_native_startup_ms": max_startup_ms,
            }
            if not args.json:
                print(f"compile: hello check {check_ms:.1f} ms "
                      f"(budget {max_check_ms} ms), native build {build_ms:.1f} ms "
                      f"(budget {max_build_ms} ms), binary {binary_bytes} bytes "
                      f"(budget {max_binary_bytes}), startup {startup_ms:.1f} ms "
                      f"(budget {max_startup_ms} ms)")
            if args.check:
                if check_ms > max_check_ms:
                    failures.append("compile: hello check budget exceeded")
                if build_ms > max_build_ms:
                    failures.append("compile: hello build budget exceeded")
                if binary_bytes > max_binary_bytes:
                    failures.append("compile: hello binary size budget exceeded")
                if startup_ms > max_startup_ms:
                    failures.append("compile: hello startup budget exceeded")

    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")
    md_path = out_path.with_suffix(".md")
    md = [
        f"# Aegir benchmark summary ({version})",
        "",
        "Generated by `tools/bench/run_bench.py` / `lang bench`; times are",
        "medians of repeated runs after a warmup on fixed deterministic inputs.",
        "",
        "## Runtime (release native vs C -O2 and Rust -O)",
        "",
        "| Benchmark | Aegir ms | C ms | Rust ms | L/C | L/Rust |",
        "|---|---:|---:|---:|---:|---:|",
    ]
    for name in BENCHMARKS:
        row = summary["benchmarks"].get(name)
        if row is None:
            md.append(f"| {name} | - | - | - | - | - |")
            continue
        rs = f"{row['rust_s'] * 1000:.2f}" if row["rust_s"] is not None else "n/a"
        rr = f"{row['ratio_rust']:.2f}" if row["rust_s"] is not None else "n/a"
        md.append(
            f"| {name} | {row['lang_s'] * 1000:.2f} | "
            f"{row['c_s'] * 1000:.2f} | {rs} | {row['ratio_c']:.2f} | {rr} |"
        )
    comp = summary.get("compile", {})
    if comp:
        md += [
            "",
            "## Compile, startup, and footprint",
            "",
            "| Metric | Value | Budget |",
            "|---|---:|---:|",
            f"| `lang check` hello | {comp.get('hello_check_ms', 0):.2f} ms | {comp.get('max_hello_check_ms', 0)} ms |",
            f"| `lang build` hello | {comp.get('hello_build_ms', 0):.2f} ms | {comp.get('max_hello_build_ms', 0)} ms |",
            f"| hello native binary | {comp.get('hello_binary_bytes', 0)} bytes | {comp.get('max_native_binary_bytes', 0)} bytes |",
            f"| hello native startup | {comp.get('hello_startup_ms', 0):.2f} ms | {comp.get('max_native_startup_ms', 0)} ms |",
        ]
    md += [
        "",
        "Tolerances (`--check`): within 10% of C (`cc -O2`) and 15% of Rust",
        "(`rustc -O`), with a 10 ms absolute floor per run; compile/startup/",
        "footprint budgets come from `spec/budgets.toml`. See `benchmarks/README.md`",
        "for methodology and per-benchmark descriptions.",
        "",
    ]
    md_path.write_text("\n".join(md))
    if failures:
        for f in failures:
            print(f"bench: FAIL: {f}", file=sys.stderr)
        print(f"bench: {len(failures)} failure(s)", file=sys.stderr)
        return 1
    if args.json:
        print(json.dumps(summary, indent=2, sort_keys=True))
    else:
        print("bench: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
