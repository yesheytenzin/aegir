# Security policy

## Supported versions

| Version | Supported |
|---|---|
| `0.6.0-m5` | Yes (current milestone) |
| `0.5.0-m4` and earlier | No (pre-1.0 milestone snapshots) |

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
- `aegir verify` soundness bugs: reporting `proved` for a violated contract,
  accepting unjustified waivers, unsafe solver invocation, or proof-cache
  poisoning/tampering/symlink traversal.
- Module privacy bypass: cross-module access to a non-`pub` function/type/
  constant/global/trait/impl without `E0368`, or private items leaking into
  package interface hashes/descriptors.
- Package/manifest/lock/vendor/cache issues: path traversal in manifests,
  lockfiles, or tar/tar.gz archives, symlink escape, oversized
  manifests/locks/archives, manifest/archive parser crashes, corrupt/wrong
  cache or artifact hits, writing outside `vendor/`/cache/artifact
  directories, arbitrary build-script execution, insecure URL schemes,
  checksum/signature bypass, or shell interpolation in `git`/`curl`/`gzip`/
  `openssl` subprocesses (argv-only exec is required).
- Tool/LSP issues: LSP buffer/incremental-edit crashes, stdout protocol
  pollution, formatter corrupting programs/comments, lint/fix codemods
  producing invalid or non-idempotent code, preflight partial writes,
  doc-test escaping/exposure, or path injection in `fmt`/`lint`/`fix`/`doc`/
  `test`/`bench`/`lsp` and package commands.
- New M5 file/argument builtins (`fs_read_file`/`fs_write_file`/`fs_exists`/
  `arg_count`/`arg_at`): path traversal/oversized/NUL path handling (bounded
  4 MiB reads, embedded-NUL rejection, bounded stack path buffer), and runtime
  ABI compatibility.
- Self-hosting bootstrap lane: untrusted source handling by `bootstrap/`
  (fixed-capacity tables with explicit failure rather than overflow, bounded
  file reads), deterministic emission, stage0 pin integrity
  (`scripts/stage0-hash.sh`), and no fake/fetched stage binaries.
- Command/path injection in the CLI or scripts, cache/report writes outside
  the documented cache/vendor/report directories, or shell invocation where
  argv-only exec is required.
- CI/release integrity issues (pinned actions, reproducibility, checksum,
  version consistency, bootstrap pin verification).

Out of scope:

- Bugs in programs written in Aegir (except where they indicate a compiler or
  runtime safety violation).
- Malicious code loaded through user-linked `extern "C"` native libraries; FFI
  is value-only by ABI but linked native code is trusted once linked.
- Denial of service via an intentionally non-terminating user program (loops
  have no implicit time budget; callers/CI use timeouts) or unbounded program
  output.
- Untrusted host C compiler, libc, pthreads, Python, gdb, or optional external
  SMT solvers, which should be reported upstream.
- Proof limitations: obligations outside the documented pure linear/bool
  fragment report `unknown` (not a false `proved`).
- Stage1/stage2 subset compiler limitations explicitly documented in
  `spec/bootstrap.md` §19 (unsupported full-language features fail cleanly with
  a non-zero exit rather than claiming support).

## Reporting a vulnerability

Please do **not** open a public issue for a suspected vulnerability. Instead,
contact the repository maintainers privately (e.g., GitHub Security Advisory
for the Aegir repository, or the maintainer email listed on the repository
profile), or use the contact in [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).
Include:

- Compiler version (`aegir version` / `aegir version --json`) and commit/checkout
  info if available.
- Exact command line and input file (minimized if possible).
- Observed output, exit code, sanitizer report, or crash backtrace.
- Impact assessment (compile-time crash, wrong code, cache write, CI issue).

Do not include secrets, private keys, or unrelated user data. If you need to
share a hostile input, prefer a minimal reproducer; avoid attaching huge or
malformed archives.

## Disclosure policy and CVE process

We aim to acknowledge reports within 5 business days, triage within the
priority targets in [`docs/internals/security-process.md`](docs/internals/security-process.md),
and provide a remediation timeline after triage. Confirmed issues on a
supported version are tracked in a private GitHub Security Advisory, and a
CVE identifier is requested through the advisory workflow (or the maintainer
CNA/MITRE route). Please allow a coordinated disclosure window (typically up
to 90 days, shorter for simple issues) so a fix, regression test, signed
replacement artifact, and advisory can be prepared. Credit is given on
request.

Severity and response targets, advisory contents, CVE assignment, embargo,
rollback/yank, and signing-key rotation are documented in
[`docs/internals/security-process.md`](docs/internals/security-process.md).
If a release artifact is affected, we follow the rollback/yank policy in
[`docs/internals/release-process.md`](docs/internals/release-process.md)
(new version, no tag rewriting). Published artifacts are verified with
`scripts/verify-release.sh <dir> --pubkey <release-key.pem>` (checksums,
SBOM, provenance, tarball safety, and signature).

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
- `make tools-test`, `make lsp-test`, `make docs-test`, `make compat-test`,
  `make fix-test`, and `make agent-test` run CLI/tool/package/cache, LSP
  JSON-RPC, migration/deprecation, and deterministic agent-workflow checks.
- `make CONFIG=tsan tsan-test` runs the concurrency suite under TSan.
- `make bootstrap selfhost-test` verifies the pinned stage0, fixpoint equality,
  and subset parity offline; `make gate`/`scripts/ci-local.sh` runs the full
  matrix mirroring CI.
- `make release-test` validates deterministic tarball/SBOM/provenance
  generation, SHA-256 verification, OpenSSL signature policy and verification,
  extraction-time stage0 pin checks, and tamper rejection; `make platform-test`
  validates the supported Linux x86-64/ARM64 platform matrix and VM/native
  parity on the current host.
- The threat model, trust boundaries, disclosure/CVE process, supported
  platforms, and TCB are in `docs/internals/security.md`,
  `docs/internals/security-process.md`, `docs/internals/platforms.md`,
  `docs/internals/trusted-core.md`, and `docs/internals/unsafe-audit.md`.
