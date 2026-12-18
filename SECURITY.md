# Security policy

## Supported versions

| Version | Supported |
|---|---|
| `0.5.0-m4` | Yes (current milestone) |
| `0.4.0-m3` and earlier | No (pre-1.0 milestone snapshots) |

Aegir is pre-1.0 research/systems toolchain software. Security fixes land on
the current milestone line and are documented in `CHANGELOG.md` and
`docs/internals/security.md`.

## Scope

In scope:

- Compiler crashes, hangs, memory-safety errors (ASan/UBSan), or undefined
  behavior when processing untrusted `.agr` source or malformed bytecode,
  including parser/lexer/sema/IR/bytecode/optimizer/emitter/verifier bugs.
- Miscompilation that violates the memory/concurrency safety guarantees or
  emits injectable C from valid/invalid source (e.g., via identifiers or
  strings).
- Resource-limit bypasses that allow unbounded memory/CPU/output on bounded
  inputs (beyond documented semantics such as user program loops).
- `lang verify` soundness bugs: reporting `proved` for a violated contract,
  accepting unjustified waivers, unsafe solver invocation, or proof-cache
  poisoning/tampering/symlink traversal.
- Package/manifest/lock/vendor/cache issues: path traversal, symlink escape,
  oversized manifests/locks, manifest parser crashes, corrupt/wrong cache hits,
  writing outside `vendor/`/cache directories, arbitrary build-script
  execution, or network access (M4 has no network fetch).
- Tool/LSP issues: LSP buffer/incremental-edit crashes, stdout protocol
  pollution, formatter corrupting programs/comments, lint fixes producing
  invalid code, doc-test escaping/exposure, or path injection in `fmt`/`lint`/
  `doc`/`test`/`bench`/`lsp` and package commands.
- Command/path injection in the CLI or scripts, cache/report writes outside
  the documented cache/vendor/report directories, or shell invocation where
  argv-only exec is required.
- CI/release integrity issues (pinned actions, reproducibility, checksum,
  version consistency).

Out of scope:

- Bugs in programs written in Aegir (except where they indicate a compiler or
  runtime safety violation).
- Malicious code loaded through user-linked `extern "C"` native libraries; FFI
  is value-only by ABI but linked native code is trusted once linked.
- Denial of service via an intentionally non-terminating user program (loops
  have no implicit time budget; callers/CI use timeouts).
- Vulnerabilities in the host C compiler, libc, pthreads, Python, gdb, or
  optional external SMT solvers, which should be reported upstream.
- Proof limitations: obligations outside the documented pure linear/bool
  fragment report `unknown` (not a false `proved`).

## Reporting a vulnerability

Please do **not** open a public issue for a suspected vulnerability. Instead,
contact the repository maintainers privately (e.g., GitHub Security Advisory
for the Aegir repository, or the maintainer email listed on the repository
profile). Include:

- Compiler version (`lang version`) and commit/checkout info if available.
- Exact command line and input file (minimized if possible).
- Observed output, exit code, sanitizer report, or crash backtrace.
- Impact assessment (compile-time crash, wrong code, cache write, CI issue).

Do not include secrets, private keys, or unrelated user data. If you need to
share a hostile input, prefer a minimal reproducer; avoid attaching huge or
malformed archives.

## Disclosure policy

We aim to acknowledge reports within 5 business days and provide a remediation
timeline after triage. Please allow a coordinated disclosure window (typically
up to 90 days, shorter for simple issues) so a fix, regression test, and
advisory can be prepared. Credit is given on request. If a release artifact is
affected, we follow the rollback/yank policy in
`docs/internals/release-process.md` (new version, no tag rewriting).

## Security testing in this repository

- `make security` runs `tests/security/run-security-tests.sh` under the chosen
  config (use `CONFIG=asan` for sanitizer coverage) with timeouts, plus
  `scripts/check-forbidden.sh`.
- `tests/security/run-security-tests.sh` additionally covers manifest/lock
  limits, forbidden `build =` scripts, dependency name/path validation
  (`../`, absolute paths), vendor symlink refusal, corrupt cache hash hard
  fail, and offline/`--locked` drift.
- `make fuzz` runs libFuzzer targets for lexer, parser, typechecker, bytecode
  decode/verify, and manifest/lock parsers under ASan/UBSan.
- `make tools-test`, `make lsp-test`, `make docs-test` run CLI/tool/package/
  cache, LSP JSON-RPC, and doc generation/test suites.
- `make CONFIG=tsan tsan-test` runs the concurrency suite under TSan.
- `make gate` / `scripts/ci-local.sh` runs the full matrix mirroring CI.
- The threat model, trust boundaries, and TCB are in
  `docs/internals/security.md`, `docs/internals/trusted-core.md`, and
  `docs/internals/unsafe-audit.md`.
