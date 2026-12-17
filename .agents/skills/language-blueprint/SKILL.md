---
name: language-blueprint
description: Design and build a new systems programming language in the C/Rust family with the safety of Rust, the runtime speed of C/Rust, the compile speed and compact syntax of C, a one-command build/run workflow, and a machine-checked proof/test gate that makes agent mistakes fail fast. Use when designing language semantics, choosing safety/ownership and compilation models, defining the CLI and grammar, specifying verification/proof obligations, or adding the verification gate that every change must pass.
license: MIT
---

# Language Blueprint: Fast, Safe, Simple, Verified

Build the language around three constraints from day one, because retrofitting any of them is a rewrite:

1. **Runtime speed like C and Rust, safety like Rust** — native ahead-of-time code on the release path (no interpreter or tracing-GC tax), memory safety and data-race freedom by construction, no undefined behavior in safe code, explicit cost for every allocation and copy, and benchmark gates that hold C/Rust parity.
2. **Compile speed and simplicity like C** — a small orthogonal grammar, linear type checking, separate compilation with content-hash caches, fast single-pass release codegen, and a single `lang build` / `lang run` without project config files.
3. **A verification gate that catches agent mistakes** — the language carries contracts and an executable spec, and one command proves or tests every change; no claim of correctness exists without a machine-checked obligation passing.

Read `references/design.md` before choosing feature semantics, `references/proof-gate.md` before designing the contract/proof system or test harness, and `references/cli-and-build.md` before defining commands and the module/build model. Every design decision must be backed by a test in `tests/conformance/` and, for semantic invariants, a proof obligation.

## Feature baseline (start here, adjust deliberately)

**Syntax (C-like systems language, compact and orthogonal):**
- Semicolon-terminated statements, braces for blocks, explicit types in C-family declaration style (`Type name = expr;`); no newline-sensitive statement parsing/ASI; no operator overloading in user code.
- Modules/files at top level with explicit imports; top-level declarations; no nested functions except closures/lambdas if the spec needs them.
- Explicit numeric types (`i8..i64`, `u8..u64`, `f32/f64`, `usize`/`size_t`) and C-compatible memory layout; no implicit numeric conversions, no truthiness, no `null` (`Option[T]`/`Result[T, E]` via sum types).
- **Explicit types everywhere; no `:=`, no type inference beyond literal/constant typing; no Hindley–Milner.** Generic type parameters are explicit; generic bodies are checked once and **monomorphized with a cached instantiation table** in release for zero-cost generics (compact generic instantiation in debug is fine if behaviorally identical and differential-tested).
- Pointers/slices/arrays explicit and C-ABI-friendly; `@repr(c)` for FFI; `unchecked` blocks for raw pointers/FFI with proof.
- Errors are values, checked explicitly (`Result`/`Option` with `?` propagation); no exceptions, no hidden control flow. Panics/traps only from defined checks (bounds/overflow/division in safe code) or explicit `unreachable`; `unchecked` opts out with documented proofs.

**Memory and concurrency (safe speed):**
- Choose one ownership model and stay with it (see `references/design.md`):
  - *Recommended default for a first version:* **immutable by default, `mut` explicit, value semantics for structs (stack-allocated, no hidden heap boxing), moves + borrow checking at function boundaries or RC without hidden tracing GC, arena/region support, and `send`/`share` capability checks for concurrency** — Rust-level safety in the common case with a far simpler borrow-checker UX and C-level runtime cost.
  - **No tracing GC in the default memory model.** A GC would undercut runtime parity with C/Rust and add pause behavior to the semantics; if one is ever offered, it is an explicit opt-in library (e.g. `gc.Allocator`), never the default for ordinary values.
  - Or full borrow checking with non-lexical lifetimes if the team accepts the complexity; do not invent a third partial scheme.
- Bounds-checked indexing and overflow checks in safe code by default; checks are elided only when range/type analysis proves them (verified and tested), and an `unchecked` block requires a written proof obligation (see proof gate) or a lint + test that the bound holds.
- No data races: parallel execution only via explicit `spawn`/`chan`/`async` constructs that enforce `Send`-like transfer rules at compile time.
- Zero-cost abstractions: monomorphized generics, static dispatch by default, inlined small functions across packages where the release backend allows, explicit `clone`/allocation, no hidden copies or boxing. When zero-cost and compile speed conflict, keep the *language semantics* zero-cost and defer optimization to the release backend; never insert hidden runtime overhead to simplify codegen.

**Compilation model (C-fast compile, C/Rust-fast runtime):**
- Two backends, one semantics. **Dev backend** (bytecode VM or direct threaded interpreter) makes `lang run`/`lang test` instant, like `go run`. **Release backend** is native ahead-of-time — emit C and hand it to the system C compiler (`cc -O2`/`-O3`) first, because that buys C runtime performance and C compile speed immediately with a small compiler; add an LLVM or direct x86-64/ARM64 backend later behind the same IR and the same verification gate. Release output is a self-contained native binary.
- Deterministic, separate compilation per package. Package cache keyed by content hash of sources, dependency interfaces, compiler version, and flags; incremental rebuilds touch only changed packages. Monomorphized generic instances are cached by instantiation key so compile time stays near C even with full specialization.
- Single-pass or two-pass parsing with error recovery; AST → typed IR → target. Release codegen performs only the optimizations that pay for their compile time (inlining small functions, constant folding, bounds-check elision proved by range analysis, dead code); no expensive whole-program passes in the default release build. Staged/per-package parallel compilation keeps `-j` scaling like C.
- No cross-package inlining or whole-program generic specialization required for *correctness*; those are release optimizations controlled by flags and covered by the differential/benchmark gates.
- Compiler itself in C (matching the repo's other skills) with the checkable invariants from `c-best-practices`.
- **Performance is a tested property:** `lang bench` runs benchmark programs and compares against checked-in C/Rust baseline numbers with a tolerance; CI fails on significant regressions. Runtime benchmarks cover arithmetic loops, struct/array access, string handling, generics/abstraction overhead, allocation/RC, and channel/thread throughput. Compile-time benchmarks cover cold stdlib build, incremental rebuild after one-file edit, and generic-heavy package build, with budgets in the same order as C toolchains.

**One-command workflow:**
- `lang run file.lang` compiles (cached) and runs, no config, no manifest required for single files.
- `lang build [dir]` builds the package into `build/` with the same cache; `lang test` finds `_test.lang` files and runs them; `lang verify` runs the proof gate; `lang fmt`, `lang doc` later.
- Minimal module rules: directory = package; one package per directory; no cyclic imports; imports are explicit and resolved from the package root and `stdlib/`. A `lang.toml`/manifest is optional metadata (name, version, deps), never required for `run`/`build` of a package-local tree.

## The verification/proof gate

A language designed for AI-assisted development must make mistakes **fail loudly and mechanically**. Design the gate into the language, not as an afterthought:

1. **Contracts on functions** (`requires`/`ensures`/`invariant`/`decreases`) with a machine-checked path:
   - Runtime checks in debug builds (`lang test`, `lang run --debug`).
   - Static proof obligations discharged by an SMT solver (Z3-compatible syntax subset) or a proof assistant/IR (Lean/Dafny-style) for the statically provable subset; `lang verify` runs the solver and fails on any unknown or violated obligation in verified modules.
   - Every contract has a stable ID; `lang verify --list` shows proved / runtime-checked / unproved obligations.
2. **Executable specification / reference interpreter**: a small, unambiguous, heavily tested reference interpreter (in a host language, not the new language) is the semantic oracle. Differential tests run conformance programs through both the compiler's output and the reference interpreter and compare stdout, stderr, exit codes, and diagnostics.
3. **A total semantic test corpus**: every grammar rule, type rule, diagnostic code, and runtime behavior has a self-describing conformance test (`// expect:`, `// expect-error: E0123`). The compiler refuses to be called complete if a spec section lacks a test; CI fails on uncovered diagnostic codes or grammar productions (coverage tracked by `scripts/spec-check`).
4. **Property-based + fuzz + mutation gates**: fuzz lexer/parser/typechecker/evaluator with ASan/UBSan; property tests for type soundness invariants (well-typed programs do not get stuck: progress/preservation executed on random programs using a small-step reference interpreter); mutation testing on the corpus so the suite demonstrably catches broken compiler behavior.
5. **Translation validation / self-check**: for each optimized stage (IR verifier, bytecode verifier, optimizer passes), run a verifier on the output and check semantic equivalence on a corpus. Trusted computing base stays small and documented in `docs/internals/trusted-core.md`.
6. **Performance and semantic-parity gates**: dev backend and release backend must produce identical observable behavior on every conformance test (differential run both ways), release must pass `lang bench` against C/Rust baselines and compile-time budgets, and `lang verify` on the release tree must pass with the same obligation results as debug.
7. **Agent definition of done**: no "done" without `lang verify` + `lang test` + `lang bench --check` + `lang fmt --check` exiting 0 on the final tree, outputs read, and any new diagnostic/grammar rule/tests committed together. An unproved obligation is a failure, not a warning; a benchmark regression or dev/release disagreement is a failure too.

## Order of work

1. Write `spec/` skeleton and `grammar/grammar.ebnf` first: lexical rules, statements, declarations, types. Keep the grammar small enough to read in one sitting.
2. Build the reference interpreter (semantic oracle) and the conformance runner before optimizing anything.
3. Build the compiler in the fast-compilation model: lexer → parser → resolver/types → typed IR → dev bytecode VM (for `lang run`) plus a C-emitting release backend (`lang build --release` → `cc -O2`). Both are needed from the start so dev/release parity tests exist before features pile up.
4. Add contracts and runtime checks; then the `lang verify` SMT path and obligation IDs; then differential (dev vs release vs reference interpreter) + property/fuzz gates in CI.
5. Add the package cache, separate compilation, and cached monomorphization before adding optimization passes. Fast rebuilds are a correctness feature for agents; `lang bench` and compile-time budgets are wired into CI here too.
6. Only then add native/LLVM codegen, generics breadth, stdlib breadth, tooling (fmt/lint/LSP), and self-hosting — each behind the same verification gate, benchmark gate, and CLI conventions.

## Non-negotiables

- No safe-code UB, no data races, no unchecked `unchecked` block without a proof/check; no feature that silently changes semantics between `run` and `verify`.
- No config file needed to run a single file; no hidden global cache state that changes program semantics.
- No release of a language feature without a spec paragraph, grammar rule, conformance tests, diagnostic IDs, and (where semantic invariants are involved) proof obligations.
- No hidden runtime overhead in safe code (no silent heap boxing, no GC in the default model, no checked operation that can't be elided when provably safe); no release build that abandons the safety checks without the `unchecked`/proof path.
- No claiming a compiler/typechecker change is correct or fast from inspection: run the gate, `lang bench --check`, and show the output.
