# Aegir Benchmarks

The benchmark corpus measures release native programs built with
`aegir build -O2` against equivalent C (`cc -O2`) and Rust (`rustc -O`)
baselines. Each benchmark directory contains `bench.agr`, `bench.c`, `bench.rs`,
and `expected.txt`; every program prints the same result and the harness
verifies stdout before timing.

`benchmarks/realworld` is separate: twelve larger programs (parsers, stores, an
order book, a query engine, a ray tracer) in Aegir, C, Rust and Go, with their
own runner and rules. See [`realworld/README.md`](realworld/README.md).

## Running

```sh
make bench          # build release compiler/runtime; regression + compile budgets
make bench-strict   # enforce production runtime targets (C/Rust parity)
make bench-report   # report timings/ratios without failing thresholds
python3 tools/bench/run_bench.py --lang build/release/aegir --out /tmp/summary.json --compile  # local run without overwriting reference results
```

`tools/bench/run_bench.py` builds each Aegir program with `aegir build -O2`,
compiles the C baseline with `cc -O2` and the Rust baseline with `rustc -O`
(`-pthread` where needed), verifies stdout, runs a warmup per binary plus
interleaved timed rounds (default 9, rotating binary order to cancel host
drift; median), and records per-run standard deviation in
`benchmarks/results/summary.json`. Workloads are scaled above process-startup
noise, and baseline inputs are runtime-opaque (`volatile` in C,
`std::hint::black_box` in Rust, and a non-foldable `arg_count()` guard in
Aegir) so compilers cannot constant-fold the benchmark loops away.

## Gate rules

- **Correctness first:** a wrong/missing stdout, stderr, or exit status fails
  the benchmark and is never timed as a valid result.
- **Production runtime target (`--strict`):** Aegir release binary is within
  **10%** of the C `-O2` baseline and within **15%** of the Rust `-O` baseline,
  with no absolute timing floor.
- **Transitional regression gate (`--check`):** enforces the per-benchmark
  ceilings in `spec/budgets.toml` and prints remaining strict-target gaps
  (currently the Phase 2 optimizer/collection-lowering work). The ceilings
  ratchet down as those gaps close.
- **Compile-time budgets** (from `spec/budgets.toml`):
  hello check/build, native binary size/startup, stdlib probe check/build, a
  40-module package (check, cold build, cache-hit build, one-file edit
  rebuild), a generic-heavy probe (check/build), and a 10-dependency package
  DAG cold build timed at `-j1` and `-j4` (isolated `LANG_CACHE`).
- **Startup/footprint:** the hello-world native binary links only `librt` +
  libc/pthread and contains no VM/compiler symbols (checked by
  `tests/ffi/run-ffi-tests.sh`).
- No network access and no wall-clock-dependent program output.

## Runtime corpus

| Area | Benchmark | Workload |
|---|---|---|
| Arithmetic loops | `benchmarks/arith` | 100M unsigned wrapping recurrence iterations |
| Function calls / recursion | `benchmarks/fib` | recursive `fib(36)` |
| Struct/field access | `benchmarks/struct` | 20M mutable field updates through `&mut` with bounded state |
| Atomics/threads | `benchmarks/threads` | 4 threads, 2M seq_cst atomic adds |
| Stdlib Vec/collections | `benchmarks/vec` | 8M pre-sized `Vec[i64]` push/get/iterate operations |
| Strings | `benchmarks/strings` | 40M byte scans over a concatenated immutable `str` |
| Generic dispatch | `benchmarks/generics` | 5M monomorphized generic struct/function operations |
| Hashing / modulo | `benchmarks/hash` | 4.5M multiply-add-modulo recurrence iterations |
| JSON-like parsing | `benchmarks/json` | 120k scans of a 144-byte token stream (strings, numbers, literals, nesting) with fixed-array bounds-check elision |
| RC/drop (deterministic RAII) | `benchmarks/drop` | 1.5M move-into-parameter constructions/destructor calls updating a seq_cst global |
| Generic data structure | `benchmarks/map` | 80k generic `Map[i64,i64]` lookups/updates over 16 keys plus checksum mixing |
| Compile/package workloads | `tools/bench/run_bench.py --compile` | hello, stdlib probe, 40-module package cold/cached/incremental, generic-heavy probe, and 10-dependency package DAG `-j1`/`-j4` |

The corpus uses the same scaled-workload and runtime-opaque-input rules for
all entries; each directory has `bench.agr`, `bench.c`, `bench.rs`, and
`expected.txt`, and `tests/tools/check_bench_corpus.py` validates files,
expected outputs, and budgets without timing. `benchmarks/results/summary.md`
records the reference-workstation release summary; local bare-metal runs
(especially without `rustc`) should use `--out <path>` rather than overwriting
those reference results. Optional backend tiers (`--backend=llvm`/`--emit=llvm`,
`--lto`, `--pgo-generate`/`--pgo-use`) are performance/flag tests outside the
default release corpus gate.

## Platform and release notes

Committed benchmark numbers are measured on the Tier 1 reference platform
(Linux x86-64, glibc, Ubuntu 24.04-class toolchain) using release artifacts
built by `make bench`. The supported platform matrix and CI mapping are in
[`docs/internals/platforms.md`](../docs/internals/platforms.md); ARM64 CI
reports benchmarks from the `ubuntu-24.04-arm` job when run, and timings are
not compared numerically across architectures. `make platform-test` checks the
host platform/toolchain and VM/native parity; `make release-test` verifies that
source tarballs/SBOM/provenance are reproducible and signed/verified with the
release workflow documented in
[`docs/internals/release-process.md`](../docs/internals/release-process.md).
