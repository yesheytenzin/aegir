# 0008: Backend Strategy (Default C Emitter, Optional LLVM Tiering, and Deferrals)

- **Status:** Accepted (implemented direct x86-64 Linux machine-code backend `--backend=native` with deterministic `--emit=obj|asm` and system-`ld` linking without a C compiler; direct verified-bytecode→LLVM IR lowering for `--emit=llvm`/`--backend=llvm`, deterministic LLVM IR goldens, cross-package/module LTO for package builds, and opt-in C LTO/PGO flags; ARM64 codegen, SSA/CFG IR migration, LLVM-native PGO, and full host-C-compiler retirement remain deferred)
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21 (backend-tiering implementation update recorded 2026-12-21; direct x86-64 machine-code backend update recorded 2026-12-22)
- **Feature matrix row:** `backend.native_aot`, `backend.native_machine`, `backend.direct_llvm`, `backend.cross_package_lto`, `backend.llvm_tier`, `backend.lto_pgo`, `tooling.native_emit`, `tooling.optimizer`, `tooling.runtime`, `tooling.cli_build`, `tooling.timing_json`, `tooling.fuzz_property_bench`, `security.suite`; deferred row `deferred.self_hosting`
- **Affects:** internals / CLI / runtime / IR / codegen / performance / security

## Summary

Aegir's default development path is the verified bytecode VM (`lang run`), and
its default release backend is the deterministic C11 emitter compiled by the
host C compiler (`cc -O2`) with the `librt` runtime. The typed bytecode/module
version 9 is the single semantic contract: it is verified before execution,
verified before/after every optimizer pass, and decoded with total bounds
checks. Check elision is proof-backed only; unproven/forged elision is rejected
by the verifier, and the VM keeps checked operations as defense in depth.
The direct machine-code backend (`--backend=native`) lowers verified
bytecode to baseline x86-64 Linux ELF64 machine code in-process (including
deterministic `--emit=obj|asm`) and links with the system `ld`/CRT/libc
discovery without invoking any C compiler or LLVM; it is accepted alongside
the default C path (and remains opt-in, not the default). The opt-in LLVM
backend tier (`--backend=llvm`) and deterministic `--emit=llvm` IR preview use
a direct in-process verified-bytecode→LLVM IR lowering (`src/codegen/llvm.c`)
with no C intermediate; package builds with `--lto` compile deterministic
dependency/root per-module units (C or direct LLVM IR) and link them with
full LTO bitcode/objects, and opt-in C PGO driver flags (`--pgo-generate`,
`--pgo-use`) are implemented without replacing the default C path. ARM64
direct codegen, SSA/CFG IR migration, LLVM-native PGO, and full
host-C-compiler retirement (default C path, stage0 source build, stage2
bootstrap C compile) remain
**deferred**, and no optional tier may replace the default C path without a
new RFC. This RFC freezes
[`spec/runtime.md`](../../spec/runtime.md) §12,
[`docs/internals/backend-tiering.md`](../internals/backend-tiering.md),
[`docs/internals/pipeline.md`](../internals/pipeline.md), and the compile/
runtime budgets in [`spec/budgets.toml`](../../spec/budgets.toml).

## Motivation

The production contract requires runtime speed comparable to C/Rust, compile
speed comparable to C/Go, deterministic artifacts, and preserved checks/traps.
The C emitter plus system compiler currently provides the best compile-speed
and C-runtime baseline, while the VM gives fast development checks and the
differential reference interpreter supplies an independent oracle. Adding a
heavier backend too early would duplicate lowering/verification work before
the IR shape and ownership model are frozen; making LLVM/PGO/LTO the default
would violate compile-time budgets. This RFC records the accepted tiering and
the invariants any optional backend must satisfy.

## Guide-level explanation

Use the VM for fast checks/runs and the default native path for release:

```sh
lang run prog.agr              # verified bytecode v9 on the dev VM
lang build prog.agr            # default release: deterministic C11 + cc -O2 + librt
lang build prog.agr --emit=c   # inspect deterministic generated C (no cc)
lang build prog.agr --emit=ir  # deterministic bytecode v9 disassembly
lang build prog.agr --emit=proof
lang build prog.agr --backend=native    # direct x86-64 machine code + ld (no C compiler)
lang build prog.agr --emit=obj          # deterministic ELF64 object preview
lang build prog.agr --emit=asm          # deterministic native assembly listing
lang build prog.agr --backend=llvm      # optional direct-IR LLVM tier (never default)
lang build prog.agr --emit=llvm         # deterministic direct LLVM IR (no toolchain)
lang build prog.agr --lto               # opt-in -flto compile+link (multi-unit in packages)
lang build pkg/ --lto                   # cross-package/module LTO units + link
lang build prog.agr --pgo-generate=dir  # instrumented native build
lang build prog.agr --pgo-use=dir       # profile-guided native build
```

For a program such as:

```agr
i32 main() {
    i32 x = 1;
    print_i32(x + 2); print_nl(); // expect: 3
    return 0;
}
```

both `lang run` and `lang build`/`./build/release/prog` print `3` and exit 0.
Arithmetic overflow, division by zero, bounds, contracts, and assertions trap
identically (exact `runtime error[R####]` first line, exit 101) across VM,
reference interpreter, and native; native grows source-located frames with
`-O0` or `--trap-frames`.

Options a user can rely on:

* `-O0` disables front-end passes and enables native trap-frame tracking;
  `-O1`/`-O2` (default `-O2`; `--release` implies at least `-O2`) run the
  verified optimizer; `-O3` runs the same verified passes and maps to host
  `cc -O3`.
* `--no-check-elision` disables proof-backed identity/overflow/division/bounds
  elision while retaining folding/DCE/inlining; `--trap-frames` emits frame
  tracking and disables small-function inlining for exact frames.
* `--backend=c` (default) selects the deterministic C emitter with host
  `cc`/`$CC`; `--backend=native` selects the direct x86-64 machine-code
  backend (deterministic ELF64 emission plus system `ld` linking; never
  invokes `cc`/`gcc`/`clang`/LLVM, works with `CC=/bin/false` and without a C
  compiler on `PATH`; unsupported hosts/missing `ld`/CRT/`librt.a` are clear
  exit-1 diagnostics); optional `--backend=llvm` lowers the same verified
  `BcModule` directly to textual LLVM IR in-process and compiles/links that
  IR with `clang`/`$LLVM_CC` (never `$CC`). Unknown backend names are usage
  errors (exit 2); a missing LLVM compiler/linker is exit 1.
  `--emit=c|ir|header|proof|cfg|obj|asm` never invokes a C compiler and
  cannot combine with `-o`/`--json` (`obj`/`asm` use the in-process native
  emitter, no external tool); `--emit=llvm` prints deterministic textual LLVM
  IR directly from the verified bytecode (all bytecode ops/runtime ABI/traps/
  contracts/exceptions/globals/drop/slices/pointers/concurrency/builtins/
  extern/export/DWARF line metadata/`--trap-frames` locations), never invokes
  `$CC`/clang/`$LLVM_CC`, and cannot combine with `-o`/`--json`.
* `--lto` (off by default) adds host `-flto` to compile and link (C and LLVM
  tiers) and cannot combine with `--backend=native`. Package builds split the
  verified module into deterministic per-module compilation units (C or direct
  LLVM IR; entry unit owns `main`/globals and other units declare cross-module
  symbols/spawn trampolines) and link all units with full LTO bitcode/objects.
  `--pgo-generate=<dir>` (compile/link `-fprofile-generate=<dir>`) and
  `--pgo-use=<dir>` (compile `-fprofile-use=<dir>`, `-fprofile-correction`,
  requiring `<dir>/gen.gcda`) are opt-in C-backend-only PGO flags; they reject
  `--emit=*`, conflict with each other, require an existing directory, and
  reject `--backend=llvm`/`--backend=native` (usage errors, exit 2). Optional
  LTO/PGO builds omit DWARF (`-g0`) and use `-frandom-seed`/relative
  debug-prefix maps for byte-reproducible artifacts across fresh and cached
  builds; default builds keep `-g`.
* `-v`/`-v --json` exposes deterministic stage timings and final-module
  elided/retained overflow/division/bounds counts; optimizer pass failures are
  fail-closed internal `E0000` diagnostics naming phase/pass/function.
* Direct ARM64 codegen, SSA/CFG IR migration, and LLVM-native PGO profile
  formats are not available and never run on the default path; the direct
  x86-64 machine-code backend, direct verified-bytecode→LLVM IR lowering, and
  cross-package/module package LTO are implemented opt-in tiers, and the
  optional append-only flags are additive and disabled by default. Full
  host-C-compiler retirement (default C backend, stage0 source build from
  `src/`, stage2 bootstrap C compile) remains deferred; the direct backend
  removes the C compiler from `--backend=native` builds (and the stage0→stage1
  bootstrap build) as far as feasible today.

## Reference-level specification

### Accepted current semantics

Normative rules: [`spec/runtime.md`](../../spec/runtime.md) §12.1–§12.10,
[`spec/03-types.md`](../../spec/03-types.md) §03.20,
[`spec/08-errors.md`](../../spec/08-errors.md) §08.2/§08.8,
[`docs/internals/abi.md`](../internals/abi.md), and
[`docs/internals/backend-tiering.md`](../internals/backend-tiering.md).
CLI options are in [`docs/reference/cli.md`](../reference/cli.md); bytecode
version 9 and runtime ABI 7 are recorded in
[`spec/version.md`](../../spec/version.md) §V.1.

1. **Pipeline and CLI.** `lang check` stops after semantic analysis. `lang
   build` lowers the typed AST to the typed module/bytecode version 9, verifies
   it (`bc_verify`; failure is `E0000`), optimizes at level ≥1 (default `-O2`;
   `--release` implies `-O2`; verifier before and after every pass), emits
   plain deterministic C11 with `#include "rt.h"` and `_Static_assert` layout
   checks, compiles with the host C compiler via `fork`/`execvp` explicit argv
   (`cc -std=c11 -O<N> -g -Wall -Wextra -Werror ...`, `-I<runtime-dir>`,
   `-fdebug-prefix-map=<tmpdir>=aegir-build`, `-c`; no shell), links with
   prebuilt `librt.a` (or source fallback), `-pthread`, and any `--link`
   inputs (repeatable ≤16) in a second explicit-argv invocation, and
   atomically installs the executable (temp output + rename). Default output
   is `build/<config>/<stem>` (`debug` for `-O0`, otherwise `release`) or
   `-o <path>`. `lang run --release` builds through this pipeline into a
   temporary directory, runs it, forwards exit status, and cleans up.
   Observables (stdout bytes, stderr bytes, exit code) must agree across VM,
   reference interpreter, and native, except the documented VM/reference
   `R0005` limitation for `extern "C"` calls. `--backend=native` replaces C
   emission/`cc` with direct in-process ELF64 x86-64 machine-code emission
   (`emit_native_object`/`native_x64`) and system-`ld` linking (CRT/libc/
   libpthread discovery, `--build-id=none`, stable staged object basename,
   explicit argv, no shell); `--link` inputs are passed to `ld`, `librt.a` is
   required, `--lto`/`--pgo-*` are rejected (exit 2), and neither codegen nor
   linking invokes a C compiler/LLVM. `--emit=obj`/`--emit=asm` produce the
   deterministic ELF64 object/textual section-symbol-relocation listing, and
   the single-file/package cache keys include the native backend identity
   without `$CC --version`.
2. **Bytecode/IR and verifier.** Bytecode v9 uses magic `AGRM`, version `9`,
   24-byte instruction records (`op`, operand, `imm`, line, col), function
   names/flags (`BC_FUNC_EXTERN`, `BC_FUNC_EXPORT`), and 14 builtin type
   descriptors plus user struct/enum/array/reference types. The verifier
   validates builtin/user type shapes, function names/flags, extern FFI
   signature shape, defined-code presence, parameter/local types, instruction
   operand/imm ranges and opcode type rules, CFG stack-depth/type consistency,
   terminators/returns, `spawn` target/argument/Send shape, reference/`&mut`
   requirements, and module decode bounds/limits on arbitrary byte input
   (trailing-byte rejection, string/name limits). Disassembly (`ir version 9
   ...`, `%04u: <op> <operand> <imm> @<line>:<col>`) is deterministic and
   golden-tested. The current IR is a verified stack-machine CFG (not SSA and
   without global analyses); moving to an SSA/CFG IR and adding range/flow/
   alias analyses is future Phase 2 work requiring its own RFC/spec changes if
   observable IR/bytecode versioning changes.
3. **Optimizer and proof-backed elision.** Passes: reachability cleanup/DCE;
   small-function inlining (direct calls to non-extern, non-recursive callees
   with ≤64 instructions and ≤32 locals when the caller remains ≤4096
   instructions and ≤512 locals; disabled under `--trap-frames`); verified
   module rounds (at most 8) covering peephole constant folding/copy reduction
   (only non-trapping operations; signed overflow/div/mod/out-of-range shift
   traps preserved; float IEEE NaN/-0/inf/division-by-zero semantics preserved
   and float identities never elided), integer identity/annihilator elision
   when check elision is enabled, local constant/copy forwarding and scalar
   replacement, and DCE. Proof-backed check elision (disabled by
   `--no-check-elision`) runs bounded range/flow analysis over signed/unsigned
   intervals through locals, stack values, casts, arithmetic, bitwise/shift
   operations, comparisons, branch refinements, and fixed-array accesses;
   only proven-safe signed overflow/division and in-bounds array accesses are
   rewritten (`BC_OPF_NOCHECK`, `BC_ARRAY_GET_NC`/`BC_ARRAY_SET_LOCAL_NC`).
   The verifier re-runs `bc_analyze_checks` for any flagged/`*_NC` function and
   rejects unproven/forged elision (`E0000`). Unproven operations keep checked
   runtime helpers/traps; the VM executes checked operations as defense in
   depth; contracts always remain runtime-checked. Analysis capacity is bounded
   (128 locals, 64 stack slots, 2,000,000 state cells, bounded fixpoint
   iterations); over-limit functions keep all checks. Final-module elided/
   retained counts are exposed by `lang build -v` and `-v --json`.
   Expensive passes (loop-invariant code motion, broader cross-function
   inlining, SSA GVN, auto-vectorization, slot-capacity elision across
   aggregate alias state) are deferred.
4. **Default backend and optional tiers.** Tiers are: dev VM (default for
   development); C emitter with host `cc -O2`/`--release` (**default release
   backend**); C emitter `-O3` (supported host optimization); optional direct
   verified-bytecode→LLVM IR backend `--backend=llvm` and in-process
   deterministic `--emit=llvm` IR emission (never default, no C intermediate;
   `--emit=llvm` needs no toolchain and `--backend=llvm` compiles/links the
   emitted IR with `clang`/`$LLVM_CC`); optional `--lto` (host `-flto`, with
   deterministic per-module compilation units for package builds) and C-only
   PGO (`--pgo-generate=<dir>`, `--pgo-use=<dir>`; opt-in, off by default);
   direct x86-64 machine-code generation (`--backend=native`; accepted,
   opt-in) and ARM64 direct codegen (deferred, highest cost). Any
   non-default backend/tier must: (a) consume the same verified `BcModule`
   after verified optimizer passes; (b) re-run the IR verifier and preserve
   checked helpers/traps for every unproven operation, emitting proof-backed
   `BC_OPF_NOCHECK`/`*_NC` only when the verifier accepted the proof bits;
   (c) emit deterministic artifacts/symbol names and pass
   VM/reference/native parity and trap-preservation suites (including goldens
   where applicable); (d) keep the C emitter buildable and tested — CI/`make
   gate` must not require LLVM. The direct LLVM IR emitter translates verified
   stack/CFG bytecode to deterministic textual LLVM IR (runtime ABI calls,
   checked helpers/traps, contracts/exceptions, globals/drop, slices/pointers,
   concurrency, builtins, extern/export symbols, DWARF line metadata, and
   `--trap-frames` source locations) and is excluded from default compile
   budgets. The C emitter remains the default and artifact-diff reference.
   LTO/PGO driver flags keep deterministic emitted artifacts and the same
   verification pipeline; package LTO partitions dependency/root modules into
   deterministic units with cross-module symbol/global/spawn resolution;
   cache keys include backend, LTO, PGO directory paths, and `--pgo-use`
   profile SHA-256; they are never default and not needed for the gate.
5. **Trap semantics, frames, layout, determinism, caches.** Traps flush stdout,
   write the exact `runtime error[R####]` first line (and deterministic
   Aegir frames when tracking is active: VM/reference always; native `-O0` or
   `--trap-frames`; optimized fast builds print the exact first line only),
   and exit 101. Runtime ABI is `AEGIR_RT_ABI_VERSION = 6`; generated C and
   `librt` assert matching ABI/layout via `_Static_assert`/`rt_abi_check`.
   Emitted C/IR ordering is deterministic with no timestamps, absolute source
   paths, or random names; `-fdebug-prefix-map` keeps debug info reproducible.
   Single-file object caching and package executable/interface/IR/
   monomorphization caching are content-addressed with compiler/IR/ABI/target/
   flags/compiler-identity/`$CC`/`rt.h`/source inputs, `O_NOFOLLOW` bounded
   verification, atomic writes, and corrupt/symlink rebuild (RFC
   [0007](0007-packages-separate-compilation.md)). `--emit=proof` emits a
   deterministic JSON proof-carrying IR certificate with the encoded-module
   SHA-256 and per-elided-site records
   ([`spec/tooling.md`](../../spec/tooling.md) §17.10).
6. **Performance and compile budgets.** The runtime library initializes no
   VM/global loop and no hidden startup allocation; stdout writes are
   unbuffered and serialized per call; single-threaded programs initialize
   only what they use. The default allocator path is lock-free with atomic
   counters (mutex-serialized when hooks are installed); emitter fusion,
   delayed loop-widening check elision, and div/mod result ranges landed with
   trap-parity coverage. `make bench` enforces transitional regression ceilings
   and reports strict gaps; `make bench-strict` enforces production targets
   (runtime within 1.10× C `-O2` and 1.15× Rust `-O` in
   [`spec/budgets.toml`](../../spec/budgets.toml), plus hello/stdlib/medium/
   cached/incremental/generic/10-dependency-package-DAG compile, startup, and
   binary-size budgets, and the expanded JSON/drop/generic-map corpus) and
   runs in `make gate`/CI. Optional LTO/PGO/clang tiers remain opt-in and are
   excluded from default budgets; any future work must not weaken checks or
   determinism.

7. **Direct machine-code backend (`--backend=native`).** Lowers the same
   verified/optimized `BcModule` directly to baseline x86-64 (SSE2, SysV
   AMD64 ABI) machine code and an ELF64 relocatable object in C
   (`src/codegen/emit_native.c`, `src/codegen/native_x64.c`) without a host C
   compiler, assembler, or LLVM. Every accepted bytecode v9 opcode is lowered:
   checked/unchecked integer arithmetic and trap/overflow/division checks,
   floats with canonical NaN/division semantics, casts, aggregates/arrays/
   enum layouts and recursive boxes, strings/interpolation/format specs,
   slices/pointers, globals/drop, contracts, typed exceptions, concurrency
   opcodes/builtins (spawn trampolines, channels/mutex/atomics payloads,
   select/scope/tasks), trap frames/locations (`rt_native_frame_enter`/
   `leave`/`set_loc`), and extern/export symbols. Calling convention and
   layout match the C ABI (`docs/internals/abi.md`) for FFI/export interop.
   Linking uses system `ld` with discovered CRT objects, dynamic linker, and
   libc/libpthread (no `cc`/`gcc`/`clang`); `CC=/bin/false` and a
   C-compiler-free `PATH` work; missing linker/CRT/libc/`librt.a` and
   unsupported hosts (non-x86-64 Linux) report explicit exit-1 diagnostics.
   Output is deterministic (fixed encodings/section/symbol ordering, no
   timestamps/temp paths, `--build-id=none`, stable `gen.o` staging) across
   fresh and cached builds; `--emit=obj|asm` are deterministic inspection
   modes. The backend is opt-in; ARM64 direct codegen remains deferred.

### Deferred items and open policy decisions

Explicitly **not implemented/accepted** today: ARM64 direct machine-code
generation, SSA/CFG IR migration and expensive global analyses,
cross-package inlining/LTO beyond the accepted package unit partition/link,
LLVM-native PGO/sample-profile formats, translation validation of every
IR/optimizer transformation, distributed/remote caches, and full-language
self-hosting/full host-C-compiler retirement. The direct x86-64 machine-code
backend (`--backend=native`, `--emit=obj|asm`), direct verified-bytecode→
LLVM IR lowering (`--emit=llvm`, `--backend=llvm`), cross-package/module
package LTO, and opt-in C LTO/PGO flags (`--lto`, `--pgo-generate`,
`--pgo-use`) **are implemented** and documented in
[`backend-tiering.md`](../internals/backend-tiering.md) and CLI docs;
`deferred.self_hosting` now retains only full-language self-hosting, full
host-C-compiler retirement, and ARM64 direct codegen, while
[`spec/00-overview.md`](../../spec/00-overview.md) §00.6 likewise lists ARM64
direct codegen, aggressive optimizations/SSA passes, and distributed/remote
caches; the default C backend, stage0 source build, and stage2 bootstrap C
compile still require a host C compiler. The production scope's explicit
post-1.0 deferrals also include tracing GC (RFC
[0001](0001-ownership-lifetimes-drop.md)), macros (rejected in RFC
[0005](0005-generics-traits.md)), and advanced concurrency syntax/traits/
thread-local state/stackful preemption/pointer lock-free nodes (RFC
[0006](0006-concurrency.md)), none of which may be introduced by a backend
change. Policy decisions requiring maintainer sign-off before future RFCs:

* Whether/when to add direct ARM64 machine-code lowering (trigger criteria,
  verification/trap-layout obligations, self-hosting budgets). The accepted
  direct x86-64 backend emits deterministic ELF64 and links with system
  `ld`/CRT/libc without a C compiler; the accepted direct LLVM IR lowering
  keeps deterministic textual IR, complete runtime ABI/trap/exception/drop/
  pointer/concurrency lowering, DWARF line metadata, and `--trap-frames`
  source locations.
* Whether to add LLVM-native PGO profiles/sample profiles or cross-package
  inlining beyond the accepted package `--lto` unit partition/link (profile
  format/reproducibility policy, cache interactions, default budgets).
  Accepted C PGO flags omit DWARF to keep artifacts reproducible across caches
  and temp directories; debugger sessions use default C or direct-LLVM tier
  builds.
* ARM64 direct codegen trigger criteria and verification/trap-layout
  obligations (x86-64 Linux direct codegen is now accepted; ARM64 hosts
  return an explicit unsupported-host diagnostic). Full host-C-compiler
  retirement remains gated on the default C backend, stage0 source build, and
  stage2 bootstrap C compile as documented in `spec/bootstrap.md` §19.5–§19.6.
* SSA/CFG IR migration and bytecode version bump (cache/artifact invalidation,
  golden updates, verifier/optimizer proof obligations, and translation
  validation scope for optimizer transformations).
* Benchmark tolerance governance for `make bench-strict` and any expanded
  benchmark corpus (Phase 2 item 6: recursion/tail calls, structs/arrays,
  hashing, strings, allocation/collections, generics, threads/channels, FFI,
  startup, binary size).

## Proof obligations and tests

Invariants: the verifier runs before execution, before/after every optimizer
pass, and on untrusted bytecode; checker elision is proof-backed and rechecked
by the verifier; traps/contracts/checks are preserved; emitted C/IR and caches
are deterministic; VM, reference interpreter, and native agree on stdout,
stderr, traps, and exit codes (except `R0005` in VM/reference); optional
backends cannot bypass verified IR; no check is disabled for speed.

* Engine parity/optimizer: `tests/run-tests.sh --ref --native` runs all
  conformance programs across VM/reference/native, and
  `tests/run-tests.sh --ref --native --backend native` runs the same matrix
  through the direct machine-code backend;
  `tests/optimizer/run-optimizer-tests.sh` compares VM/reference/native
  `-O0`, `-O2`, `-O2 --no-check-elision`, and `-O2 --trap-frames` fixtures
  for output and trap/frame parity; `tests/golden/check-goldens.sh` checks
  deterministic C/IR/CFG/LLVM IR goldens; `tests/tools/run_pkg_lto_tests.py`
  validates cross-package multi-unit LTO builds, deterministic binaries/cache
  keys, and multi-module symbols; `tests/properties/run-properties.sh` runs
  typed differential properties; `tests/mutation/run-mutation-tests.sh` checks
  trap/source/diagnostic mutants.
* Direct native backend: `tests/tools/run_native_backend_tests.sh` proves
  `CC=/bin/false`/no-compiler-`PATH` builds, fake `cc`/`gcc`/`clang` wrappers
  are never invoked, deterministic ELF64 objects/asm/executables fresh and
  cache-hit, ELF magic/readelf headers, full native conformance parity,
  FFI/export `--link` interop, package builds, and linker/librt/conflict/
  unsupported-host diagnostics; `tests/conformance/runtime/native_backend_features.agr`
  exercises globals, contracts, slices, structs/drop, enums/match, exceptions,
  strings/interpolation, floats, and concurrency across VM/reference/C/native.
* Verifier/optimizer/unit/fuzz: host unit tests cover bytecode v9 codec,
  verifier/analyzer/optimizer accounting and direct LLVM emitter
  determinism/opcode/split-unit coverage; `fuzz_bytecode_load` and
  `fuzz_verify_ir` fuzz decoding/verification; `tests/optimizer` fixtures
  include invalid/elision/aggregate/array/float trap cases; `--emit=proof`
  and `--emit=c|ir|llvm` are covered by `tests/tools/run_tool_tests.sh`,
  `tests/golden/`, `tests/debug/run-debug-tests.sh`, and
  `tests/security/run_security_tests.py` (emitted-C injection/safety).
* Caches/reproducibility: `tests/tools/run_native_cache_tests.py`,
  `tests/tools/run_pkg_cache_tests.py`, `tests/tools/run_pkg_phase3_tests.py`
  cover cache keys/invalidation/corruption/concurrency/determinism;
  `tests/release/run_release_tests.sh` and `scripts/release.sh --dry-run`
  check reproducible artifacts/provenance.
* Sanitizers/gates/benchmarks: `make CONFIG=asan test`, `make tsan-test`,
  `make security`, `make verify`, `make bench`, and `make bench-strict`
  (wired into `make gate`/CI) cover memory/concurrency/security/performance;
  the complete matrix and commands are in
  [`unsafe-audit.md`](../internals/unsafe-audit.md) §"Phase 0 safety baseline".

## Alternatives considered

* **Make LLVM the default backend** — rejected: high compile-time cost and a
  hard toolchain dependency violate C/Go-like compile budgets and the default
  gate; LLVM remains an opt-in peak-hot-code tier at most.
* **Direct x86-64/ARM64 codegen now** — x86-64 Linux direct codegen is now
  accepted (`--backend=native`) to remove the host C compiler from the
  direct build/link and stage0→stage1 bootstrap path with deterministic
  ELF64 output; ARM64 remains deferred because of implementation and
  maintenance cost. The default C backend still provides host optimization,
  portability, and DWARF debugger support.
* **Enable PGO/LTO by default** — rejected: non-deterministic profiles and
  longer builds; users can emit C and use host toolchain optimization, or use
  a future explicitly opted-in flag.
* **A different IR per backend** — rejected: every backend consumes the same
  verified bytecode/IR and re-runs verification, preserving one semantic
  contract and trap/parity suites; the direct LLVM emitter lowers that IR
  in-process rather than adding a C intermediate.
* **Turn on aggressive SSA/vectorized optimizations before Phase 2** —
  rejected: semantics/ownership rules and IR shape must stabilize first; the
  current verified cheap optimizer plus host C compiler meets the baseline,
  and new passes need proof/equivalence obligations.
* **Remove the VM/reference interpreter to reduce maintenance** — rejected:
  the VM is the fast dev path and the reference interpreter is the independent
  parity oracle; both stay required gates.

## Compatibility and migration

`--backend=c`, opt-in `--backend=native`, and opt-in `--backend=llvm` are the
accepted backend names; unknown backends remain usage errors (exit 2).
`--emit=obj`/`--emit=asm` and `--emit=llvm` are additive emit modes alongside
`c|ir|cfg|header|proof`; `--emit=llvm` uses the direct in-process
bytecode→LLVM IR lowering; `--lto` (including cross-package/module package
units), `--pgo-generate=<dir>`, and `--pgo-use=<dir>` are opt-in build flags
(default path unchanged). Bytecode
v9 and runtime ABI 7 are versioned; future non-additive IR/ABI changes bump
versions, invalidate content-addressed caches/artifacts, and require
recompilation—documented in `CHANGELOG.md` and
[`spec/version.md`](../../spec/version.md) §V.1. Generated C/IR text,
diagnostic wording, and compiler internals are not stable API; golden
snapshots detect unintended drift
([`docs/reference/stability.md`](../reference/stability.md)). CLI options
(`-O0`–`-O3`, `--release`, `--emit`, `--trap-frames`, `--no-check-elision`,
`--link`, `-v`, `--json`, `--emit=llvm`, `--backend=llvm`, `--lto`,
`--pgo-generate`, `--pgo-use`) are additive/stable-tier; any further
`--backend` or PGO/LTO flag requires its own RFC, spec/CLI/docs updates,
deterministic-artifact rules, and migration notes. ARM64 direct codegen
remains deferred and is not an accepted flag; the default C path stays
whole-program deterministic C, while the direct x86-64 machine-code backend,
direct LLVM IR lowering, and package LTO are additive opt-in tiers. Emitted
C/IR/LLVM text remain compatible with prior M2–M5 builds after
version-matched recompilation per
[`spec/compatibility.md`](../../spec/compatibility.md) §20.
