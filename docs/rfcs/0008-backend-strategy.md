# 0008: Backend Strategy (Default C Emitter, Optional LLVM Tiering, and Deferrals)

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `backend.native_aot`, `tooling.optimizer`, `tooling.runtime`, `tooling.cli_build`, `tooling.timing_json`, `tooling.fuzz_property_bench`, `security.suite`; deferred row `deferred.self_hosting`
- **Affects:** internals / CLI / runtime / IR / codegen / performance / security

## Summary

Aegir's default development path is the verified bytecode VM (`lang run`), and
its default release backend is the deterministic C11 emitter compiled by the
host C compiler (`cc -O2`) with the `librt` runtime. The typed bytecode/module
version 9 is the single semantic contract: it is verified before execution,
verified before/after every optimizer pass, and decoded with total bounds
checks. Check elision is proof-backed only; unproven/forged elision is rejected
by the verifier, and the VM keeps checked operations as defense in depth.
Optional LLVM IR lowering, PGO/LTO driver flags, and direct x86-64/ARM64
codegen are **design-only/deferred** and none may replace the default C path
without a new RFC. This RFC freezes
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
* `--backend=c` is the only backend; unknown backend names are usage errors
  (exit 2). `--emit=c|ir|header|proof` never invokes `cc` and cannot combine
  with `-o`/`--json`.
* `-v`/`-v --json` exposes deterministic stage timings and final-module
  elided/retained overflow/division/bounds counts; optimizer pass failures are
  fail-closed internal `E0000` diagnostics naming phase/pass/function.
* LLVM, first-class PGO/LTO flags, and direct machine-code backends are not
  available and never run on the default path; PGO/LTO can already be done
  manually by emitting C (`--emit=c`) and using the host toolchain.

## Reference-level specification

### Accepted current semantics

Normative rules: [`spec/runtime.md`](../../spec/runtime.md) §12.1–§12.10,
[`spec/03-types.md`](../../spec/03-types.md) §03.20,
[`spec/08-errors.md`](../../spec/08-errors.md) §08.2/§08.8,
[`docs/internals/abi.md`](../internals/abi.md), and
[`docs/internals/backend-tiering.md`](../internals/backend-tiering.md).
CLI options are in [`docs/reference/cli.md`](../reference/cli.md); bytecode
version 9 and runtime ABI 6 are recorded in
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
   `R0005` limitation for `extern "C"` calls.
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
   backend**); C emitter `-O3` (supported host optimization); optional LLVM IR
   backend (design only, never default); optional PGO/LTO (design only, opt-in,
   off by default); direct x86-64/ARM64 codegen (deferred, highest cost). Any
   future non-default backend must: (a) consume the same verified `BcModule`
   after verified optimizer passes; (b) re-run the IR verifier and preserve
   checked helpers/traps for every unproven operation, emitting proof-backed
   `BC_OPF_NOCHECK`/`*_NC` only when the verifier accepted the proof bits;
   (c) emit deterministic artifacts/symbol names and pass VM/reference/native
   parity and trap-preservation suites (including goldens where applicable);
   (d) keep the C emitter buildable and tested — CI/`make gate` must not
   require LLVM. An optional LLVM lowering would translate verified
   stack/CFG bytecode to LLVM IR (one basic block per bytecode block,
   scalar slots promoted by `mem2reg`, calls to the same `librt` helpers) and
   is excluded from default compile budgets; the C emitter remains the default
   and artifact-diff reference. PGO/LTO as first-class `lang build` flags would
   be opt-in driver flags that keep deterministic emitted C and the same
   verification pipeline; they are never default and not needed for the gate.
5. **Trap semantics, frames, layout, determinism, caches.** Traps flush stdout,
   write the exact `runtime error[R####]` first line (and deterministic
   Aegir frames when tracking is active: VM/reference always; native `-O0` or
   `--trap-frames`; optimized fast builds print the exact first line only),
   and exit 101. Runtime ABI is `AEGIR_RT_ABI_VERSION = 5`; generated C and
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
   only what they use. `make bench` enforces transitional regression ceilings
   and reports strict gaps; `make bench-strict` enforces production targets
   (runtime within 1.10× C `-O2` and 1.15× Rust `-O` in
   [`spec/budgets.toml`](../../spec/budgets.toml), plus hello/stdlib/medium/
   incremental/cached/generic compile, startup, and binary-size budgets) and
   runs in `make gate`/CI. Phase 2 emitter quality/runtime tuning/backend
   tiering items remain open work and must not weaken checks or determinism.

### Deferred items and open policy decisions

Explicitly **not implemented/accepted** today: optional LLVM IR lowering,
first-class PGO/LTO driver flags, direct x86-64/ARM64 code generation,
SSA/CFG IR migration and expensive global analyses, cross-package inlining/LTO,
translation validation of every IR/optimizer transformation, and full-language
self-hosting/host-compiler retirement. These are deferred (for example
`deferred.self_hosting` in [`spec/features.toml`](../../spec/features.toml)
includes LLVM/direct native backends and LTO/PGO;
[`spec/00-overview.md`](../../spec/00-overview.md) §00.6 lists LLVM/direct
backends, aggressive optimizations/LTO, and distributed/remote caches). The
production scope's explicit post-1.0 deferrals also include tracing GC (RFC
[0001](0001-ownership-lifetimes-drop.md)), macros (rejected in RFC
[0005](0005-generics-traits.md)), and advanced concurrency syntax/traits/thread-local
state/stackful preemption/pointer lock-free nodes (RFC
[0006](0006-concurrency.md)), none of which may be introduced by a backend
change. Policy decisions requiring maintainer sign-off before future RFCs:

* Whether/when to add an opt-in `--backend=llvm` (flag spelling, LLVM
  dependency/version policy, artifact naming, proof/trap parity, and whether
  it is a separate binary/distribution).
* PGO/LTO first-class flags (profile format/generation, reproducibility policy,
  interactions with caches/determinism and default budgets).
* Direct x86-64/ARM64 codegen trigger criteria (only if startup/compile-speed/
  self-hosting requirements require bypassing the host C compiler) and its
  verification/trap-layout obligations.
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
  conformance programs across VM/reference/native;
  `tests/optimizer/run-optimizer-tests.sh` compares VM/reference/native
  `-O0`, `-O2`, `-O2 --no-check-elision`, and `-O2 --trap-frames` fixtures
  for output and trap/frame parity; `tests/golden/check-goldens.sh` checks
  deterministic C/IR goldens; `tests/properties/run-properties.sh` runs typed
  differential properties; `tests/mutation/run-mutation-tests.sh` checks
  trap/source/diagnostic mutants.
* Verifier/optimizer/unit/fuzz: host unit tests cover bytecode v9 codec,
  verifier/analyzer/optimizer accounting; `fuzz_bytecode_load` and
  `fuzz_verify_ir` fuzz decoding/verification; `tests/optimizer` fixtures
  include invalid/elision/aggregate/array/float trap cases; `--emit=proof`
  and `--emit=c|ir` are covered by `tests/tools/run_tool_tests.sh`,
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
* **Direct x86-64/ARM64 codegen now** — rejected: highest implementation and
  maintenance cost; the host C compiler already provides high-quality codegen
  and portability, and direct codegen is only justified if startup/compile/
  self-hosting targets demand it.
* **Enable PGO/LTO by default** — rejected: non-deterministic profiles and
  longer builds; users can emit C and use host toolchain optimization, or use
  a future explicitly opted-in flag.
* **A different IR per backend** — rejected: every backend must consume the
  same verified bytecode/IR and re-run verification, preserving one semantic
  contract and trap/parity suites.
* **Turn on aggressive SSA/vectorized optimizations before Phase 2** —
  rejected: semantics/ownership rules and IR shape must stabilize first; the
  current verified cheap optimizer plus host C compiler meets the baseline,
  and new passes need proof/equivalence obligations.
* **Remove the VM/reference interpreter to reduce maintenance** — rejected:
  the VM is the fast dev path and the reference interpreter is the independent
  parity oracle; both stay required gates.

## Compatibility and migration

`--backend=c` is the only accepted backend name and unknown backends remain
usage errors (exit 2). Bytecode v9 and runtime ABI 6 are versioned; a future
IR/ABI change bumps versions, invalidates content-addressed caches/artifacts,
and requires recompilation—documented in `CHANGELOG.md` and
[`spec/version.md`](../../spec/version.md) §V.1. Generated C/IR text,
diagnostic wording, and compiler internals are not stable API; golden
snapshots detect unintended drift
([`docs/reference/stability.md`](../reference/stability.md)). CLI options
(`-O0`–`-O3`, `--release`, `--emit`, `--trap-frames`, `--no-check-elision`,
`--link`, `-v`, `--json`) are additive/stable-tier; any new `--backend` or
PGO/LTO flag requires its own RFC, spec/CLI/docs updates, deterministic-artifact
rules, and migration notes. Deferred backends/optimizations are not accepted
flags today; the default C path and whole-program deterministic emission stay
compatible with prior M2–M5 builds after version-matched recompilation per
[`spec/compatibility.md`](../../spec/compatibility.md) §20.
