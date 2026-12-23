# Aegir trusted computing base (TCB) — M5

The TCB is the set of components whose correctness is assumed when trusting
Aegir's safety and verification claims. Everything outside the TCB must be
justified by tests, verification, or an explicit waiver.

## Components in the TCB

| Component | Why trusted | Validation / oversight |
|---|---|---|
| Host C compiler (`cc`/`$CC`; optional `clang`/`$LLVM_CC` tier), libc, pthreads, linker | Compiles generated C (or direct textual LLVM IR for `--backend=llvm`) and links programs; underpins memory safety and ABI | Fixed flags (`-std=c11 -Wall -Wextra -Werror`), `_Static_assert` layout/ABI checks, replayable commands via `-v`, CI matrix; direct `--emit=llvm` has no toolchain dependency; optional `--backend=llvm` and LTO/PGO flags are opt-in and tested for determinism/parity, never required by the default gate. |
| Compiler front end (`src/lexer`, `src/parser`, `src/ast`, `src/sema`, `src/driver/frontend.c`) | Defines syntax/semantics, modules/prelude resolution, generics/arrays/strings, and enforces type/move/borrow/Send/FFI/contract rules | Differential tests vs reference interpreter, unit tests, fuzzers (`fuzz_lexer`/`fuzz_parser`/`fuzz_typecheck`), typed property differential (`make property`), conformance mutation harness (`make mutation`; nightly `--full`), ASan/UBSan, spec/features gate, module/cycle/path tests. |
| IR lowering, optimizer, encoder/decoder/verifier (`src/ir`) | Defines executable semantics; verifier guards VM and untrusted bytecode | Unit tests, optimizer identity/verification checks, fuzz targets (`fuzz_bytecode_load`/`fuzz_verify_ir`), golden tests, property differential, mutation source/directive mutants for optimizer/trap tests, ASan/UBSan. |
| C emitter, native/LLVM codegen (`src/codegen`, `src/driver/driver.c`) | Turns verified IR into C, direct textual LLVM IR, or direct x86-64/ARM64 machine code; must not miscompile or inject code | Layout asserts, golden C/IR/LLVM snapshots, injection tests, triple-plus-native backend parity (including direct LLVM and direct native differential conformance), `#line`/DWARF/frame debug tests, forbidden-call check, ASan/UBSan, mutation source-output/trap mutants. |
| Runtime (`src/runtime/rt.c`, `rt.h`, `librt.a`) | Implements checked arithmetic, traps, printing, allocation/string/buffer primitives, threads/channels/mutex/atomic, IEEE float/format helpers, typed concurrency/select/scope/task/timer/TLS/per-thread-allocator runtime, raw pointer/atomic helpers, frame/trap reports (ABI 7) | Unit tests, conformance across VM/native/ref, property differential, TSan concurrency suite, ASan/UBSan, security suite, mutation trap-source/directive mutants, ABI version assert/audit. |
| VM (`src/vm`) | Executes verified bytecode for `aegir run` | Bytecode verifier before execution, conformance/property differential, unit tests, TSan concurrency suite, mutation trap-source mutants, UBSan/ASan builds. |
| Contract verifier (`src/verify/verify.c`, `aegir verify`) | Discharges obligations, computes waivers, writes reports/cache | Proof/soundness-mutation tests (`make verify`), unit solver tests, cache/symlink tests. |
| Built-in solver | Sound simple decision procedure for supported linear/bool fragment | Unit tests for proved/failed/unknown and unsoundness guards; unknown on unsupported formulas. |
| Package/cache engine (`src/tools/pkg.c`, `src/common/sha256.c`) | Resolves manifests/locks/features/vendor, computes content hashes/cache keys, writes lock/vendor/cache atomically | Manifest/lock parser fuzz + ASan/UBSan, resolver/cycle/conflict/determinism tests, `--locked` drift, vendor symlink/limits tests, corrupt cache rejection, security tests. |
| Tooling frontends (`src/tools/{fmt,lint,doc,testcmd,lsp}.c`) | Transform/analyze source and LSP buffers; must preserve semantics and never corrupt user files | Idempotence/AST-equivalence/comment preservation tests, lint rule/fix compile tests, doc generation/check/doc-test parity, runner timeout/isolation tests, LSP JSON-RPC/UTF-16/diagnostic parity/malformed-input tests. |
| Stdlib (`stdlib/**/*.agr`) | Shipped library compiled from source with the same semantics | Conformance + stdlib tests, property/security/mutation suites, `aegir audit stdlib --json` (11 `unchecked` sites, waiver registry checked), DAG check, doc comments checked, fmt/lint clean, fuzz/property exposure via programs. |
| System tools in gates (`make`, `python3`, `tar`, `gzip`, `sha256sum`, `openssl`, `git`, optional tree-sitter CLI) | Build/test/release/tree-sitter validation orchestration; release signing/verification | CI pinning; release reproducibility checked by deterministic tarball/SBOM/provenance double-generation and dry-run; release tests cover signature policy/tamper/extraction; tree-sitter CLI optional with documented fallback validator. |
| Release metadata/verification scripts (`scripts/release.sh`, `scripts/release-metadata.py`, `scripts/verify-release.sh`) | Produce/validate shipped tarball, checksums, SBOM, provenance, signatures, and extracted stage0 pin | `make release-test` covers reproducible metadata, signing policy, tamper rejection, extraction/stage0 pin; docs in `release-process.md`/`security-process.md`. |

## Components outside the TCB (verified or sandboxed)

* **Reference interpreter** (`tools/reference/refinterp.py`): oracle for
  testing, never shipped into compiled programs.
* **Spec-check, property generator, benchmark harness, corpus/tree-sitter
  validators, fuzz harnesses, mutation harness and its self-tests**
  (`tests/mutation/`): test infrastructure; failure blocks gates but
  correctness does not affect user binaries. The Phase 0 inventory and
  sanitizer/fuzzer/property/mutation coverage record is in
  [`unsafe-audit.md`](unsafe-audit.md) §"Phase 0 safety baseline".
* **CI workflows/actions**: pinned actions with read-only default permissions;
  orchestrate local gates but are not part of compiled output.
* **External SMT solver** (optional `--solver <path>`): explicit argv + stdin,
  timeout-bounded; not trusted for built-in soundness; identity recorded.
* **Linked FFI libraries** (`extern "C"`): native code outside Aegir's memory
  model; recorded as waivers, restricted to the C-compatible ABI (including
  pointers/slices/strings/callbacks/allocator helpers gated by `unchecked`).
* **Package sources / vendored code**: user/chosen path/git/registry sources
  compiled by the same compiler; checksums and optional Ed25519 signatures
  verified, archive extraction hardened, hashes checked against lock/vendor
  checksums; no package build scripts or shell execution.
* **`unchecked` blocks**: explicit, annotation-gated sites reported by
  `aegir audit` and validated against `spec/unchecked-waivers.toml`; the stdlib
  documents its single-owner buffer-release boundaries (the vec waiver plus
  inline map/set invariants) and the eight annotated `collections::lockfree`
  raw-node operations. Language-level raw pointers (`*T`/`*mut T`) are
  allowed only for creation/deref/store/arithmetic inside `unchecked`
  (`E0368` outside), with null traps `R0014` and the documented non-null
  OOB/dangling UB boundary; C string/slice/pointer/callback FFI and ownership
  transfer are accepted under `unchecked` with explicit lifetime/free contracts
  transfer remain deferred/rejected (`E0330`).

## Changes to the TCB

Any change to a component above requires:

1. A test change in the same commit (conformance, unit, tool, package, LSP,
   proof, security, or debug as applicable), plus spec/grammar/features/docs
   updates when behavior is normative.
2. Passing the full gate (`scripts/ci-local.sh`) including debug/release/asan/
   tsan, verify, security, fuzz smoke, property, bench, tool/LSP/package/cache/
   docs/stdlib/examples gates, and release dry-run. Run the optional mutation
   harness (`make mutation`; nightly CI `make mutation-full`) when changing
   diagnostics, traps, conformance directives, or the test runner/harness.
3. An entry in [`docs/internals/unsafe-audit.md`](unsafe-audit.md) if the
   change touches untrusted input paths, FFI, runtime memory/concurrency,
   tooling transformations, package parsing, or verifier soundness; keep the
   Phase 0 unsafe inventory/coverage matrix current when adding those surfaces
   or gates.

M5 adds trusted components: the pinned stage0 source hash
(`scripts/stage0-hash.sh`, `bootstrap/stage0/SOURCES.sha256`), the
`bootstrap/` self-hosting subset compiler (compiled by stage0 and itself, with
fixpoint equality enforced), `aegir fix`'s preflight/atomic write path sharing
`src/tools/lint.c`, and the five file/argument runtime builtins in
`src/runtime/rt.c` (bounded, checked). The bootstrap subset intentionally
exposes less surface to reduce TCB in stage1/2; full-language self-hosting is
deferred until the retirement criteria in `docs/internals/bootstrap.md` are met.
