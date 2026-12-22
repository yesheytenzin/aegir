# Backend tiering design

The production release path stays **C emitter + system C compiler** as the
default. This page documents the accepted opt-in tiers for peak hot-code
workloads, their determinism/cache behavior, and the invariants that keep them
behind the same verified IR; none is required or invoked on the default path.

## Tiers

| Tier | Status | Purpose | Build cost |
|---|---|---|---|
| Dev VM (`lang run`) | default for development | fast lex/parse/sema/lower/verify execution, reference parity | lowest |
| C emitter (`lang build -O2`, `--release`) | **default release backend** | C-level runtime with protected-process link, deterministic C/IR, compile speed comparable to C/Go | `cc -O2` |
| C emitter `-O3` | supported via `-O3` | host C compiler's more aggressive local optimization | slightly higher |
| Optional LLVM backend tier (`--backend=llvm`) | accepted, opt-in, never default | lower verified `BcModule` directly to deterministic LLVM IR and compile/link that IR with `clang`/`llc`/LTO (`$LLVM_CC`) for peak hot-code tuning | higher; requires host LLVM toolchain |
| LLVM IR preview (`--emit=llvm`) | accepted, opt-in inspection | print deterministic textual LLVM IR lowered directly from the verified `BcModule` in-process; no C intermediate and no clang/`$LLVM_CC`/`$CC` invocation | lowest (no toolchain) |
| Optional LTO (`--lto`) | accepted, opt-in, off by default | pass `-flto` for compile+link; package builds partition dependency/root modules into separate per-module compilation units (C or direct LLVM IR) and link them with full LTO bitcode/objects | higher link/compile cost |
| Optional C PGO (`--pgo-generate=<dir>`, `--pgo-use=<dir>`) | accepted, opt-in, off by default, C backend only | GCC-style instrumentation/profile-use flags with isolated profile directories | higher compile/run cost |
| Direct x86-64/ARM64 backend | deferred | only if startup/compile-speed/self-hosting targets require bypassing the host C compiler | highest |

`--backend=c` (the default) is the only backend used by `make gate`/CI
without optional toolchains. The LLVM tier lowers the verified `BcModule`
directly to textual LLVM IR in C (`src/codegen/llvm.c`) without an
intermediate C translation unit: every accepted bytecode operation, runtime
ABI call, trap/contract/exception path, global/drop/slice/pointer/concurrency
construct, builtin, extern/export symbol, DWARF line metadata, and
`--trap-frames` source location is emitted deterministically. `--emit=llvm`
uses only that in-process lowering (no clang/cc); `--backend=llvm` compiles
the emitted `.ll` with clang/`$LLVM_CC` (and links with `librt.a`). Every tier
consumes the same verified `BcModule`/optimizer result, preserves checked
helpers/traps for unproven operations, and keeps the C emitter buildable and
tested without LLVM.

## Optional backend contract

Any non-default backend or toolchain tier must:

1. Consume the same verified `BcModule` after the verified optimizer passes
   (not source AST and not an alternate semantic path).
2. Re-run the IR verifier and preserve checked helpers/traps for every
   unproven operation; proof-backed `BC_OPF_NOCHECK`/`*_NC` instructions may
   only be emitted when the verifier accepted their proof bits.
3. Emit deterministic artifacts/symbol names and pass the VM/reference/native
   parity and trap-preservation suites (`tests/run-tests.sh`, properties,
   golden IR/C where applicable).
4. Keep the C emitter buildable and tested; CI does not require LLVM for
   `make gate`.

## CLI and diagnostics

* `--backend=c|llvm` (default `c`, also accepted as `--backend <name>`):
  `llvm` lowers the verified bytecode directly to LLVM IR in-process and
  selects `clang`/`$LLVM_CC` only to compile that `.ll` unit and link the
  executable; `$CC` is never invoked. Unknown names are usage errors (exit 2),
  and a missing LLVM compiler is an exit-1 compile error, not a silent
  fallback. `--emit=c|ir|header|proof` remains backend-independent.
* `--emit=llvm` prints deterministic textual LLVM IR to stdout directly from
  the verified bytecode; no C emitter clang phase is used, and it never
  invokes `$CC`, `clang`, or `$LLVM_CC`, never creates output files/build
  artifacts, and rejects `-o`/`--json` (exit 2). `CC=/bin/false` and missing
  `LLVM_CC`/clang have no effect on it.
* `--lto` adds `-flto` to both compile and link for the C or LLVM tier. In
  package builds it partitions the verified module into deterministic
  per-module compilation units (source-map ownership; entry unit owns `main`
  and globals; other units declare cross-module definitions/spawn trampolines
  external), compiles each unit with `-flto` (C or direct LLVM IR), and links
  all units with full LTO bitcode/objects. `--lto` cannot combine with any
  `--emit` mode (usage error).
* `--pgo-generate <dir>` / `--pgo-generate=<dir>` adds
  `-fprofile-generate=<abs-dir>`, `-fprofile-prefix-path=<tmpdir>` on compile
  and link; the directory must already exist. Generated binaries write the
  deterministic profile `<dir>/gen.gcda` when run.
* `--pgo-use <dir>` / `--pgo-use=<dir>` requires an existing directory
  containing `gen.gcda` and adds `-fprofile-use=<abs-dir>`,
  `-fprofile-prefix-path=<tmpdir>`, and `-fprofile-correction` on compile.
  `--pgo-generate`/`--pgo-use` cannot be combined with each other, any
  `--emit` mode, or `--backend=llvm` (usage errors, exit 2).
* Flag parse/validation errors exit 2 with `lang: error: ...` on stderr;
  missing toolchains/compiler/link failures exit 1. Emitted stdout and
  generated artifacts remain deterministic.

## Determinism and cache behavior

* Default builds hash the verified encoded IR, source path, compiler/ABI/
  target, `$CC` identity/version, compile flags (including temp-dir prefix
  map), runtime include dir, and `rt.h` hash. Optional-tier cache keys add the
  backend name, LTO flag, PGO generate/use paths, and the SHA-256 of
  `--pgo-use`'s `gen.gcda`; package executable cache keys likewise include
  backend/LTO/PGO paths and the profile digest (root/dependency source and
  interface hashes keep cross-package LTO cache keys deterministic and
  invalidation-correct). Optional-tier builds never collide with default
  cached objects or executables. Direct LLVM IR text is a pure function of the
  verified module, options, and source path; repeated `--emit=llvm` runs are
  byte-identical and never touch caches.
* LTO/PGO artifacts omit DWARF (`-g0`), pass `-frandom-seed=aegir-build`, and
  apply a relative temporary-directory `-fdebug-prefix-map`; this prevents GCC
  producer/gcov stamps and LTO link-time paths from causing nondeterministic
  binaries across fresh builds, cache hits, or temp directories. Default
  builds keep `-g`/`-fdebug-prefix-map`.
* Emitted C (`--emit=c`) and IR (`--emit=ir`/`--emit=proof`) are unchanged by
  `--backend`, `--lto`, or PGO flags (those flags cannot combine with `--emit`).
  Repeated `--emit=llvm` runs produce byte-identical textual IR; repeated
  `--lto`/`--pgo-generate`/`--pgo-use` builds and cache hits produce
  byte-identical executables and identical program stdout/stderr/exit/trap
  behavior (via the normal parity gate).
* `--lto`/PGO default-off behavior and budgets: default release budgets
  (`make bench-strict`) remain measured on the unchanged `cc -O2` path; the
  optional tiers are outside default compile-time budgets and never run in
  `make gate` except targeted flag/parity/determinism tests.
* Direct LLVM IR emission is deterministic, self-contained (runtime ABI
  declarations, checked arithmetic/float/string/buffer helpers, bytecode CFG
  lowering, DWARF line metadata, and `--trap-frames` source-location calls),
  and validated by golden `tests/golden/llvm/*.ll`, unit tests, tool tests,
  and full conformance differential runs against the C backend. Package LTO
  unit splitting preserves deterministic binaries and cache hits.

## Remaining gaps

Direct x86-64/ARM64 machine-code generation, richer LLVM-native profile
formats (`-fprofile-instr-generate`/sample profiles), and whole-language
self-hosting/host-compiler removal remain deferred. Optional LTO/PGO builds
omit DWARF line tables (`-g0`); `--backend=llvm` default builds include
DWARF line metadata for `.agr` source mapping. `--backend=llvm` and
`--pgo-*`/`--lto` are `lang build` flags only; `lang run` keeps its documented
option surface.
