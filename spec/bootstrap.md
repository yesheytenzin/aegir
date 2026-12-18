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

* Builtin value types `bool`, `i32`, `i64`, `u32`, `u64`, `str`, handle types
  `chan`, `mutex`, `atomic`, `buf`, and `void` returns; user structs with at
  most 16 fields declared before use (no recursive aggregates); fixed arrays
  of Copy scalars; references `&T`/`&mut T` only as parameter types with local
  borrow and reference-parameter reborrow.
* Top-level functions (no generics, contracts, `extern`, `spawn`, `enum`, or
  `match`), local declarations with initializers, `if`/`else`, `while`,
  C-style `for`, `return`, `break`, `continue`, expression statements,
  assignments to locals, struct fields, and local array elements, blocks.
* Expressions: integer/bool/string literals, variables, field access, array
  literals/indexing, struct literals, unary `-`/`!`, binary arithmetic,
  comparison, equality (`str` included), short-circuit `&&`/`||`, explicit
  casts, calls, and `&`/`&mut` borrow expressions.
* Imports preceding all declarations in a module, resolved relative to the
  entry directory and then the stdlib root (same order as §14.1) with
  deduplicated loading. Forward calls are allowed; structs must be declared
  before use.
* Builtins: all `print_*`/`eprint_*`, `str_len`/`str_byte`/`str_slice`/
  `str_concat`/`str_eq`, `assert`, `buf_*`, `slot_load`/`slot_store`,
  `chan_*`, `mutex_*`, `atomic_*`, and the M5 file/argument builtins
  (`fs_read_file`, `fs_write_file`, `fs_exists`, `arg_count`, `arg_at`).
* Not in the subset (rejected with a non-zero exit and diagnostic text):
  generics, enums/`match`, traits, contracts, `extern`, spawn/threads,
  runtime cycles, floating point, slices/raw pointers, globals/constants,
  compound assignment, bitwise/shift operators, and closures. The host
  compiler remains authoritative for the full language.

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
runs are checked by `tests/bootstrap/run_selfhost_tests.sh`.

## §19.4 Dual stdlib and parity

The supported stdlib subset (`stdlib/io`, `stdlib/testing`, `stdlib/os`) is
compiled by both the host toolchain and stage1/stage2 through
`tests/bootstrap/cases/stdlib_subset.agr`; the host also checks `lang fmt
--check`, `lang lint`, and `lang doc --check` on those modules. Parity tests
compile/run the same subset cases under stage1 and stage2 and compare emitted C
and program output against the host compiler. The self-hosted subset compiler
diagnostics are limited to `langc: error: <message>` (with module:line when
available); full host diagnostic codes/spans remain the normative oracle, and
stage parity requires identical exit status (0 success, non-zero rejection) and
output for accepted subset programs. M5 does not claim full-language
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
Until then `bootstrap/` is a real subset compiler and `src/` remains the
definition-of-done authority.

## §19.6 Deferred items

Full-language self-hosting, removing the C host compiler, LLVM/direct machine
code backends, LTO/PGO, and compiling the full stdlib/toolchain with the
self-hosted compiler remain deferred (see `spec/00-overview.md` §00.6 and
`spec/features.toml`).
