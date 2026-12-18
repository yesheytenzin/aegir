# Aegir M3 — Overview

This document is the entry point of the normative Aegir M3 specification.
Aegir is a C-family systems programming language: braces delimit blocks,
semicolons terminate statements, declarations are explicit and C-like, types are
written before names, newlines are whitespace, and there is no automatic
semicolon insertion and no `:=` or type-inference binding syntax.

## §00.1 Status and scope

**Status:** M3 (milestone 3), specification version `0.4.0-m3`.

M3 builds on M2's verified native pipeline and concurrency/FFI surface with
runtime-checked function and loop contracts (`requires`/`ensures`/`invariant`/
`decreases`, traps `R0006`–`R0009`), a built-in and optional external-solver
`lang verify` gate with stable obligation IDs/hashes, waivers, counterexamples,
and proof caching, source-located deterministic trap stack reports with
bytecode v4 line tables and C `#line`/DWARF debug info, compiler stage timing
(`-v`/`--json`), versioned JSON diagnostics, gdb line-mapping tooling, a
security threat model/regression suite, and mirrored CI/release engineering.

The implementation is a C11 compiler with the M1/M2 front end, a typed
bytecode v4 VM (`lang run`), a native C emitter compiled by the system `cc`
(`lang build`), an independent Python reference interpreter, a `librt` runtime
shared by the VM and native code, a verifier module (`src/verify`), and a
Python spec/feature/grammar gate.

Programs are single `.agr` source files with one implicit module. There are
still no imports, packages, manifests, configuration files, or command-line
arguments visible to a program (tokens after `--` are forwarded/ignored per
`docs/reference/cli.md`).

## §00.2 Normative language

The key words **MUST**, **MUST NOT**, **REQUIRED**, **SHALL**, **SHOULD**,
**SHOULD NOT**, **MAY**, and **OPTIONAL** are to be interpreted as described
in RFC 2119.

* A **conforming M3 implementation** MUST accept every program that this
  specification and `grammar/grammar.ebnf` define as valid, MUST produce the
  observable behavior specified in `spec/04-expressions.md`,
  `spec/05-statements.md`, `spec/06-declarations.md`,
  `spec/07-memory.md`, `spec/08-errors.md`, `spec/concurrency.md`,
  `spec/ffi.md`, `spec/runtime.md`, and `spec/contracts.md`, and MUST reject
  every program that violates a MUST or MUST NOT rule with the registered
  diagnostic code named by the rule.
* Observable behavior consists of: standard output bytes, standard error
  bytes, and the process exit code. Everything else (internal IR, bytecode
  encoding, memory layout of compiler data structures, buffering strategy) is
  an implementation detail unless a rule says otherwise.
* A well-typed M3 program MUST NOT invoke undefined behavior in the language.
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
3. **Small, machine-checkable surface.** M3 has 29 keywords, 11 built-in
   types (`void`, `bool`, `i32`, `i64`, `u32`, `u64`, `str`, `chan`, `mutex`,
   `atomic`, plus the predeclared `Thread` handle type name), user structs and
   enums, parameter-only references, 21 runtime builtins, and a fixed registry
   of 53 compile-time diagnostic codes and 10 runtime trap codes
   (`spec/diagnostics.md`), governed by `spec/budgets.toml`.
4. **Fast feedback for agents and tools.** Diagnostics are stable, code-tagged,
   single-line-header plus caret-rendered, and deterministic. One invocation
   reports one diagnostic; phases and error ordering are fixed.
5. **Real speed.** Release builds emit verified plain C compiled by the system
   C compiler; the VM and reference interpreter remain semantic oracles for
   differential testing. The verified IR is shared by VM, optimizer, C
   backend, and tooling.
6. **Safety extends to boundaries.** Safe code cannot create data races
   (Send/Share + move semantics + synchronized handle types) or undefined
   behavior at the C FFI boundary (value-only C-compatible types with checked
   layout).

## §00.4 M3 execution model

A program is compiled in-process as follows (normative details in §08.1 and
§12.1):

1. **Read** the `.agr` file as bytes (limit in §01.9).
2. **Lex** the whole file into tokens. On the first lexical error, report it
   and stop.
3. **Parse** the token stream into an AST. On the first syntax error, report it
   and stop.
4. **Check** (sema) the AST: collect and validate struct/enum/extern/function
   declarations, validate `main` (must be a defined `i32 main()`), resolve
   names/types, validate operands/returns/scoping/casts/constructors/match/
   moves/borrows/reference rules, and validate `extern` FFI signatures and
   `spawn` Send rules. On the first semantic error, report it and stop.
5. **Lower** the typed AST to a typed module with its type table, function
   names/flags, contract checks, source line/column spans, and bytecode
   version 4.
6. **Verify** the module; run the cheap verified optimizer at `-O1` or above
   (default `-O2` for native builds, verifier around every pass).
7. **Dev path (`lang run`):** encode the module to bytecode v4, decode it
   (bounds-checked), verify the decoded module, and execute it on the
   stack-based VM starting at `main`.
8. **Native path (`lang build`, `lang run --release`):** emit deterministic
   plain C11 from the verified module (`#line` directives and runtime frame
   locations included), invoke the system C compiler with explicit argv,
   link `librt`, and atomically install/run the executable.
9. **`lang check`** stops after step 4. **`lang verify`** stops after sema and
   discharges contract obligations (`spec/contracts.md` §13).

`lang run` without `--release` is a compile-then-execute VM model and does not
invoke an external compiler. `lang build`/`run --release` invoke `cc` via
`fork`/`execvp` with no shell. The entry point MUST be `i32 main()` with no
parameters and a body (an `extern` declaration of `main` is `E0315`). Output is
produced only by the print builtins (and FFI calls under native); the process
exit code for normal completion is the low 8 bits of `main`'s return value;
traps exit with code `101` (§08).

## §00.5 Standard library and builtins

M3 has no user-importable standard library or modules. Twenty-one runtime
builtins are predeclared in every file and documented in §03.2, §06.6,
§04.4, `spec/concurrency.md`, and `docs/reference/language.md`:

```
print_i32(i32) -> void      print_i64(i64) -> void
print_u32(u32) -> void      print_u64(u64) -> void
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
```

Builtins are part of the runtime supplied by the VM/native runtime, not source
files. `extern "C"` declarations call host C symbols under the native backend
only (`spec/ffi.md`). Contract clauses are not builtins: they are syntax
attached to function and loop declarations (`spec/contracts.md`).

## §00.6 Deferred beyond M3

The following are explicitly **not** part of M3. They are listed in
`spec/features.toml` with status `deferred`; none of their syntax or semantics
is accepted in M3.

| Area | Deferred items |
|---|---|
| Control flow | `for`, `loop`, `do`/`while`, labeled `break`/`continue`, `goto`, `defer`, match as an expression, wildcard/bool/integer patterns, match guards |
| Declarations | global variables, constants, non-extern function prototypes, function pointers, nested functions, overloading, default/variadic parameters, type aliases, imports/modules/packages, methods, C callbacks/exports |
| Types | floats (`f32`/`f64`), `i8`/`i16`/`u8`/`u16`, `usize`/`isize`, `char`, arrays, slices, raw pointers, `Option`/`Result`, user generics, nested aggregate fields, reference locals/fields/returns, generic channel/mutex/atomic payloads |
| Expressions | assignment as an expression, compound assignment (`+=`, ...), increments (`++`/`--`), bitwise and shift operators, ternary `?:`, string operations/comparison/concatenation/length, indexing, lambdas/closures |
| Memory/FFI | RC/Arc, allocators as language syntax, destructors/`drop`, `unchecked` blocks, explicit heap allocation, GC (never in the default model), escaping references, pointer/string/callback FFI, ownership transfer across FFI |
| Concurrency | Send/Share opt-out/impl traits, unsafe lock-free structures, thread-local state/stdlib, async/M:N scheduling, scoped threads, channel select, RAII mutex guards, non-seq_cst atomic orderings |
| Errors/verification | error values/`?`, exceptions, `assert`, `unchecked` blocks, proof-assistant export, refinement/range types, full symbolic loop/array verification |
| Tooling/backends | `lang test`/`bench`/`fmt`/`doc`/`lint`/`lsp` subcommands, warnings (`W####`), LLVM/direct native backends, aggressive optimizations/LTO, incremental/cache/package builds (outside verify's proof cache), LSP/editor tooling, self-hosting |

Reserved words for deferred features are not added in M3; only the 29 keywords
in §01.5 are reserved. M3 appends `requires`, `ensures`, `invariant`, and
`decreases`. New diagnostic codes append after M2's E0332 (M3 adds E0333) and
traps after R0005 (M3 adds R0006–R0009); existing codes keep their meaning.

## §00.7 Document map

| File | Normative content |
|---|---|
| `spec/00-overview.md` | goals, model, scope, deferred list |
| `spec/01-lexical.md` | bytes, UTF-8, lines/columns, whitespace, comments, keywords, identifiers, literals, tokens, limits |
| `spec/02-grammar.md` | grammar conventions, productions, precedence table, lookahead, parser error conditions |
| `spec/03-types.md` | type universe, typing rules, user types, casts, match typing, scopes, name resolution, M2 handle/FFI types, builtins |
| `spec/04-expressions.md` | evaluation order, operators, overflow/division traps, aggregates, casts, references, spawn, match execution, builtins' output format |
| `spec/05-statements.md` | execution of statements, control flow, guaranteed return, assignment, match |
| `spec/06-declarations.md` | functions, parameters, structs, enums, extern declarations, entry point, builtins, duplicate rules |
| `spec/07-memory.md` | value/move semantics, Copy types, references and borrow rules, loop/branch ownership, cost model, Send/Share |
| `spec/08-errors.md` | diagnostic rendering, streams, exit codes, traps, build/backend errors |
| `spec/concurrency.md` | M2 threads, channels, mutexes, atomics, Send/Share, trap-in-thread policy (§10) |
| `spec/ffi.md` | M2 `extern "C"` declarations, types, layout, ownership and safety (§11) |
| `spec/runtime.md` | M3 native pipeline, bytecode v4, optimizer, librt ABI, layout, debug info, timing, security/gates (§12) |
| `spec/contracts.md` | M3 contracts, runtime enforcement, verification obligations, solvers, waivers, cache, `lang verify` (§13) |
| `spec/diagnostics.md` | normative registry of `E####` and `R####` codes |
| `spec/features.toml` | feature matrix and conformance test paths |
| `spec/version.md` | version alignment and compatibility |
| `spec/budgets.toml` | simplicity-guard budgets and compile-time budgets |
| `grammar/grammar.ebnf` | normative EBNF grammar (matches `spec/02-grammar.md`) |

Section references use `§NN.M` for `spec/NN-*.md`-style files (new files use
`§10`, `§11`, `§12`, `§13`), `§09.M` for `spec/diagnostics.md`, and `§V.M`
for `spec/version.md`. `grammar/grammar.ebnf` is the authoritative syntax;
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
```

`make spec-check` runs `tools/spec-check/check_spec.py`, which validates the
feature matrix against the specification sections, grammar productions,
diagnostic registry, documentation anchors, conformance test files, deferred
probes, and the simplicity/compile budgets in `spec/budgets.toml`.

The conformance runner `tests/run-tests.sh` supports `--ref` (compare with the
Python reference interpreter) and `--native` (build via `lang build` and
compare dev VM, native binary, and expected outputs/stderr/exit codes). Trap
tests may add `// expect-trap-location: <line>:<col> <func>` (repeatable,
innermost first) and `// expect-trap-frames: <total>` directives; frame lines
are validated for syntax and deterministic path/function/line content.
`make test` runs the full VM/reference/native parity suite, FFI interop tests
(`tests/ffi`), golden IR/C snapshots (`tests/golden`), property tests
(`tests/properties`), `lang verify` annotation tests (`tests/verify`), the
security regression suite (`tests/security`), and the gdb line-mapping test
(`tests/debug`). `make unit`, `make fuzz`, `make tsan-test`, `make security`,
`make verify`, `make gate`/`make ci-local`, and `make bench` cover host unit
tests, libFuzzer targets, ThreadSanitizer concurrency, adversarial/security
checks, contract verification, the mirrored CI gate sequence, and C/Rust
runtime + compile-time budgets respectively.
