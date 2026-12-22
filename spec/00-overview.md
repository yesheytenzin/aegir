# Aegir M5 — Overview

This document is the entry point of the normative Aegir M5 specification.
Aegir is a C-family systems programming language: braces delimit blocks,
semicolons terminate statements, declarations are explicit and C-like, types are
written before names, newlines are whitespace, and there is no automatic
semicolon insertion and no `:=` or type-inference binding syntax.

## §00.1 Status and scope

**Status:** M5 (milestone 5, "maturity"), specification version
`0.6.0-m5`.

M5 builds on M4's verified bytecode/IR/native pipeline, contracts/verification,
debug info, concurrency, FFI, modules, stdlib and tooling with: modules/imports and package loading, an in-language standard library
(`Option`/`Result` prelude, collections, strings, math, I/O, OS, testing),
fixed-length arrays and indexing, C-style `for` loops, string builtins,
`assert`, heap/slot-buffer primitives, generic structs/enums/functions with
cached monomorphization, nested aggregate fields/payloads, and the toolchain
around the compiler: canonical formatter (`lang fmt`), typed-AST linter
(`lang lint`, warnings `W0101`–`W0106`/`W0199`), documentation generator and
doc tests (`lang doc`, `lang test --docs`), test runner (`lang test`), LSP
server (`lang lsp`), benchmark CLI (`lang bench`), and package commands
(`lang add`/`remove`/`update`/`tree`/`fetch`/`vendor`) with optional
`lang.toml` manifests, `lang.lock`, vendoring/offline mode, and a
content-addressed native build cache.

M5 builds on M4 with compatibility/migration tooling (`lang fix`, deprecation
warning `W0200`, migration diagnostic `E0347`, stability policy and a versioned
compatibility corpus), agent-ergonomics guarantees (uniform versioned JSON,
determinism tests, single `make gate`, agent evaluation harness), community
process/templates and a tested onboarding walkthrough, and a real self-hosting
**subset** compiler under `bootstrap/` with pinned stage0, stage1/stage2/stage3
fixpoint equality, dual stdlib subset compilation, and reproducible offline
bootstrap (`spec/bootstrap.md` §19). Five bounded file/argument builtins are
added for the bootstrap lane; the float vertical slice adds IEEE-754
`f32`/`f64` types, literals, operators, casts, FFI-safe layout, and
`print_f32`/`print_f64` (§01.11, §03.20, §04.6, §04.12). The deferred string
slice adds byte-oriented `str` indexing `s[i]`, bytewise lexicographic
ordering `< <= > >=` on `str` (reusing `E0344`/`E0314`/`R0011`), and
`$"..."` string interpolation with canonical print-style scalar formatting and
per-placeholder format specifiers (`{expr:spec}`, §01.12, §02.14, §02.16,
§03.21, §04.22); no separate printf-style format macros are added. The
restricted declarations slice accepts
non-extern function prototypes (`Type name(params);`, §06.15) and explicit
mutable module globals (`global NAME: Type = expr;`) for `bool`/integer atomic
scalars with compile-time constant initializers and sequentially consistent
atomic accesses (§06.14); the completed globals-ext slice adds
runtime-initialized `f32`/`f64`/`str`/handle/Copy-array/Send-aggregate/
reference globals with deterministic dependency-ordered initialization before
`main`, reverse-order drop cleanup on normal exit, data-race-free
synchronization, restricted single-threaded global borrows and static
reference aliases, and generic or contract-bearing prototypes with
alpha-equivalent signature/clause matching (§06.14–§06.15). Bytecode/IR is
version 9 and runtime ABI is 7.
Full-language self-hosting, full host C compiler retirement, and ARM64 direct
machine-code codegen remain deferred (direct x86-64 machine-code backend
`--backend=native`, opt-in direct bytecode→LLVM IR lowering for
`--emit=llvm`/`--backend=llvm`, cross-package/module package LTO, and C PGO
flags are accepted via `backend.native_machine`/`backend.llvm_tier`/
`backend.direct_llvm`/`backend.lto_pgo`/`backend.cross_package_lto`); the
bootstrap subset continues to exclude floats, `$"..."` interpolation, and the
new string operators (`spec/bootstrap.md` §19.1). The production-track tooling
slice adds versioned formatter configuration (`lang.fmt.toml`,
`spec/tooling.md` §17.1) and refreshed source-only editor packages (Vim syntax,
Helix, VS Code TextMate fallback, Zed, and Emacs) covering the current
language surface.

The implementation is a C11 compiler with the M1–M4 front end extended for M5,
a typed bytecode v9 VM (`lang run`), a native C emitter compiled by the system
`cc` (`lang build`), an independent Python reference interpreter, a `librt`
runtime shared by the VM and native code, a verifier module (`src/verify`),
tool modules (`src/tools`), an in-repo stdlib written in Aegir (`stdlib/`),
and a Python spec/feature/grammar gate.

Single-file programs need no manifest: `lang run file.agr` works with zero
setup. A directory with `lang.toml` forms a package (a multi-module program
plus path dependencies). Program arguments after `--` are forwarded to both
the VM and native run paths and are exposed through the `arg_count`/`arg_at`
builtins (`docs/reference/cli.md`).

## §00.2 Normative language

The key words **MUST**, **MUST NOT**, **REQUIRED**, **SHALL**, **SHOULD**,
**SHOULD NOT**, **MAY**, and **OPTIONAL** are to be interpreted as described
in RFC 2119.

* A **conforming M5 implementation** MUST accept every program that this
  specification and `grammar/grammar.ebnf` define as valid, MUST produce the
  observable behavior specified in `spec/04-expressions.md`,
  `spec/05-statements.md`, `spec/06-declarations.md`,
  `spec/07-memory.md`, `spec/08-errors.md`, `spec/concurrency.md`,
  `spec/ffi.md`, `spec/runtime.md`, `spec/contracts.md`,
  `spec/modules.md`, `spec/packages.md`, `spec/style.md`,
  `spec/tooling.md`, and `spec/stdlib.md`, and MUST reject every program that
  violates a MUST or MUST NOT rule with the registered diagnostic code named
  by the rule.
* Observable behavior consists of: standard output bytes, standard error
  bytes, and the process exit code. Everything else (internal IR, bytecode
  encoding, memory layout of compiler data structures, buffering strategy) is
  an implementation detail unless a rule says otherwise.
* A well-typed M5 program MUST NOT invoke undefined behavior in the language.
  Every defined runtime failure is a **trap** with a registered `R####` code
  (`spec/08-errors.md`). Compiler bugs are internal errors (`E0000`).
* Where a rule gives a diagnostic code, the implementation MUST emit that code
  and MUST report the error at the specified source location. Message wording
  is specified in `spec/diagnostics.md`.
* Requirements marked **implementation limit** are hard bounds. Inputs that
  exceed a limit MUST be rejected with the listed diagnostic code; an
  implementation MUST NOT crash, over-read, or consume unbounded resources on
  hostile input within the limit.

## §00.3 Design goals

1. **C-family syntax, readable in one sitting.** Braces, semicolons, explicit
   types, prefix declarations, C-like operator precedence, no ASI, no
   newline sensitivity.
2. **Deterministic and total.** Evaluation order is fully specified. Integer
   arithmetic either has a defined result or traps. There is no implicit
   numeric conversion, no truthiness, no `null`, no garbage collector, and no
   undefined behavior in well-typed programs.
3. **Small, machine-checkable surface.** M5 plus production safety, deferred
   declarations, floats, loop forms, goto/general labels, defer, for contracts,
   restricted declarations, static-dispatch traits, error values, and the
   concurrency extension and concurrency-advanced slice have 51 keywords, 12
   built-in type keywords (plus predeclared `Thread`/`buf` identifiers and
   prelude `Option`/`Result`/`Error`), structs/enums (generic and nested), fixed arrays (including
   reference arrays), references (parameters, lexically scoped locals,
   non-escaping returns, struct fields, enum payloads, reference arrays, and
   generic arguments with lexical-origin rules), module-scope and block-scope
   compile-time constants, explicit atomic bool/integer module globals and
   signature-only non-extern prototypes, inhabited recursive aggregates with
   boxed layout, `loop`/`do ... while`/labeled loops, `goto`/general statement
   labels, `defer`, match expressions/patterns/guards, `$"..."` interpolation
   with format specifiers, static-dispatch traits/implementations/bounds/
   generic traits, associated types, HKT constructor parameters, inherent
   methods, method calls, first-class `fn` function values/lambdas/closures
   and indirect calls, generic `From` error conversions, `?` on
   Result/Option/custom result-like enums, static `fn` parameters and typed
   `throw`/`try`/`catch` exceptions with cross-thread propagation and
   structured backtraces, prelude combinators, generic payload handles
   `chan[T]`/`mutex[T]`/`atomic[T]`, explicit atomic orderings/fences, channel
   `select`, scoped threads, stackful work-stealing M:N async tasks with timers
   and cancellation, unchecked-gated wait/wake and raw-pointer lock-free nodes,
   Send/Share marker impls/opt-out, `@thread_local` globals with per-thread
   allocator APIs, and pointer/slice/string/callback FFI plus explicit
   ownership/allocator helpers under `unchecked`; 82 runtime builtins, 100
   compile-time diagnostic codes, 16 runtime trap codes, and 8 lint warning
   codes (`spec/diagnostics.md`), governed by `spec/budgets.toml`.
4. **Fast feedback for agents and tools.** Diagnostics are stable, code-tagged,
   single-line-header plus caret-rendered, and deterministic, with versioned
   JSON (`schema_version` 1) on stdout for all tool commands and structured
   lint fixes. One compiler invocation reports one diagnostic; phases and error
   ordering are fixed.
5. **Real speed.** Release builds emit verified plain C compiled by the system
   C compiler; the VM and reference interpreter remain semantic oracles for
   differential testing. The verified IR is shared by VM, optimizer, C
   backend, and tooling.
6. **Usable ecosystem.** The standard library is ordinary Aegir source with
   validated doc comments and executable examples; formatting/linting/LSP
   share the compiler's front end and formatter API; packages are optional,
   lockfile-pinned, offline/vendor-capable, and cache builds by content hash;
   nothing in the toolchain shells out to build scripts or runs network code.

## §00.4 M5 execution model

A program is compiled in-process as follows (normative details in §08.1,
§12.1, §14.1, and §15.4):

1. **Read** the `.agr` entry file as bytes (limit in §01.9).
2. **Load modules:** lex/parse the entry, auto-import the stdlib prelude when
   available, resolve and load imports recursively (entry directory, stdlib
   root, package dependency roots), rejecting cycles/missing modules with
   `E0340`/`E0341`. All modules share one arena and source map.
3. **Lex and parse** each module into the combined AST. On the first lexical
   or syntax error, report it with the module's path and stop.
4. **Check** (sema) the combined AST: collect and validate struct/enum/extern/
   function declarations (including generic templates and instantiations),
   validate `main` (must be a defined `i32 main()`), resolve names/types,
   validate operands/returns/scoping/casts/constructors/match/moves/borrows/
   reference rules/arrays/indexing/`for`/FFI/`spawn` Send rules/contracts. On
   the first semantic error, report it and stop.
5. **Lower** the typed AST to a typed module with its type table, global
   table, function names/flags, contract checks, source line/column spans, and
   bytecode version 9 (including hidden global init/fini functions, concurrency scope/select/task opcodes, and the additive `BC_GLOBAL_TLS` global flag).
6. **Verify** the module; run the cheap verified optimizer at `-O1` or above
   (default `-O2` for native builds, verifier around every pass).
7. **Dev path (`lang run`):** encode the module to bytecode v9, decode it
   (bounds-checked), verify the decoded module, and execute it on the
   stack-based VM starting at `main`.
8. **Native path (`lang build`, `lang run --release`):** emit deterministic
   plain C11 from the verified module (`#line` directives and runtime frame
   locations included), invoke the system C compiler with explicit argv,
   link `librt`, atomically install/run the executable, and (for package/single
   file without `--emit`/`--no-cache`) consult/populate the content-addressed
   build cache (§15.4, §17.11).
9. **`lang check`** stops after step 4. **`lang verify`** stops after sema and
   discharges contract obligations (`spec/contracts.md` §13). **Tool commands**
   (`fmt`, `lint`, `doc`, `test`, `lsp`, `bench`, package commands) use the
   same front end/public APIs or the documented tool contracts (§17).

`lang run` without `--release` is a compile-then-execute VM model and does not
invoke an external compiler. `lang build`/`run --release` invoke `cc` via
`fork`/`execvp` with no shell. The entry point MUST be `i32 main()` with no
parameters and a body (an `extern` declaration of `main` is `E0315`). Output is
produced by the print/eprint builtins (and FFI calls under native); the process
exit code for normal completion is the low 8 bits of `main`'s return value;
traps exit with code `101` (§08).

## §00.5 Standard library and builtins

M5 provides both predeclared runtime builtins (documented in §03.2, §03.17,
§04.4, §04.18, `spec/concurrency.md`, and `spec/stdlib.md`) and an in-language
standard library under `stdlib/` (`spec/stdlib.md` §18):

```
print_i32(i32) -> void      print_i64(i64) -> void
print_u32(u32) -> void      print_u64(u64) -> void
print_f32(f32) -> void      print_f64(f64) -> void
print_str(str) -> void      print_bool(bool) -> void
print_nl() -> void
chan_create(i32) -> chan    chan_send(chan, i64) -> bool
chan_recv(chan, &mut i64) -> bool  chan_close(chan) -> void
mutex_create() -> mutex     mutex_lock(mutex) -> void
mutex_unlock(mutex) -> void
atomic_create(i64) -> atomic   atomic_load(atomic) -> i64
atomic_store(atomic, i64) -> void
atomic_add(atomic, i64) -> i64
atomic_cas(atomic, i64, i64) -> i64
join(Thread) -> void        detach(Thread) -> void
str_len(str) -> i64         str_byte(str, i64) -> i32
str_slice(str, i64, i64) -> str   str_concat(str, str) -> str
str_eq(str, str) -> bool    assert(bool) -> void
buf_new() -> buf            buf_reserve(buf, i64) -> void
buf_free(buf) -> void       slot_load[T](buf, i64) -> T
slot_store[T](buf, i64, T) -> void
slot_get_opt[T](buf, i64, i64) -> Option[T]
slot_try_push[T](buf, i64, i64, T) -> i64
eprint_str(str) -> void     eprint_nl() -> void
```

Builtins are part of the runtime supplied by the VM/native runtime, not source
files. `extern "C"` declarations call host C symbols under the native backend
only (`spec/ffi.md`). Contract clauses are not builtins: they are syntax
attached to function and loop declarations (`spec/contracts.md`).

## §00.6 Deferred beyond M5

The following are explicitly **not** part of M5. They are listed in
`spec/features.toml` with status `deferred`; none of their syntax or semantics
is accepted in M5. M5 ships a real self-hosting subset compiler (`bootstrap/`,
`spec/bootstrap.md` §19); full-language self-hosting and host-compiler removal
remain deferred here.

| Area | Deferred items |
|---|---|
| Control flow | — all loop forms, `goto`/general statement labels, labeled `break`/`continue` on all loop forms, `for` loop contracts, and `defer` are accepted (§05.7–§05.8, §05.13, §05.15–§05.18; match expressions, wildcard/bool/integer patterns, and guards are accepted in §03.9/§04.14/§05.12) |
| Declarations | nested functions, overloading, default/variadic parameters, type aliases, trait objects/dynamic dispatch, blanket trait implementations over bare type parameters, user-defined/generic exception types, custom/non-C calling-convention FFI, global getters/setters, unchecked pointer storage, full-language self-hosting/host removal (immutable module-scope and block-scope `const NAME: Type = expr;` declarations are accepted, §06.13; mutable module globals with runtime initialization, scalar/float/str/handle/aggregate/array/reference storage, deterministic dependency ordering, drop cleanup, restricted single-thread borrows/reference aliases are accepted, §06.14; non-extern prototypes including generic/contract-bearing matching are accepted, §06.15; static traits, generic traits and trait arguments, associated types, practical higher-kinded constructor parameters, inherent methods, implementations, bounds, supertraits, generic methods, method calls, first-class function values/lambdas/closures and indirect calls, and prelude `From` error conversion are accepted in §03.22/§04.3/§04.23/§06.16; static `fn` parameters of generic functions are accepted for zero-allocation combinators and now interoperate with first-class function values, §03.22; raw C pointer/slice/string/callback FFI and exports are accepted under `unchecked`, §11) |
| Types | `i8`/`i16`/`u8`/`u16`, `usize`/`isize`, `char` (inhabited recursive aggregates with terminating enum base cases and boxed layout are accepted in §03.1/§03.9/§03.16/§07.8; reference fields/payloads, reference arrays, and generic reference storage are accepted under §07.2 lexical-origin rules; trait/interface constraints on type parameters are accepted in §03.22/§06.16; generic traits/trait arguments, associated types, practical HKT constructor parameters, inherent methods, and prelude `From` conversion are accepted in §03.22/§06.16; slice types `&[T]`/`&mut [T]`, raw pointers `*T`/`*mut T`, dynamic-array literals, and unchecked-gated pointer operations are accepted in §03.22/§04.23/§07.12; first-class function value types `fn(T...) -> R` are accepted in §03.2/§03.22/§04.3; Send/Share marker impls/opt-out, thread-local state/allocators, stackful work-stealing tasks/timers, and raw-pointer lock-free nodes are accepted in §10.1/§10.6–§10.12/§03.13; generic payload handles `chan[T]`/`mutex[T]`/`atomic[T]` are accepted in §10.6/§03.13; uninhabited cycles remain `E0328`; IEEE-754 `f32`/`f64` are accepted in §03.20/§04.6; `str` indexing/ordering are accepted in §03.17/§04.18) |
| Expressions | assignment as an expression, increments (`++`/`--`), ternary `?:`, pointer comparisons/pointer-to-pointer casts, printf-style string format macros/specifiers (bitwise and shift operators are accepted in §04.20; string indexing/ordering in §04.18; `$"..."` string interpolation and per-placeholder format specifiers in §01.12/§02.16/§04.22; no separate printf-style macros are added; slice literals/indexing/range slicing and raw pointer arithmetic/deref are accepted in §04.23; static trait method calls, function-value evaluation/indirect calls, and lambda expressions are accepted in §03.22/§04.2–§04.3/§04.23; static `fn` parameter calls and typed exception evaluation in §04.23) |
| Memory/FFI | RC/Arc, declarative allocator syntax, GC (never in the default model), escaping references from locals, arbitrary global pointers/getters, custom/non-C calling conventions (`drop`/destructors, `defer`, and annotation-gated `unchecked` blocks are accepted in production-track Phase 1; RAII `MutexGuard` is accepted; lexically scoped reference locals, non-escaping reference returns from reference parameters, and stored references in struct fields/enum payloads/reference arrays/generic aggregates are accepted with E0408 lifetime diagnostics and §07.2 lexical-origin rules; single-threaded global borrows and static reference globals with exclusive/shared target rules are accepted in §06.14; dynamic-array literals and raw pointer types/operations gated by `unchecked` are accepted in §03.22/§07.12; pointer/slice/string/callback FFI and explicit allocator/ownership transfer helpers are accepted under the audited `unchecked` boundary in §11; typed `throw`/`try`/`catch` exceptions with lexical cleanup, cross-thread propagation/backtraces, and `R0015` uncaught boundary are accepted in §03.22/§05.18; function values are internal `ag_fn` values and are not FFI-safe; non-null OOB/dangling raw pointer deref remains the documented unchecked UB boundary) |
| Concurrency | Force-preemption of pure-compute task loops and distributed/remote task surfaces (generic payload handles, explicit atomic orderings/fences, channel select, scoped threads, stackful work-stealing M:N async tasks/timers, Send/Share marker impls/opt-out, thread-local state/allocators, unchecked-gated futex wait/wake and raw-pointer lock-free nodes are accepted in §10.1/§10.6–§10.12; RAII `MutexGuard` is accepted via `stdlib/sync`) |
| Errors/verification | user-defined/generic exception types, proof-assistant export, refinement/range types, full symbolic loop/array verification (typed `Error` `throw`/`try`/`catch` with cross-thread propagation and structured backtraces, first-class `fn` function values/lambdas/closures, static `fn`-parameter Option/Result combinators, and `?` on `Result`/`Option`/custom result-like enums with `From` error conversion are accepted, §03.18, §03.22, §05.18) |
| Tooling/backends | ARM64 direct codegen, aggressive optimizer/SSA passes, distributed/remote caches/full-language self-hosting/full host-compiler retirement, hosted registry protocol/module privacy (separate per-package artifacts, monomorphization cache, git/registry source fetch, semver solving, signed release metadata, versioned `lang.fmt.toml` formatter configuration, and updated editor packages are accepted in production-track Phase 3; direct x86-64 Linux machine-code backend `--backend=native` with deterministic ELF64 objects, `--emit=obj|asm`, system `ld` linking without a C compiler, and stage0→stage1 native bootstrap build are accepted, as are direct verified-bytecode→LLVM IR lowering for `--emit=llvm`/`--backend=llvm` with opt-in clang/llc/LTO toolchain use, cross-package/module package LTO, C PGO `--pgo-generate`/`--pgo-use`, and `--lto`; the default C backend, stage0 source build, and stage2 bootstrap C compile still require a host C compiler) |

Reserved words for remaining deferred features are not added; only the 51
keywords in §01.5 are reserved (M4 appended `import` and `for`; production
safety adds `drop` and `unchecked`; module/block constants and mutable globals
append `const` and `global`; floats add `f32` and `f64`; deferred loop forms
append `loop` and `do`; the defer slice appends `defer`; goto/general labels
append `goto`; the trait slice appends `trait` and `impl`; error values append
`fn`, `throw`, `try`, and `catch`; the concurrency extension appends
`select`, `scope`, and `async`). Match extensions
add no keywords and two grammar productions (`match_expr`, `match_expr_arm`);
string interpolation adds `interpolated_string` and `interpolation`; format
specifiers add `format_spec`; `defer_stmt`, `global_decl`, `goto_stmt`, and
`labeled_stmt` add four productions; the trait slice adds `trait_decl`,
`impl_decl`, `bound_list`, and `method_call`; slices/raw pointers update
`type`, `postfix_expr`, and `lvalue` in place; error values add
`function_type`, `throw_stmt`, and `try_stmt`; the concurrency extension adds
`scope_stmt`, `select_stmt`, and `select_arm`; generic constraints add
`bound`, `generic_param`, `trait_item`, `impl_item`, `assoc_type_decl`, and
`assoc_type_binding` (101 total); the error-values completion slice adds
`lambda_expr` (102 total), extending `type`, `statement`,
`param`/`primary_expr`, `pattern`, `match_arm`, `string_literal`,
`spawn_expr`, `for_stmt`, and `trait_decl`/`impl_decl` in place. New diagnostic codes
append after E0346 (M5 adds `E0347`; production safety adds `E0348`–`E0351`;
constants add `E0352`; floats add `E0353`; loop forms add `E0354`/`E0355`;
match extensions add `E0356`; defer adds `E0357`; globals add `E0358`;
prototypes add `E0359`; format specifiers add `E0360`; goto adds `E0361`;
traits/constraints add `E0362`–`E0367`; slices/pointers add `E0368`; error
values add `E0369`/`E0370`; module privacy adds `E0371`; the concurrency
extension adds `E0372` invalid select and `E0373` invalid atomic memory
ordering; the trait/constraint extension adds `E0419`–`E0424`, concurrency
advanced adds `E0439`–`E0441`, and the error-values completion slice adds
`E0409` invalid error conversion, `E0410` invalid function value, and `E0411`
invalid lambda expression => 100 total), traps after R0013 (`R0014` null pointer dereference,
`R0015` uncaught exception => 16 total), and lint warnings after W0199 (M5
adds `W0200`); existing codes keep their meaning. M5 adds the five
file/argument builtins, floats add `print_f32`/`print_f64`, and slices add
`slice_len`; the concurrency extension adds 19 builtins (63 total), and the
concurrency-advanced slice adds 19 timer/raw-pointer/thread-local-allocator
builtins (82 builtins total in §03.2). `goto` is function-scoped and validated structurally
(same/enclosing scope target, no direct declaration/defer bypass or re-entry,
cleanup emitted for exited scopes, and backward-cycle move barriers);
arbitrary cross-function or irreducible CFG jumps remain outside the language.

## §00.7 Document map

| File | Normative content |
|---|---|
| `spec/00-overview.md` | goals, model, scope, deferred list |
| `spec/01-lexical.md` | bytes, UTF-8, lines/columns, whitespace, comments, keywords, identifiers, literals, tokens, limits |
| `spec/02-grammar.md` | grammar conventions, productions, precedence table, lookahead, parser error conditions, M4 additions |
| `spec/03-types.md` | type universe, typing rules, user types, casts, match typing, scopes, name resolution, arrays, generics, builtins |
| `spec/04-expressions.md` | evaluation order, operators, overflow/division traps, aggregates, casts, references, spawn, match execution, arrays/strings/builtins' output format |
| `spec/05-statements.md` | execution of statements, control flow, guaranteed return, assignment, match, `for` |
| `spec/06-declarations.md` | functions, parameters, structs, enums, generics, extern declarations, entry point, builtins, duplicate rules |
| `spec/07-memory.md` | value/move semantics, Copy types, references, loop/branch ownership, cost model, Send/Share, heap/allocation, nested aggregates |
| `spec/08-errors.md` | diagnostic rendering, streams, exit codes, traps, build/backend errors |
| `spec/concurrency.md` | threads, generic channel/mutex/atomic payloads, orderings/fences, select, scoped threads, stackful work-stealing async/M:N tasks/timers, unchecked wait/wake and raw-pointer lock-free nodes, Send/Share marker impls, thread-local state/allocators, trap-in-thread policy (§10) |
| `spec/ffi.md` | `extern "C"` declarations/exports, values, pointers, references, slices, `str`/C strings, callbacks, ownership helpers, `@repr(c)`, headers, and safety (§11) |
| `spec/runtime.md` | native pipeline, bytecode v9, optimizer, librt ABI, layout, debug info, timing, security/gates (§12) |
| `spec/contracts.md` | contracts, runtime enforcement, verification obligations, solvers, waivers, cache, `lang verify` (§13) |
| `spec/modules.md` | modules/imports, resolver search order, prelude auto-import, module limits (§14) |
| `spec/packages.md` | `lang.toml`, `lang.lock`, resolution/vendor/offline, package commands, build cache (§15) |
| `spec/style.md` | canonical formatter style, spacing, line breaking, comment preservation (§16) |
| `spec/tooling.md` | `lang fmt`/`lint`/`doc`/`test`/`lsp`/`bench` contracts and JSON schemas (§17) |
| `spec/stdlib.md` | stdlib module layout, prelude/collection/text/math/io/os/testing APIs (§18) |
| `spec/bootstrap.md` | M5 bootstrap subset, stage graph/pinning, fixpoint, dual stdlib, retirement criteria (§19) |
| `spec/compatibility.md` | M5 stability tiers, deprecation cycle, `lang fix`, removed syntax, compat corpus (§20) |
| `spec/diagnostics.md` | normative registry of `E####`, `R####`, and `W####` codes |
| `spec/features.toml` | feature matrix and conformance test paths |
| `spec/version.md` | version alignment and compatibility |
| `spec/budgets.toml` | simplicity-guard budgets and compile-time budgets |
| `grammar/grammar.ebnf` | normative EBNF grammar (matches `spec/02-grammar.md`) |

Section references use `§NN.M` for `spec/NN-*.md`-style files (new files use
`§10`–`§18`), `§09.M` for `spec/diagnostics.md`, and `§V.M` for
`spec/version.md`. `grammar/grammar.ebnf` is the authoritative syntax;
`spec/02-grammar.md` explains it and MUST agree with it.

## §00.8 Conformance and tests

Each feature row in `spec/features.toml` names its spec sections, grammar
productions, and conformance test paths under `tests/conformance/`.
Conformance tests are self-describing `.agr` files using line-comment
directives before the first non-comment token:

```text
// test: <optional name>
// expect-exit: <n>          (default 0; for valid programs)
// expect: <line of stdout>  (zero or more, exact lines in order)
// expect-error: E####       (for invalid programs; compile must fail with this code)
// expect-error-span: L:C-L:C (optional primary span)
// expect-stderr: <line>     (for runtime trap tests, exact stderr line)
// expect-lint: W####        (for lint conformance fixtures)
```

`make spec-check` runs `tools/spec-check/check_spec.py`, which validates the
feature matrix against the specification sections, grammar productions,
diagnostic/trap/warning registry, documentation anchors, conformance test
files, deferred probes, and the simplicity/compile budgets in
`spec/budgets.toml`.

The conformance runner `tests/run-tests.sh` supports `--ref` (compare with the
Python reference interpreter) and `--native` (build via `lang build` and
compare dev VM, native binary, and expected outputs/stderr/exit codes). Trap
tests may add `// expect-trap-location: <line>:<col> <func>` (repeatable,
innermost first) and `// expect-trap-frames: <total>` directives; frame lines
are validated for syntax and deterministic path/function/line content.
`make test` runs the full VM/reference/native parity suite, tool/CLI/LSP/package/
cache tests (`tests/tools`, `tests/lsp`), stdlib DAG/doc checks, FFI interop
tests (`tests/ffi`), golden IR/C snapshots (`tests/golden`), property tests
(`tests/properties`), `lang verify` annotation tests (`tests/verify`), the
security regression suite (`tests/security`), the gdb line-mapping test
(`tests/debug`), example tests, and docs checks. `make unit`, `make fuzz`,
`make tsan-test`, `make security`, `make verify`, `make gate`/`make ci-local`,
`make compat-test`, `make fix-test`, `make agent-test`,
`make onboarding-test`, `make bootstrap selfhost-test`, and `make bench` cover
host unit tests, libFuzzer targets, ThreadSanitizer concurrency,
adversarial/security checks, contract verification, compatibility/migration
checks, deterministic agent-workflow checks, the clean-copy onboarding
walkthrough, the self-hosting subset fixpoint/parity lane, the mirrored CI gate
sequence, and Aegir/C/Rust runtime + compile-time budgets respectively. M5
makes `make gate` the single documented definition-of-done command mirrored in
README, CONTRIBUTING, CI, and `scripts/ci-local.sh`.
