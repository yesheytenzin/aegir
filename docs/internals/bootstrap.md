# Bootstrap and self-hosting (M5)

M5 ships a real self-hosting **subset** compiler written in Aegir under
[`bootstrap/`](../../bootstrap/main.agr). It is compiled first by the host C
compiler (`stage0`), then by itself (`stage1`, `stage2`, `stage3`), and proves
fixpoint equality. The normative subset and acceptance scope are in
[`spec/bootstrap.md`](../../spec/bootstrap.md) §19.

## Stage graph

```text
src/                       host C compiler (stage0 source, kept until retirement)
bootstrap/
  main.agr                 CLI + module loader
  common.agr               tables, strings, types, diagnostics, builtins
  lexer.agr                lexer
  parser.agr               recursive-descent parser
  sema.agr                 name/type resolution + annotations
  codegen.agr              C11 backend using librt
  stage0/VERSION           pinned host version (0.6.0-m5)
  stage0/SOURCES.sha256    pinned hash of src/ + VERSION
bootstrap/stage0/README.md pin/upgrade policy

build/<config>/            isolated lanes (default BOOT_CONFIG=release)
  stage0/lang              host compiler copied after pin verification
  stage1/langc             stage0 compiles bootstrap/ via host C backend
  stage2/bootstrap.c       C emitted by stage1 for bootstrap/
  stage2/langc             stage2 compiled from stage2/bootstrap.c
  fixpoint/bootstrap.c     C emitted by stage2 (must equal stage2/bootstrap.c)
  fixpoint/langc_stage3    stage3 compiled from fixpoint/bootstrap.c (equals stage2/langc)
```

Targets: `make stage0` (verify pin, build/copy host compiler), `make stage1`,
`make stage2`, `make fixpoint`, `make bootstrap` (all), `make selfhost-test`
(parity/determinism/dual stdlib), `make stage0-update-pin` (deliberate host
bump). The self-hosted compiler CLI is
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
nondeterminism. A diff is a compiler/determinism bug: inspect `diff -u
build/<cfg>/stage2/bootstrap.c build/<cfg>/fixpoint/bootstrap.c`, reduce with
`--emit`-style direct invocation of `langc` on a minimal program, compare host
vs self-hosted diagnostics/output (`lang run` as semantic oracle), and fix the
compiler. Never blindly update a golden to accept a fixpoint diff.

Debugging tips:

* Build a single case: `build/release/stage2/langc tests/bootstrap/cases/... stdlib > /tmp/x.c`
  then compile with `cc -std=c11 -O0 -g -I src/runtime /tmp/x.c build/release/librt.a -pthread`.
* Compare host vs stage output per case; `tests/bootstrap/run_selfhost_tests.sh`
  prints PASS/FAIL per stage and compares stage1/stage2 emitted C.
* Stage1 is host-emitted C (so host compiler bugs surface there); stage2 is
  self-emitted C (so subset backend bugs surface there). Isolate which stage
  diverges with `cmp` and `diff`.

## Dual stdlib, parity, and metrics

The supported subset (`stdlib/io`, `stdlib/testing`, `stdlib/os`) is compiled
through both host and stage1/stage2 via `tests/bootstrap/cases/stdlib_subset.agr`;
host `lang fmt --check`, `lang lint`, and `lang doc --check` also cover those
modules. Subset conformance cases (`hello`, arithmetic, arrays/for, strings,
nested structs, structs, os channels, stdlib subset, enums/`match`, contracts,
spawn, `drop`/`unchecked`, compound assignment, scalar reference dereference,
and native `extern "C"` interop through `extern_helper.c`) must match
host stdout and exit status, with stage1/stage2 C byte-identical. Contract
trap parity is checked for `R0006`–`R0009` against host exit status and the
first stderr line; negative cases (`bad_type`, `bad_feature`, `bad_enum_match`,
`bad_contract`, `bad_extern`, `bad_spawn`, `bad_spawn_send`, `bad_deref_immut`,
`bad_deref_nonref`, `bad_drop_aggregate`, `bad_unchecked_empty`) must be
rejected cleanly with no emitted C. Self-hosted errors report
`langc: error: <message>` (module:line when available) with identical
accept/reject behavior; full host diagnostic codes/spans remain normative.
Subset compile metrics are printed by the lane: the bootstrap sources are
~7.0k lines, generated C is ~41k lines, and stage builds run offline in a few
seconds on a developer machine; host `make bench` performs the measured compile
budget gate.

## Language coverage after Phase 4 bootstrap work

`bootstrap/` now implements the following M5 surface with parity cases:

| Feature | Support | Evidence |
|---|---|---|
| Contracts `requires`/`ensures`/`invariant`/`decreases`, `result`/`old(p)` | Runtime checks and trap codes `R0006`–`R0009`; pure-fragment validation; contract group/old snapshots per function and loop-step checks (`continue` included). | `tests/bootstrap/cases/contracts.agr`, `tests/conformance/contracts/*` trap matrix in `make selfhost-test`. |
| Enums and `match` | Enum declarations with 0..16 Copy scalar payloads, constructors `E::V(...)`, exhaustive local-enum `match` with bindings, duplicate/non-exhaustive rejection. | `tests/bootstrap/cases/enums_match.agr`, `bad_enum_match.agr`. |
| Value-only `extern "C"` | Scalar/flat-struct C ABI declarations and direct C calls; rejects `str`/handles/references/enums/void params. | `tests/bootstrap/cases/extern_interop.agr` + `extern_helper.c` host/stage parity. |
| `spawn`/`Thread`/`join`/`detach` | Void defined callees, Send value arguments, per-target trampoline allocation/`rt_free`, join/detach builtins, Thread expression-statement rejection. | `tests/bootstrap/cases/spawn.agr`, `bad_spawn.agr`, concurrency conformance parity. |
| `drop`/`unchecked` | Non-generic struct destructors with deterministic scope/assignment/return/parameter release, runtime per-local drop flags (discarded temporaries, move-source clearing, reassignment after move, self-assignment, dereference pointee replacement), and recursive drop-in-aggregate rejection (including nested field chains); `unchecked "proof" { ... }` lexical blocks with non-empty printable annotation validation. | `tests/bootstrap/cases/drop_unchecked.agr`, `drop_moves.agr` host/stage parity; `bad_drop_aggregate.agr`, `bad_unchecked_empty.agr` rejection. |
| Scalar reference dereference | `*p` reads for `&T`/`&mut T` parameter references, `*p = v` writes and compound assignment through `&mut T`, rejection of mutation through `&T` and dereference of non-reference values. | `tests/bootstrap/cases/deref_reference.agr` host/stage parity; `bad_deref_immut.agr`, `bad_deref_nonref.agr` rejection. |

Language coverage also includes compound assignment (`+=`/`-=`/`*=`/`/=`/`%=`)
for integer locals/fields/array elements/dereference targets, scalar `*p`
reference dereference reads/writes, recursive `Send` validation over struct
fields and enum payloads, and drop/unchecked parity in both host and
self-hosted stages.

Remaining language gaps: generics/type parameters (and therefore prelude
`Option`/`Result`, `stdlib/core`, `stdlib/math`, `stdlib/text::string`,
`stdlib/collections`), reference locals and returns, full diagnostic
codes/spans, and move/borrow checking; scalar `*p` reads/writes through
parameter references are now included (`tests/bootstrap/cases/deref_reference.agr`). Host tooling
(`lang verify`, `fmt`, `lint`, `doc`, `test`, `lsp`, package commands) is not
self-hosted.

## Host compiler retirement criteria (not yet met)

`src/` remains in M5. Retirement requires: (1) all accepted spec features
implemented and tested in the self-hosted compiler; (2) full conformance,
differential, stdlib, verification, fmt/lint/doc, LSP, and package parity under
stage1/stage2; (3) reproducible from-source bootstrap from the pinned stage0
with no host compiler code in the build; (4) two consecutive releases built
only by the self-hosted compiler; (5) documented rollback plan. Rollback:
retain the previous pinned `stage0` binary/source tag and the last known-good
host-built release; if a bootstrap issue arises, rebuild stage1/stage2 from the
previous stage0 and publish a fixed milestone/version (tags are never moved).

Status against these criteria is recorded normatively in
[`spec/bootstrap.md`](../../spec/bootstrap.md) §19.5: criteria (5) is met;
criterion (3) is met only for the stage0→stage1→stage2→stage3 reproducible
fixpoint while stage0 still requires the host compiler; criteria (1), (2), and
(4) are unmet because generics/prelude/collections and host tooling remain
host-only and no self-built release has shipped. Until then `bootstrap/` is a
genuine subset compiler and the host compiler is the definition-of-done
authority and part of the TCB.
