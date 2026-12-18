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
modules. Subset conformance cases (`hello`, arithmetic, arrays/for,
strings, nested structs, structs, os channels, stdlib subset) must match host
stdout and exit status, with stage1/stage2 C byte-identical. Self-hosted errors
report `langc: error: <message>` (module:line when available) with identical
accept/reject behavior; full host diagnostic codes/spans remain normative.
Subset compile metrics are printed by the lane: generated C is ~27k lines,
stage builds run offline in a few seconds on a developer machine; host
`make bench` performs the measured compile budget gate.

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
Until criteria are met, `bootstrap/` is a genuine subset compiler and the host
compiler is the definition-of-done authority.
