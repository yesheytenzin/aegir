# Aegir M1 — Overview

This document is the entry point of the normative Aegir M1 specification.
Aegir is a C-family systems programming language: braces delimit blocks,
semicolons terminate statements, declarations are explicit and C-like, types are
written before names, newlines are whitespace, and there is no automatic
semicolon insertion and no `:=` or type-inference binding syntax.

## §00.1 Status and scope

**Status:** M1 (milestone 1), specification version `0.2.0-m1`.

M1 builds on M0's total deterministic core with user-defined types, exhaustive
sum-type matching, explicit casts, and a checked ownership/borrow model for
references. The implementation is a C11 compiler with a single-file front end,
a typed bytecode VM (`lang run`), a standalone checker (`lang check`), and an
independent Python reference interpreter used as the conformance oracle.

M1 is a single-language-dialect milestone. Programs are single `.agr` source
files with one implicit module. There are no imports, packages, manifests,
configuration files, or command-line arguments visible to a program.

## §00.2 Normative language

The key words **MUST**, **MUST NOT**, **REQUIRED**, **SHALL**, **SHOULD**,
**SHOULD NOT**, **MAY**, and **OPTIONAL** are to be interpreted as described
in RFC 2119.

* A **conforming M1 implementation** MUST accept every program that this
  specification and `grammar/grammar.ebnf` define as valid, MUST produce the
  observable behavior specified in `spec/04-expressions.md`,
  `spec/05-statements.md`, `spec/06-declarations.md`,
  `spec/07-memory.md`, and `spec/08-errors.md`, and MUST reject every program
  that violates a MUST or MUST NOT rule with the registered diagnostic code
  named by the rule.
* Observable behavior consists of: standard output bytes, standard error
  bytes, and the process exit code. Everything else (internal IR, bytecode
  encoding, memory layout of compiler data structures, buffering strategy) is
  an implementation detail unless a rule says otherwise.
* A well-typed M1 program MUST NOT invoke undefined behavior in the language.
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
3. **Small, machine-checkable surface.** M1 has 20 keywords, seven built-in
   types, user-defined structs and enums, reference types restricted to
   parameters, seven runtime builtins, and a fixed registry of 49 compile-time
   diagnostic codes and 4 runtime trap codes (`spec/diagnostics.md`).
4. **Fast feedback for agents and tools.** Diagnostics are stable, code-tagged,
   single-line-header plus caret-rendered, and deterministic. One invocation
   reports one diagnostic; the phases and error ordering are fixed so that a
   given input produces the same diagnostic, line, and column every time.
5. **A foundation that can grow.** Explicit types, value semantics, move-only
   aggregates, and explicit borrows are chosen so later milestones can add
   arrays/slices, generics/`Option`/`Result`, contracts, modules, and a native
   backend without changing M1's meaning.

## §00.4 M1 execution model

An M1 program is compiled in-process and executed by a bytecode VM:

1. **Read** the `.agr` file as bytes (limit in §01.9).
2. **Lex** the whole file into tokens. On the first lexical error, report it
   and stop.
3. **Parse** the token stream into an AST. On the first syntax error, report it
   and stop.
4. **Check** (sema) the AST: collect and validate struct/enum declarations,
   collect top-level function signatures, validate `main`, resolve names and
   types, validate operands, returns, scoping, casts, constructor/field use,
   match exhaustiveness, moves, borrow exclusivity, and reference rules. On the
   first semantic error, report it and stop.
5. **Lower** the typed AST to a typed module with its type table.
6. **Encode** the module to bytecode (version 2), decode it, and verify the
   bytecode.
7. **Execute** the verified bytecode on the stack-based VM starting at `main`
   for `lang run`. `lang check` stops after step 4.

M1 is a **compile-then-execute** model for `lang run`: the VM executes bytecode
produced in-process; `lang run` does not invoke an external compiler, shell, or
subprocess.

The entry point MUST be `i32 main()` with no parameters (§06.5). The program
starts by calling `main`. Output is produced only by the print builtins
(§06.6). The process exit code for a normal run is the low 8 bits of `main`'s
return value (§06.5). Traps exit with code `101` (§08).

## §00.5 Standard library and builtins

M1 has no user-importable standard library and no modules. Seven runtime
builtins are predeclared in every file and are documented in §06.6 and
`docs/reference/language.md`:

```
print_i32(i32) -> void
print_i64(i64) -> void
print_u32(u32) -> void
print_u64(u64) -> void
print_str(str) -> void
print_bool(bool) -> void
print_nl() -> void
```

Builtins are part of the runtime supplied by the VM, not source files.

## §00.6 Deferred beyond M1

The following are explicitly **not** part of M1. They are listed in
`spec/features.toml` with status `deferred`; none of their syntax or semantics
is accepted in M1.

| Area | Deferred items |
|---|---|
| Control flow | `for`, `loop`, `do`/`while`, labeled `break`/`continue`, `goto`, `defer`, match as an expression, wildcard/bool/integer patterns, match guards |
| Declarations | global variables, constants, function prototypes, function pointers, nested functions, overloading, default/variadic parameters, type aliases, imports/modules/packages, methods |
| Types | floats (`f32`/`f64`), `i8`/`i16`/`u8`/`u16`, `usize`/`isize`, `char`, arrays, slices, raw pointers, `Option`/`Result`, user generics, generic instantiation/monomorphization, nested aggregate fields (struct fields and enum payloads are restricted to built-in Copy scalar types in M1), reference locals/fields/returns |
| Expressions | assignment as an expression, compound assignment (`+=`, ...), increments (`++`/`--`), bitwise and shift operators (`&`, `|`, `^`, `~`, `<<`, `>>`), ternary `?:`, string operations/comparison/concatenation, indexing, lambdas/closures |
| Memory model | RC/Arc, allocators, destructors/drop, `unchecked`, explicit heap allocation, GC (never in the default model), escaping references, reference containers |
| Errors/verification | error values/`?`, exceptions, `assert`, contracts (`requires`/`ensures`/`invariant`/`decreases`), proof obligations, `lang verify` |
| Tooling/backends | `lang build`/`test`/`bench`/`fmt`/`doc`/`verify`, `--json` diagnostics, warnings (`W####`), native AOT/C-emitting release backend, optimizations, incremental/cache/package builds, LSP/editor tooling, concurrency, FFI, self-hosting |

Reserved words for deferred features are not added in M1; only the 20 keywords
in §01.5 are reserved. New diagnostic codes for M1 append after M0's E0319;
existing M0 codes keep their meaning and their new M1 conditions are
documented in `spec/diagnostics.md`.

## §00.7 Document map

| File | Normative content |
|---|---|
| `spec/00-overview.md` | goals, model, scope, deferred list |
| `spec/01-lexical.md` | bytes, UTF-8, lines/columns, whitespace, comments, keywords, identifiers, literals, tokens, limits |
| `spec/02-grammar.md` | grammar conventions, productions, precedence table, lookahead, parser error conditions |
| `spec/03-types.md` | type universe, typing rules, literal contextual typing, user types, casts, match typing, scopes, name resolution |
| `spec/04-expressions.md` | evaluation order, operators, overflow/division rules, traps, aggregates, casts, references, match execution, builtins' output format |
| `spec/05-statements.md` | execution of statements, control flow, guaranteed return, assignment, match |
| `spec/06-declarations.md` | functions, parameters, structs, enums, entry point, builtins, duplicate rules |
| `spec/07-memory.md` | value/move semantics, Copy types, references and borrow rules, loop/branch ownership, cost model |
| `spec/08-errors.md` | diagnostic rendering, streams, exit codes, traps |
| `spec/diagnostics.md` | normative registry of `E####` and `R####` codes |
| `spec/features.toml` | feature matrix and conformance test paths |
| `spec/version.md` | version alignment and compatibility |
| `grammar/grammar.ebnf` | normative EBNF grammar (matches `spec/02-grammar.md`) |

Section references use `§NN.M` for `spec/NN-*.md`, `§09.M` for
`spec/diagnostics.md`, and `§V.M` for `spec/version.md`.
`grammar/grammar.ebnf` is the authoritative syntax; `spec/02-grammar.md`
explains it and MUST agree with it.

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
diagnostic registry, documentation anchors, and conformance test files
(including accepted versus deferred rows and the simplicity budgets in
`spec/budgets.toml`). The conformance runner is a separate test harness and is
not part of the `lang` CLI in M1; the `lang` CLI still has only `run`, `check`,
`version`, and `--help`.
