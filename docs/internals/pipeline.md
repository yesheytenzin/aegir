# Aegir M5 compiler pipeline

This page explains how an M5 `.agr` source file (or package) becomes observable
program behavior: the stages, module boundaries, IR/bytecode v9, native C and
direct machine-code backends, runtime, toolkit, and caching. The normative details live in
[`spec/runtime.md`](../../spec/runtime.md) §12,
[`spec/modules.md`](../../spec/modules.md) §14,
[`spec/packages.md`](../../spec/packages.md) §15,
[`spec/tooling.md`](../../spec/tooling.md) §17, and
[`spec/stdlib.md`](../../spec/stdlib.md) §18; this page explains how the
implementation is organized.

## Invariants

* Deterministic diagnostics and output for a given input/version.
* No undefined behavior in well-typed programs; runtime checks trap with
  registered codes and source-located frames.
* Well-typed programs agree across the dev VM, the Python reference
  interpreter, the native C backend, and the direct machine-code backend
  (`--backend=native`; stdout, trap report, exit code).
* Bytecode is decoded/verified before execution; untrusted source/bytecode/
  manifest/lock parsing is bounded and total.
* No shell invocation: subprocesses (`cc`, `ld` for `--backend=native`,
  optional solver, bench tools) use `fork`/`execvp` with explicit argv.
* The direct native backend (`--backend=native`) lowers verified bytecode to
  deterministic x86-64 or ARM64 ELF64 machine code and links with `ld`/CRT/libc without
  invoking a C compiler; default builds keep the deterministic C emitter.

## Frontend: package, modules, lex, parse, sema

```text
entry .agr or lang.toml
  │  [driver/pkg] manifest/lock/resolver/features/vendor/cache key
  ▼
[driver/frontend] module loader
  │  stdlib/prelude auto-import; entry-relative / stdlib / dependency roots
  │  cycle detection (E0340), missing (E0341), per-module parse+sema into
  │  one shared Program (single namespace; duplicates E0302)
  ├─ [lexer/lexer] bytes → tokens (51 keywords incl. import for loop do defer goto trait impl drop unchecked const global pub f32 f64 fn throw try catch async select scope)
  ├─ [parser/parser] tokens → AST (arrays, generics/bounds, traits/impls, method calls, slices/pointers, error values, for, strings, assert, select/scope/async)
  └─ [sema/sema] types/builtins (82), generics monomorphization incl.
                 function-value/closure types and monomorphization
                 (E0342/E0370/E0410/E0411), handle payload instantiation,
                 traits/impls/bounds/coherence/static dispatch (E0362-E0367/E0419-E0424),
                 arrays (E0343/E0344), calls/control flow/contracts (E0333),
                 throw/try/catch and may_throw effect pass (E0369),
                 FFI (E0330), Send/spawn/scoped borrows (E0331/E0332),
                 select/orderings (E0372/E0373), borrow/move rules,
                 pub visibility/module-private E0371, main check
```

The module loader runs before lowering and collects every declaration into a
single `Program`; imports are resolved once per source identity and the
prelude is loaded from `stdlib/prelude.agr` (or `$AEGIR_STDLIB`) unless it is
already the entry. Packages configure include roots, compiler-version checks,
features (`--features`), lock verification (`--locked`), vendor preference,
and offline mode; registry fetches use strict protocol-v1 index metadata,
HTTPS/TLS (optional CA pin/bearer auth), cache `.sha256` sidecars, offline
locked-tree verification, and atomic rollback; no package code or build
scripts/hooks are ever executed (`build`/`scripts`/`hooks` keys/tables are
`E0345`).

Compile-path lookups stay deterministic and linear-scan-free on hot paths:
sema indexes source type/function/template names and monomorphized
struct/enum/function instances in open-addressing tables keyed by name or
`(template, type-args)` while preserving first-declaration and reuse
semantics; scopes above 12 entries maintain a per-scope identifier hash index
that preserves lexical shadowing and reverse declaration order. Source line
tables are built with `memchr` and a single exact allocation (retaining
BOM/CRLF/trailing-newline positions). Phase 3 item 3 still tracks parser/lexer
throughput, arena/interner churn, and generic body-clone/typecheck caching.

## IR, optimizer, bytecode v9

```text
typed AST
  [ir/lower]   → BcModule v9 (type table incl. Option/Result/Error/generic instances, slice/pointer kinds,
                 globals table/flags/init-fini indices and array types, function name table,
                 module/block constants folded to literals, static/runtime globals,
                 line/column tables, contract check descriptors, extern decls,
                 string/buffer/array/layout metadata, function value/closure metadata (TY_FN, make_closure/call_fn),
                 inline throw/try cleanup handlers with throw/exc_check/exc_take/zero)
  [ir/cfg]     → verifier-checked CFG/SSA view of verified bytecode: basic blocks,
                 successors/predecessors, reverse postorder, immediate dominators,
                 natural loops, SSA versions/phis/use counts/const-copy facts for
                 non-escaped scalar Copy locals (bounded; `--emit=cfg`)
  [ir/optimize] → verified passes (SSA constant propagation and dead-store
                 elimination, small-function inlining, constant folding,
                 DCE, local copy/scalar replacement, proof-backed check
                 elision; exception-containing functions are conservatively
                 skipped) when -O1+ and not disabled; module verification runs
                 before/after every pass and fails closed with E0000 context;
                 CFG/SSA is rebuilt and structurally verified around SSA rewrites
  [ir/verify]  → module invariants: function/type indices, CFG targets,
                 abstract stack, local/field indices, string/type refs, call
                 arity/type signatures, extern/contract shapes, exception
                 operands/handler stack consistency
  [ir/bytecode] → deterministic encoder/decoder/disassembler (`AGRM`, v9);
                 decode is bounds-checked/total; disassembly `ir version 9`
```

`aegir check` stops after sema. `aegir run` builds/verifies the module and runs
the VM; `aegir verify` extracts obligations from contracts before lowering
(§13); `aegir build` emits native C (or IR/C/CFG from `--emit`).

## Native backend

`[codegen/emit_c]` lowers verified IR to C11 with `#line` directives and
runtime calls (`ag_fn_N`, `ag_ty_N`, `ag_lN`, literal byte arrays, `_Static_assert`
layout checks). `[driver/driver]` invokes `cc`/`$CC` with explicit argv
(`-std=c11 -Wall -Wextra -Werror`, `-g` or `-g1`, normalized `-ffile-prefix-map`,
config sanitizer flags, link inputs) into an atomic temp output, then installs
the binary. For non-package builds, verified/optimized encoded IR plus
compiler/toolchain/flags/runtime-header hashes key a content-addressed object
cache (`<cwd>/build/<config>/cache/<key>.{o,meta}`, override `LANG_CACHE`):
hits skip C emission and `cc -c`, then link the verified object fresh and
atomically install it; misses compile and store atomically. Large programs are
divided into units of neighbouring functions (`build_size_split_plan`), each
declaring only the names its own text mentions, and compiled by up to `-j`
child processes; each unit object has its own cache entry, keyed by its C text.
`AEGIR_C_UNIT_CODE=<instructions>` lowers the unit size for tests. Within a
function, pure operations become typed C expressions and calls, traps and
memory effects become statements with single-assignment temporaries, in bytecode
order. Runtime
`[runtime/rt.c]` implements traps, printing, allocation/string/buffer
primitives, threads/channels/mutex/atomics, threaded exception state and throw-site frame snapshots (`rt_exception`/`rt_exc_*`/`rt_exc_frames`, `rt_thread_*` exception transfer for join/await/scope/detached `R0015`), generic payload/select/scope/task/wait/wake runtime entry points, tracked closure-environment/box allocation, float/add IEEE helpers, and trap frames (ABI version 7).

## Toolkit and verification

| Component | Role |
|---|---|
| `src/tools/fmt.c` | Lexer-driven canonical formatter (comment/trivia preserving, idempotent, width-aware, LSP shared API). |
| `src/tools/lint.c` | Typed-AST lint rules `W0101`–`W0106`, suppression `W0199`, deprecation `W0200`, structured fixes shared with `aegir fix`/LSP code actions. |
| `src/tools/doc.c` | Parses `//` doc comments, generates/checks `docs/reference/stdlib`, validates completeness/tags. |
| `src/tools/testcmd.c` | Self-describing test runner, docs extraction (`--docs`), timeouts/isolation/JSON. |
| `src/tools/lsp.c` | JSON-RPC 2.0 stdio server over public compiler APIs; in-memory buffers, UTF-16 diagnostics, hover/def/completion/symbols/format/fixes. |
| `src/tools/pkg.c` | Manifest/lock/resolver/vendor/cache and package CLI commands. |
| `src/common/sha256.c` | Self-contained SHA-256 for lock/vendor/cache integrity. |
| `stdlib/` | In-language stdlib + prelude; compiled by the same frontend. |
| `src/verify/` | Contract obligation extraction, built-in/external solver, waivers, proof cache/reports. |

## Configuration, caching, and reproducibility

* `lang.toml`/`lang.lock` (when present) define name/version/entry/dependencies/
  features and highest-wins/path resolution; the lock records resolved paths,
  versions, feature sets, and SHA-256 hashes of dependency contents.
* Package cache keys include compiler version, profile/optimization flags,
  target, resolved source identity, and all transitive dependency hashes/
  features; single-file object keys include encoded optimized IR + source
  location data, compiler executable identity/build-id/version/IR/ABI/target,
  host `$CC` identity/version and compile flags, runtime include path, and
  `rt.h` content. Lookup verifies stored metadata/SHA-256 with `O_NOFOLLOW`,
  refuses
  symlinks, and deletes corrupt entries; writes are atomic (unique temp +
  rename). `--no-cache` bypasses reads/writes and `--emit` never caches.
* Tiered compilation is not implemented in M5: default compilation is
  whole-program per invocation (one frontend/IR/C emission unit); opt-in
  package `--lto` builds partition the verified module into deterministic
  per-module compilation units (C or direct LLVM IR) and link them with full
  LTO bitcode/objects. Incremental reuse is at the cache level: package
  executable cache (`spec/packages.md` §15.4) and single-file object cache
  with fresh link (`spec/tooling.md` §17.11).
* Emitted C/IR ordering is deterministic for identical options/inputs; native
  binaries are reproducible with `-fdebug-prefix-map`.

## Tests and gates

* `make unit` — host unit tests (including manifest/lock/SHA-256/LSP/frontend
  helpers, bytecode v9, CFG/SSA structural validation and malformed-view
  rejection, optimizer, solver).
* `make spec-check` — feature/grammar/keyword/builtin/diagnostic/trap/warning
  budgets, docs anchors, deferred probes, docs-mode check.
* `make CONFIG=<cfg> test` — spec-check, VM/reference/native parity, FFI,
  goldens, properties, verify, security, debug, examples, stdlib DAG,
  `aegir test` stdlib/conformance/`--docs`, `aegir doc --check`, fmt/lint corpus,
  tool/package/native-cache/LSP/tree-sitter suites.
* `make CONFIG=tsan tsan-test`, `make CONFIG=release fuzz`, `make bench`,
  `make gate`/`scripts/ci-local.sh`, and `scripts/release.sh --dry-run` cover
  concurrency, fuzz smoke, benchmarks/compile budgets, the full mirror, and
  release artifacts.

## Deferred beyond M5

See `spec/00-overview.md` §00.6 and the `deferred.*` rows in
`spec/features.toml`: (the direct x86-64/ARM64 machine-code backend `--backend=native`/`--emit=obj|asm`, direct verified-bytecode→LLVM IR lowering for `--emit=llvm`/`--backend=llvm` with opt-in clang/llc/LTO toolchain use, cross-package/module package LTO, and opt-in C LTO/PGO flags are accepted), full host-C-compiler retirement (default C backend/stage0 source build/stage2 bootstrap C compile), generic collections of non-Copy types, runtime iterators/operators, user-defined/generic exception types, trait objects/dynamic dispatch/blanket impls and unsupported higher-order HKT forms (associated types, generic traits and `From`, practical higher-kinded constructor parameters, inherent methods, first-class function values/closures/lambdas, Option/custom `?` with `From` error conversion, and cross-thread exception propagation/backtraces are accepted), destructors/allocator interfaces, custom/non-C calling-convention FFI (pointer/slice/string/callback/ownership C FFI is accepted under `unchecked`), forced preemption of pure-compute task loops, distributed/remote caches, publisher/advisory registry APIs beyond protocol v1, external package code/build hooks, and self-hosting beyond the M0 bootstrap lane. LSP
features listed as
deferred in `spec/tooling.md` (rename/refactor across workspace, semantic
tokens push, code lenses) are not implemented.
