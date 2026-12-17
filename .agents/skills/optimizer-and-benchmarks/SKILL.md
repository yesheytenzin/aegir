---
name: optimizer-and-benchmarks
description: Build the optimization passes and performance benchmark gate for a new language — cheap high-payoff passes (inlining, constant folding, DCE, proved bounds/overflow check elision), pass verifier and equivalence goldens, C/Rust runtime baselines, and compile-time budgets. Use when adding an optimization, changing codegen performance, benchmarking runtime or compile speed, or enforcing performance parity.
license: MIT
---

# Optimizer and Benchmarks

Runtime parity with C/Rust and compile parity with C/Go are tested properties, not aspirations. Optimize only what pays for its compile time; every optimization is verified against the unoptimized semantics; every performance claim is measured against a checked-in baseline.

## Optimization policy

- **Default release (`-O2`) runs cheap passes only:** constant folding/propagation, dead code elimination, small-function inlining (shared budget, no exponential blowup), local simplification, predicted bounds/overflow check elision based on provable range/type facts (loop `0..len(a)`, non-zero divisors, checked literal ranges), layout/name lowering. No whole-program LTO, loop-invariant code motion requiring global analysis, or auto-vectorization in the default build unless measured compile-cost is negligible.
- **Expensive passes explicit:** `-O3` (loop opts, aggressive inlining), `--lto`, etc. off by default, benchmarked separately (runtime win vs compile-time cost recorded).
- **C backend leverage:** most optimization is delegated to the system C compiler (`cc -O2`), so the language optimizer focuses on: emitting C that is easy for GCC/Clang to optimize (locals not aliased via restrict where valid, simple control flow, no unnecessary copies/checks, direct layout), eliding checks the C compiler cannot prove, and not emitting patterns that defeat cc (opaque runtime helpers in hot paths, pointer spills). Do not duplicate GCC optimization passes in the front end.
- **Semantics-preserving, verified:** run the IR verifier before and after every pass; illegal IR is rejected. Each pass that changes observable structure has an equivalence test corpus (`tests/golden/opt/`): optimized IR/behavior must match unoptimized on conformance + property programs and on targeted pass tests; any pass bug is P0 with regression.
- **Check elision is proof-backed:** bounds/overflow check removal rules are either (a) implemented as small verified analyses with tests that the removed check was indeed unreachable on the range constraints (mutate the bound to confirm the check reappears), or (b) driven by SMT obligations (`contracts-and-proofs`) for `unchecked`/`requires` facts. `--no-check-elision`/debug verification mode for tests.
- **No unsafe optimization shortcuts:** no assuming no-aliasing without the ownership/`@restrict` rule, no fast-math by default (IEEE per spec), no skipping drop/RC semantics, no removing traps in `unchecked` without proof. Document each pass's assumptions in `docs/internals/optimizer.md`.
- **Deterministic:** pass output deterministic (stable ordering, deterministic inlining decisions), no timestamps/hash-random behavior; optimized vs unoptimized behavior identical on all conformance tests.

## Benchmark suite (`benchmarks/`)

- **Reference baselines in C and Rust** for the same programs: arithmetic loops, array/struct access + bounds-check elision, string processing/concat/format, generics/interface dispatch, allocation + RC/drop, threads/channels throughput, JSON-like parser/AST workload. Each benchmark directory: program in lang + C + Rust, input generator (fixed seed/size), expected output check (benchmarks verify result to avoid optimizing away work), timing script using `hyperfine`-style repeated warm runs (median/percentiles, pin CPU affinity if available, tiered sizes).
- **Runner `lang bench [--check] [--compile]`:** builds release binaries, runs each benchmark against baselines, enforces tolerance (documented per benchmark; default fail >10% slower than C baseline / >15% vs Rust baseline, plus absolute floors to avoid noise at tiny times) and reports ratios; `--check` exits nonzero on breach; `--compile` reports compile-time budgets. Noise handling: multiple iterations, confidence check, compare against stored baseline numbers from the same CI hardware class; local runs opt-in warn-only unless `--check`. Results JSON under `benchmarks/results/` (summary committed per release, raw gitignored).
- **Compile-time benchmarks:** cold stdlib build, one-file incremental rebuild (must be sub-second scale), generic-heavy package build, full `lang verify` on stdlib; budgets in the same order as C/Go (e.g., cold stdlib under a few seconds; `lang run` hello-world compile + start < 100ms after cache miss on dev backend; measured relative to `cc`/`go` baselines where possible). A change exceeding budget fails CI unless budget intentionally updated in the same change with justification.
- **Startup/footprint:** hello-world binary startup and RSS vs C baseline; binary size sanity; no interpreter/GC init on release path.
- **Zero-cost inspection tests** (with `native-codegen`/`ownership-and-memory-model`): emitted C for benchmark patterns has no bounds checks in `0..len(a)` loops, no RC ops around borrows, `Option[Int]` is tagged value (no heap), no hidden allocation in slices; assert via text checks + disassembly when toolchain available.

## Implementation (compiler in C)

- Pass manager over `IrModule`: each pass `run(module, diag) -> ok/err`, logs pre/post stats with `-v` (instruction counts, checks elided, inline count, compile ms). Pass tests live in `tests/unit/test_opt_*.c`; verifier run around passes; pass enable/disable flags (`--passes=name,-name` for debugging).
- Range/flow analysis for check elision: simple bounded-value/range lattice over ints, lengths, loop induction vars; bail out to runtime check whenever uncertain (correctness first). Every elision decision recorded in IR metadata (`sec`/reason) so codegen and debug/test can verify.
- Cache: optimized IR/emitted C keyed by IR hash + pass config + compiler version (`cli-and-build-system`); never reuse across configs/flags changes.

## Checklist

- [ ] New pass: documented assumptions/proof in `docs/internals/optimizer.md`, verifier before/after, unit tests, golden/equivalence diff, deterministic output, `-O2` compile-time budget measured.
- [ ] Behavior unchanged: conformance + differential tests pass with pass on/off (and both), ASan/UBSan clean.
- [ ] Check elision backed by analysis test or proof; mutation test re-inserts check when bound uncertain.
- [ ] Benchmark baseline updated when adding a benchmark (lang+C+Rust), result verified to prevent dead-code elimination, tolerance documented.
- [ ] `lang bench --check` and compile-time budgets green; regressions justified in commit/CHANGELOG or fixed.
- [ ] Zero-cost inspection tests added for new abstraction/pattern; startup/bench number recorded.
