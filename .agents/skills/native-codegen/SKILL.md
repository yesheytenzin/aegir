---
name: native-codegen
description: Implement the release native backend for a new language — emitting plain C compiled by the system cc -O2/-O3 first (later LLVM/direct machine code), C ABI and runtime linking, bounds/overflow check elision, translation validation, and runtime-parity benchmarks. Use when writing or changing code generation, the C emitter, backend flags, calling conventions, or emitted-code equivalence tests.
license: MIT
---

# Native Code Generation

The release binary must run at C/Rust speed while the default build stays C/Go-fast to compile. The pragmatic path is **emit plain C and let the system C compiler optimize it**, behind the same verifiable IR. LLVM or direct x86-64/ARM64 comes later without changing language semantics.

## C emitter (`src/codegen/emit_c.c`)

- **One emitted C function per language function**, plain C11, no giant macros/tables; names mangled deterministically with package prefix; `static` for internal symbols; no reliance on compiler extensions beyond a documented, feature-tested subset. Generated C must compile with `cc -std=c11 -O2 -Wall -Wextra` warning-free.
- **A shared runtime header/ABI (`librt`, `runtime-and-ffi`)** provides traits: `rt_trap(code, span)`, panic formatting, slice/string helpers, allocator hooks, atomics/threads/channels, RC helpers where the memory model requires. Generated code calls these; runtime code never depends on compiler internals.
- **Lowering is direct and predictable:** local slots → C locals; blocks → labels/gotos or structured code (prefer structured locals/gotos only for joins); `match` → switch on tag with checked exhaustive default trap; short-circuit → explicit branches. Values by value; moves compile to copies with lifetime reasoning (release optimizes them away); RC/drop calls emitted exactly where IR says, nowhere else.
- **Layout comes from the IR module:** struct/enum/slice/string typedefs emitted with exact sizes/alignment asserted by `_Static_assert` against the shared layout constants; C ABI structs use `@repr(c)` layout.
- **Bounds/overflow checks:** emit the check from IR (`if (i >= len) rt_trap(...)`); when range analysis in the optimizer elides a check, it marks the IR instruction; emit tests confirm `for i in 0..len(a)` has no checks and arithmetic in proved ranges is unchecked.
- **No interpreter/VM initialization** in release output; `main` calls generated entry with argc/argv translation and returns the language exit code. No hidden thread-local state, no global locks, no startup allocations beyond runtime init required by spec.
- **Determinism/reproducibility:** generated C is byte-identical for identical input; `-ffile-prefix-map`/`__FILE__` relative paths; no timestamps, no random name generation (use deterministic id counters). Emit `#line` directives so diagnostics/debuggers map to `.lang` spans (`debug-info-and-tooling`).
- **Compilation pipeline:** `lang build --release` → lower → optimize (cheap default passes, see `optimizer-and-benchmarks`) → verify IR → emit C into `build/release/gen/<pkg>/…` → invoke `cc -O2` with flags from config → link runtime + native libs → `build/release/<name>`. Compile-time budget includes the `cc` step; cache generated C and objects per package keyed by IR hash + flags.

## Backends and flags

- `--backend=c|llvm|native`, default `c` initially; `-O0..-O3` (release default `-O2`), `--emit=c|ir|asm`, `--no-cache`. Expensive flags (`-O3`, `--lto`) explicit and budgeted separately.
- `--release` implies native AOT; `lang run` uses the dev VM unless `--release` is passed; both must agree on observable behavior for every conformance test (differential gate).
- All backends consume the same verified IR and the same layout/ABI specs. A semantic disagreement between backends is a P0 bug with a differential regression test.

## Translation validation and tests

- **IR verifier** (`ir-and-bytecode`) runs before emission; **emitted-C sanity check** compiles with warnings-as-errors in CI.
- **Differential runs:** every conformance program runs under reference interpreter, dev VM, and release binary; outputs/stderr/exit code must match. Error/trap messages use the same registered codes.
- **Golden emitted C:** `tests/golden/c/` snapshots for representative features (values, generics monomorphized, loops, match, RC/drop, traps), reviewed like code. Golden C must actually compile in CI.
- **Emitted-code inspection tests** (from `ownership-and-memory-model` and optimizer): no RC ops around borrows, no extra copies/allocs, no bounds checks where proved, no hidden boxing of `Option[Int]`; assert via regex/text checks on emitted C and via benchmarks.
- **FFI tests:** call C functions with structs/strings/pointers; verify ABI alignment and ownership rules (`runtime-and-ffi`).
- **Benchmarks:** `lang bench --check` runs release binaries vs C/Rust baselines (loops/arith, arrays/structs, string handling, generics/dispatch, allocation/RC, threads/channels, JSON-like parser); fail on tolerance breach; compile-time budgets for cold/incremental/generic-heavy builds (`optimizer-and-benchmarks`).
- **Sanitizers:** run tests with release-equivalent code generated under ASan/UBSan too (`CONFIG=asan` release backend) so codegen bugs are caught; fuzz parsers of emitted data structures not needed but fuzz IR→C on random verified IR.

## Checklist

- [ ] New language feature: IR lowering + C emission + runtime helper (if needed) + golden C + conformance/differential tests + verifier rule.
- [ ] Emitted C compiles warning-free with project flags; no UB (ASan/UBSan clean on tests).
- [ ] Layout constants match IR/spec with `_Static_assert`s.
- [ ] No interpreter/GC/global lock in release output; `#line`/spans map back to `.lang`.
- [ ] Benchmarks within tolerance of C/Rust baselines; compile-time budgets unchanged or justified.
- [ ] Deterministic emitted output; cache key covers IR hash + flags + backend version.
