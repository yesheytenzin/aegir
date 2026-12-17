---
name: security-and-threat-model
description: Define and enforce the security model of a new language toolchain — untrusted input boundaries, parser/resource limits, trusted computing base, supply-chain pinning, unsafe/unchecked auditing, FFI boundaries, package integrity, and vulnerability reporting. Use when auditing or changing compiler input handling, runtime/FFI unsafe code, package fetching, release integrity, or anything processing untrusted programs/nodes.
license: MIT
---

# Security and Threat Model

Compilers and their package managers are attack surface: they process hostile source files, bytecode, manifests, dependency tarballs, and network input. Write the threat model first (`docs/internals/security.md`), then make each boundary explicit, resource-bounded, and tested.

## Threat model document

- **Assets:** user machine/process, compiler correctness (silent miscompilation is a security bug), package supply chain, source privacy, release artifacts/signing keys.
- **Adversaries:** untrusted `.lang` source/eval input, malicious dependency/registry tarball, MITM on network fetch, malicious FFI/C library, local unprivileged user tampering with cache, compromised CI/dependency.
- **Boundaries & guarantees:** list each input boundary and its required properties: total parsing (never crash/hang/OOM), bounded resource consumption (token/IR/node/AST depth/size limits, memory caps, compile timeouts?), no arbitrary code execution at build time (no build scripts/hooks), FFI only explicit `unchecked`/documented, network only with pinned hashes/TLS, cache integrity verified, `unchecked` audited. Document what is *not* guaranteed (e.g., running an untrusted program is inherently arbitrary code unless a sandbox flag exists — `lang run --sandbox` optional later).
- **Trusted computing base (TCB):** list every assumed-correct component (`docs/internals/trusted-core.md`): C compiler used for host build, host libc/pthreads, SMT solver in verify (proof checking/SMT assumptions vs Trusted), runtime, bootstrap stage0 binary pin, proof checker assumptions. Keep TCB minimal; changes to TCB get extra review + tests; every non-TCB piece covered by differential/verification tests (`language-blueprint`, `native-codegen`).

## Limits and hardening (compiler + runtime)

- **Resource limits everywhere untrusted input is parsed/processed:** max token count, identifier/literal length, comment nesting, AST/IR depth, generic instantiation count/depth, match arms, module import count/cycle rejection, bytecode pool/code size, SMT problem size, diagnostic count, doc-test/parser input sizes, manifest/lock counts. Each limit has a registered diagnostic code and a test at the boundary (limit-1 passes, limit fails cleanly); no OOM/hang on 10GB input or deeply nested constructs.
- **Memory safety of host C code:** `c-best-practices` enforced (checked allocations, no unchecked copies, overflow-checked sizes, no UB); ASan/UBSan/MSan + fuzzing in CI (`fuzzing-and-property-tests`); every fuzz crash fixed with regression test. Compiler crash handler (`debug-info-and-tooling`) never prints secrets/env dumps.
- **Compiler runs with user privileges only:** never setuid; no privileged operations; temp files created securely (mkstemp-like, O_NOFOLLOW where relevant), no predictable temp paths; symlink races minimized; cache dirs with restrictive permissions; never follow untrusted symlinks out of package roots/vendor dirs; path containment checks (`..`, absolute paths, symlink escapes) for module resolution, vendor extraction, doc includes.
- **No dynamic code execution from input:** no macros/compile-time eval of untrusted code (comptime limited to constant folding per blueprint), no build scripts in packages, no `system()`/shell interpolation anywhere in compiler/runtime/tools (use fork/exec with argv arrays; document). Emitted C is only compiled from verified IR, never from raw input strings; C identifier mangling/escaping prevents injection into emitted C (tested with adversarial identifiers/strings/`__attribute__` names).
- **FFI/`unchecked` boundary:** every `unchecked` block requires proof/invariant (`ownership-and-memory-model`, `contracts-and-proofs`); audit report lists all `unchecked`/FFI/raw-pointer sites in stdlib/runtime with justification; periodic audit required for stdlib release (checklist in `docs/internals/unsafe-audit.md`). Runtime/FFI validation of lengths/pointers; no trusting C callbacks' lengths.
- **Sandbox/limits for running untrusted programs** (when offered): documented flags (memory limit, CPU timeout, fd/network denial via rlimits/seccomp optional) — never claim safety by default; document that `lang run` executes arbitrary code.

## Supply chain and package security

- **Package manager** (`package-manager`): pinned content hashes verified on every use (mismatch = hard error), HTTPS+TLS verification with system CAs, pinned git commits verified after checkout, tarball extraction hardened (path traversal/symlink/size), no network in offline/vendored builds, lockfile integrity, `--locked` in CI. Registry metadata parsing is untrusted input (fuzzed, limits). Credentials never logged; env scrubbed for children? Document.
- **Third-party code:** allowlist/`vendor/` with source URL, version, license, patch, and hash recorded; updates reviewed; no unpinned tool downloads during build (stage0 pinned binary + hash per bootstrap skill). CI actions/toolchains pinned to versions/digests.
- **Release integrity** (`ci-and-release`): reproducible artifacts, checksums, signatures/attestations, publish only from CI with least-privilege tokens, protected tags, no secrets in PR builds; yanked versions announced.
- **Vulnerability reporting:** `SECURITY.md` with contact, scope (compiler hangs/crashes/miscompilation, runtime UB, package fetch bypass), disclosure policy; advisories linked to `CHANGELOG`. `lang audit`/advisory DB optional later with documented trust.

## Testing and audits

- Security regression suite (`tests/security/`): adversarial inputs (huge/deeply nested files, invalid bytecode/manifests/tarballs, path escapes, emitted-C injection strings, cache poisoning, duplicate lock entries) run under ASan/UBSan with timeouts and memory limits; expected clean diagnostics, no crash/hang/escape.
- Fuzz targets for every untrusted parser (`fuzzing-and-property-tests`); sanitizers; leak checks.
- Path-containment unit tests for module resolver, vendor/registry extraction, doc includes, cache dirs (symlink cases where CI can create them).
- Periodic manual/scheduled audit checklist: new `unchecked`/FFI sites, new network code, new subprocess invocations, TCB changes, dependency updates; record audit date/findings in `docs/internals/unsafe-audit.md`; any finding gets issue + test.
- CI includes security checks: `grep` for forbidden `system`/`popen`/`gets`/unbounded copies, dependency integrity test, secret scanning, release verify (`ci-and-release`).

## Checklist

- [ ] New untrusted input path: listed in threat model, bounded with registered diagnostics + limit tests, fuzzed, sanitizer-clean.
- [ ] New subprocess/network/path operation: argv exec (no shell), explicit limits/TLS/pinning, containment test, no secret leakage.
- [ ] New `unchecked`/FFI/raw pointer: proof/invariant + waiver recorded, audit doc updated, safe wrapper where possible.
- [ ] TCB change documented/justified; no untested TCB components; differential/verification tests cover the rest.
- [ ] Emitted-code injection test passes for malicious identifiers/strings; emitted C compiles from verified IR only.
- [ ] Supply-chain invariants (hashes, extraction hardening, pinned CI actions, release reproducibility/signing) remain tested in CI.
