# Aegir M5 — Bootstrap and Self-Hosting Subset

This section defines the M5 self-hosting lane, the guaranteed bootstrap
subset, stage/fixpoint rules, dual stdlib coverage, and host-compiler
retirement criteria. Section number `§19`.

## §19.1 Bootstrap subset

`bootstrap/` is an Aegir program (`bootstrap/main.agr` plus `common`, `lexer`,
`parser`, `sema`, `codegen` modules) compiled first by the host C compiler
(`stage0`) and then by itself (`stage1`, `stage2`, `stage3`). Both the
bootstrap source and the programs it accepts use only the **bootstrap
subset**:

* Builtin value types `bool`, `i32`, `i64`, `u32`, `u64`, `str`; handle types
  `chan`, `mutex`, `atomic`, `buf`, and predeclared `Thread`; `void` returns;
  user structs with at most 16 fields declared before use (no recursive
  aggregates); user enums with 1..64 variants and 0..16 Copy scalar payload
  entries per variant; fixed arrays of Copy scalars; references `&T`/`&mut T`
  as parameter, local, and return types with local borrows, lexically scoped
  reference locals (initialized from borrow expressions or shared reference
  copies, borrow ending at the enclosing scope), shared/mutable borrow
  exclusivity and move-state checks (`E0401`–`E0403`), mutable-reference copy
  rejection, reborrowing for parameters and locals, dereference reads and
  `&mut` writes/compound assignment, struct-field read/mutation through
  references, and non-escaping reference returns derived from reference
  parameters or shared copies of external origin (`E0404`–`E0408`; reference
  fields/payloads and storing references in aggregates remain outside the
  subset). Reference-returning calls keep argument borrows active through the
  enclosing statement so returned references can be dereferenced,
  field-accessed, or reborrowed before the statement ends.
* Top-level functions (no generics, type parameters, global variables or
  explicit `global` declarations, module or block constants, non-extern
  prototypes, nested functions, overloading, or traits), local declarations
  with initializers, `if`/`else`, `while`, C-style `for`, `return`, `break`,
  `continue`, `match` statements over local enum variables with exhaustive
  variant patterns and payload bindings (the host-only match extensions —
  match expressions, wildcard/bool/integer patterns, and guards — remain
  outside the bootstrap subset), `unchecked "annotation" { ... }`
  blocks (non-empty printable annotation validated), expression statements,
  assignments to locals, struct fields, and local array elements, compound
  assignment (`+=`, `-=`, `*=`, `/=`, `%=`) to integer locals/fields/array
  elements with index/dereference target evaluation before the RHS, blocks, and
  `drop Type { ... }` destructors for non-generic
  declared structs (scope-exit, assignment-overwrite, self-assignment,
  reassignment-after-move, temporary/discarded value, dereference pointee
  replacement, parameter, and return move/release parity; nested
  drop-in-aggregate rejection; `self` exemption).
* Expressions: integer/bool/string literals, variables, field access, array
  literals/indexing (arrays only; `str` indexing and ordering are host-only,
  see below), string builtins, struct literals, enum constructors `Enum::Variant` /
  `Enum::Variant(args...)`, unary `-`/`!`/`*` (reference dereference of Copy
  pointees for parameters, locals, and returned references), binary arithmetic, comparison,
  equality (`str` included), short-circuit `&&`/`||`, explicit casts, calls,
  `spawn callee(args...)` for defined `void` functions with Send arguments,
  and `&`/`&mut` borrow expressions.
* Function contracts `requires <expr>;` / `ensures <expr>;` with `result` and
  `old(param)` in `ensures`, and loop clauses `invariant <expr>;` /
  `decreases <expr>;` on `while` statements. Contracts are enforced at runtime
  with the normative trap codes (`R0006` precondition, `R0007` postcondition,
  `R0008` loop invariant, `R0009` decreases) and the normative pure-expression
  restrictions (no calls other than `old(param)`, casts, borrows, indexing,
  field access, struct/enum constructors, or strings; contract variables are
  bool or integer scalars). Static `lang verify` proof obligations, waivers,
  and `--solver` remain host-side.
* Value-only `extern "C"` declarations (`extern "C" <type> name(params);`) for
  C-compatible `bool`/integer scalars and flat structs whose fields are those
  scalars (void return allowed; no `str`, handles, references, enums, or void
  parameters). Native builds emit direct C calls; the self-hosted compiler
  does not link or execute programs itself, so the caller links any required C
  objects/libraries when compiling emitted C. Extern declarations cannot carry
  contracts or bodies.
* Imports preceding all declarations in a module, resolved relative to the
  entry directory and then the stdlib root (same order as §14.1) with
  deduplicated loading. Forward calls are allowed; structs and enums must be
  declared before use.
* Builtins: all `print_*`/`eprint_*`, `str_len`/`str_byte`/`str_slice`/
  `str_concat`/`str_eq`, `assert`, `buf_*`, `slot_load`/`slot_store`,
  `chan_*`, `mutex_*`, `atomic_*`, `join`, `detach`, and the M5 file/argument
  builtins (`fs_read_file`, `fs_write_file`, `fs_exists`, `arg_count`,
  `arg_at`).
* Not in the subset (rejected with a non-zero exit and diagnostic text):
  generics and type parameters (including the prelude `Option`/`Result` and
  generic stdlib collections), static contract verification, reference
  fields/payloads and storing references in aggregates (`E0327` in the
  bootstrap subset; the host compiler accepts them under §07.2 lifetime and
  borrow rules; reference locals and non-escaping returns are accepted subject
  to §07.2), floating point,
  string indexing (`s[i]`) and string ordering comparisons (`< <= > >=` on
  `str`; the host accepts them per §03.17/§04.18, while bootstrap rejects
  them with `E0344`/`E0314`), string interpolation `$"..."` and its format
  specifiers (host-only per §01.12/§02.16/§04.22; bootstrap rejects the `$"`
  syntax), slices, slice/pointer types, range slicing, dynamic-array literals,
  and unchecked raw pointer operations (`&[T]`/`&mut [T]`, `*T`/`*mut T`, `..`,
  pointer casts/deref/arithmetic are host-only per §03.22/§04.23/§07.12),
  match expressions/wildcard/
  bool/integer patterns/guards (host-only per §03.9; bootstrap accepts only
  statement match over a local enum variable with variant patterns), mutable
  globals and module/block `const` declarations (module-scope and block-scope;
  the host accepts constants per §06.13 and bootstrap rejects them),
  `?` error propagation (bootstrap parses postfix `?` and rejects it with
  `E0348` at the `?` when the operand type checks—or `E0333` in contracts—
  because generic `Result[T, E]` is outside the subset), `@repr(c)` attributes
  (bootstrap parses attributes only to reproduce host `E0351` validation and
  rejects valid attributes with a subset-only `E0351`), bitwise/shift
  operators, closures/lambdas, `export` definitions, `loop`/`do ... while`
  statements, loop labels and labeled `break`/`continue`, `defer` statements,
  `for` loop contracts (`invariant`/`decreases` on `for`), static-dispatch
  traits/implementations/bounds/method calls (`trait`/`impl` keywords, `Self`
  methods, generic bounds, coherence, E0362–E0367; host-only and rejected by
  the subset), static `fn(T...) -> R` parameter types and their prelude
  Option/Result combinators, typed `throw`/`try`/`catch` exceptions with the
  prelude `Error` enum and `R0015` (host-only), non-extern prototypes and
  explicit `global NAME: Type = expr;` declarations (host-only; bootstrap
  rejects them), the concurrency extension (`chan[T]`/`mutex[T]`/`atomic[T]`
  payload handles, payload mutex/atomic/try builtins, `*_ord`
  ordering/fence builtins, `select`, `scope`, `async`, `await`, `task_*`,
  `thread_yield`, and unchecked-gated `atomic_wait`/`atomic_wake_*`; host-only
  per §10.6–§10.11, bootstrap rejects the new syntax/keywords and unknown
  generic/builtin forms), `goto` and general statement labels (host-only;
  bootstrap reserves `goto` and rejects `goto`/general labels subset-only), and
  host-side tooling (`lang verify`, `fmt`,
  `lint`, `doc`, `test`, `lsp`, package commands). Package diagnostics
  `E0345`/`E0346` are host package-command codes with no manifest/package
  resolution in `langc`, so they are not applicable to the bootstrap CLI. The
  host compiler remains authoritative for the full language and diagnostics.

## §19.2 Stage graph and pinning

Build lanes are isolated under `build/<config>/`:

```text
src/                         host C compiler source (stage0)
bootstrap/                   self-hosting subset compiler source
bootstrap/stage0/VERSION     pinned host compiler version
bootstrap/stage0/SOURCES.sha256  deterministic hash of src/ and VERSION
build/<config>/stage0/lang   host compiler copied after pin verification
build/<config>/stage1/langc  built by stage0 from bootstrap/main.agr
build/<config>/stage2/       stage1 emits bootstrap.c; cc builds langc
build/<config>/fixpoint/     stage2 emits bootstrap.c; cmp with stage2;
                             cc builds langc_stage3; cmp with stage2 binary
```

`make stage0` builds the host compiler from `src/` and verifies the pin with
`scripts/stage0-hash.sh`; no network fetch or prebuilt binary download occurs.
A deliberate stage0 change updates the pin (`make stage0-update-pin`), rebuilds
stage1/stage2, and is recorded in `docs/internals/bootstrap.md`. `make stage1`,
`make stage2`, `make fixpoint`, `make bootstrap`, and `make selfhost-test` drive
the lane; the self-hosted compiler CLI is
`langc <entry.agr> [stdlib-root]` and prints C11 to stdout.

## §19.3 Fixpoint and reproducibility

`make fixpoint` requires:

1. Stage1 re-emitted C for `bootstrap/` equals stage2's emitted C byte-for-byte
   (deterministic emission; no timestamps, absolute paths, random ids, or hash
   iteration).
2. Stage2 emitted C equals stage3 emitted C byte-for-byte.
3. Stage2 and stage3 executables compiled with identical flags
   (`-O2 -DNDEBUG -fno-ident`, same source basename, same compiler/runtime)
   are byte-identical. A diff is a compiler/determinism bug, not a golden
   update.

Generated C must compile warning-free under `-Wall -Wextra -Werror`. Repeated
runs are checked by `tests/bootstrap/run_selfhost_tests.sh` for every subset
parity case, including enum/match, contracts, spawn, and extern interop.

## §19.4 Dual stdlib and parity

The supported stdlib subset (`stdlib/io`, `stdlib/testing`, `stdlib/os`) is
compiled by both the host toolchain and stage1/stage2 through
`tests/bootstrap/cases/stdlib_subset.agr`; the host also checks `lang fmt
--check`, `lang lint`, and `lang doc --check` on those modules. Parity tests
compile/run the same subset cases under stage1 and stage2 and compare emitted C
and program output against the host compiler, including runtime trap-code
parity for `requires`/`ensures`/`invariant`/`decreases`, scalar literal range
parity (`u64` max, `i64`/`i32` min), and native extern interop through a C
helper object.

Self-hosted subset compiler diagnostics use the host first-line form and
1-based byte-column span rendering, followed by the source line and caret:

```text
<path>:<line>:<col>: error[E####]: <message>
  <source line>
  <caret prefix>^
```

`<message>` begins with the registered base message for the code from
§09.2/`spec/diagnostics.md`, optionally followed by `: <detail>`; rejection
exits non-zero (1), emits no C on stdout, and emits one deterministic
diagnostic block (stage1 and stage2 stderr are byte-identical). Diagnostics
without a source offset (for example an unreadable module file) use
`<path>: error[E####]: <message>`; CLI usage errors keep
`langc: error: usage: ...` and exit 2. The covered stable codes are lexical
`E0101`–`E0107`; syntax `E0201`–`E0205` (including struct-field/enum-payload/
enum-variant limits); semantic `E0301`–`E0333`; module/generic/array/drop/
unchecked/attribute/migration/error-propagation `E0340`–`E0344`, `E0347`–
`E0351`; and borrow/move/lifetime `E0401`–`E0408`. `E0342` covers generic
argument syntax on non-generic types/functions, `Thread`/`buf` type arguments,
and `slot_load`/`slot_store` type-argument count; `E0340` covers direct and
transitive import cycles and the import depth limit; `E0347` covers reserved
keyword identifiers; `E0348` covers type-checked `?` operands (valid
`Result` propagation remains outside the subset); `E0351` covers host
attribute validation and subset-only rejection of valid attributes. Error-value
codes `E0369`/`E0370` and trap `R0015` are host-only with the error-value
surface absent from the subset.
The concurrency-extension host diagnostics `E0372` (invalid select) and
`E0373` (invalid atomic memory ordering) are outside the bootstrap subset
parity coverage; bootstrap rejects `select`/`scope`/`async` and generic
handle syntax as unsupported host-only syntax. `tests/bootstrap/cases/bad_*.agr` carry
`// bootstrap-expect-error: E####`, `// bootstrap-expect-span: L:C`, and
`// bootstrap-expect-message: <base message>` directives; `make selfhost-test`
asserts that host and both self-hosted stages report the same code, span, and
registered base message (89 negative cases covering `E0101`–`E0106`,
`E0201`–`E0205`, `E0301`–`E0333`, `E0340`–`E0344`, `E0347`–`E0351`, and
`E0401`–`E0408`). Subset-only rejections are marked
`// bootstrap-host-accepts` and use the nearest registered code (for example a
generic declaration reports `E0204` at the unsupported `[` while the host
accepts generics, and a valid `@repr(c)` struct is rejected with `E0351` at
the attribute).

Host-only diagnostic features that remain outside the self-hosted subset
compiler: `E0000` internal-error rendering, `--json` diagnostic output,
TTY colors/`--no-color`, help/notes/suggested fixes and structured fix ranges,
lint warnings (`W####`), multi-span/secondary labels, and exact detail wording
after the registered base message for some diagnostics. Host-only language
checks that remain absent: full generic declarations/instantiation and prelude
types (`Option`/`Result`, including valid `?` propagation and the enclosing-
return `E0348` paths), module/block constants (`const`, subset-only `E0204`;
host `E0352`), match extensions (`E0356` and non-variant match patterns),
float literals/operators (`E0353` and float operand/cast checks), string
indexing/ordering (`E0344`/`E0314` subset-only), `loop`/`do` statements and
labels (subset-only `E0201`), and error values (`fn` type parameters, typed
`throw`/`try`/`catch`/`Error`, prelude combinators, `E0369`, `E0370`, and
`R0015`). Package codes `E0345`/`E0346` are not applicable
to `langc` (no package manifest or resolver). Some spans remain approximated
at the enclosing token where the bootstrap AST does not retain finer
provenance (for example a duplicate match-arm binding is reported at the arm
variant token). `stdlib/math` and `stdlib/core`/`text::string`/`collections`
remain outside the dual subset because they use contracts together with generic
`Option`/prelude types. M5 does not claim full-language self-hosting; full
conformance/verify/LSP/package tooling remains host-side until retirement
criteria are met.

## §19.5 Host compiler retirement criteria

`src/` and the host compiler stay in the tree through M5. Retirement requires
all of: (1) every accepted spec feature implemented and tested in the
self-hosted compiler; (2) full conformance, differential, stdlib, verification,
fmt/lint/doc parity passing with stage1/stage2; (3) reproducible offline
bootstrap from the pinned stage0 with no host-compiler code in the build; (4)
two consecutive releases built solely by the self-hosted compiler; and (5) a
documented rollback plan (previous stage0 binary/tag and build instructions).

Phase 4 status against these criteria (2026-12-19 production track):

| Criterion | Status | Evidence |
|---|---|---|
| 1. All accepted spec features | Not met | Generics/type parameters (including prelude `Option`/`Result` and valid `?` propagation), reference fields/payloads or aggregate reference storage (accepted by the host under §07.2), module/block constants, floats, match extensions, string interpolation/format specifiers, inhabited recursive aggregates, error values (`fn` static parameters, typed `throw`/`try`/`catch`/`Error`, prelude combinators, `E0369`/`E0370`/`R0015`), and new loop forms (`loop`/`do`, labeled jumps, `defer`, `for` contracts) as well as `goto`/general statement labels are absent in `bootstrap/`. Reference locals, non-escaping reference returns, borrow/lifetime conflict checks, move-state checks (`E0401`–`E0408`), missing-return/function-name/cycle/generic-syntax/removed-syntax/error-propagation/attribute diagnostics (`E0312`, `E0316`, `E0340`, `E0342`, `E0347`, `E0348` non-Result path, `E0351`), and host-accepts subset rejections for new features are implemented with host code/span/base-message parity; diagnostic parity for the implemented subset is enforced by 92 negative cases. Host-only diagnostic features (JSON/colors/fixes/warnings, exact detail wording) remain absent. Contracts, enums/`match`, `extern "C"`, `spawn`/`Thread`, compound assignment, drop/unchecked, reference locals/returns/borrows, and scalar literal range parity are implemented and parity-tested. |
| 2. Full conformance/tooling parity | Not met | `make selfhost-test` covers subset parity incl. contracts, enums/match, spawn, extern interop, drop/unchecked, compound assignment, reference locals/returns, borrow and move conflicts, literal ranges, trap codes, negative rejection with host diagnostic code/span/base-message parity, determinism, and dual stdlib (`io`/`testing`/`os`); full conformance corpus, `lang verify`, `fmt`/`lint`/`doc`/`test`/`lsp`, package commands, and full stdlib (`core`/`math`/`text`/`collections`) remain host-only. |
| 3. Reproducible bootstrap from pinned stage0 | Partial | Source pin verification, stage1/stage2/stage3 byte-identical C and binaries, and offline bootstrap from a release tarball are enforced; the build still compiles `src/` to produce the pinned stage0 host compiler. |
| 4. Two releases built only by self-hosted compiler | Not met | Releases are still built by the host compiler; no self-built release has shipped. |
| 5. Rollback plan | Met | Documented in `docs/internals/bootstrap.md`: retain previous pinned stage0 source/tag and last host-built release; rebuild stage1/2 or publish a fixed version; tags are never moved. |

Until all criteria are met, `bootstrap/` is a real subset compiler and `src/`
remains the definition-of-done authority and part of the trusted computing
base.

## §19.6 Deferred items

Full-language self-hosting (generics/prelude/collections and valid `?`
propagation, bootstrap-subset reference fields/payloads and aggregate
reference storage that the host accepts under §07.2, module/block constants,
floats, match extensions, error values (`fn` static parameters, typed
`throw`/`try`/`catch`, and prelude combinators), valid `@repr(c)` attribute
acceptance, host-only diagnostic features such as JSON/fixes/warnings and exact
detail wording, full tooling parity, tools/LSP/verify on stage1/stage2),
removing the C host compiler, LLVM/direct machine code backends, LTO/PGO, and
compiling the full stdlib/toolchain with the self-hosted compiler remain
deferred (see `spec/00-overview.md` §00.6 and `spec/features.toml`).
