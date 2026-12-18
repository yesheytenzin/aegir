# Backend tiering design

The production release path stays **C emitter + system C compiler** as the
default. This page documents the optional heavier tiers for peak hot-code
workloads and the invariants that keep them behind the same verified IR; it is
a design/planning document, not a default build dependency.

## Tiers

| Tier | Status | Purpose | Build cost |
|---|---|---|---|
| Dev VM (`lang run`) | default for development | fast lex/parse/sema/lower/verify execution, reference parity | lowest |
| C emitter (`lang build -O2`, `--release`) | **default release backend** | C-level runtime with protected-process link, deterministic C/IR, compile speed comparable to C/Go | `cc -O2` |
| C emitter `-O3` | supported via `-O3` | host C compiler's more aggressive local optimization | slightly higher |
| Optional LLVM IR backend | design only; not default | peak hot-code tuning by lowering verified bytecode/IR to LLVM IR and invoking `clang`/`llc` | high; must be opt-in |
| Optional PGO/LTO | design only; optional flags | profile-guided or link-time optimization of generated C for long-running workloads | high; off by default |
| Direct x86-64/ARM64 backend | deferred | only if startup/compile-speed/self-hosting targets require bypassing the host C compiler | highest |

The C emitter remains the contract boundary: the typed bytecode verifier and
optimizer proofs run before any backend, and every backend must preserve the
same trap, contract, layout, trap-frame (when enabled), and determinism rules
in `spec/runtime.md` §12. The default `lang build` never invokes LLVM.

## Optional backend contract

Any future non-default backend must:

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

## LLVM lowering sketch (optional)

A future `--backend=llvm` option can translate the verified stack/CFG
bytecode to LLVM IR with one basic block per bytecode block, alloca-free
scalar slots promoted by `mem2reg`, and calls to the same `librt` helpers for
checks, traps, printing, and concurrency. It would be opt-in and excluded
from the default compile-time budgets; the C emitter remains the default and
the reference for artifact diffing.

## PGO/LTO (optional, host C compiler)

Because generated C is plain C11, a user may already compile it with a host
compiler's LTO/PGO flow by emitting C (`lang build --emit=c`) and compiling
with the platform toolchain. Promoting that to a first-class `lang build`
flag would add opt-in driver flags (for example profile generate/use or LTO
object selection) without changing the default argv or budgets; those flags
must keep deterministic emitted C and the same verification pipeline. They are
not required for `make gate` and are never the default release path.
