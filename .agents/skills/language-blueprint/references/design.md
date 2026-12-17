# Design Trade-offs: Safety, Speed, Compile Time, Simplicity

The four goals pull against each other. Use this file to pick a coherent point and record the decision in an RFC.

## Memory model options

| Model | Safety | Runtime cost | Compile cost | Complexity for users |
|---|---|---|---|---|
| Full Rust borrow checker (NLL/Polonius) | High (no GC, no UB) | Zero (moves) | High (region inference, errors) | High (lifetimes, `Pin`, etc.) |
| Affine types + reference counting (no cycles or cycle breaker) | High (no UAF/races; cycles leak unless handled) | Cheap atomic/non-atomic RC | Low (local checks, no regions) | Medium-low |
| Regions/arenas + capability rules | High within region; escape checked | Zero | Low-medium (escape analysis) | Medium |
| Tracing GC (optional managed runtime) | High memory safety, still needs race freedom | GC pauses / overhead | Low | Low |
| Opt-in GC library, no GC in default model | High for GC types | Only where opted in | Low | Low |
| Manual malloc/free | None | Zero | Low | High (UB) |

Recommendation for a first version aiming at **Rust-level safety and C/Rust runtime speed** with a simpler UX and C compile speed:
- Values: structs/arrays are values, stack-allocated by default with C-compatible layout; copying is explicit for large values (`clone`), implicit only for small fixed-size values. No hidden heap boxing of ordinary structs/enums; `Option[T]` is a tagged value, not a pointer unless T is recursive.
- Ownership: single owner + move with static borrow checking where feasible; where lifetimes get too complex, the fallback is **non-atomic reference counting with `Weak[T]`, cycles forbidden or broken explicitly**, never a tracing GC. Zero-cost guarantees must hold in `--release`: no reference-count increments inserted around borrowed values, no hidden allocation.
- Mutability: `mut` marker; aliasing a `mut` reference while other refs exist is rejected at compile time (the same `&mut` exclusivity rule as Rust) even if lifetime analysis is simplified.
- Concurrency: `spawn` moves its captures; shared state is `Atomic[T]` or locked `Mutex[T]` with no manual unlocking (RAII guard), so the compiler guarantees no data races in safe code by ownership/`Send` rules. No green threads runtime unless opt-in; OS threads map 1:1 with C/Rust performance.
- **No tracing GC in the default memory model.** GC pauses and write barriers break runtime parity with C/Rust; if GC is offered, it is an explicit opt-in library (`gc.Allocator`) with its own types, never implicit for ordinary allocation.
- Document the guarantee precisely in `spec/memory.md`: which programs are safe, what the compiler proves, what `unchecked` waives, and the exact release-mode cost model (moves, RC, bounds/overflow checks, allocation sites).

## Numeric and bounds semantics

- `+ - *` on signed integers checked in safe code (panic/trap is a defined error, not UB; testable behavior). Unchecked variants are explicit (`+%`, or `unchecked { a + b }`).
- Indexing is bounds-checked; compiler elides checks only when a proof obligation or range analysis proves them — with a test/verifier confirming the elision rule, never ad hoc.
- Float: IEEE-754, no fast-math by default; NaN comparisons follow the spec; conversions explicit and checked.
- Shifts, division by zero, and overflow have defined, tested trap semantics in safe code.
- `unchecked` blocks are allowed only where the programmer supplies either an SMT-discharged proof of the precondition or a `// invariant:` comment plus a conformance test; the verifier records the waiver.

## Runtime speed parity with C and Rust

Targets are benchmarked, not asserted. The release path must be able to do what C/Rust do at the same order of magnitude:

- **AOT native output**: `lang build --release` emits a native binary with no interpreter, no VM dispatch, and no runtime startup cost beyond libc/allocator startup. The simplest route to C parity: emit C and compile it with the system `cc -O2`/`-O3` (inherits the whole GCC/Clang optimizer); the fallback/next route is LLVM or direct machine code behind the same IR.
- **Explicit cost model**: every operation has a predictable cost documented in `spec/performance.md` — value copies, moves, RC inc/dec where used, bounds checks, overflow checks, allocation sites, channel send, string concat. No hidden allocation, no hidden copies, no hidden boxes, no hidden locks.
- **Bounds/overflow checks are cheap and elidable**: a predictable branch or `cmov` when not proved; range/type analysis removes checks in hot loops (e.g. `for i in 0..len(a) { a[i] }` has zero checks) and the elision is verified by a test/obligation, not guesswork.
- **Optimizable abstractions**: static dispatch by default, monomorphized release generics, small-function inlining, struct layout control (field order/repr), no virtual dispatch unless `dyn`/interface is explicitly used. FFI with C ABI structs and functions is direct, not marshalled.
- **Concurrency at OS-thread speed**: no global lock or central scheduler in the default runtime; channels/mutex atomics use native primitives; single-threaded programs pay nothing for concurrency machinery.
- **Benchmark suite and gate**: `benchmarks/` holds C and Rust reference implementations of the same programs (loops/arithmetic, array/struct access, string processing, generics/interface dispatch, allocation/RC, channel/thread throughput, JSON-like parser). `lang bench --check` runs language vs baselines and fails CI above a documented tolerance (e.g. >10% slower on release, or absolute budget). Results are tracked per release.
- **Escape hatch for the last few percent**: `unchecked` blocks, `@inline`, `@repr(c)`, raw pointer/FFI modules with proofs — Rust's `unsafe` equivalent, gated by the verification rules.

## Compile speed rules (C's lesson)

Targets: cold build of the stdlib and a medium package in seconds, incremental rebuild under a second, scaling with `-j` like C. Benchmarks (`lang bench --compile`) enforce budgets on cold stdlib build, one-file incremental rebuild, and a generic-heavy package, measured against C toolchain build times.

- **Linear-ish type checking**: no global inference, no type classes; explicit declaration types everywhere (C-like; literal/constant typing only). Generics: bodies checked once against constraints; monomorphize with a **cache keyed by instantiation** in release so repeated builds and unchanged instantiations cost nothing; a compact debug instantiation is allowed only if behaviorally identical (differential tests).
- **No header/implementation split double parse**: one module syntax, parse once per package, cache typed package interfaces (`.iface`-like) keyed by content hash.
- **Separate compilation**: a package depends only on the interfaces of imported packages, not their bodies; interface changes invalidate only dependents.
- **Simple IR**: typed tree or low-level SSA-lite; few passes; release default runs only cheap high-payoff passes (small-function inlining, constant folding, dead code, proved check elision). No expensive whole-program optimization before the gate is green; expensive passes are explicit flags (`-O3`/`--lto`) budgeted separately.
- **Fast dev backend**: `lang run` uses a bytecode interpreter or direct threaded interpreter that starts in milliseconds; release uses the native/C backend. The dev VM is never the release runtime.
- **C emitter is cheap to compile**: generate straightforward C with one function per language function, minimal macros, no giant generated tables per program unless small; keep compile times of emitted C comparable to hand-written C (`cc -O2` on the generated output is part of the compile-time budget).
- **Parallelism**: type-check and codegen independent packages in parallel; deterministic diagnostics order (stable sort by span) so parallel builds produce identical output.
- **Cache correctness**: cache key includes compiler version, source content hash, flags, backend, dependency interface hashes, and generic instantiation set; cache never affects semantics (`lang verify` reruns necessary obligations, never trusts cached proofs across compiler changes).

## Syntax rules that keep it simple and fast to parse

- **LL(1)-ish statement grammar, C-family conventions:** braces, semicolon-terminated statements, newlines carry no semantic meaning (no ASI). Define the exact declaration syntax and precedence table explicitly in the grammar; prefer C-readable forms over inventing new punctuation.
- One way to declare a variable, one way to write a function, one error-propagation operator.
- No macros in the core language; no template metaprogramming; comptime limited to constant folding and simple compile-time functions if needed, with deterministic limits.
- Types are written left-to-right and readable without a type-system textbook: `name: Type`, `func f(x: Int) -> Result[Int, Error]`.
- Keep the keyword set under ~25; keep the grammar's special forms list in `spec/` and enforce it in `grammar/grammar.ebnf`.

## Safety/verification cost budget

- `lang test` default run should finish in seconds on the stdlib corpus; runtime contract checks are on in debug/test, off in release (unless `verify` mode).
- `lang verify` uses SMT per obligation with per-obligation and total budget; a timeout is reported as `unknown` and blocks a verified build. Every new invariant needs a small, solvable obligation — avoid constructs that blow up solver time (deep quantifier nesting, nonlinear arithmetic); provide a bounded/reference path when the solver cannot prove something.
- The **trusted core** (code whose correctness is assumed, not proven: lexer/parser implementation? no — the proof checker, SMT solver, codegen emission) is listed explicitly in `docs/internals/trusted-core.md` and kept as small as possible; every other compiler stage gets differential tests against the reference interpreter.
