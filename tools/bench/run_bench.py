#!/usr/bin/env python3
"""Aegir runtime benchmark and compile-time budget runner."""

from __future__ import annotations

import argparse
import json
import os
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
BENCHMARKS = ["arith", "fib", "struct", "threads", "vec", "strings", "generics",
              "hash", "json", "drop", "map"]
DEFAULT_STRICT_C = 1.10
DEFAULT_STRICT_RUST = 1.15


def run(cmd, timeout=60, cwd=None, env=None):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=timeout, cwd=cwd, env=env)


def timed_stats(cmd, expected, timeout=60, iters=5, cwd=None):
    return timed_stats_multi([cmd], expected, timeout=timeout, iters=iters,
                             cwd=cwd)[0]


def timed_stats_multi(cmds, expected, timeout=60, iters=9, cwd=None):
    """Time command variants in rotating order to cancel host drift."""
    if iters < 1:
        raise ValueError("iterations must be at least 1")
    for cmd in cmds:
        first = run(cmd, timeout=timeout, cwd=cwd)
        if first.returncode != 0 or first.stdout != expected:
            raise RuntimeError(
                f"benchmark output mismatch for {cmd}: rc={first.returncode} "
                f"stdout={first.stdout[:80]!r} stderr={first.stderr[:120]!r}"
            )
    times = [[] for _ in cmds]
    n = len(cmds)
    for it in range(iters):
        for idx in [(it + k) % n for k in range(n)]:
            cmd = cmds[idx]
            t0 = time.perf_counter()
            r = run(cmd, timeout=timeout, cwd=cwd)
            dt = time.perf_counter() - t0
            if r.returncode != 0 or r.stdout != expected:
                raise RuntimeError(f"benchmark failed during timing: {cmd}")
            times[idx].append(dt)
    return [
        {
            "median_s": statistics.median(ts),
            "stdev_s": statistics.stdev(ts) if len(ts) > 1 else 0.0,
            "min_s": min(ts),
        }
        for ts in times
    ]


def timed_median_ms(cmd, timeout=60, iters=3, cwd=None, env=None):
    times = []
    for _ in range(iters):
        t0 = time.perf_counter()
        r = run(cmd, timeout=timeout, cwd=cwd, env=env)
        dt = (time.perf_counter() - t0) * 1000.0
        if r.returncode != 0:
            raise RuntimeError(
                f"command failed ({r.returncode}): {cmd}: "
                f"{r.stderr.decode(errors='replace')[:160]}"
            )
        times.append(dt)
    return {
        "median_ms": statistics.median(times),
        "stdev_ms": statistics.stdev(times) if len(times) > 1 else 0.0,
    }


def make_medium_package(root, modules=40):
    pkg = root / "pkg"
    mods = pkg / "mods"
    mods.mkdir(parents=True, exist_ok=True)
    (pkg / "lang.toml").write_text(
        'name = "benchpkg"\nversion = "0.1.0"\nentry = "main.agr"\n',
        encoding="utf-8",
    )
    for i in range(modules):
        (mods / f"m{i}.agr").write_text(
            f"pub i32 m{i}(i32 x) {{ return x + 1; }}\n", encoding="utf-8"
        )
    lines = [f"import mods::m{i};" for i in range(modules)]
    lines.append("i32 main() {")
    lines.append("    i32 x = 0;")
    for i in range(modules):
        lines.append(f"    x = m{i}(x);")
    lines.append("    print_i32(x);")
    lines.append("    print_nl();")
    lines.append("    return 0;")
    lines.append("}")
    (pkg / "main.agr").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return pkg


def make_generic_probe(path, funcs=80):
    lines = [
        "struct Box[T] { T value; }",
        "T bump0[T](Box[T] b) { return b.value + 1; }",
    ]
    for i in range(1, funcs):
        lines.append(f"T bump{i}[T](Box[T] b) {{ return b.value + 1; }}")
    lines.append("i32 main() {")
    lines.append("    i64 acc = 0;")
    for i in range(funcs):
        lines.append(f"    Box[i64] a{i} = Box[i64] {{ value: acc }};")
        lines.append(f"    acc = bump{i}[i64](a{i});")
        lines.append(f"    Box[u64] b{i} = Box[u64] {{ value: acc as u64 }};")
        lines.append(f"    acc = bump{i}[u64](b{i}) as i64;")
    lines.append("    print_i64(acc);")
    lines.append("    print_nl();")
    lines.append("    return 0;")
    lines.append("}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def make_dep_dag(root, deps=10):
    root.mkdir(parents=True, exist_ok=True)
    main_lines = []
    manifest = ['name = "benchdag"', 'version = "0.1.0"', 'entry = "main.agr"',
                "", "[dependencies]"]
    for i in range(deps):
        d = root / f"dep{i}"
        d.mkdir(parents=True, exist_ok=True)
        (d / "lang.toml").write_text(
            f'name = "dep{i}"\nversion = "0.1.0"\n', encoding="utf-8"
        )
        (d / f"dep{i}.agr").write_text(
            f"pub i32 dep{i}_value() {{\n    return {i + 1};\n}}\n",
            encoding="utf-8",
        )
        main_lines.append(f"import dep{i};")
        manifest.append(f'dep{i} = {{ path = "dep{i}" }}')
    main_lines.append("i32 main() {")
    main_lines.append("    i32 x = 0;")
    for i in range(deps):
        main_lines.append(f"    x += dep{i}_value();")
    main_lines.extend([
        "    print_i32(x);",
        "    print_nl();",
        "    return 0;",
        "}",
    ])
    (root / "lang.toml").write_text("\n".join(manifest) + "\n", encoding="utf-8")
    (root / "main.agr").write_text("\n".join(main_lines) + "\n", encoding="utf-8")
    return root


def measure_dep_dag(lang, td_path, iterations):
    pkg = make_dep_dag(td_path / "dagpkg", deps=10)
    out = {"pkg_dag_build_ms": 1e9, "pkg_dag_parallel_build_ms": 1e9}
    # Warm once to establish the deterministic lockfile, then remove build
    # outputs and the isolated cache before each cold timed build.
    warm_env = os.environ.copy()
    warm_env["LANG_CACHE"] = str(td_path / "dag_cache_warm")
    wr = run([lang, "build", "-o", str(td_path / "dag_warm")], cwd=str(pkg),
             env=warm_env, timeout=120)
    if wr.returncode != 0:
        return out
    for key, jobs in (("pkg_dag_build_ms", "1"),
                      ("pkg_dag_parallel_build_ms", "4")):
        times = []
        for _ in range(max(1, min(iterations, 2))):
            shutil.rmtree(pkg / "build", ignore_errors=True)
            cache = td_path / f"dag_cache_{jobs}"
            shutil.rmtree(cache, ignore_errors=True)
            env = os.environ.copy()
            env["LANG_CACHE"] = str(cache)
            t0 = time.perf_counter()
            r = run([lang, "build", "-j" + jobs, "-o",
                     str(td_path / f"dag_out_{jobs}")],
                    cwd=str(pkg), env=env, timeout=120)
            dt = (time.perf_counter() - t0) * 1000.0
            if r.returncode != 0:
                raise RuntimeError(
                    f"package DAG build failed: {r.stderr.decode(errors='replace')[:200]}"
                )
            times.append(dt)
        out[key] = statistics.median(times)
    return out


def measure_compile(lang, td_path, budgets, iterations):
    out = {"budgets": {}}
    hello = ROOT / "examples/tour/hello.agr"
    hc = timed_median_ms([lang, "check", str(hello)], iters=iterations)
    out["hello_check_ms"] = hc["median_ms"]
    out["hello_check_stdev_ms"] = hc["stdev_ms"]
    hello_bin = td_path / "hello_native"
    hb = timed_median_ms([lang, "build", "--no-cache", str(hello), "-o", str(hello_bin)],
                         iters=iterations)
    out["hello_build_ms"] = hb["median_ms"]
    out["hello_build_stdev_ms"] = hb["stdev_ms"]
    if hello_bin.exists():
        out["hello_binary_bytes"] = hello_bin.stat().st_size
        st = timed_stats([str(hello_bin)], b"hello, world!\n",
                         iters=max(3, min(iterations, 5)))
        out["hello_startup_ms"] = st["median_s"] * 1000.0
    else:
        out["hello_binary_bytes"] = 11 ** 9
        out["hello_startup_ms"] = 1e9

    probe = td_path / "stdlib_probe.agr"
    probe.write_text(
        "import collections::vec;\n"
        "import collections::map;\n"
        "import collections::set;\n"
        "import text::string;\n"
        "import io;\n"
        "import math;\n"
        "import os;\n"
        "i32 main() { return 0; }\n",
        encoding="utf-8",
    )
    sc = timed_median_ms([lang, "check", str(probe)], iters=iterations)
    out["stdlib_check_ms"] = sc["median_ms"]
    out["stdlib_check_stdev_ms"] = sc["stdev_ms"]
    sb = timed_median_ms([lang, "build", "--no-cache", str(probe), "-o", str(td_path / "stdlib_bin")],
                         iters=iterations)
    out["stdlib_build_ms"] = sb["median_ms"]
    out["stdlib_build_stdev_ms"] = sb["stdev_ms"]

    pkg = make_medium_package(td_path)
    mc = timed_median_ms([lang, "check", "."], cwd=str(pkg), iters=iterations)
    out["medium_check_ms"] = mc["median_ms"]
    out["medium_check_stdev_ms"] = mc["stdev_ms"]
    mbin = td_path / "pkg_native"
    mb = timed_median_ms([lang, "build", "--no-cache", "-o", str(mbin)],
                         cwd=str(pkg), iters=iterations)
    out["medium_build_ms"] = mb["median_ms"]
    out["medium_build_stdev_ms"] = mb["stdev_ms"]
    # Warm the package cache, then measure cache-hit and one-file-change times.
    warm = run([lang, "build", "-o", str(mbin)], cwd=str(pkg))
    if warm.returncode != 0:
        out["cached_build_ms"] = 1e9
        out["incremental_build_ms"] = 1e9
    else:
        cb = timed_median_ms([lang, "build", "-o", str(mbin)],
                             cwd=str(pkg), iters=iterations)
        out["cached_build_ms"] = cb["median_ms"]
        out["cached_build_stdev_ms"] = cb["stdev_ms"]
        inc_times = []
        for k in range(iterations):
            mod = pkg / "mods" / "m0.agr"
            mod.write_text(
                f"pub i32 m0(i32 x) {{ return x + {2 + k}; }}\n", encoding="utf-8"
            )
            r = timed_median_ms([lang, "build", "-o", str(mbin)],
                                cwd=str(pkg), iters=1)
            inc_times.append(r["median_ms"])
        out["incremental_build_ms"] = statistics.median(inc_times)
        out["incremental_build_stdev_ms"] = (
            statistics.stdev(inc_times) if len(inc_times) > 1 else 0.0
        )

    generic = td_path / "generic_probe.agr"
    make_generic_probe(generic)
    gc = timed_median_ms([lang, "check", str(generic)], iters=iterations)
    out["generic_check_ms"] = gc["median_ms"]
    out["generic_check_stdev_ms"] = gc["stdev_ms"]
    gb = timed_median_ms([lang, "build", "--no-cache", str(generic), "-o", str(td_path / "generic_bin")],
                         iters=iterations)
    out["generic_build_ms"] = gb["median_ms"]
    out["generic_build_stdev_ms"] = gb["stdev_ms"]
    out.update(measure_dep_dag(lang, td_path, iterations))

    budget_keys = [
        "max_hello_check_ms", "max_hello_build_ms", "max_native_startup_ms",
        "max_native_binary_bytes", "max_stdlib_check_ms", "max_stdlib_build_ms",
        "max_medium_check_ms", "max_medium_build_ms", "max_cached_build_ms",
        "max_incremental_build_ms", "max_generic_check_ms", "max_generic_build_ms",
        "max_pkg_dag_build_ms", "max_pkg_dag_parallel_build_ms",
    ]
    for key in budget_keys:
        out["budgets"][key] = budgets.get(key)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--lang", default=str(ROOT / "build/release/aegir"))
    ap.add_argument("--check", action="store_true",
                    help="fail on transitional regression boundaries or compile budgets")
    ap.add_argument("--strict", action="store_true",
                    help="fail unless C/Rust production targets and compile budgets pass")
    ap.add_argument("--compile", action="store_true",
                    help="also measure and report compile-time budgets")
    ap.add_argument("--iterations", type=int, default=9,
                    help="timed rounds per runtime binary (default 9)")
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
    strict_c = float(budgets.get("strict_runtime_ratio_c", DEFAULT_STRICT_C))
    strict_rust = float(budgets.get("strict_runtime_ratio_rust", DEFAULT_STRICT_RUST))
    reg_c = budgets.get("runtime_regression_ratio_c", {})
    reg_rust = budgets.get("runtime_regression_ratio_rust", {})

    failures = []
    strict_gaps = []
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
                failures.append(f"{name}: aegir build failed: {r.stderr.decode(errors='replace')[:200]}")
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
                cmds = [str(lang_bin), str(c_bin)]
                if rustc is not None:
                    cmds.append(str(rs_bin))
                stats = timed_stats_multi(cmds, expected, iters=args.iterations)
                lst, cst = stats[0], stats[1]
                rust_time = stats[2] if rustc is not None else None
            except Exception as e:
                failures.append(f"{name}: {e}")
                continue
            lang_t = lst["median_s"]
            c_t = cst["median_s"]
            ratio_c = lang_t / c_t if c_t > 0 else 1.0
            ratio_rust = (lang_t / rust_time["median_s"]) if rust_time and rust_time["median_s"] > 0 else 1.0
            row = {
                "lang_s": lang_t, "lang_stdev_s": lst["stdev_s"],
                "c_s": c_t, "c_stdev_s": cst["stdev_s"],
                "rust_s": rust_time["median_s"] if rust_time is not None else None,
                "rust_stdev_s": rust_time["stdev_s"] if rust_time is not None else None,
                "ratio_c": ratio_c, "ratio_rust": ratio_rust,
            }
            summary["benchmarks"][name] = row
            rs_disp = f"{row['rust_s'] * 1000:.2f}" if row["rust_s"] is not None else "n/a"
            rr_disp = f"{ratio_rust:.2f}" if row["rust_s"] is not None else "n/a"
            if not args.json:
                print(f"{name:<10} {lang_t * 1000:>10.2f} "
                      f"{c_t * 1000:>10.2f} {rs_disp:>10} "
                      f"{ratio_c:>7.2f} {rr_disp:>7}")
            if args.check or args.strict:
                if ratio_c > strict_c:
                    strict_gaps.append(f"{name}: {ratio_c:.2f}x C > {strict_c:.2f}x")
                if args.strict and ratio_c > strict_c:
                    failures.append(f"{name}: STRICT {ratio_c:.2f}x C exceeds {strict_c:.2f}x")
                if row["rust_s"] is not None:
                    if ratio_rust > strict_rust:
                        strict_gaps.append(f"{name}: {ratio_rust:.2f}x Rust > {strict_rust:.2f}x")
                    if args.strict and ratio_rust > strict_rust:
                        failures.append(f"{name}: STRICT {ratio_rust:.2f}x Rust exceeds {strict_rust:.2f}x")
                if args.check and not args.strict:
                    maxc = float(reg_c.get(name, 2.0))
                    maxr = float(reg_rust.get(name, 2.0))
                    if ratio_c > maxc:
                        failures.append(f"{name}: regression {ratio_c:.2f}x C > {maxc:.2f}x baseline")
                    if row["rust_s"] is not None and ratio_rust > maxr:
                        failures.append(f"{name}: regression {ratio_rust:.2f}x Rust > {maxr:.2f}x baseline")

        if args.compile:
            comp = measure_compile(lang, td_path, budgets, max(3, min(args.iterations, 5)))
            summary["compile"] = comp
            if not args.json:
                print(f"compile: hello check {comp.get('hello_check_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_hello_check_ms')} ms), "
                      f"native build {comp.get('hello_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_hello_build_ms')} ms), "
                      f"binary {comp.get('hello_binary_bytes', 0)} bytes "
                      f"(budget {comp['budgets'].get('max_native_binary_bytes')}), "
                      f"startup {comp.get('hello_startup_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_native_startup_ms')} ms)")
                print(f"compile: stdlib check {comp.get('stdlib_check_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_stdlib_check_ms')} ms), "
                      f"build {comp.get('stdlib_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_stdlib_build_ms')} ms)")
                print(f"compile: medium package check {comp.get('medium_check_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_medium_check_ms')} ms), "
                      f"cold build {comp.get('medium_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_medium_build_ms')} ms), "
                      f"cached {comp.get('cached_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_cached_build_ms')} ms), "
                      f"one-file edit {comp.get('incremental_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_incremental_build_ms')} ms)")
                print(f"compile: generic-heavy check {comp.get('generic_check_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_generic_check_ms')} ms), "
                      f"build {comp.get('generic_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_generic_build_ms')} ms)")
                print(f"compile: 10-dep package DAG -j1 {comp.get('pkg_dag_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_pkg_dag_build_ms')} ms), "
                      f"-j4 {comp.get('pkg_dag_parallel_build_ms', 0):.1f} ms "
                      f"(budget {comp['budgets'].get('max_pkg_dag_parallel_build_ms')} ms)")
            if args.check or args.strict:
                if comp.get("hello_check_ms", 0) > float(comp["budgets"].get("max_hello_check_ms") or 1e18):
                    failures.append("compile: hello check budget exceeded")
                if comp.get("hello_build_ms", 0) > float(comp["budgets"].get("max_hello_build_ms") or 1e18):
                    failures.append("compile: hello build budget exceeded")
                if comp.get("hello_binary_bytes", 0) > float(comp["budgets"].get("max_native_binary_bytes") or 1e18):
                    failures.append("compile: hello binary size budget exceeded")
                if comp.get("hello_startup_ms", 0) > float(comp["budgets"].get("max_native_startup_ms") or 1e18):
                    failures.append("compile: hello startup budget exceeded")
                for metric, budget_key in [
                    ("stdlib_check_ms", "max_stdlib_check_ms"),
                    ("stdlib_build_ms", "max_stdlib_build_ms"),
                    ("medium_check_ms", "max_medium_check_ms"),
                    ("medium_build_ms", "max_medium_build_ms"),
                    ("cached_build_ms", "max_cached_build_ms"),
                    ("incremental_build_ms", "max_incremental_build_ms"),
                    ("generic_check_ms", "max_generic_check_ms"),
                    ("generic_build_ms", "max_generic_build_ms"),
                    ("pkg_dag_build_ms", "max_pkg_dag_build_ms"),
                    ("pkg_dag_parallel_build_ms", "max_pkg_dag_parallel_build_ms"),
                ]:
                    limit = comp["budgets"].get(budget_key)
                    if limit is not None and comp.get(metric, 0) > float(limit):
                        failures.append(f"compile: {metric} budget {limit} ms exceeded")

    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n")
    md_path = out_path.with_suffix(".md")
    md = [
        f"# Aegir benchmark summary ({version})",
        "",
        "Generated by `tools/bench/run_bench.py` / `aegir bench`; times are",
        "medians of interleaved repeated rounds after a warmup on fixed",
        "deterministic inputs; per-run standard deviations are recorded in",
        "the JSON summary.",
        "Baselines use runtime-opaque inputs so the compiler cannot fold the",
        "workloads away.",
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
        b = comp.get("budgets", {})
        md += [
            "",
            "## Compile, startup, and footprint",
            "",
            "| Metric | Value | Budget |",
            "|---|---:|---:|",
            f"| `aegir check` hello | {comp.get('hello_check_ms', 0):.2f} ms | {b.get('max_hello_check_ms')} ms |",
            f"| `aegir build` hello | {comp.get('hello_build_ms', 0):.2f} ms | {b.get('max_hello_build_ms')} ms |",
            f"| hello native binary | {comp.get('hello_binary_bytes', 0)} bytes | {b.get('max_native_binary_bytes')} bytes |",
            f"| hello native startup | {comp.get('hello_startup_ms', 0):.2f} ms | {b.get('max_native_startup_ms')} ms |",
            f"| stdlib probe check | {comp.get('stdlib_check_ms', 0):.2f} ms | {b.get('max_stdlib_check_ms')} ms |",
            f"| stdlib probe build | {comp.get('stdlib_build_ms', 0):.2f} ms | {b.get('max_stdlib_build_ms')} ms |",
            f"| 40-module package check | {comp.get('medium_check_ms', 0):.2f} ms | {b.get('max_medium_check_ms')} ms |",
            f"| 40-module package cold build | {comp.get('medium_build_ms', 0):.2f} ms | {b.get('max_medium_build_ms')} ms |",
            f"| package cache hit build | {comp.get('cached_build_ms', 0):.2f} ms | {b.get('max_cached_build_ms')} ms |",
            f"| one-file edit rebuild | {comp.get('incremental_build_ms', 0):.2f} ms | {b.get('max_incremental_build_ms')} ms |",
            f"| generic-heavy check | {comp.get('generic_check_ms', 0):.2f} ms | {b.get('max_generic_check_ms')} ms |",
            f"| generic-heavy build | {comp.get('generic_build_ms', 0):.2f} ms | {b.get('max_generic_build_ms')} ms |",
            f"| 10-dep package DAG `-j1` | {comp.get('pkg_dag_build_ms', 0):.2f} ms | {b.get('max_pkg_dag_build_ms')} ms |",
            f"| 10-dep package DAG `-j4` | {comp.get('pkg_dag_parallel_build_ms', 0):.2f} ms | {b.get('max_pkg_dag_parallel_build_ms')} ms |",
        ]
    md += [
        "",
        "Runtime target (`--strict`): within 10% of C (`cc -O2`) and 15% of Rust",
        "(`rustc -O`) with no absolute timing floor. `--check` enforces the",
        "transitional regression ceilings in `spec/budgets.toml` and prints any",
        "remaining strict-target gaps; `--strict` fails on them. See `benchmarks/README.md`.",
        "",
    ]
    md_path.write_text("\n".join(md))
    if strict_gaps and not args.json:
        print("bench: strict target gaps: " + "; ".join(strict_gaps), file=sys.stderr)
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
