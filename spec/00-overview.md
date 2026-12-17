# Aegir M0 — Overview

This document is the entry point of the normative Aegir M0 specification.
Aegir is a C-family systems programming language: braces delimit blocks,
semicolons terminate statements, declarations are explicit and C-like, types are
written before names, newlines are whitespace, and there is no automatic
semicolon insertion and no `:=` or type-inference binding syntax.

## §00.1 Status and scope

**Status:** M0 (milestone 0), specification version `0.1.0-m0`.

The M0 language is a deliberately small, total, deterministic core intended to
validate the toolchain shape: a C compiler with a bytecode VM (`lang run`) and a
standalone typechecker (`lang check`). M0 is the normative source of truth for
that implementation. Everything in `spec/` and `grammar/grammar.ebnf` is
normative; `docs/` is explanatory and non-normative where it disagrees with
`spec/`.

M0 is a single-language-dialect milestone. Programs are single `.agr` source
files with one implicit module. There are no imports, packages, manifests,
configuration files, or command-line arguments visible to a program.

## §00.2 Normative language

The key words **MUST**, **MUST NOT**, **REQUIRED**, **SHALL**, **SHOULD**,
**SHOULD NOT**, **MAY**, and **OPTIONAL** are to be interpreted as described
in RFC 2119.

* A **conforming M0 implementation** MUST accept every program that this
  specification and `grammar/grammar.ebnf` define as valid, MUST produce the
  observable behavior specified in `spec/04-expressions.md`,
  `spec/05-statements.md`, `spec/06-declarations.md`, and
  `spec/08-errors.md`, and MUST reject every program that violates a MUST or
  MUST NOT rule with the registered diagnostic code named by the rule.
* Observable behavior consists of: standard output bytes, standard error
  bytes, and the process exit code. Everything else (internal IR, bytecode
  encoding, memory layout of compiler data structures, buffering strategy) is
  an implementation detail unless a rule says otherwise.
* A well-typed M0 program MUST NOT invoke undefined behavior in the language.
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
3. **Small enough to implement correctly in one day.** The M0 surface has 15
   keywords, seven types, seven runtime builtins, and a fixed diagnostic
   registry (`spec/diagnostics.md`).
4. **Fast feedback for agents and tools.** Diagnostics are stable, code-tagged,
   single-line-header plus caret-rendered, and deterministic. One invocation
   reports one diagnostic; the phases and error ordering are fixed so that a
   given input produces the same diagnostic, line, and column every time.
5. **A foundation that can grow.** Forward-compatible grammar decisions
   (explicit types, function namespace separate from locals, value semantics)
   are chosen so later milestones can add ownership, pointers, user types,
   generics, and a native backend without changing M0's meaning.

## §00.4 M0 execution model

An M0 program is compiled in-process and executed by a bytecode VM:

1. **Read** the `.agr` file as bytes (limit in §01.9).
2. **Lex** the whole file into tokens. On the first lexical error, report it
   and stop.
3. **Parse** the token stream into an AST. On the first syntax error, report it
   and stop.
4. **Check** (sema) the AST: collect top-level function signatures, validate
   `main`, resolve names and types, validate operands, returns, and scoping. On
   the first semantic error, report it and stop.
5. **Lower** the typed AST to a typed IR.
6. **Encode** the IR to bytecode and verify the bytecode.
7. **Execute** the bytecode on the stack-based VM, starting at `main`, for
   `lang run`. `lang check` stops after step 4.

M0 is a **compile-then-execute** model for `lang run`: the VM executes bytecode
produced in-process; `lang run` does not invoke an external compiler, shell, or
subprocess.

The entry point MUST be `i32 main()` with no parameters (§06.5). The program
starts by calling `main`. Output is produced only by the print builtins
(§06.6). The process exit code for a normal run is the low 8 bits of `main`'s
return value (§06.5). Traps exit with code `101` (§08).

## §00.5 Standard library and builtins

M0 has no user-importable standard library, no modules, and no user-defined
types. Seven runtime builtins are predeclared in every file and are documented
in §06.6 and `docs/reference/language.md`:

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

## §00.6 Deferred beyond M0

The following are explicitly **not** part of M0. They are listed in
`spec/features.toml` with status `deferred`; none of their syntax is accepted
in M0, and their keywords/operators are not reserved unless noted in §01.5.

| Area | Deferred items |
|---|---|
| Control flow | `for`, `loop`, `do`/`while`, `match`, labeled break/continue, `goto`, `defer` |
| Declarations | global variables, constants, function prototypes, function pointers, nested functions, overloading, default/variadic parameters, user-defined types, structs, enums, type aliases, imports/modules/packages |
| Types | floats (`f32`/`f64`), `i8`/`i16`/`u8`/`u16`, `usize`/`isize`, `char`, arrays, slices, pointers/references, `Option`/`Result`, user generics, generic instantiation/monomorphization, casts/conversions |
| Expressions | assignment as an expression, compound assignment (`+=`, ...), increments (`++`/`--`), bitwise operators (`&`, `|`, `^`, `~`, `<<`, `>>`), ternary `?:`, string operations/comparison/concatenation, indexing, field access, lambdas/closures |
| Memory model | ownership/move checking, borrows/references, `mut`, RC, allocators, destructors, `unchecked`, explicit heap allocation, GC (never in the default model) |
| Errors/verification | error values/`?`, exceptions, `assert`, contracts (`requires`/`ensures`/`invariant`/`decreases`), proof obligations, `lang verify` |
| Tooling/backends | `lang build`/`test`/`bench`/`fmt`/`doc`/`spec-check`/`verify`, `--json` diagnostics, warnings (`W####`), native AOT/C-emitting release backend, optimizations, incremental/cache/package builds, LSP/editor tooling, concurrency, FFI, self-hosting, stdlib |

Reserved words for future features are **not** added in M0; only the 15
keywords in §01.5 are reserved. Any future keyword is a breaking change governed
by the compatibility policy in `spec/version.md`.

## §00.7 Document map

| File | Normative content |
|---|---|
| `spec/00-overview.md` | goals, model, scope, deferred list |
| `spec/01-lexical.md` | bytes, UTF-8, lines/columns, whitespace, comments, keywords, identifiers, literals, tokens, limits |
| `spec/02-grammar.md` | grammar conventions, productions, precedence table, lookahead, parser error conditions |
| `spec/03-types.md` | type universe, typing rules, literal contextual typing, scopes, name resolution |
| `spec/04-expressions.md` | evaluation order, operators, overflow/division rules, traps, builtins' output format |
| `spec/05-statements.md` | execution of statements, control flow, guaranteed return, assignment |
| `spec/06-declarations.md` | functions, parameters, entry point, builtins, duplicate rules |
| `spec/07-memory.md` | value semantics, no GC, cost model, future direction |
| `spec/08-errors.md` | diagnostic rendering, streams, exit codes, traps |
| `spec/diagnostics.md` | normative registry of `E####` and `R####` codes |
| `spec/features.toml` | feature matrix and conformance test paths |
| `spec/version.md` | version alignment and compatibility |
| `grammar/grammar.ebnf` | normative EBNF grammar (matches `spec/02-grammar.md`) |

Section references use `§NN.M` for `spec/NN-*.md`, `§09.M` for
`spec/diagnostics.md`, and `§G.M` is not used. `grammar/grammar.ebnf` is the
authoritative syntax; `spec/02-grammar.md` explains it and MUST agree with it.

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

The M0 compiler itself has only the four CLI operations in
`docs/reference/cli.md`; the conformance runner is a separate test harness and
is not part of the `lang` CLI in M0.
