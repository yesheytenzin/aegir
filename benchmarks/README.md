# Aegir Benchmarks (M0 stub)

M0 defines the language core, reference interpreter, conformance corpus, and
diagnostic/exit-code contract. It has no native release backend, optimization
passes, or `lang bench` command yet (`spec/00-overview.md` §00.6), so this
directory is a placeholder for the benchmark methodology required by the
language blueprint. No benchmark suite is claimed to exist in M0.

## Baseline methodology for later milestones

The benchmark gate compares release native code against checked-in C and Rust
baselines on the same machine and compiler versions, with a fixed tolerance for
noise. Every benchmark records its exact source, expected output, compiler
flags, input size, and baseline source so results are reproducible.

### Runtime corpus (required coverage)

| Area | What it measures | Baseline shape |
|---|---|---|
| Arithmetic loops | integer add/mul/div/mod, checked arithmetic, branch-heavy loops | C `-O2` and Rust `-O` equivalents |
| Struct/array access | value copies, indexing, bounds-check elision | C struct/array loops |
| String handling | literal/byte-slice printing and copying | C byte-buffer loop |
| Generics/abstraction | monomorphized generic functions vs dynamic dispatch | C macro/template and Rust generic equivalents |
| Allocation/ownership | explicit allocations, moves/RC, cleanup cost | C malloc/free and Rust owned/RC equivalents |
| Channels/threads | message throughput and shared-state synchronization | C pthread and Rust channel baselines |

### Compile-time corpus

Compile time is a first-class budget, measured cold and incrementally:

1. Cold build of a representative package and the standard library.
2. Incremental rebuild after a one-file edit (must only rebuild dependents).
3. Generic-heavy package build (cached monomorphization must keep compile time
   near C, not exponential in instantiations).

### Gate rules

- `lang bench --check` (future command) runs the corpus and fails on runtime
  regression beyond the documented tolerance or compile-time budget overrun.
- Benchmarks verify output and checksum before timing; wrong output fails the
  gate, never counts as a fast result.
- Timing uses repeated warm runs with medians; correctness must never depend
  on wall-clock timing. Results are recorded with host, compiler, and flags.
- M0's reference interpreter is the semantic oracle for benchmark outputs; it
  is not a performance baseline.
