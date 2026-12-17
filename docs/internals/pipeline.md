# Aegir M0 compiler pipeline

This page explains how an M0 `.agr` source file becomes observable program
behavior: the stages, their module boundaries, the diagnostic/trap model, the
test gates, and what is deferred beyond M0.

## Invariants

The M0 implementation must preserve these properties on every input within the
normative limits:

- **Fixed phase order.** Driver/read → lex → parse → semantic check →
  lower/encode/verify → VM execute (`lang run` only). See
  [`spec/00-overview.md` §00.4](../../spec/00-overview.md) and
  [`spec/08-errors.md` §08.1](../../spec/08-errors.md).
- **At most one diagnostic per invocation.** A lexical error anywhere in the
  file takes precedence over any syntax or semantic error; a syntax error takes
  precedence over a semantic error. Each phase stops at its first error.
- **Deterministic diagnostics.** The same input produces the same code, line,
  byte column, and base message every time. Message wording starts with the
  registered base message in [`spec/diagnostics.md`](../../spec/diagnostics.md).
- **No safe-code undefined behavior.** A well-typed program either has a
  defined result or traps with a registered `R####` code; `lang check` never
  executes code and never traps.
- **Observable behavior is exactly stdout bytes, stderr bytes, and exit code.**
  Internal IR, bytecode encoding, and memory layout are implementation details.
- **Limits are enforced before they can exhaust the host.** File size (16 MiB),
  identifier length (255 bytes), integer literal value (`0..2^64-1`), string
  literal decoded length (65,535 bytes), block/statement/expression depth
  (256), parameters (255), and runtime call depth (1024 active user
  activations) are normative and fail with the specified `E0205`/`E0105`/
  `E0106`/`E0107`/`R0003` code.

## Design

### End-to-end flow

```text
  .agr bytes
      │
      ▼
  [driver] ── CLI args, .agr extension, read file, file-size limit (E0205)
      │
      ▼
  [lexer] ── UTF-8/BOM/NUL, tokens, comments, literals, E01xx; whole file first
      │  token stream (positions = 1-based line, 1-based byte column)
      ▼
  [parser] ── recursive descent + precedence climbing against grammar.ebnf
      │  AST (spans) + parser limits E0205; syntax errors E02xx
      ▼
  [sema] ── signature pass → main check → body pass
      │  typed AST (real types; untyped integer literals resolved); E03xx
      ├── lang check stops here: success exit 0, stdout/stderr empty
      ▼
  [ir] ── lower typed AST to typed IR
      │
      ▼
  [bytecode] ── encode IR to bytecode; verify bytecode
      │
      ▼
  [vm/runtime] ── stack-based execution from main
      │  print builtins → stdout; traps R0001/R0002/R0003 (or R0000) → stderr
      ▼
  exit code: main's i32 & 0xFF, or 101 on trap
```

`lang run` is a compile-then-execute model: the VM executes bytecode produced
in-process; `lang run` does not invoke an external compiler, shell, or
subprocess. `lang check` runs only through the semantic checker.

### Module boundaries

The M0 compiler is organized by pipeline stage under `src/` (see the
[repository layout](../../README.md#repository-layout)). Each stage has one
responsibility and a narrow interface to its neighbours; later stages must not
re-run earlier phases.

| Module | Responsibility | May depend on |
|---|---|---|
| Driver / CLI | Parse the four M0 commands, validate `.agr` extension and operands, read source bytes, enforce file-size limit, own stdout/stderr and exit codes (`0`/`1`/`2`/`101`). | Common diagnostics, front end, VM |
| Common | Source spans/positions (byte offset → line and byte column), diagnostic registry base messages, three-line caret rendering, internal error format `lang: internal error[E0000]: <detail>`. | Host C library only |
| Lexer | Validate UTF-8/BOM/NUL and scan the whole file into tokens with spans; enforce identifier/int/string limits; emit `E01xx` and file-size/lexical `E0205` rules. | Common |
| Parser / AST | Consume tokens with at most two-token lookahead; build spanned AST nodes matching `grammar/grammar.ebnf`; enforce nesting/depth/parameter limits; emit `E02xx`/`E0205`. | Lexer tokens, Common, AST |
| Semantic checker (sema) | Collect top-level signatures, check `main`, resolve names in value/function/type namespaces, type expressions with contextual integer literals, check statements/returns, apply guaranteed-return analysis; emit `E03xx`. | AST, Common |
| Typed IR | Lower the typed AST into a typed IR with explicit types on values and operations; no re-typechecking or source parsing. | Typed AST, Common |
| Bytecode encoder/verifier | Encode typed IR to bytecode and verify structural invariants (stack effect, jump targets, operand types) before execution; malformed bytecode is an internal defect (`E0000`/`R0000`). | Typed IR, Common |
| VM / runtime | Execute verified bytecode from `main`; implement the seven print builtins, signed/unsigned arithmetic semantics, call-depth tracking (1024), and traps `R0001`/`R0002`/`R0003`; flush stdout before exit/trap. | Bytecode, Common |
| Reference interpreter (`tools/reference/`) | Independent executable semantics oracle for differential tests; not linked into the compiler binary and not part of the `lang` CLI. | Host runtime only |

The compiler binary contains the driver and stages; `tools/reference` and the
conformance runner are separate test-harness components. The M0 CLI does not
expose internal stages, IR dumps, or `--json` diagnostics.

### Diagnostics and traps

- Compile-time diagnostics (`E####`) are rendered by Common in the exact
  three-line form:

  ```text
  <path>:<line>:<col>: error[E####]: <message>
    <source line text>
    <prefix>^
  ```

  `<path>` is the operand string unchanged; `<line>` and `<col>` are 1-based
  with byte columns; TAB bytes in the prefix are preserved as TAB. `E0000` is
  the exception: `lang: internal error[E0000]: <detail>` on stderr, exit 1,
  no source span or caret.
- Runtime traps (`R####`) have no source location and write exactly one line
  `runtime error[R####]: <message>` to stderr, flush stdout first, and exit
  101. `R0001` uses `division by zero` for `/` and `modulo by zero` for `%`;
  `R0002` is `integer overflow`; `R0003` is `call depth limit exceeded`;
  `R0000` is `internal VM error` with an optional `: <detail>`.
- CLI usage/environment errors exit 2 with `lang: error: <message>` plus a
  usage line on stderr; they carry no `E####` code.
- Exit codes: `0` for `lang check` success, `lang version`/`--help` success,
  or `lang run` with `main & 0xFF == 0`; `1` for compile diagnostics/`E0000`;
  `2` for CLI usage/environment errors; `101` for runtime traps; otherwise
  `lang run` exits with `main`'s returned `i32 & 0xFF` (`0..255`).

See the [error reference](../reference/errors.md) for every code and a fix,
and the [CLI reference](../reference/cli.md) for the exact command contract.

## Failure modes and debugging

- **Diagnostic points at the wrong column or caret is misaligned** — byte
  columns count UTF-8 bytes and tabs as one column; the caret prefix preserves
  TAB bytes. Check the driver passes the operand path unchanged and spans use
  the first byte of the reported token/span.
- **A lexical error did not take precedence** — the whole file must be lexed
  before parsing, and the lexer must report the smallest byte offset. Do not
  stop lexing at the first token or let the parser run first.
- **Wrong phase/code for a malformed declaration** — the parser's lookahead
  rules and `E0204` cases are fixed in `spec/02-grammar.md` §02.1/§02.7; for
  example `i32 x = ;` is `E0203`, `i32 x;` is `E0202`, top-level
  `i32 x = 1;` is `E0204`.
- **Signed overflow wrapped instead of trapping** — check the VM uses checked
  `i32`/`i64` add/sub/mul/unary minus and `min / -1` / `min % -1`; unsigned
  `u32`/`u64` arithmetic must wrap modulo `2^N` and never trap `R0002`.
- **Output lost on trap** — stdout must be flushed before writing the trap
  line and exiting 101; no extra newline is added.
- **`R0000` on valid input** — the bytecode encoder/verifier and VM have an
  internal defect; a verified bytecode stream from a conforming compiler must
  not trigger it.
- **`E0000` on hostile input** — limits must be enforced before recursion or
  unbounded allocation; host crashes/assertions on user input are defects.

## Tests and gates

The M0 verification gates are:

- `make` builds the compiler (`build/release/lang`).
- `make test` invokes `tests/run-tests.sh`, which runs the self-describing
  conformance suite under `tests/conformance/`. Each test uses the header
  directives from `spec/00-overview.md` §00.8: `// expect:`, `// expect-exit:`,
  `// expect-error:`, `// expect-error-span:`, and `// expect-stderr:`.
- `make CONFIG=asan test` runs the same suite under AddressSanitizer to catch
  host memory errors on valid and hostile inputs.
- `spec/features.toml` is the coverage checklist: every accepted row names its
  spec sections, grammar productions, and conformance test paths; every
  grammar production appears in an accepted row; every registered diagnostic
  and trap code has a `diag.<CODE>` row (except `E0000` and `R0000`, which are
  covered by implementation unit tests because no source program triggers
  them).
- `tools/reference/` provides an independent reference interpreter for
  differential checks of stdout, stderr, and exit codes against the bytecode
  VM.
- `docs/reference/errors.md` has an explicit `<a id="CODE"></a>` anchor and a
  tested fix example for every registered `E####` and `R####` code (36 codes:
  32 compile-time including `E0000`, plus 4 traps). The coverage map in
  [`docs/reference/coverage.md`](../reference/coverage.md) tracks grammar,
  keywords, builtins, CLI commands, and diagnostics.

Deferred tooling (`lang test`, `lang verify`, `lang bench`, `lang fmt`,
`lang doc`, `lang spec-check`, `--json` diagnostics, warnings `W####`) is not
part of M0; do not add M0 CLI flags that claim to provide it.

## Deferred beyond M0

None of the following syntax or behavior is accepted in M0; their keywords are
not reserved (only the 15 keywords in `spec/01-lexical.md` §01.5 are
reserved), and using their syntax yields the ordinary M0 diagnostics
(`E0101`/`E0201`/`E0202`/`E0303`, or identifier errors where tokens are valid
identifiers). See [`spec/00-overview.md` §00.6](../../spec/00-overview.md) and
the `status = "deferred"` rows in
[`spec/features.toml`](../../spec/features.toml).

| Deferred area | Items |
|---|---|
| Control flow | `for`, `loop`, `do`/`while`, `match`, labeled `break`/`continue`, `goto`, `defer` |
| Declarations | global variables, constants, function prototypes, function pointers, nested functions, overloading, default/variadic parameters, user-defined types, structs, enums, type aliases, imports/modules/packages |
| Types | floats (`f32`/`f64`), `i8`/`i16`/`u8`/`u16`, `usize`/`isize`, `char`, arrays, slices, pointers/references, `Option`/`Result`, user generics, generic instantiation/monomorphization, casts/conversions |
| Expressions | assignment as an expression, compound assignment (`+=`, ...), increments (`++`/`--`), bitwise operators (`&`, `|`, `^`, `~`, `<<`, `>>`), ternary `?:`, string operations/comparison/concatenation, indexing, field access, lambdas/closures |
| Memory model | ownership/move checking, borrows/references, `mut`, RC, allocators, destructors, `unchecked`, explicit heap allocation, GC (never in the default model) |
| Errors/verification | error values/`?`, exceptions, `assert`, contracts (`requires`/`ensures`/`invariant`/`decreases`), proof obligations, `lang verify` |
| Tooling/backends | `lang build`/`test`/`bench`/`fmt`/`doc`/`spec-check`/`verify`, `--json` diagnostics, warnings (`W####`), native AOT/C-emitting release backend, optimizations, incremental/cache/package builds, LSP/editor tooling, concurrency, FFI, self-hosting, stdlib |

The `spec/features.toml` deferred feature IDs are: `deferred.for_loop`,
`deferred.match`, `deferred.structs_enums`, `deferred.generics`,
`deferred.floats`, `deferred.casts`, `deferred.pointers_arrays`,
`deferred.string_ops`, `deferred.modules`, `deferred.globals_consts`,
`deferred.compound_assignment`, `deferred.bitwise`,
`deferred.ownership_memory`, `deferred.contracts_verify`,
`deferred.cli_json_warnings`, `deferred.native_backend`, and
`deferred.tooling`.

## See also

- [Normative overview and execution model](../../spec/00-overview.md)
- [Normative errors, diagnostics, and exit codes](../../spec/08-errors.md)
- [Diagnostic registry](../../spec/diagnostics.md)
- [Feature matrix](../../spec/features.toml)
- [Language reference](../reference/language.md)
- [CLI reference](../reference/cli.md)
- [Error reference](../reference/errors.md)
- [Coverage map](../reference/coverage.md)
