# Bootstrap and self-hosting (M5)

M5 ships a real self-hosting **subset** compiler written in Aegir under
[`bootstrap/`](../../bootstrap/main.agr). It is compiled first by the stage0
host compiler (`src/`, itself built with the host C compiler) using the direct
machine-code backend (`--backend=native`, no C compiler for the build/link),
then by itself (`stage1`, `stage2`, `stage3`), and proves fixpoint equality.
The normative subset and acceptance scope are in
[`spec/bootstrap.md`](../../spec/bootstrap.md) §19.

## Stage graph

```text
src/                       host C compiler (stage0 source, kept until retirement)
bootstrap/
  main.agr                 CLI + module loader (auto-loads stdlib/prelude.agr)
  common.agr               tables, strings, types, generic/trait metadata, diagnostics, builtins
  lexer.agr                lexer (pub/trait/impl/fn keywords; token kinds 86/87/88/89)
  parser.agr               recursive-descent parser (generics, bounds, traits, impls, methods)
  sema.agr                 name/type resolution, monomorphization, trait checks/dispatch, annotations
  codegen.agr              C11 backend (generic instances, method calls, Result early returns, librt)
  stage0/VERSION           pinned host version (0.6.0-m5)
  stage0/SOURCES.sha256    pinned hash of src/ + VERSION
bootstrap/stage0/README.md pin/upgrade policy

build/<config>/            isolated lanes (default BOOT_CONFIG=release)
  stage0/aegir              host compiler copied after pin verification
  stage1/langc             stage0 compiles bootstrap/ via --backend=native
                           (direct ELF64 + system ld; no host C compiler)
  stage2/bootstrap.c       C emitted by stage1 for bootstrap/
  stage2/langc             stage2 compiled from stage2/bootstrap.c (host cc)
  fixpoint/bootstrap.c     C emitted by stage2 (must equal stage2/bootstrap.c)
  fixpoint/langc_stage3    stage3 compiled from fixpoint/bootstrap.c (equals stage2/langc)
```

Targets: `make stage0` (verify pin, build/copy host compiler), `make stage1`,
`make stage2`, `make fixpoint`, `make bootstrap` (all), `make selfhost-test`
(parity/determinism/dual stdlib), `make stage0-update-pin` (deliberate host
bump). Stage1 is built by `scripts/bootstrap-build.sh` with
`--backend=native` by default (`BOOT_BACKEND=c` selects the legacy host-C
stage1 path), so that step succeeds with `CC=/bin/false` and without a C
compiler on `PATH`. The pinned stage0 source build (`make stage0` from `src/`)
and the stage2/fixpoint compilation of bootstrap-emitted C still require a
host C compiler; those are the remaining host-compiler requirements.

The bootstrap subset excludes slices (`&[T]`/`&mut [T]`), raw pointers
(`*T`/`*mut T`), range slicing (`..`), dynamic-array literals, and
unchecked-gated pointer operations; these are host-only features
(`spec/bootstrap.md` §19). The self-hosted compiler CLI is
`build/<cfg>/stage{1,2}/langc <entry.agr> [stdlib-root]` and prints C11 to
stdout; `scripts/bootstrap-build.sh` compiles the emitted C with librt.

## Pinning and upgrades

`make stage0` runs `scripts/stage0-hash.sh verify`: it computes a deterministic
SHA-256 over `VERSION` and sorted `src/**/*.c|h` files and compares
`bootstrap/stage0/SOURCES.sha256`. A mismatch fails the lane (deliberate host
changes update the pin with `scripts/stage0-hash.sh update`, rebuild stage1/2,
and record the change in CHANGELOG). No network fetch or prebuilt stage binary
is used. Release tarballs include the host source, `bootstrap/` source, and the
stage0 pin/checksums; offline bootstrap is `make bootstrap selfhost-test` from
the extracted tarball.

## Fixpoint test and failure diagnosis

`make fixpoint` (`scripts/bootstrap-build.sh fixpoint`) checks:

1. Re-emitting `bootstrap/` with stage1 equals stage2's emitted C
   (`stage1 == stage2` C).
2. Stage2 re-emitting `bootstrap/` equals stage2's own C (`stage2 == stage3`
   C).
3. Stage2 and stage3 executables built with identical flags
   (`-std=c11 -O2 -DNDEBUG -D_POSIX_C_SOURCE=200809L -fno-ident -Wall -Wextra
   -Werror -Wno-infinite-recursion`) are byte-identical.

The C backend emits a deterministic three-address C translation unit (fixed
type/function/string order, no timestamps/absolute paths/random names); stage
builds use the same C basename so symbol/debug metadata cannot introduce
nondeterminism. Generic monomorphization caches and trait/impl tables are
append-only and traversed in deterministic declaration/argument order; cloned
function bodies keep originating AST spans. A diff is a compiler/determinism
bug: inspect `diff -u build/<cfg>/stage2/bootstrap.c
build/<cfg>/fixpoint/bootstrap.c`, reduce with `--emit`-style direct invocation
of `langc` on a minimal program, compare host vs self-hosted diagnostics/output
(`aegir run` as semantic oracle), and fix the compiler. Never blindly update a
golden to accept a fixpoint diff.

Debugging tips:

* Build a single case: `build/release/stage2/langc tests/bootstrap/cases/... stdlib > /tmp/x.c`
  then compile with `cc -std=c11 -O0 -g -I src/runtime /tmp/x.c build/release/librt.a -pthread`.
* Compare host vs stage output per case; `tests/bootstrap/run_selfhost_tests.sh`
  prints PASS/FAIL per stage and compares stage1/stage2 emitted C.
* Stage1 is host-native machine code emitted by stage0's direct backend (so
  host native backend bugs surface there); stage2 is self-emitted C compiled
  by the host C compiler (so subset backend bugs surface there). Isolate which
  stage diverges with `cmp` and `diff`.

## Dual stdlib, parity, and metrics

The supported subset stdlib (`stdlib/prelude`, `stdlib/io`, `stdlib/testing`,
`stdlib/os`, `stdlib/core`, `stdlib/math`, `stdlib/text/string`, and
`stdlib/collections/{vec,map,set}`) is compiled through both host and
stage1/stage2 via `tests/bootstrap/cases/stdlib_subset.agr` and
`tests/bootstrap/cases/stdlib_generics.agr`; host `aegir fmt --check`, `aegir
lint`, and `aegir doc --check` also cover those modules. Subset conformance
cases (`hello`, arithmetic, arrays/for, strings, nested structs, structs, os
channels, stdlib subset, generic prelude/Result `?` propagation, collections,
generic/trait/bounds/method-dispatch conformance, enums/`match`, contracts,
spawn, `drop`/`unchecked`, compound assignment, reference locals/returns,
borrow conflicts, moves/field moves, scalar reference dereference, scalar
literal ranges, and native `extern "C"` interop through `extern_helper.c`) must
match host stdout and exit status, with stage1/stage2 C byte-identical. The
host/stage matrix also runs the overlapping conformance cases
`tests/conformance/memory/{ref_locals,borrows,moves,field_move}.agr` directly.
Scalar literal range parity (`u64` max, `i64`/`i32` min) is covered by
`tests/bootstrap/cases/literals_range.agr`. Contract trap parity is checked for
`R0006`–`R0009` against host exit status and the first stderr line.

Negative cases (`tests/bootstrap/cases/bad_*.agr`, 109 files) must be rejected
cleanly with no emitted C and a deterministic diagnostic block; each carries
`// bootstrap-expect-error: E####`, `// bootstrap-expect-span: L:C`, and
`// bootstrap-expect-message: <base message>` directives (plus
`// bootstrap-host-accepts` for subset-only rejections such as valid `@repr(c)`
attributes, `defer`/`for` contracts, forward prototypes, loop forms, and
`goto`/labels). Self-hosted diagnostics use the host first-line form and
1-based byte-column span rendering:

```text
<path>:<line>:<col>: error[E####]: <message>
  <source line>
  <caret prefix>^
```

`<message>` begins with the registered base message from
`spec/diagnostics.md` (an optional `: <detail>` suffix may differ from the
host). Rejection exits 1, writes nothing to stdout, and stage1/stage2 stderr is
byte-identical. `make selfhost-test` also runs `aegir check` on each invalid
case and requires the host to report the same code, span, and base message
(or, for `bootstrap-host-accepts`, requires the host to accept it). Covered
codes: lexical `E0101`–`E0107`; syntax `E0201`–`E0205`; semantic
`E0301`–`E0333`; module/generic/array/drop/unchecked/attribute/migration/
error-propagation `E0340`–`E0344`, `E0347`–`E0351`; trait/generic-constraint
`E0362`–`E0367`; borrow/move/lifetime `E0401`–`E0408`. `E0312` missing return
uses the closing `}` span; `E0316` covers function/builtin names in expression,
assignment, borrow, dereference, and match scrutinee positions; `E0340` covers
cyclic imports; `E0342` covers generic argument syntax on non-generic
types/functions, wrong/missing type-argument counts, `Thread`/`buf` arguments,
and slot-intrinsic type-argument counts; `E0347` covers reserved-keyword
identifier positions; `E0348` rejects non-`Result` operands and mismatched/void
enclosing-return `?` propagation; `E0351` reproduces attribute
syntax/placement/generic/`@repr(c)` field validation and rejects valid
attributes with a subset-only `E0351`; `E0362`–`E0367` cover trait declaration,
bounds, coherence, implementation/method conformance, dispatch, unsupported
forms, and recursive constraints. Error-value codes `E0369`/`E0370`/`E0409`–`E0411` and trap `R0015` remain host-only with the error-value surface (first-class function values/closures, `From` conversion, Option/custom `?`, cross-thread exception propagation/backtraces) absent; generic trait declarations such as prelude `From[E]` are parsed for stdlib compatibility. The concurrency-extension host diagnostics `E0372` (invalid select), `E0373` (invalid atomic memory ordering), and `E0439`–`E0441` (Send/Share marker impls and thread-local declarations) are outside bootstrap subset parity coverage;
bootstrap rejects `select`/`scope`/`async` and generic handle syntax as
unsupported host-only syntax. Diagnostics without a source offset (e.g.
unreadable module file) use `<path>: error[E####]: <message>`; CLI usage errors
keep `langc: error: usage: ...` and exit 2.

Remaining host-only diagnostic features: `E0000` internal-error rendering,
`--json`, TTY colors/`--no-color`, help/notes/suggested fixes and structured
fix ranges, lint warnings (`W####`), multi-span/secondary labels, and exact
detail wording after the registered base message for some diagnostics.
Remaining language gaps: inhabited recursive aggregates and boxed layout
(host accepts, bootstrap rejects `E0328`), reference fields/payloads and
storing references in aggregates (`E0327`; the host compiler accepts them per
§07.2), module/block-scope constants (`const`; host `E0352`), non-extern
prototypes and explicit `global` declarations, runtime-initialized/non-scalar
mutable globals (including runtime initialization, scalar/float/str/handle/
aggregate/array/reference storage, drop cleanup, restricted single-thread
borrows and reference aliases), generic/contract-bearing prototypes, floats,
match extensions (`E0356`, match expressions, wildcard/bool/integer patterns,
guards, and non-local match scrutinees), string indexing/ordering
(`E0344`/`E0314` subset-only), `$"..."` interpolation and format specifiers
(host-only; bootstrap rejects `$"` at the `$` byte), error values (first-class
function values/closures/lambdas, static `fn` parameters, typed
`throw`/`try`/`catch`, prelude `Error`/`From`/combinators, Option/custom `?`,
cross-thread propagation/backtraces, `E0369`, `E0370`, `E0409`–`E0411`,
`R0015`; host-only), `loop`/`do ... while` statements and loop
labels/labeled jumps (`loop`/`do` keywords are lexed and rejected subset-only
with `E0201`), `defer` statements and `for` loop contracts (host-only;
bootstrap rejects them), the concurrency extension (`chan[T]`/`mutex[T]`/
`atomic[T]` payload handles, payload mutex/atomic/try builtins, `*_ord`
ordering/fence builtins, `select`, `scope`, `async`, `await`, `task_*`,
`thread_yield`, and unchecked-gated `atomic_wait`/`atomic_wake_*`; host-only
per §10.6–§10.12, with `E0372`/`E0373` and `E0439`–`E0441` host-only;
`@thread_local` globals, Send/Share marker impls/opt-out, stackful timers and
raw-pointer `collections::lockfree` are host-only), valid `@repr(c)` attribute
acceptance (validation parity implemented, valid attributes rejected
subset-only with `E0351`), bitwise/shift operators, closures, `export`
definitions, `goto`/general statement labels (host-only; the bootstrap lexer
reserves `goto` and the parser rejects `goto`/labels subset-only), module
privacy/`E0371` enforcement (`pub` is parsed/skipped without host visibility
checks), and the host-only diagnostic features listed above (JSON/colors/
fixes/warnings and exact detail wording).

## Language coverage after Phase 4 bootstrap work

`bootstrap/` now implements the following M5 surface with parity cases:

| Feature | Support | Evidence |
|---|---|---|
| Generic types, functions, and monomorphization | Explicit `[P: Bound...]` parameters on structs/enums/functions/impls/methods (up to 8 parameters, 16 bounds); cached per concrete argument tuple with depth limit 32; structural type substitution into signatures, fields/payloads, contracts, cloned AST bodies, and nested instantiations; deterministic emission and ordering. | `tests/bootstrap/cases/generics_prelude.agr`, `tests/conformance/m4/generics_option_result.agr`, `tests/bootstrap/cases/stdlib_generics.agr`; negative fixtures `bad_generic_*`, `bad_trait_*`. |
| Static traits, implementations, bounds, and methods | Trait supertraits/cycles, signature-only `Self` methods, implementation conformance/signature matching after `Self`/method-parameter substitution, target-bound implication, coherence/unification overlap rejection, concrete bound checking through supertraits, static method-call dispatch with receiver move rules, generic impls/methods, and `E0362`–`E0367` host code/span/base-message parity. | `tests/conformance/semantics/{traits_basic,trait_generic_bounds,trait_move_dispatch}.agr`, `tests/bootstrap/cases/generics_prelude.agr`, 16 trait/generic negative fixtures. |
| Prelude Option/Result and `?` propagation | Auto-loaded `stdlib/prelude.agr` (`Option[T]`, `Result[T,E]`, `option_is_some`/`none`/`unwrap_or`, `result_is_ok`/`err`/`unwrap_or`); generic enum constructors/matching; postfix `?` on matching `Result[T,E]` with operand consumption, early return, ensures/drop cleanup, and `E0348` for invalid/mismatched/void cases. | `tests/bootstrap/cases/generics_prelude.agr`, `tests/conformance/memory/drop_raii.agr`, `bad_error_propagation*.agr`. |
| Generic stdlib and collections | `slot_get_opt[T]` and `slot_try_push[T]` builtins plus generic prelude support compile/run `stdlib/core`, `stdlib/math`, `stdlib/text/string`, and `stdlib/collections/{vec,map,set}` with host parity; dual host fmt/lint/doc checks include these modules. | `tests/bootstrap/cases/stdlib_generics.agr`, `tests/conformance/stdlib/{vec,map_set,string_math}.agr`, `stdlib_subset.agr`. |
| Contracts `requires`/`ensures`/`invariant`/`decreases`, `result`/`old(p)` | Runtime checks and trap codes `R0006`–`R0009`; pure-fragment validation; contract group/old snapshots per function and loop-step checks (`continue` included). | `tests/bootstrap/cases/contracts.agr`, `tests/conformance/contracts/*` trap matrix in `make selfhost-test`. |
| Enums and `match` | Enum declarations with scalar/`str` payloads and generic instantiations with non-recursive struct/enum/array payloads, constructors `E::V(...)`, exhaustive local-enum `match` with bindings, duplicate/non-exhaustive rejection (host-only match extensions — match expressions, wildcard/bool/integer patterns, non-local scrutinees, and guards — are not part of the bootstrap subset). | `tests/bootstrap/cases/enums_match.agr`, `bad_enum_match.agr`. |
| Value-only `extern "C"` | Scalar/flat-struct C ABI declarations and direct C calls; rejects `str`/handles/references/enums/void params and generic externs (the host extended FFI accepts pointers/slices/strings/callbacks under `unchecked`). | `tests/bootstrap/cases/extern_interop.agr` + `extern_helper.c` host/stage parity. |
| `spawn`/`Thread`/`join`/`detach` | Void defined callees, Send value arguments (recursive aggregate Send checks for plain aggregates; recursive aggregate storage itself is outside subset), per-target trampoline allocation/`rt_free`, join/detach builtins, Thread expression-statement rejection. | `tests/bootstrap/cases/spawn.agr`, `bad_spawn.agr`, concurrency conformance parity. |
| `drop`/`unchecked` | Non-generic struct destructors with deterministic scope/assignment/return/parameter release, runtime per-local drop flags (discarded temporaries, move-source clearing, reassignment after move, self-assignment, dereference pointee replacement), and recursive drop-in-aggregate rejection (including nested field chains and generic instantiations); `unchecked "proof" { ... }` lexical blocks with non-empty printable annotation validation. | `tests/bootstrap/cases/drop_unchecked.agr`, `drop_moves.agr` host/stage parity; `bad_drop_aggregate.agr`, `bad_generic_drop_aggregate.agr`, `bad_unchecked_empty.agr` rejection. |
| Scalar reference dereference | `*p` reads for `&T`/`&mut T` parameter, local, and returned references (Copy pointees; non-Copy `E0407`), `*p = v` writes and compound assignment through `&mut T`, rejection of mutation through `&T` and dereference of non-reference values. | `tests/bootstrap/cases/deref_reference.agr`, `tests/conformance/memory/ref_locals.agr` host/stage parity; `bad_deref_immut.agr`, `bad_deref_nonref.agr` rejection. |
| Reference locals, borrows, and lifetimes | `&T`/`&mut T` locals initialized from borrow expressions or shared reference copies; dereference/field read/field mutation/compound assignment and reborrow for reference parameters and locals; shared/mutable exclusivity, direct-read/assignment/move conflict checks, mutable-reference copy rejection, and parenthesized/target rejection (`E0401`–`E0405`). | `tests/bootstrap/cases/ref_locals.agr`, `tests/conformance/memory/{ref_locals,borrows}.agr` host/stage parity; `bad_borrow_*.agr`, `bad_assign_borrowed_*.agr`, `bad_deref_immut.agr` rejection. |
| Non-escaping reference returns | Functions return `&T`/`&mut T` for reference parameters or shared copies of external origin; returning locals/call results/unprovable initializers is `E0408`; returned references can be dereferenced/field-accessed/reborrowed while argument borrows remain active through the enclosing statement (`E0402`). | `tests/bootstrap/cases/ref_returns.agr` host/stage parity; `bad_ref_return_borrow.agr`, `bad_ref_return_local_origin.agr`, `bad_ref_local_call_init.agr`, `bad_borrow_ref_return_lifetime.agr` rejection. |
| Move-state checking | Conservative moved tracking with value/field/argument/return consumption, reinitialization on assignment, loop outer-move rejection, branch/match merge, field moves, and move-vs-borrow conflicts (`E0401`, `E0402`, `E0349` drop self/field move). | `tests/conformance/memory/{moves,field_move}.agr`, `tests/bootstrap/cases/drop_moves.agr` host/stage parity; `bad_use_after_move.agr`, `bad_borrow_move_conflict.agr` rejection. |
| Host diagnostic parity | Missing-return (`E0312`), function/builtin name misuse (`E0316`), cyclic imports (`E0340`), generic-argument syntax/arity (`E0342`), reserved-keyword identifiers (`E0347`), `?` type errors (`E0348`), attribute validation (`E0351`), trait/generic constraint diagnostics (`E0362`–`E0367`), recursive aggregate/cycle rejection (`E0328`), and drop declarations (`E0349`) use host code/span/base message. | `tests/bootstrap/cases/bad_*.agr` host/stage parity (109 fixtures). |

Language coverage also includes compound assignment (`+=`/`-=`/`*=`/`/=`/`%=`)
for integer locals/fields/array elements/dereference targets, reference
dereference reads/writes through parameters, locals, and returned references,
recursive `Send` validation over struct fields and enum payloads, and
drop/unchecked parity in both host and self-hosted stages.

Diagnostic code/span/base-message parity for the implemented subset is covered
by the 109 negative fixtures (`tests/bootstrap/cases/bad_*.agr`), including
reference locals/returns, borrow/lifetime conflicts, move-state checks, missing
returns, function-name misuse, cyclic imports, generic argument syntax,
reserved identifiers, error propagation, trait/generic constraints, and
attributes, plus `defer`/`for` contract/global/prototype host-accepts fixtures
(`tests/bootstrap/cases/ref_locals.agr`, `ref_returns.agr`,
`tests/conformance/memory/{ref_locals,borrows,moves,field_move}.agr`). Host
tooling (`aegir verify`, `fmt`, `lint`, `doc`, `test`, `lsp`, package commands)
is not self-hosted; package codes `E0345`/`E0346` are not applicable to `langc`.

## Host compiler retirement criteria (not yet met)

`src/` remains in M5. Retirement requires: (1) all accepted spec features
implemented and tested in the self-hosted compiler; (2) full conformance,
differential, stdlib, verification, fmt/lint/doc, LSP, and package parity under
stage1/stage2; (3) reproducible from-source bootstrap from the pinned stage0
with no host compiler code in the build; (4) two consecutive releases built
only by the self-hosted compiler; (5) documented rollback plan. Rollback:
retain the previous pinned `stage0` binary/source tag and the last known-good
host-built release; if a bootstrap issue arises, rebuild stage1/stage2 from
the previous stage0 and publish a fixed milestone/version (tags are never
moved).

Status against these criteria is recorded normatively in
[`spec/bootstrap.md`](../../spec/bootstrap.md) §19.5: criteria (5) is met;
criterion (3) is met only for the stage0→stage1→stage2→stage3 reproducible
fixpoint while stage0 still requires the host compiler; criteria (1), (2), and
(4) are unmet because inhabited recursive aggregates, reference storage,
constants/prototypes/globals, floats, match/string/interpolation/loop/defer/goto
forms, error values/typed exceptions, the concurrency extension, valid
`@repr(c)`, module privacy/`E0371` enforcement, and host tooling remain outside
the subset and no self-built release has shipped. Until then `bootstrap/` is a
genuine subset compiler and the host compiler is the definition-of-done
authority and part of the TCB.
