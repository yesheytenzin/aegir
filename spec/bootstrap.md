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
  only as parameter types with local borrow, reference-parameter reborrow,
  and struct-field read/mutation through references, plus scalar `*p` reads and
  writes/compound assignment for `&mut` parameters (reference locals/fields/
  returns remain outside the subset).
* Top-level functions (no generics, type parameters, global variables,
  constants, nested functions, overloading, or traits), local declarations
  with initializers, `if`/`else`, `while`, C-style `for`, `return`, `break`,
  `continue`, `match` statements over local enum variables with exhaustive
  variant patterns and payload bindings, `unchecked "annotation" { ... }`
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
  literals/indexing, struct literals, enum constructors `Enum::Variant` /
  `Enum::Variant(args...)`, unary `-`/`!`/`*` (parameter-reference scalar
  dereference), binary arithmetic, comparison,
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
  locals/fields/returns (scalar `*p` for parameter references is accepted),
  floating point,
  slices/raw pointers, globals/constants, bitwise/shift operators,
  closures/lambdas, `export` definitions, and host-side tooling (`lang verify`, `fmt`,
  `lint`, `doc`, `test`, `lsp`, package commands). The host compiler remains
  authoritative for the full language and diagnostics.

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
parity for `requires`/`ensures`/`invariant`/`decreases` and native extern
interop through a C helper object. The self-hosted subset compiler diagnostics
are limited to `langc: error: <message>` (with module:line when available);
full host diagnostic codes/spans remain the normative oracle, and stage parity
requires identical exit status (0 success, non-zero rejection) and output for
accepted subset programs. `stdlib/math` and `stdlib/core`/`text::string`/
`collections` remain outside the dual subset because they use contracts
together with generic `Option`/prelude types. M5 does not claim full-language
self-hosting; full conformance/verify/LSP/package tooling remains host-side
until retirement criteria are met.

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
| 1. All accepted spec features | Not met | Generics/type parameters (including prelude `Option`/`Result`), reference locals/fields/returns, and full diagnostic-code/span parity are absent in `bootstrap/`. Contracts, enums/`match`, `extern "C"`, `spawn`/`Thread`, compound assignment, drop/unchecked, and scalar `*p` parameter-reference dereference are implemented and parity-tested. |
| 2. Full conformance/tooling parity | Not met | `make selfhost-test` covers subset parity incl. contracts, enums/match, spawn, extern interop, drop/unchecked, compound assignment, scalar dereference, trap codes, negative rejection, determinism, and dual stdlib (`io`/`testing`/`os`); full conformance corpus, `lang verify`, `fmt`/`lint`/`doc`/`test`/`lsp`, package commands, and full stdlib (`core`/`math`/`text`/`collections`) remain host-only. |
| 3. Reproducible bootstrap from pinned stage0 | Partial | Source pin verification, stage1/stage2/stage3 byte-identical C and binaries, and offline bootstrap from a release tarball are enforced; the build still compiles `src/` to produce the pinned stage0 host compiler. |
| 4. Two releases built only by self-hosted compiler | Not met | Releases are still built by the host compiler; no self-built release has shipped. |
| 5. Rollback plan | Met | Documented in `docs/internals/bootstrap.md`: retain previous pinned stage0 source/tag and last host-built release; rebuild stage1/2 or publish a fixed version; tags are never moved. |

Until all criteria are met, `bootstrap/` is a real subset compiler and `src/`
remains the definition-of-done authority and part of the trusted computing
base.

## §19.6 Deferred items

Full-language self-hosting (generics/prelude/collections, full diagnostic and
tooling parity, tools/LSP/verify on stage1/stage2), removing the C host
compiler, LLVM/direct machine code backends, LTO/PGO, and compiling the full
stdlib/toolchain with the self-hosted compiler remain deferred (see
`spec/00-overview.md` §00.6 and `spec/features.toml`).
