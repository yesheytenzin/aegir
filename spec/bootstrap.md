# Aegir M5 — Bootstrap and Self-Hosting Subset

This section defines the M5 self-hosting lane, the guaranteed bootstrap
subset, stage/fixpoint rules, dual stdlib coverage, and host-compiler
retirement criteria. Section number `§19`.

## §19.1 Bootstrap subset

`bootstrap/` is an Aegir program (`bootstrap/main.agr` plus `common`, `lexer`,
`parser`, `sema`, `codegen` modules) compiled first by the stage0 host
compiler (`src/`, built with the host C compiler) using the direct
machine-code backend (`--backend=native`, no C compiler invoked), then by
itself (`stage1`, `stage2`, `stage3`). Both the bootstrap source and the
programs it accepts use only the **bootstrap subset**:

* Builtin value types `bool`, `i32`, `i64`, `u32`, `u64`, `str`; handle types
  `chan`, `mutex`, `atomic`, `buf`, and predeclared `Thread`; `void` returns;
  user structs with at most 16 fields declared before use (no inhabited
  recursive aggregates); user enums with 1..64 variants and 0..16 payload
  entries per variant (plain enums accept Copy scalar/`str` payloads; generic
  enum instantiations also accept non-recursive struct/enum/array payload types);
  fixed arrays of Copy scalars; references `&T`/`&mut T` as parameter, local,
  and return types with local borrows, lexically scoped reference locals
  (initialized from borrow expressions or shared reference copies, borrow
  ending at the enclosing scope), shared/mutable borrow exclusivity and
  move-state checks (`E0401`–`E0403`), mutable-reference copy rejection,
  reborrowing for parameters and locals, dereference reads and `&mut` writes/
  compound assignment, struct-field read/mutation through references, and
  non-escaping reference returns derived from reference parameters or shared
  copies of external origin (`E0404`–`E0408`; reference fields/payloads and
  storing references in aggregates remain outside the subset). Reference-returning
  calls keep argument borrows active through the enclosing statement so
  returned references can be dereferenced, field-accessed, or reborrowed
  before the statement ends.
* **Generics and monomorphization.** `struct Name[P...]`, `enum Name[P...]`,
  and `Type name[P...](params)` declare up to 8 explicit type parameters
  (`E0205` on the 9th; duplicate parameters `E0302`), with optional
  `P: Trait + ...` bounds (up to 16 bounds per parameter, `E0205`; unknown or
  duplicate bound traits `E0362`). Generic instantiations are cached
  deterministically per declaration and concrete argument tuple, share the
  instantiation depth limit of 32 (`E0343`), and are only created through
  explicit type arguments in type positions (`Option[i32]`), calls
  (`id[i32](x)`), variant constructors (`Option[i32]::Some(x)`), struct
  literals (`Box[i32] { ... }`), or nested type arguments. Wrong/missing type
  argument counts or arguments to non-generic types/functions are `E0342` at
  the type/callee name; instantiated templates substitute type parameters in
  field/payload types, parameter/return types, contracts, and cloned function
  bodies (including body-local type annotations and type arguments). Type
  arguments may be scalar/`str`, arrays, references where allowed, or other
  instantiated user types; array element types are validated after
  substitution (`E0343`), enum payloads are type-checked per instantiation
  (`E0328`), and generic aggregate cycles have the same inhabited-base
  rejection (`E0328`) and recursive aggregates remain outside this subset.
  Generic instantiation must be deterministic and independent of traversal
  order (`spec/bootstrap.md` §19.3).
* **Static traits, implementations, bounds, and methods.** `trait Name
  [: Super1 + Super2] { Ret m(Self x, ...); ... }` declares signature-only
  methods (bodies/contract clauses `E0362`; first parameter must be bare
  `Self`; duplicate method/parameter names `E0302`/`E0313`; unknown/duplicate
  supertraits `E0362`; supertrait cycles `E0367`). `impl[P: B...] Trait for
  Type { ... }` supplies method bodies with full signature matching after
  `Self`/type-parameter substitution, required/extra/duplicate method checks
  (`E0365`/`E0302`), unused implementation type parameters (`E0365`), and
  target-bound validation through outer parameter bounds/supertraits
  (`E0363`). Coherence compares implementation targets by first-order
  unification treating implementation parameters as variables and rejects any
  overlap (`E0364`). Trait names share the type namespace; traits cannot be
  value types, generic trait arguments/implementations, associated
  types/projections, or higher-kinded applications (`E0366` on the bootstrap
  parser; the host accepts generic trait declarations/arguments including
  prelude `From[E]`, associated types/projections, and practical higher-kinded
  constructor parameters); blanket implementations over a bare
  type parameter are `E0366`. Concrete instantiations check every parameter
  bound recursively through supertraits (`E0363`), and recursion/depth limits
  report `E0367`. Method calls `receiver.method[type_args](args...)` dispatch
  statically to the unique applicable implementation after receiver/argument
  type checking, receiver move/consumption checks, method type-argument count
  and bound checks, and direct monomorphized method instantiation (no hidden
  vtables, trait objects, or runtime metadata); missing/ambiguous dispatch is
  `E0365`/`E0364`. Generic method bodies are cloned/typechecked per concrete
  `(Self, impl args, method args)` cache key like generic functions.
* **Prelude, Option/Result, error propagation, and collections.** The
  `stdlib/prelude.agr` module is auto-loaded before the entry module when the
  stdlib root contains it (deduplicated with an explicit `import prelude;`),
  providing `enum Option[T] { None, Some(T) }`, `enum Result[T, E] { Ok(T),
  Err(E) }`, and the host prelude helpers `option_is_some`, `option_is_none`,
  `option_unwrap_or`, `result_is_ok`, `result_is_err`, and
  `result_unwrap_or`. Postfix `?` on an instantiated `Result[T, E]` operand
  requires the enclosing function to return the same `Result[T, E]` (otherwise
  `E0348` at `?`), consumes the operand, returns `Err(e)` early after contract
  /drop cleanup, and evaluates to the `Ok` payload; non-Result operands remain
  `E0348`. `slot_get_opt[T](buf, index, length)` (returns `Option[T]`) and
  `slot_try_push[T](buf, index, cap, value)` (returns `i64`) are supported
  builtins alongside `slot_load[T]`/`slot_store[T]` for Copy scalar and `str`
  element types. As in the host they are `E0368` outside `unchecked`, and so
  are `buf_reserve` and `buf_free`. `stdlib/core`, `stdlib/math`, and
  `stdlib/text/string` compile and run with host parity, as do generic
  `Vec`/`Map`/`Set` templates over raw slots
  (`tests/bootstrap/cases/subset/{vec,map,set}.agr`).
* Top-level functions (generic and non-generic, no global variables or
  explicit `global` declarations, module or block constants, non-extern
  prototypes, nested functions, overloading, or inherent methods), local
  declarations with initializers, `if`/`else`, `while`, C-style `for`,
  `return`, `break`, `continue`, `match` statements over local enum variables
  with exhaustive variant patterns and payload bindings (the host-only match
  extensions — match expressions, wildcard/bool/integer patterns, field/other
  scrutinees, and guards — remain outside the bootstrap subset),
  `unchecked "annotation" { ... }` blocks (non-empty printable annotation
  validated), expression statements, assignments to locals, struct fields, and
  local array elements, compound assignment (`+=`, `-=`, `*=`, `/=`, `%=`) to
  integer locals/fields/array elements with index/dereference target evaluation
  before the RHS, blocks, and `drop Type { ... }` destructors for non-generic
  declared structs (scope-exit, assignment-overwrite, self-assignment,
  reassignment-after-move, temporary/discarded value, dereference pointee
  replacement, parameter, and return move/release parity; nested
  drop-in-aggregate rejection including generic instantiations; `self`
  exemption).
* Expressions: integer/bool/string literals, variables, field access, array
  literals/indexing (arrays only; `str` indexing and ordering are host-only,
  see below), string builtins, struct literals, enum constructors `Enum::Variant` /
  `Enum::Variant(args...)`, unary `-`/`!`/`*` (reference dereference of Copy
  pointees for parameters, locals, and returned references), binary arithmetic, comparison,
  equality (`str` included), short-circuit `&&`/`||`, explicit casts, calls,
  generic calls/type arguments, static method calls, `spawn callee(args...)`
  for defined `void` functions with Send arguments, and `&`/`&mut` borrow
  expressions.
* Function contracts `requires <expr>;` / `ensures <expr>;` with `result` and
  `old(param)` in `ensures`, and loop clauses `invariant <expr>;` /
  `decreases <expr>;` on `while` statements. Contracts are enforced at runtime
  with the normative trap codes (`R0006` precondition, `R0007` postcondition,
  `R0008` loop invariant, `R0009` decreases) and the normative pure-expression
  restrictions (no calls other than `old(param)`, casts, borrows, indexing,
  field access, struct/enum constructors, or strings; contract variables are
  bool or integer scalars). Static `aegir verify` proof obligations, waivers,
  and `--solver` remain host-side.
* Value-only `extern "C"` declarations (`extern "C" <type> name(params);`) for
  C-compatible `bool`/integer scalars and flat structs whose fields are those
  scalars (void return allowed; no `str`, handles, references, enums, or void
  parameters). Native builds emit direct C calls; the self-hosted compiler
  does not link or execute programs itself, so the caller links any required C
  objects/libraries when compiling emitted C. Extern declarations cannot carry
  contracts or bodies and cannot be generic.
* Imports preceding all declarations in a module, resolved relative to the
  entry directory and then the stdlib root (same order as §14.1) with
  deduplicated loading. Forward function calls are allowed; structs, enums,
  generic templates, and traits must be declared before use (no forward type
  declarations in this subset). The prelude module is auto-loaded when present.
* Builtins: all `print_*`/`eprint_*`, `str_len`/`str_byte`/`str_slice`/
  `str_concat`/`str_eq`, `assert`, `buf_*`, `slot_load`/`slot_store`/
  `slot_get_opt`/`slot_try_push`, `chan_*`, `mutex_*`, `atomic_*`, `join`,
  `detach`, and the M5 file/argument builtins (`fs_read_file`, `fs_write_file`,
  `fs_exists`, `arg_count`, `arg_at`).
* Not in the subset (rejected with a non-zero exit and diagnostic text):
  inhabited recursive aggregates (`E0328` at the recursive use/field),
  reference fields/payloads and storing references in aggregates (`E0327`;
  the host compiler accepts them under §07.2 lifetime and borrow rules;
  reference locals and non-escaping returns are accepted subject to §07.2),
  module/block-scope `const` declarations (module-scope and block-scope; the
  host accepts constants per §06.13 and bootstrap rejects them), non-extern
  function prototypes and explicit `global NAME: Type = expr;` declarations
  (host-only; bootstrap rejects them), runtime-initialized/non-scalar mutable
  globals (including runtime initialization, scalar/float/str/handle/aggregate/
  array/reference storage, drop cleanup, restricted single-thread borrows and
  reference aliases), generic/contract-bearing prototypes, static contract
  verification, floating point, string indexing (`s[i]`) and string ordering
  comparisons (`< <= > >=` on `str`; the host accepts them per §03.17/§04.18,
  while bootstrap rejects them with `E0344`/`E0314`), string interpolation
  `$"..."` and its format specifiers (host-only per §01.12/§02.16/§04.22;
  bootstrap rejects the `$"` syntax), slices, slice/pointer types, range
  slicing, dynamic-array literals, and unchecked raw pointer operations
  (`&[T]`/`&mut [T]`, `*T`/`*mut T`, `..`, pointer casts/deref/arithmetic are
  host-only per §03.22/§04.23/§07.12), match expressions/wildcard/bool/integer
  patterns/guards and non-local match scrutinees (host-only per §03.9;
  bootstrap accepts only statement match over a local enum variable with
  variant patterns), generic trait arguments/implementations (host accepts
  generic trait declarations/arguments/impls including `From[E]`; bootstrap
  parses generic trait declarations for prelude compatibility but rejects
  trait arguments/impls as a subset gap `E0366`), associated types/projections,
  higher-kinded applications, trait objects, and inherent (traitless) methods
  (`E0366`/`E0342` subset rejections; the host compiler accepts generic
  traits/trait arguments, associated types/projections, practical
  higher-kinded constructor parameters, and inherent methods with E0419–E0424
  diagnostics), valid
  `@repr(c)` attribute acceptance (bootstrap reproduces host attribute
  validation and rejects valid attributes subset-only with `E0351`),
  bitwise/shift operators, first-class function values and closures/lambdas
  (host-only; bootstrap parses `fn` type signatures and prelude `From`
  declarations but rejects function-value/lambda uses as subset gaps),
  `export` definitions,
  `loop`/`do ... while` statements, loop labels and labeled `break`/`continue`,
  `defer` statements, `for` loop contracts (`invariant`/`decreases` on `for`),
  static `fn(T...) -> R` parameter types and calling their prelude Option/Result
  combinators (bootstrap parses `fn` type signatures and skips uninstantiated
  generic templates so the prelude loads, but rejects instantiating or calling
  them), typed `throw`/`try`/`catch` exceptions with the prelude `Error`
  enum and `R0015` (host-only), the concurrency extension (`chan[T]`/`mutex[T]`/
  `atomic[T]` payload handles, payload mutex/atomic/try builtins, `*_ord`
  ordering/fence builtins, `select`, `scope`, `async`, `await`, `task_*`,
  `thread_yield`, and unchecked-gated `atomic_wait`/`atomic_wake_*`; host-only
  per §10.6–§10.11, bootstrap rejects the new syntax/keywords and unknown
  generic/builtin forms, with `E0372`/`E0373` host-only), `goto` and general
  statement labels (host-only; bootstrap reserves `goto` and rejects
  `goto`/general labels subset-only), and host-side tooling (`aegir verify`,
  `fmt`, `lint`, `doc`, `test`, `lsp`, package commands). Module privacy
  (`pub`) is lexed/parsed and skipped by the bootstrap subset without host
  `E0371` enforcement. Not accepted either, so that
  `stdlib/collections/{vec,key,map,set,arena}` are host-only: `pub` struct
  fields (`E0202`), slots of other types and slot references, typed
  `buf_reserve[T]`/`buf_free[T]`, borrows of a field path (`&x.f`), generic
  destructors, the `Copy` bound, `&Self` receivers, and Send/Share marker
  implementations. Package diagnostics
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
build/<config>/stage0/aegir   host compiler copied after pin verification
build/<config>/stage1/langc  built by stage0 from bootstrap/main.agr via --backend=native
                             (direct ELF emission + ld; no C compiler)
build/<config>/stage2/       stage1 emits bootstrap.c; host cc builds langc
build/<config>/fixpoint/     stage2 emits bootstrap.c; cmp with stage2;
                             host cc builds langc_stage3; cmp with stage2 binary
```

`make stage0` builds the host compiler from `src/` (the pinned stage0 source
build still requires a host C compiler) and verifies the pin with
`scripts/stage0-hash.sh`; no network fetch or prebuilt binary download occurs.
Stage1 is compiled by stage0 with `--backend=native`, so the host C compiler
is not invoked for the stage0→stage1 direct build/link path; `CC=/bin/false`
and a C-compiler-free `PATH` work for that step. Stage2/fixpoint still compile
the bootstrap compiler's emitted C (`bootstrap.c`) with the host C compiler
(`scripts/bootstrap-build.sh` `compile_c`), and the C emitter remains the
default `aegir build` backend; those are the remaining host-C-compiler
requirements documented in §19.5–§19.6.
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
parity case, including generic instantiation, trait dispatch, prelude/Result
propagation, collections, enum/match, contracts, spawn, and extern interop.
The stage1 executable itself is built through the direct native backend and
must still emit stage1/stage2 byte-identical C and pass the same subset tests;
`tests/tools/run_native_backend_tests.sh` additionally checks that the direct
backend build/link path invokes no C compiler.

## §19.4 Dual stdlib and parity

The supported stdlib subset (`stdlib/prelude`, `stdlib/io`, `stdlib/testing`,
`stdlib/os`, `stdlib/core`, `stdlib/math`, and `stdlib/text/string`) is
compiled by both the host toolchain and
stage1/stage2 through `tests/bootstrap/cases/stdlib_subset.agr` and
`tests/bootstrap/cases/stdlib_generics.agr`; the host also checks `aegir fmt
--check`, `aegir lint`, and `aegir doc --check` on those modules. Parity tests
compile/run the same subset cases under stage1 and stage2 and compare emitted C
and program output against the host compiler, including runtime trap-code
parity for `requires`/`ensures`/`invariant`/`decreases`, scalar literal range
parity (`u64` max, `i64`/`i32` min), Result `?` propagation with drop cleanup,
and native extern interop through a C helper object.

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
enum-variant/generic-parameter limits); semantic `E0301`–`E0333`; module/generic/
array/drop/unchecked/attribute/migration/error-propagation `E0340`–`E0344`,
`E0347`–`E0351`; trait/generic constraint `E0362`–`E0367`; and borrow/move/
lifetime `E0401`–`E0408`. `E0342` covers generic argument syntax on
non-generic types/functions, wrong/missing type-argument counts, `Thread`/`buf`
type arguments, and `slot_load`/`slot_store`/`slot_get_opt`/`slot_try_push`
type-argument count; `E0340` covers direct and transitive import cycles and the
import depth limit; `E0347` covers reserved-keyword identifiers; `E0348` covers
non-`Result` operands and mismatched/void enclosing-return `?` propagation;
`E0351` covers host attribute validation and subset-only rejection of valid
attributes; `E0362`–`E0367` cover trait declarations/supertraits/method
signatures, bounds, coherence, method conformance/dispatch, unsupported
constraint forms, and recursive constraints with host code/span/base-message
parity. Error-value codes `E0369`/`E0370`/`E0409`–`E0411` and trap `R0015`
are host-only with the error-value surface (first-class functions, closures,
From conversion, Option/custom `?`, cross-thread propagation/backtraces)
absent from the subset; bootstrap parses generic trait declarations such as
prelude `From[E]` for stdlib compatibility. The concurrency-extension host
diagnostics `E0372` (invalid select) and `E0373` (invalid atomic memory
ordering) are outside the bootstrap subset parity coverage; bootstrap rejects
`select`/`scope`/`async` and generic handle syntax as unsupported host-only
syntax. `tests/bootstrap/cases/bad_*.agr` (111 negative cases) carry
`// bootstrap-expect-error: E####`, `// bootstrap-expect-span: L:C`, and
`// bootstrap-expect-message: <base message>` directives; `make selfhost-test`
asserts that host and both self-hosted stages report the same code, span, and
registered base message (covering `E0101`–`E0106`, `E0201`–`E0205`,
`E0301`–`E0333`, `E0340`–`E0344`, `E0347`–`E0351`, `E0362`–`E0367`, and
`E0401`–`E0408`). Subset-only rejections are marked
`// bootstrap-host-accepts` and use the nearest registered code (for example a
valid `@repr(c)` struct is rejected with `E0351` at the attribute; inhabited
recursive aggregates are rejected `E0328`).

Host-only diagnostic features that remain outside the self-hosted subset
compiler: `E0000` internal-error rendering, `--json` diagnostic output,
TTY colors/`--no-color`, help/notes/suggested fixes and structured fix ranges,
lint warnings (`W####`), multi-span/secondary labels, and exact detail wording
after the registered base message for some diagnostics. Host-only language
checks that remain absent: inhabited recursive aggregates and boxed layout,
reference fields/payloads and aggregate reference storage, module/block-scope
constants (`const`, subset-only `E0204`; host `E0352`), non-extern prototypes
and explicit `global` declarations/runtime-initialized non-scalar globals,
floats (literal/operators/casts; host `E0353` and float operand/cast checks),
match extensions (`E0356`, match expressions, wildcard/bool/integer patterns,
guards, and non-local match scrutinees), string indexing/ordering
(`E0344`/`E0314` subset-only), `$"..."` string interpolation/format specifiers
(host-only), `loop`/`do ... while` statements and labels (subset-only
`E0201`), `defer` and `for` loop contracts (host-only; bootstrap rejects),
error values (first-class function values/closures/lambdas, `fn` type
parameters, typed `throw`/`try`/`catch`/`Error`, prelude `From`/combinators,
Option/custom `?`, cross-thread propagation/backtraces, `E0369`, `E0370`,
`E0409`–`E0411`, and `R0015`), the concurrency extension
(generic handle payloads, orderings/fences, `select`, scoped threads,
`async`/`await` tasks, unchecked-gated wait/wake; `E0372`/`E0373` host-only),
valid `@repr(c)` attribute acceptance (host accepts, subset-only `E0351`),
bitwise/shift operators, closures, `export` definitions, `goto`/general
statement labels (subset-only `E0201`), module privacy/`E0371` enforcement
(`pub` parsed/skipped without host visibility checks), and host-side tooling/
package commands. Package codes `E0345`/`E0346` are not
applicable to `langc` (no package manifest or resolver). Some spans remain
approximated at the enclosing token where the bootstrap AST does not retain
finer provenance (for example a duplicate match-arm binding is reported at the
arm variant token, and diagnostics from generic template bodies use the
template source span against the entry source map). M5 does not claim
full-language self-hosting; full conformance/verify/LSP/tooling parity remains
host-side until retirement criteria are met.

## §19.5 Host compiler retirement criteria

`src/` and the host compiler stay in the tree through M5. Retirement requires
all of: (1) every accepted spec feature implemented and tested in the
self-hosted compiler; (2) full conformance, differential, stdlib, verification,
fmt/lint/doc parity passing with stage1/stage2; (3) reproducible offline
bootstrap from the pinned stage0 with no host-compiler code in the build; (4)
two consecutive releases built solely by the self-hosted compiler; and (5) a
documented rollback plan (previous stage0 binary/tag and build instructions).

Phase 4 status against these criteria (2026-12-21 production track):

| Criterion | Status | Evidence |
|---|---|---|
| 1. All accepted spec features | Not met | Explicit generics/type parameters (structs, enums, functions, impls/methods) with cached monomorphization, trait bounds/supertraits, static trait method dispatch/coherence, prelude `Option[T]`/`Result[T,E]` and helpers, valid `?` propagation, and the generic `core`/`math`/`text::string`/`collections` stdlib subset are implemented with host code/span/base-message parity and positive/negative tests. Still absent in `bootstrap/`: inhabited recursive aggregates/boxed layout (rejected `E0328`), reference fields/payloads or aggregate reference storage (`E0327`), module/block constants, non-extern prototypes and explicit `global` declarations/runtime-initialized mutable globals, floats (`E0353`), match extensions/non-local scrutinees, string indexing/ordering and interpolation/format specifiers, `loop`/`do`, labeled jumps, `defer`, `for` loop contracts, error values (`fn` static parameters and first-class function values/closures/lambdas, typed `throw`/`try`/`catch`/`Error`, prelude `From`/combinators, Option/custom `?`, cross-thread propagation/backtraces, `E0369`/`E0370`/`E0409`–`E0411`/`R0015`), the concurrency extension (generic handle payloads, orderings/fences, `select`, scoped threads, `async`/`await`, `E0372`/`E0373`), valid `@repr(c)` acceptance, bitwise/shift operators, closures, module privacy/`E0371` enforcement (`pub` parsed/skipped), and `goto`/general labels. Host-only diagnostic features (JSON/colors/fixes/warnings, exact detail wording) remain absent. Reference locals, non-escaping reference returns, borrow/lifetime and move-state checks (`E0401`–`E0408`), missing-return/function-name/cycle/generic-syntax/error-propagation/attribute diagnostics (`E0312`, `E0316`, `E0340`, `E0342`, `E0347`, `E0348`, `E0351`, `E0362`–`E0367`), and host-accepts subset rejections for new features are implemented with host code/span/base-message parity; diagnostic parity for the implemented subset is enforced by 109 negative cases. Contracts, enums/`match`, `extern "C"`, `spawn`/`Thread`, compound assignment, drop/unchecked, reference locals/returns/borrows, and scalar literal range parity are implemented and parity-tested. |
| 2. Full conformance/tooling parity | Not met | `make selfhost-test` covers subset parity incl. generics/traits/prelude/collections, contracts, enums/match, spawn, extern interop, drop/unchecked, compound assignment, reference locals/returns, borrow and move conflicts, literal ranges, trap codes, Result propagation, negative rejection with host diagnostic code/span/base-message parity (109 negative cases), determinism, and dual stdlib (`prelude`/`io`/`testing`/`os`/`core`/`math`/`text::string`/`collections`); full conformance corpus, `aegir verify`, `fmt`/`lint`/`doc`/`test`/`lsp`, package commands, and full stdlib modules beyond the subset remain host-only. |
| 3. Reproducible bootstrap from pinned stage0 | Partial | Source pin verification, stage1/stage2/stage3 byte-identical C and binaries, and offline bootstrap from a release tarball are enforced; stage1 uses the direct `--backend=native` path (no C compiler for that build/link), but the build still compiles `src/` with a host C compiler to produce the pinned stage0 host compiler and compiles stage2/fixpoint emitted C with a host C compiler. |
| 4. Two releases built only by self-hosted compiler | Not met | Releases are still built by the host compiler; no self-built release has shipped. |
| 5. Rollback plan | Met | Documented in `docs/internals/bootstrap.md`: retain previous pinned stage0 source/tag and last host-built release; rebuild stage1/2 or publish a fixed version; tags are never moved. |

Until all criteria are met, `bootstrap/` is a real subset compiler and `src/`
remains the definition-of-done authority and part of the trusted computing
base.

## §19.6 Deferred items

Full-language self-hosting (remaining declarations/control-flow/type surface:
inhabited recursive aggregates/boxed layout, reference fields/payloads and
aggregate reference storage that the host accepts under §07.2, module/block
constants, prototypes/globals and runtime-initialized mutable globals, floats,
match extensions/non-local match scrutinees, string indexing/ordering,
`$"..."` interpolation/format specifiers, valid `@repr(c)` acceptance,
`loop`/`do`, labels/`goto`, `defer`/`for` contracts, error values (first-class
function values/closures/lambdas, `fn` static parameters, typed
`throw`/`try`/`catch`, prelude `From`/combinators, Option/custom `?`, and
cross-thread propagation/backtraces), the
concurrency extension (generic handle payloads, orderings/fences, `select`,
scoped threads, `async`/`await`, `E0372`/`E0373`), module privacy/`E0371`
enforcement, and host-only diagnostic feature parity such as JSON/fixes/
warnings and exact detail wording), full tooling parity (tools/LSP/verify/
fmt/lint/doc/package commands on stage1/stage2), full host C compiler
retirement (the default C backend, the stage0 source build from `src/`, and
stage2/fixpoint compilation of bootstrap-emitted C still require a host C
compiler; the direct `--backend=native` build/link path and stage0→stage1 lane
no longer do) and compiling the full
stdlib/toolchain with the self-hosted compiler remain deferred. Direct x86-64/
ARM64 Linux machine-code emission (`--backend=native`, including the deterministic
`--emit=obj`/`--emit=asm` preview and stage0→stage1 native bootstrap build) and
host-side direct verified-bytecode→LLVM IR lowering (`--backend=llvm`/
`--emit=llvm`, with opt-in clang/llc/LTO toolchain use), cross-package/module
package LTO, and C LTO/PGO driver flags are accepted, not used by default or
required for the bootstrap lane (see `spec/00-overview.md` §00.6 and
`spec/features.toml`).
