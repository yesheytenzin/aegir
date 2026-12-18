# Aegir trusted computing base (TCB) — M5

The TCB is the set of components whose correctness is assumed when trusting
Aegir's safety and verification claims. Everything outside the TCB must be
justified by tests, verification, or an explicit waiver.

## Components in the TCB

| Component | Why trusted | Validation / oversight |
|---|---|---|
| Host C compiler (`cc`/`$CC`), libc, pthreads, linker | Compiles generated C and links programs; underpins memory safety and ABI | Fixed flags (`-std=c11 -Wall -Wextra -Werror`), `_Static_assert` layout/ABI checks, replayable commands via `-v`, CI matrix. |
| Compiler front end (`src/lexer`, `src/parser`, `src/ast`, `src/sema`, `src/driver/frontend.c`) | Defines syntax/semantics, modules/prelude resolution, generics/arrays/strings, and enforces type/move/borrow/Send/FFI/contract rules | Differential tests vs reference interpreter, unit tests, fuzzers, spec/features gate, module/cycle/path tests. |
| IR lowering, optimizer, encoder/decoder/verifier (`src/ir`) | Defines executable semantics; verifier guards VM and untrusted bytecode | Unit tests, optimizer identity/verification checks, fuzz targets, golden tests, ASan/UBSan. |
| C emitter and native codegen (`src/codegen`, `src/driver/driver.c`) | Turns verified IR into C; must not miscompile or inject code | Layout asserts, golden C/IR snapshots, injection tests, triple backend parity, `#line`/debug tests, forbidden-call check. |
| Runtime (`src/runtime/rt.c`, `rt.h`, `librt.a`) | Implements checked arithmetic, traps, printing, allocation/string/buffer primitives, threads/channels/mutex/atomic, frame/trap reports (ABI 4) | Unit tests, conformance across VM/native/ref, TSan concurrency suite, ASan/UBSan, security suite, ABI version assert/audit. |
| VM (`src/vm`) | Executes verified bytecode for `lang run` | Bytecode verifier before execution, conformance parity, unit tests, UBSan/ASan builds. |
| Contract verifier (`src/verify/verify.c`, `lang verify`) | Discharges obligations, computes waivers, writes reports/cache | Proof/mutation tests, soundness fixtures, unit solver tests, cache/symlink tests. |
| Built-in solver | Sound simple decision procedure for supported linear/bool fragment | Unit tests for proved/failed/unknown and unsoundness guards; unknown on unsupported formulas. |
| Package/cache engine (`src/tools/pkg.c`, `src/common/sha256.c`) | Resolves manifests/locks/features/vendor, computes content hashes/cache keys, writes lock/vendor/cache atomically | Manifest/lock parser fuzz + ASan/UBSan, resolver/cycle/conflict/determinism tests, `--locked` drift, vendor symlink/limits tests, corrupt cache rejection, security tests. |
| Tooling frontends (`src/tools/{fmt,lint,doc,testcmd,lsp,pkg}.c`, `lang audit` in `src/driver/driver.c`) | Transform/analyze source and LSP buffers; must preserve semantics and never corrupt user files; audit reports unchecked sites and validates waiver registry | Idempotence/AST-equivalence/comment preservation tests, lint rule/fix compile tests, doc generation/check/doc-test parity, runner timeout/isolation tests, LSP JSON-RPC/UTF-16/diagnostic parity/malformed-input tests, audit text/JSON/waiver tests. |
| Stdlib (`stdlib/**/*.agr`) | Shipped library compiled from source with the same semantics | Conformance + stdlib tests, DAG check, doc comments checked, fmt/lint clean, fuzz/property exposure via programs. |
| System tools in gates (`make`, `python3`, `tar`, `gzip`, `sha256sum`, optional tree-sitter CLI) | Build/test/release/tree-sitter validation orchestration | CI pinning; release reproducibility checked by deterministic tarball/dry-run; tree-sitter CLI optional with documented fallback validator. |

## Components outside the TCB (verified or sandboxed)

* **Reference interpreter** (`tools/reference/refinterp.py`): oracle for
  testing, never shipped into compiled programs.
* **Spec-check, property generator, benchmark harness, corpus/tree-sitter
  validators, fuzz harnesses**: test infrastructure; failure blocks gates but
  correctness does not affect user binaries.
* **CI workflows/actions**: pinned actions with read-only default permissions;
  orchestrate local gates but are not part of compiled output.
* **External SMT solver** (optional `--solver <path>`): explicit argv + stdin,
  timeout-bounded; not trusted for built-in soundness; identity recorded.
* **Linked FFI libraries** (`extern "C"`): native code outside Aegir's memory
  model; recorded as waivers, restricted to value-only ABI.
* **Path dependencies / vendored code**: user/chosen local sources compiled by
  the same compiler; hashes verified against lock/vendor checksums; no build
  scripts or network fetch.
* **`unchecked` blocks**: explicit, annotation-gated sites reported by `lang audit` and validated against `spec/unchecked-waivers.toml`; the stdlib uses a documented single-owner buffer-release waiver. Raw pointers, C string callback FFI, and ownership transfer remain absent/deferred.

## Changes to the TCB

Any change to a component above requires:

1. A test change in the same commit (conformance, unit, tool, package, LSP,
   proof, security, or debug as applicable), plus spec/grammar/features/docs
   updates when behavior is normative.
2. Passing the full gate (`scripts/ci-local.sh`) including debug/release/asan/
   tsan, verify, security, fuzz smoke, bench, tool/LSP/package/cache/docs/
   stdlib/examples gates, and release dry-run.
3. An entry in [`docs/internals/unsafe-audit.md`](unsafe-audit.md) if the
   change touches untrusted input paths, FFI, runtime memory/concurrency,
   tooling transformations, package parsing, or verifier soundness.

Production-track Phase 1 adds trusted validation for `drop` lowering, `?`
propagation, `@repr(c)`/exported-function header emission, and `lang audit`
(unchecked site/waiver registry report); these are covered by conformance,
C interop, tool, and reference-parity tests.

M5 adds trusted components: the pinned stage0 source hash
(`scripts/stage0-hash.sh`, `bootstrap/stage0/SOURCES.sha256`), the
`bootstrap/` self-hosting subset compiler (compiled by stage0 and itself, with
fixpoint equality enforced), `lang fix`'s preflight/atomic write path sharing
`src/tools/lint.c`, and the five file/argument runtime builtins in
`src/runtime/rt.c` (bounded, checked). The bootstrap subset intentionally
exposes less surface to reduce TCB in stage1/2; full-language self-hosting is
deferred until the retirement criteria in `docs/internals/bootstrap.md` are met.
