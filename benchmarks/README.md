# Aegir Benchmarks (M2)

M2 adds a native C backend (`lang build`) and a small checked-in benchmark
corpus with equivalent C and Rust baselines. Each benchmark directory contains
`bench.agr`, `bench.c`, `bench.rs`, and `expected.txt`; every program prints
the same result and the harness verifies stdout before timing.

## Running

```sh
make bench          # build release compiler/runtime, check runtime + compile budgets
make bench-report   # report timings/ratios without failing on tolerance
```

The runner is `tools/bench/run_bench.py`. It builds each Aegir program through
`lang build -O2`, compiles the C baseline with `cc -O2` and the Rust baseline
with `rustc -O` (both `-pthread` where needed), runs warmup plus repeated timed
runs (median), and records `benchmarks/results/summary.json`.

## Gate rules

- **Correctness first:** a wrong/missing stdout, stderr, or exit status fails
  the benchmark and is never timed as a valid result.
- **Runtime tolerance:** Aegir release binary must be within **10%** of the C
  `-O2` baseline and within **15%** of the Rust `-O` baseline, with an absolute
  floor of **10 ms** on the per-run comparison to avoid noise on tiny timings.
- **Compile-time budgets** (read from `spec/budgets.toml`):
  - cold `lang build` of `examples/hello.agr` to a native executable:
    `max_hello_build_ms` (default 5000 ms);
  - `lang check examples/hello.agr`: `max_hello_check_ms` (default 500 ms).
- **Startup/footprint:** the hello-world native binary links only `librt` +
  libc/pthread and contains no VM/compiler symbols (checked by
  `tests/ffi/run-ffi-tests.sh`).
- No network access and no wall-clock-dependent program output.

## Runtime corpus

| Area | Benchmark | Baseline shape |
|---|---|---|
| Arithmetic loops | `benchmarks/arith` (u64 accumulation loop) | C `-O2`, Rust `-O` |
| Function calls / recursion | `benchmarks/fib` (recursive `fib(30)`) | C `-O2`, Rust `-O` |
| Struct/field access | `benchmarks/struct` (2M mutable field updates through `&mut`) | C `-O2`, Rust `-O` |
| Atomics/threads | `benchmarks/threads` (4 threads, 800k seq_cst atomic adds) | C pthreads, Rust `std::thread` |

Arrays/slices, generics/dispatch, string processing, allocation/RC, and JSON
parsing remain deferred beyond M2 (`spec/00-overview.md` §00.6), so their
benchmark rows are not claimed yet. Compile-time benchmarks cover the hello
program; incremental/package/generic-heavy build caches are deferred with the
package/build-cache milestone.
