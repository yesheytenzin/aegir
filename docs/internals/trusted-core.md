# Aegir trusted computing base (TCB) — M3

The TCB is the set of components whose correctness is assumed when trusting
Aegir's safety and verification claims. Everything outside the TCB must be
justified by tests, verification, or an explicit waiver.

## Components in the TCB

| Component | Why trusted | Validation / oversight |
|---|---|---|
| Host C compiler (`cc`/`$CC`), libc, pthreads, linker | Compiles generated C and links programs; underpins memory safety and ABI | Fixed flags (`-std=c11 -Wall -Wextra -Werror`), `_Static_assert` layout/ABI checks in generated C, replayable commands via `-v`, CI matrix. |
| Compiler front end (`src/lexer`, `src/parser`, `src/ast`, `src/sema`) | Defines syntax/semantics and enforces type/move/borrow/Send/FFI/contract rules | Differential tests against `tools/reference/refinterp.py`, unit tests, fuzzers, spec/features gate. |
| IR lowering, optimizer, encoder/decoder/verifier (`src/ir`) | Defines executable semantics; verifier guards VM and untrusted bytecode | Unit tests, optimizer identity/verify checks, fuzz targets (`fuzz_verify_ir`, `fuzz_bytecode_load`), golden tests, ASan/UBSan. |
| C emitter and native codegen (`src/codegen`, `src/driver`) | Turns verified IR into C; must not miscompile or inject code | Layout asserts, golden C/IR snapshots, injection tests, triple backend parity, `#line`/debug tests, forbidden-call check. |
| Runtime (`src/runtime/rt.c`, `rt.h`, `librt.a`) | Implements checked arithmetic, traps, printing, allocator hooks, threads/channels/mutex/atomic, frame/trap reports | Unit tests, conformance across VM/native/ref, TSan concurrency suite, ASan/UBSan, ABI version assert/audit. |
| VM (`src/vm`) | Executes verified bytecode for `lang run` | Bytecode verifier before execution, conformance parity, unit tests, UBSan/ASan builds. |
| Contract verifier (`src/verify/verify.c`, `lang verify`) | Discharges obligations, computes waivers, writes reports/cache | Proof/mutation tests (`tests/verify`), soundness fixtures, unit solver tests, cache/symlink tests. |
| Built-in solver | Sound simple decision procedure for the supported linear/bool fragment | Unit tests for proved/failed/unknown and unsoundness guards; unknown on anything unsupported. |
| System tools in gates (`make`, `python3`, `tar`, `gzip`, `sha256sum`) | Build/test/release orchestration | CI pinning; release reproducibility checked by deterministic tarball/dry-run. |

## Components outside the TCB (verified or sandboxed)

* **Reference interpreter** (`tools/reference/refinterp.py`): oracle for
  testing, never shipped into compiled programs.
* **Spec-check, property generator, benchmark tools, fuzz harnesses**: test
  infrastructure; failure blocks gates but their correctness does not affect
  user binaries.
* **CI workflows/actions**: pinned actions with read-only default permissions;
  they orchestrate the same local gates but are not part of compiled output.
* **External SMT solver** (optional `--solver <path>`): invoked with explicit
  argv and stdin, timeout-bounded; not trusted for soundness of the built-in
  path. If configured, its `unsat` claim is recorded with its identity in the
  proof cache; users needing the built-in guarantees use the default solver.
* **Linked FFI libraries** (`extern "C"`): native code outside Aegir's memory
  model; recorded as waivers by verify and restricted to value-only ABI.
* **`unchecked` / raw pointers**: absent in M3.

## Changes to the TCB

Any change to a component above requires:

1. A test change in the same commit (conformance, unit, proof, security, or
   debug as applicable), plus spec/grammar/features updates when behavior is
   normative.
2. Passing the full gate (`scripts/ci-local.sh`) including debug/release/asan/
   tsan, verify, security, fuzz smoke, bench, and release dry-run.
3. An entry in [`docs/internals/unsafe-audit.md`](unsafe-audit.md) if the
   change touches untrusted input paths, FFI, runtime memory/concurrency, or
   verifier soundness.
