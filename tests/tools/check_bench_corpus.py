#!/usr/bin/env python3
"""Validate the committed benchmark corpus files, outputs, and budgets."""

from __future__ import annotations

import ast
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

try:
    import tomllib
except Exception:  # pragma: no cover
    tomllib = None

ROOT = pathlib.Path(__file__).resolve().parents[2]


def fail(msg: str) -> None:
    print(f"bench-corpus: FAIL: {msg}", file=sys.stderr)
    raise SystemExit(1)


def run(cmd, cwd=None, timeout=120):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          cwd=cwd, timeout=timeout)


def main() -> int:
    lang = pathlib.Path(sys.argv[1] if len(sys.argv) > 1
                        else "build/release/aegir").resolve()
    if not lang.is_file():
        fail(f"missing compiler binary {lang}")
    src = (ROOT / "tools/bench/run_bench.py").read_text(encoding="utf-8")
    m = re.search(r"^BENCHMARKS\s*=\s*(\[[^\]]*\])", src, re.M | re.S)
    if not m:
        fail("BENCHMARKS list not found in tools/bench/run_bench.py")
    names = ast.literal_eval(m.group(1))
    dirs = sorted(p.name for p in (ROOT / "benchmarks").iterdir()
                  if p.is_dir() and p.name not in ("results", "realworld"))
    if sorted(names) != dirs:
        fail(f"BENCHMARKS {sorted(names)} != benchmark dirs {dirs}")
    readme = (ROOT / "benchmarks/README.md").read_text(encoding="utf-8")
    for name in names:
        for rel in ("benchmarks/" + name):
            if rel not in readme:
                fail(f"benchmarks/README.md does not describe {rel}")
    if tomllib is None:
        fail("python3.11+ tomllib is required")
    with (ROOT / "spec/budgets.toml").open("rb") as f:
        budgets = tomllib.load(f)
    reg_c = budgets.get("runtime_regression_ratio_c", {})
    reg_r = budgets.get("runtime_regression_ratio_rust", {})
    for name in names:
        if name not in reg_c or name not in reg_r:
            fail(f"missing regression ratio budget for benchmark {name}")
    for key in ("max_pkg_dag_build_ms", "max_pkg_dag_parallel_build_ms",
                "max_native_binary_bytes", "max_generic_build_ms"):
        if key not in budgets:
            fail(f"missing compile budget {key}")

    cc = shutil.which("cc")
    rustc = shutil.which("rustc")
    with tempfile.TemporaryDirectory(prefix="aegir-bench-corpus-") as tdname:
        td = pathlib.Path(tdname)
        for name in names:
            bdir = ROOT / "benchmarks" / name
            for fname in ("bench.agr", "bench.c", "bench.rs", "expected.txt"):
                if not (bdir / fname).is_file():
                    fail(f"{name}: missing {fname}")
            expected = (bdir / "expected.txt").read_bytes()
            if not expected:
                fail(f"{name}: empty expected.txt")
            out_bin = td / f"{name}.agr.bin"
            r = run([str(lang), "build", "--no-cache", "-O2",
                     str(bdir / "bench.agr"), "-o", str(out_bin)])
            if r.returncode != 0:
                fail(f"{name}: aegir build failed: {r.stderr.decode(errors='replace')[:200]}")
            rr = run([str(out_bin)])
            if rr.returncode != 0 or rr.stdout != expected:
                fail(f"{name}: native output mismatch rc={rr.returncode} "
                     f"out={rr.stdout[:80]!r} expected={expected[:80]!r}")
            if cc is None:
                fail("cc not found")
            c_bin = td / f"{name}.c.bin"
            r = run([cc, "-std=c11", "-O2", "-pthread",
                     str(bdir / "bench.c"), "-o", str(c_bin)])
            if r.returncode != 0:
                fail(f"{name}: C baseline build failed: "
                     f"{r.stderr.decode(errors='replace')[:200]}")
            rr = run([str(c_bin)])
            if rr.returncode != 0 or rr.stdout != expected:
                fail(f"{name}: C baseline output mismatch rc={rr.returncode}")
            if rustc is not None:
                rs_bin = td / f"{name}.rs.bin"
                r = run([rustc, "-O", str(bdir / "bench.rs"), "-o", str(rs_bin)])
                if r.returncode != 0:
                    fail(f"{name}: Rust baseline build failed: "
                         f"{r.stderr.decode(errors='replace')[:200]}")
                rr = run([str(rs_bin)])
                if rr.returncode != 0 or rr.stdout != expected:
                    fail(f"{name}: Rust baseline output mismatch rc={rr.returncode}")
    print(f"bench-corpus: OK ({len(names)} benchmarks across Aegir/C"
          + ("/Rust" if rustc else "") + ")")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
