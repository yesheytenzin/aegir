# Production readiness plan (post-M5)

Status: **Phase 3 fast compile/package architecture landed with item 3 frontend sema scope/declaration/instantiation indexing and line-table scanning (remaining frontend throughput work open); Phase 1 safety model and language-surface hardening in progress (reference locals/returns, drop/unchecked, compound/bitwise/shift, floats, module/block-scope constants, loop forms, `defer` and `for` loop contracts, match extensions, string indexing/ordering, `$"..."` interpolation and per-placeholder format specifiers, inhabited recursive aggregates with boxed layout, generic constraints/associated types/generic traits/practical higher-kinded parameters/inherent methods, generic concurrency payload handles, explicit atomic orderings/fences, channel `select`, scoped threads, stackful work-stealing M:N async tasks/timers, Send/Share marker impls/opt-out, thread-local state/allocators, unchecked-gated wait/wake and raw-pointer lock-free nodes, and `goto`/general statement labels accepted); Phase 0 measurement, safety baseline, and production-scope RFC set documented; Phase 2 items 1–2 in progress (verifier-checked CFG/SSA IR layer, dominators/natural loops/SSA def-use, dominance-based constant propagation and dead-store elimination landed; remaining SSA/global analyses open) and items 3–6 landed for emitter fusion/runtime tuning/delayed-widening check elision/direct x86-64 machine-code backend (`--backend=native`, no host C compiler)/direct verified-bytecode→LLVM IR lowering (`--backend=llvm`/`--emit=llvm`) plus cross-package LTO and PGO tiers/expanded corpus (ARM64 direct codegen remains open); Phase 4 self-hosting/hardening partial**
Last updated: 2026-12-21
Starting point: `0.6.0-m5`

This document defines the work required to move Aegir from a verified
pre-1.0 milestone compiler to a production-grade systems language/compiler:
**runtime speed comparable to C/Rust, compile speed comparable to C/Go, and
memory/thread safety comparable to Rust.** It is a planning document; normative
language changes still require RFCs and updates to `spec/`,
`grammar/grammar.ebnf`, `spec/features.toml`, diagnostics, tests, and docs
under the existing design-review process.

## Current baseline

Aegir M5 plus the production-track additions has a working lexer/parser/sema
pipeline, typed IR and verifier, bytecode v9 VM, native C backend (`cc -O2`),
runtime ABI 7, contracts and
`lang verify`, deterministic formatting/linting/fix/LSP/tooling, source
packages with lock/vendor/offline/cache plus per-package interfaces/artifacts,
a self-hosting subset compiler with a stage0→stage1→stage2/3 fixpoint, and a
full local gate (`make gate` / `scripts/ci-local.sh`).

Known production gaps from the M5 evaluation:

- Version `0.6.0-m5` is pre-1.0 with no cross-milestone source guarantees.
- Deferred language surface includes `i8`/`i16`/`u8`/`u16`, `usize`/`isize`,
  runtime-initialized/non-scalar mutable globals and generic/contract-bearing
  prototypes are accepted (with dependency-ordered runtime initialization,
  scalar/float/str/handle/aggregate/array/reference storage, drop cleanup,
  restricted single-thread borrows/reference aliases, and alpha-equivalent
  generic/contract prototype matching), slices/raw pointers, dynamic-array
  literals, and unchecked-gated pointer arithmetic are accepted, refinement
  types, forced preemption of pure-compute task loops and distributed/remote
  task surfaces, user-defined/generic exception types, and trait objects/
  dynamic dispatch/blanket impls and unsupported higher-order HKT forms
  (associated types, generic traits and `From` conversion, practical
  higher-kinded constructor parameters, inherent methods, first-class function
  values/lambdas/closures, Option/custom `?` with `From` error conversion, and
  cross-thread exception propagation/backtraces are accepted; Send/Share marker
  impls/opt-out, thread-local state/allocators, stackful work-stealing
  tasks/timers, and raw-pointer lock-free nodes are accepted) (static-dispatch
  traits, implementations, bounds, supertraits, generic methods, and method
  calls are accepted; compound/bitwise/shift
  assignment, integer bitwise/shift operators,
  IEEE-754 `f32`/`f64`, `Result` `?`, `unchecked`, `@repr(c)`/C exports,
  RAII drop/guards, `loop`/`do ... while`/labeled control flow, `defer`,
  `for` loop contracts, match expressions/patterns/guards, `str`
  indexing/ordering, `$"..."` string interpolation, `{expr:spec}` format
  specifiers, inhabited recursive aggregates with boxed layout, generic
  `chan[T]`/`mutex[T]`/`atomic[T]` payloads, explicit atomic orderings/fences,
  channel `select`, scoped threads, FIFO M:N `async`/`await` tasks with
  cancellation, unchecked-gated atomic wait/wake, and function-scoped
  `goto`/general statement labels are accepted).
- FFI supports `extern "C"` calls/exports with scalars/flat structs,
  pointers, references, slices, `str`/C strings, callbacks/trampolines,
  ownership/allocator helpers, `@repr(c)`, generated headers, and compiled C
  interop under the `unchecked` boundary; custom/non-C calling conventions
  remain missing.
- Packages include path/file/git/registry sources (protocol-v1 index metadata,
  HTTPS/TLS CA pin/bearer auth, bounded redirects, cache `.sha256` sidecars and
  offline tree-hash verification, deterministic lock/vendor/offline/audit),
  deterministic semver, checksums/signatures, explicit `pub` module
  privacy/exports (`E0371`, `pub`-only package interfaces), per-package
  interfaces/artifacts, monomorphization caching, parallel DAG builds, and
  explicit rejection of arbitrary/declarative build scripts and hooks
  (`E0345`); publisher/advisory registry APIs, semver `||` unions,
  distributed caches, and full-language self-hosting remain deferred.
- The bootstrap compiler covers a subset and now emits host diagnostic codes
  and spans for detected errors; it implements explicit generics/type
  parameters with monomorphization, static traits/bounds/dispatch, the
  auto-loaded prelude Option/Result with `?` propagation, and the generic
  `core`/`math`/`text::string`/`collections` stdlib subset. Full-language
  self-hosting (inhabited recursive aggregates/boxed layout, reference
  fields/payloads and aggregate reference storage, module/block constants,
  non-extern prototypes/globals and runtime-initialized mutable globals,
  floats, match/interpolation/loop/defer/goto forms, error values/typed
  exceptions, the concurrency extension with `E0372`/`E0373`, module privacy/
  `E0371` enforcement, tools/LSP/verify/package commands on stage1/stage2),
  and host-compiler retirement remain deferred.
- Verification is bounded to the supported linear/bool fragment; unsupported
  formulas return `unknown`.
- The original benchmark gate used a 10 ms absolute floor and tiny workloads
  that masked overhead/startup: it reported Aegir at roughly 6.1× C for
  `fib`, 3.6× for `struct`, 2.3× for `vec`, and 1.8× for `strings`, while
  compile-time measurement covered only hello-world. The Phase 0 baseline
  below now scales workloads, uses runtime-opaque inputs, removes the timing
  floor from target checks, and adds compile benchmarks. `make bench-strict`
  now passes and is enforced by `make gate` and CI.

## Production contract

These are the acceptance targets for the production track. Targets are measured
on the committed benchmark corpus on pinned runners and enforced by `make gate`
and CI.

### Runtime

- Every scaled benchmark is within **10% of C `-O2`** and **15% of Rust `-O`**.
- All safety checks remain enabled by default; check elision is allowed only
  when range/flow analysis proves the check redundant, with verifier and
  counterexample tests.
- No benchmark result may be hidden by an absolute-time floor: workloads are
  scaled or normalized so slow/fast differences are measurable.
- VM, reference interpreter, and native output agree on stdout, stderr, traps,
  exit codes, and contracts for every conformance test.
- Startup and binary size stay within `spec/budgets.toml`; single-threaded
  programs do not initialize heavy runtime state.

### Compile speed

The default build path must be C/Go-fast and must not invoke LLVM or expensive
whole-program optimization. Initial budgets, calibrated after Phase 0:

- Hello check stays well under 10 ms; native hello build under 100 ms.
- Cold stdlib build under a few seconds on CI hardware.
- A medium (~100-file) package checks/builds in single-digit seconds cold,
  with near-linear per-core parallel speedup across independent packages.
- Incremental single-file edit rebuild under 200 ms for a small/medium package.
- Generic monomorphization/instantiation time is bounded and cached; no
  superlinear generic explosion.
- Emitted C, IR, bytecode, cache keys, and artifacts are deterministic and
  reproducible.

### Safety

- Safe code has no undefined behavior and no data races; bounds, overflow,
  division, null/deref, and ownership violations trap or are rejected with
  registered diagnostics.
- `unchecked` is a small, explicit, proof/waiver-gated boundary used by
  runtime/stdlib/FFI only; every site is reported and audited.
- FFI ownership, allocator, ABI, layout, callback, and thread-entry rules are
  explicit and tested with C interop programs.
- Every semantic rule has spec text, grammar/diagnostics, conformance tests,
  negative tests, and where applicable proof obligations.
- Sanitizers, TSan concurrency stress/litmus tests, fuzzing, property tests,
  mutation tests, and soundness tests are part of the default gate or a
  documented nightly gate with blocking regressions.

## Phases

### Phase 0 — Measurement, scope freeze, and profiling (first sprint)

**Status:** measurement/benchmark implementation, profiling slice, the
safety baseline (item 5: unsafe-surface inventory, sanitizer/fuzzer/property
coverage record, and deterministic conformance mutation harness), and the
production-scope RFC set (item 4) are documented. Do this before
optimizing the emitter or adding the large safety surface.

1. **Fix the benchmark gate.** Scale the runtime corpus above the timing floor
   (or measure normalized CPU work/iterations); report median and variance;
   fail on C/Rust tolerance regressions without a masking floor.
2. **Add compile-time benchmarks.** Cold stdlib, medium multi-module package,
   generic-heavy package, clean vs cached, incremental one-file edit, and
   `-j1` vs `-jN` scaling. Record wall time and peak memory.
3. **Profile current slow benchmarks.** Classify `fib`, `struct`, `vec`, and
   `strings` overhead into checks, aggregate/tag lowering, runtime calls,
   allocation/copy, generic specialization, or generated-C shape.
4. **Freeze the production scope RFC set.** Decide and write RFCs for:
   ownership/lifetimes/`Drop`, slices/pointers/`unchecked`, error values/`?`,
   FFI, generic constraints/traits, concurrency payloads/guards, packages/
   separate compilation, and backend strategy. Explicitly list post-1.0
   deferrals (for example tracing GC, macros, and remaining advanced concurrency
   traits/thread-local state/stackful preemption/pointer lock-free nodes).

   **Item 4 status (2026-12-21): documented.** The accepted production-scope
   RFC set is recorded in [`docs/rfcs/`](../rfcs/README.md) (0001 ownership/
   lifetimes/`Drop`, 0002 slices/pointers/`unchecked`, 0003 error values/`?`,
   0004 FFI contract, 0005 generic constraints/traits/monomorphization, 0006
   concurrency payloads/guards/threading, 0007 packages/separate compilation/
   caching/security, 0008 backend strategy). Each RFC separates accepted
   current semantics (grounded in `spec/`, `spec/features.toml`, diagnostics,
   and conformance/tool/security tests) from explicitly deferred/post-1.0
   items and policy decisions still needing maintainer sign-off before a
   future RFC: partial moves/allocators; user-defined/generic exception types;
   custom/non-C calling conventions (pointer/slice/string/callback FFI and
   ownership/allocator transfer are accepted under `unchecked`, documented in
   `spec/ffi.md` §11); trait objects/dynamic dispatch, blanket impls over bare
   type parameters, and unsupported higher-order HKT forms (accepted
   static-dispatch traits/impls/bounds/method calls, associated types, generic
   traits and `From` conversion, practical higher-kinded constructor
   parameters, inherent methods, first-class function values/lambdas/closures,
   `?` on Result/Option/custom result-like enums, cross-thread exception
   propagation/backtraces, Send/Share marker impls/opt-out, thread-local
   state/allocators, stackful work-stealing tasks/timers, and raw-pointer
   lock-free nodes are documented in `spec/03-types.md` §03.22 and
   `spec/concurrency.md` §10);
   publisher/advisory registry APIs beyond protocol v1, semver `||` unions,
   distributed caches, and build hooks (explicitly rejected);
   direct ARM64 machine-code lowering, full host C compiler retirement, and
   IR/SSA migration triggers (direct x86-64 machine-code backend
   `--backend=native`, direct verified-bytecode→LLVM IR lowering for
   `--emit=llvm`/`--backend=llvm`, cross-package/module package LTO,
   opt-in clang/llc/LTO toolchain use, and C PGO flags are implemented).
   No deferred item is presented as accepted.
5. **Establish the safety baseline.** Inventory existing `unchecked` surfaces
   (C runtime/stdlib/compiler), add progress/preservation property tests,
   mutation-test the conformance corpus, and record sanitizer/fuzzer coverage.

   **Item 5 status (2026-12-21): landed.** The inventory of `unchecked` sites
   (11 stdlib sites: 3 buffer-release boundaries with the `stdlib-vec-free-001`
   waiver plus inline `map_free`/`set_free` invariants, and 8 annotated
   `collections::lockfree` node operations), runtime C unsafe primitives
   (allocator/memory/pthread/atomic/file-I/O), C FFI/C exports/helpers, and
   the compiler trusted core is recorded with the sanitizer (ASan/UBSan/TSan),
   libFuzzer (6 targets), property differential, verify/security suites, and
   mutation coverage and exact commands in
   [`unsafe-audit.md`](unsafe-audit.md) §"Phase 0 safety baseline". Property
   tests are deterministic and nightly-extended (`PROPERTY_COUNT`/`PROP_SEEDS`);
   the deterministic conformance/negative mutation harness is runnable via
   `make mutation` (focused 55-mutant subset plus harness self-tests) and
   `make mutation-full` (all baseline corpus mutants), with nightly CI
   running `mutation-nightly` so the default `make gate` stays bounded. The
   concurrency extension adds unchecked-gated `atomic_wait`/`atomic_wake_*`
   (E0350 outside unchecked, audit-reported) and TSan/litmus conformance for
   ordered atomics, payload channels/mutexes/atomics, select, scoped threads,
   FIFO M:N tasks, and cancellation.

Exit gate: reproducible performance and compile-time baselines; ranked
bottleneck list; accepted production-scope RFCs; benchmark gate cannot pass
while a scaled workload misses its tolerance. Transitional `make bench`
enforces regression ceilings and reports strict gaps; `make bench-strict`
enforces the production targets and is wired into `make gate` and CI.

### Phase 1 — Complete the safety model (M6)

**Status (2026-12-21, in progress):** `drop`/RAII, annotated `unchecked`
boundaries, `Result` `?`, lexically scoped reference locals, non-escaping
reference returns from reference parameters (`E0408`), recursive `Send`/
aggregate-cycle checks, `@repr(c)`/C exports/headers, RAII `MutexGuard`,
`loop`/`do ... while`/labeled control flow, `defer` and `for` loop contracts,
match expressions/patterns/guards, string indexing/ordering comparisons and
interpolation, module/block-scope constants, and explicit sequentially
consistent atomic scalar module globals with signature-only non-extern
  prototypes are implemented and tested, including runtime-initialized/
  non-scalar/reference global storage, dependency ordering, drop cleanup,
  restricted borrows/reference aliases, generic/contract-bearing prototype
  matching, reference storage in struct fields/enum payloads/reference
  arrays/generic aggregates, static-dispatch generic constraints/traits
  (declarations, implementations with coherence/overlap rejection, bounds on
  structs/enums/functions/impls/methods, supertraits, generic
  implementations/methods, static method calls, associated types, generic
  traits and `From` conversion, practical higher-kinded constructor parameters,
  inherent methods, first-class function values/lambdas/closures, `?` on
  Option/custom result-like enums, and cross-thread exception
  propagation/backtraces; trait objects/dynamic dispatch, blanket impls, and
  unsupported higher-order HKT forms
  remain deferred), generic concurrency payload handles, explicit atomic
  orderings/fences, channel `select`, scoped threads, FIFO M:N async tasks with
  cancellation, Send/Share marker impls/opt-out, thread-local
  state/allocators, stackful work-stealing tasks/timers, raw-pointer
  lock-free nodes, and unchecked-gated wait/wake. Pointer/slice/string/
  callback FFI and ownership/allocator transfer are accepted under
  `unchecked` (extended RFC 0004); forced preemption of compute-only task
  loops and parts
  of the soundness/mutation campaign remain open.

Goal: Rust-equivalent safety guarantees in safe code, with one explicit unsafe
boundary. Do not add a second overlapping ownership or error mechanism.

1. **Ownership and lifetimes.** Choose one model and specify it fully.
   Recommended direction: value semantics plus explicit moves, deterministic
   `Drop`/RAII, non-escaping references governed by lexical/lifetime borrow
   checking, optional explicit `Rc`/`Arc` library types, no tracing GC.
   References in locals, fields, and returns are accepted only where the rules
   prove non-escaping/valid; unsafe escape requires `unchecked`. Implemented
   via lexical borrow promotion, origin/lifetime scope containment, and
   capability consumption for stored references (§07.2).
2. **Resource management and cost model.** Implement `Drop`/destructors,
   move-out from aggregates and fields, non-Copy generic collections,
   explicit allocator/arena interfaces, and documented copy/allocation costs.
   Never introduce hidden boxing, copying, or GC.
3. **Unsafe boundary.** Add `unchecked` blocks with required invariant/proof
   annotations, a waiver registry, a complete site report, and tests showing
   safe code cannot reach unchecked behavior without an explicit token.
4. **Errors.** Add `Result`/`Option`/custom result-like `?` propagation with
   static `From` error conversion, explicit typed
   `Error`/`throw`/`try`/`catch` with cross-thread propagation and structured
   backtraces, and first-class `fn(T...) -> R` function values/lambdas/closures
   for the prelude Option/Result combinators; traps remain
   process-aborting/uncatchable, and user-defined/generic exception types and
   FFI callbacks remain deferred.
5. **Abstraction.** Add the minimal static-dispatch generic constraint/trait
   mechanism needed for production stdlib and user libraries, monomorphized
   through the cache. Reject HM inference, user operator overloading, macros,
   and dynamic dispatch by default; respect `spec/budgets.toml`.
6. **FFI contract.** Implement `@repr(c)` layout assertions, pointer/string/
   slice mapping, callbacks, C→Aegir exports, explicit ownership/allocator
   transfer, generated C headers, and compiled C interop tests. Keep raw calls
   inside the unsafe boundary with safe stdlib wrappers.
7. **Concurrency safety.** Generic `Send`/`Share` derivation, generic
   channel/mutex/atomic payloads with Send/Copy/drop bounds, explicit atomic
   orderings/fences, channel `select`, scoped threads, FIFO M:N async tasks
   with cooperative cancellation, unchecked-gated wait/wake, RAII guards,
   documented channel close/order rules, and trap-in-thread behavior are
   accepted and tested, including Send/Share marker impls/opt-out,
   thread-local state/allocators, stackful work-stealing task migration and
   timers, and raw-pointer lock-free nodes. Remaining: force-preemption of
   compute-only task loops and distributed/remote task surfaces. Default to
   1:1 OS threads with an opt-in M:N worker pool (`task_set_workers`).
8. **Soundness gate.** Specify typing/borrow rules normatively; add progress/
   preservation property tests, negative conformance diagnostics, fuzz targets,
   mutation tests, ASan/UBSan/TSan runs, and translation validation of IR/optimizer
   transformations. Document the trusted computing base and every waiver.

Exit gate: no known safe-code UB or data race; all new rules have spec,
diagnostics, conformance/negative tests, and docs; C interop/FFI suite passes;
every `unchecked` site has a proof/invariant or approved waiver; full gate
passes under debug/release/ASan/TSan.

### Phase 2 — Runtime performance and codegen (M7)

**Status (2026-12-21, items 1–2 in progress; items 3–6 landed):** every
optimizer pass is verified before and after execution with fail-closed
pass/function diagnostics; the `tests/optimizer/run-optimizer-tests.sh` gate
compares optimized vs unoptimized behavior and trap parity across VM,
reference interpreter, and native builds; per-function elided/retained
overflow/division/bounds check statistics are exposed via `lang build -v` and
deterministic `-v --json` output. A verifier-checked deterministic CFG/SSA IR
layer (`src/ir/cfg.h`/`src/ir/cfg.c`) is derived from verified bytecode: basic
blocks with successor/predecessor edges, reverse postorder, immediate
dominators, natural loops (headers/latches/bodies/depth), and SSA entry/phi/
store versions with use counts and constant/copy metadata for non-escaped
scalar Copy locals (bounded at 128 locals/512 blocks/65,536 cells/65,536
instructions with conservative `ssa.available=false` fallback). `ir_cfg_build`
validates invariants and `ir_cfg_verify` rebuilds/compares against bytecode;
`lang build --emit=cfg` exposes the deterministic CFG/SSA dump with goldens.
The optimizer added an SSA/CFG pass enabling dominance-based constant
propagation (direct and copy chains, phi versions conservatively unknown) and
dead scalar-store elimination with jump remapping, rebuilding/re-verifying the
CFG/SSA view around rewrites, with `const_propagated`/`dead_stores` counters.
Range analysis now propagates div/mod result intervals, uses delayed sign-aware
loop-back-edge widening with fresh-origin comparison tracking, clears per-PC
proofs per re-evaluation, and preserves trap semantics (regression fixtures for
wide-loop overflow traps).
Items 3–6 landed: emitter fusion for aggregate field/tag/payload and array
element accesses (eliminating whole-array stack copies), lock-free default
allocator fast path with atomic counters, direct x86-64 Linux machine-code
backend `--backend=native` with deterministic `--emit=obj|asm` and system-`ld`
linking (no C compiler), direct verified-bytecode→LLVM IR lowering for
`--emit=llvm`/`--backend=llvm`, cross-package/module package LTO, and opt-in
`--lto`/`--pgo-generate`/`--pgo-use` deterministic
artifact flags, and an expanded corpus (JSON-like parser, deterministic
drop/RAII, generic Map lookup/checksum, and a 10-dependency package DAG
`-j1`/`-j4` compile workload). Remaining item 1–2 gaps: escape/alias analysis,
SSA/global range and check-elision improvements, SSA scalar replacement of
aggregates, loop optimizations/GVN, explicit copy/ownership lowering, and
inlining heuristics beyond the current small-function threshold; direct
ARM64 machine-code generation remains deferred for Phase 2/4
follow-up (x86-64 direct machine code and direct LLVM IR lowering are
accepted).

Start IR/codegen work once Phase 1's type/memory RFCs fix the IR shape; do not
optimize the old emitter against a semantics that will change.

1. **IR and analyses.** Move the typed IR to a verifier-checked SSA/CFG form
   with spans. Add range/flow/escape analyses for proven bounds/overflow/
   division check elision, small-function inlining, constant folding, DCE,
   scalar replacement, and explicit copy/ownership lowering.
2. **Optimizer invariants.** Verify the module before and after every pass;
   preserve trap semantics; add optimizer equivalence goldens/property tests;
   expose per-function check-elision statistics.
3. **C emitter quality first.** Emit idiomatic C with typed locals, direct
   calls, simple control flow, minimal tag unions/temporaries, and inline hot
   runtime helpers. Fixed the profiled emitter taxes via aggregate
   field/tag/payload fusion, fused local/struct-reference array element
   access (including cast indices), retained slot-wrapper fast paths, and
   deterministic golden updates; default C remains the artifact-diff reference.
4. **Runtime tuning.** Added the lock-free default allocator/Hook-selection
   fast path with atomic counters, branchless `slot_get_opt` sentinel, and
   preserved checked arithmetic/traps/buffers and sanitizer cleanliness.
   Further arena/non-Copy collection/channel tuning remains available work.
5. **Backend tiering.** Kept the C emitter + system `cc -O2` as the default
   release backend for compile speed, DWARF/debugger support, and C-level
   runtime. Implemented the direct x86-64 Linux machine-code backend
   `--backend=native` (in-process deterministic ELF64 emission, system `ld`
   linking, no C compiler/LLVM, deterministic `--emit=obj|asm`), optional
   direct verified-bytecode→LLVM IR lowering for `--emit=llvm`/`--backend=llvm`
   (deterministic IR, runtime ABI/traps/contracts/exceptions/globals/drop/
   slices/pointers/concurrency/builtins/extern-export, DWARF line metadata,
   `--trap-frames` locations), cross-package/module package LTO units, and
   opt-in `--lto`/`--pgo-generate`/`--pgo-use` flags with isolated,
   reproducible cache behavior; direct ARM64 machine-code generation remains
   deferred.
6. **Benchmark corpus.** Expanded with JSON-like parsing (`json`),
   deterministic drop/RAII (`drop`), generic Map lookup/checksum (`map`), and
   a 10-dependency package DAG compile workload (`-j1`/`-j4`), alongside the
   existing arithmetic/recursion/struct/threads/vec/strings/generics/hash
   workloads and compile budgets; reference-workstation result refresh remains
   a release-platform step (local unsigned timings are not committed).

Exit gate: all scaled runtime benchmarks meet the C/Rust tolerances with
safety checks enabled; no regression in VM/ref/native parity; optimizer proofs
and trap-preservation tests pass; check-elision reports account for removed
checks.

### Phase 3 — Fast compile and package architecture (M8)

**Status (2026-12-21, item 3 partial; package/ecosystem gap slice landed):**
items 4's production package gaps are closed in the current branch: hosted
registry protocol v1/client (strict index metadata/schema/name, HTTPS/TLS
with optional CA pin and bearer auth from env/bounded token file via transient
0600 curl config, bounds/redirect-scheme policy, `.sha256` index/archive cache
sidecars, refresh and atomic rollback, offline locked tree-hash verification,
deterministic lock/vendor/offline/audit integration), explicit `pub` module
privacy/exports (`E0371`, pub-only interface descriptors, `pub` parsed/skipped
by the bootstrap subset), and the normative no-build-script policy (all
`build`/`scripts`/`hooks` keys and tables rejected `E0345` with security
non-execution tests). Remaining Phase 3 work is frontend throughput (item 3)
and final compile-budget CI measurement (item 5). The semantic front end now indexes
source declarations (`struct`/`enum`/function/template names), monomorphized
struct/enum/function instances by template and concrete type arguments, and
scope identifiers above 12 entries with deterministic open-addressing tables
instead of linear scans; first-match order, shadowing, and instantiation
reuse are preserved and covered by unit tests. Source line tables use
`memchr` with exact-size allocation (BOM/CRLF/empty semantics unchanged).
Local measurement (`tools/bench/run_bench.py --compile`, generic-heavy check)
improved generic-heavy `lang check` from ~1.59 ms to ~1.50 ms and reduced
in-process sema time for that probe from ~0.30 ms to ~0.21 ms. Remaining
Phase 3 item 3 work: parser/lexer throughput, arena/interning churn, generic
body clone/typecheck caching, and per-LOC/scaling reporting.

1. **Separate compilation.** Define stable per-package interface descriptors
   (exports, types, generic signatures, ABI/layout hashes) and emit/cache
   per-package IR/object artifacts. Cache monomorphizations by instantiation
   key so generics do not force whole-program compilation.
2. **Incremental and parallel builds.** Schedule the package DAG in parallel,
   rebuild only changed packages and interface dependents, precompile stdlib/
   runtime, and key caches by compiler/IR/ABI/target/flags/features/dependency
   interface hashes. Opt-in cross-package/module LTO compiles deterministic
   per-module units and links them with full LTO bitcode/objects (not required
   for correctness; default emission remains whole-program C).
3. **Frontend speed.** Reduce redundant module loading/parsing/sema work,
   interning/arena allocation churn, and generic instantiation cost; preserve
   bounded error recovery and diagnostics. Measure per-LOC throughput and
   scaling.
4. **Packages for production.** Add deterministic version resolution and
   git/registry HTTPS fetch with checksums/signatures, lock/vendor/offline/
   audit, archive path-escape hardening, registry protocol v1 auth/TLS/cache
   integrity, explicit `pub` module privacy, and no arbitrary build scripts or
   hooks (all rejected `E0345`; no declarative hook in manifest v1).
   Single-file `lang run` remains manifest-free.
5. **Compile budgets in CI.** Encode the production compile budgets in the
   benchmark gate and fail on regressions; test determinism/reproducibility
   across clean caches and parallel jobs.

Exit gate: medium-package cold/incremental/parallel budgets pass; dependency
interface changes invalidate only dependents; cache corruption/offline/tarball
security tests pass; emitted artifacts are deterministic.

### Phase 4 — Full self-hosting, hardening, and 1.0 (M9)

**Status (production-track slice, 2026-12-21):** partial progress landed
without claiming completion:
- Bootstrap compiler now implements runtime contracts (`requires`/`ensures`/
  `invariant`/`decreases` with `result`/`old(p)` and trap codes `R0006`–`R0009`),
  enums and exhaustive `match`, `extern "C"` FFI, `spawn`/`Thread`/
  `join`/`detach`, `drop`/`unchecked`, compound assignment, lexically scoped
  reference locals, non-escaping reference returns, borrow/lifetime and
  move-state conflict checks (`E0401`–`E0408`), dereference reads/writes,
  host-accepts rejection for `defer`/`for` contracts and restricted
  globals/prototypes, explicit generics/type parameters and monomorphization,
  static traits/bounds/supertraits/method dispatch, auto-loaded prelude
  Option/Result with valid `?` propagation, generic core/math/string/
  collections stdlib subset, and host diagnostic codes/spans for detected
  errors; parity tests cover host output/exit status, trap codes, extern C
  helper interop, negative rejection, diagnostics, determinism, and
  stage1/stage2 byte-identical C;
  stage1/stage2/stage3 fixpoint and stage2/stage3 binary equality remain
  enforced. Host retirement criteria (1), (2), and (4) remain unmet
  (inhabited recursive aggregates/boxed layout, reference fields/payloads and
  aggregate reference storage, constants/prototypes/globals, runtime-
  initialized mutable globals, floats, match/interpolation/loop/defer/goto
  forms, error values/typed exceptions, the concurrency extension with
  `E0372`/`E0373`, module privacy/`E0371` enforcement, full diagnostics/tool
  parity, no self-built releases);
  criterion (3) is partial (pinned stage0→stage1→stage2→stage3 reproducible,
  stage0 still from host compiler); criterion (5) rollback plan is documented.
  Exact evidence is in `spec/bootstrap.md` §19.5 and
  `docs/internals/bootstrap.md`.
- Release/platform hardening landed: Tier 1 Linux x86-64/ARM64 matrix doc and
  CI job (`docs/internals/platforms.md`, `.github/workflows/ci.yml`
  `linux-arm64`), deterministic CycloneDX 1.5 SBOM and SLSA-style provenance
  (`scripts/release-metadata.py`), fail-closed OpenSSL signing of `SHA256SUMS`
  in `scripts/release.sh`, verification/extraction/tarball-safety script
  `scripts/verify-release.sh`, and tests (`tests/release/`,
  `tests/platform/`). ARM64 CI has not been executed in this workspace.
- Security process landed: CVE/CVD/severity/advisory/rollback/signing-key
  policy in `docs/internals/security-process.md` and `SECURITY.md`.
- Still open for Phase 4 exit: full-language self-hosting/tool parity and host
  retirement, independent external audit, long-running dedicated fuzzing
  campaigns, two clean release cycles with no P0/P1 issues, production pilot
  evidence, and macOS/Windows support (explicitly not promised).

Freeze the 1.0 language surface before porting the full compiler; otherwise
every semantic change must be implemented twice.

1. **Full self-host or explicit host decision.** Bring `bootstrap/` to full-
   language parity (compiler, optimizer, emitter, tools/LSP/verify as scoped),
   enforce stage1/stage2/stage3 fixpoint, host-vs-self-hosted diagnostic and
   behavior parity, and full gates. Retire the host compiler only after two
   consecutive self-built releases and a tested rollback path; otherwise record
   the host compiler as an intentional permanent part of the TCB.
2. **Platforms and releases.** Support Linux x86-64/ARM64 first; add macOS/
   Windows only with tested CI jobs. Harden release artifacts with checksums/
   signatures, SBOM/provenance, reproducible builds, versioned docs, yank/
   rollback policy, and debug/profiling workflows.
3. **Security and reliability.** Run continuous fuzzing, long mutation/
   sanitizer jobs, an external audit, and CVE/disclosure/response processes.
   Publish a TCB and `unchecked` audit; enforce dependency/tarball integrity.
4. **Real-world proof and 1.0.** Ship non-trivial applications and a public
   library/benchmark corpus, maintain compatibility/migration corpora, and
   require two clean release cycles with no P0/P1 known issues before declaring
   1.0 and freezing semver/ABI guarantees.

Exit gate: full language/tooling gate green on supported platforms; external
audit and fuzzing/sanitizer campaigns clean; reproducible signed releases;
production pilot evidence; 1.0 stability and compatibility contracts published.

## Non-negotiables for every phase

- **Safety first:** never disable checks for speed; prove elision. `unchecked`
  requires a proof/invariant or approved waiver and is reported.
- **One language surface:** no duplicate syntax/semantics, no hidden allocation/
  copying/GC, no macro/build-script escape hatch in core; preserve simplicity
  budgets and update complexity reports for every addition.
- **Tiered speed:** dev VM/check fast; default release C backend fast; optional
  LLVM/PGO/LTO only for peak workloads, never the default path.
- **One gate:** every feature lands with spec/grammar/diagnostics/conformance/
  property/benchmark impact and passes `make gate` (plus sanitizer/TSan/fuzz
  jobs where relevant); CI must not use weaker checks than local `make gate`.
- **Ordering:** measurement and scope freeze first; safety semantics before
  final IR/codegen optimization; separate compilation before registry/ecosystem
  scale; full self-hosting after the surface freeze.
