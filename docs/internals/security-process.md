# Security disclosure, CVE, and response process

This document is the operational companion to [`SECURITY.md`](../../SECURITY.md),
[`security.md`](security.md), [`trusted-core.md`](trusted-core.md), and
[`unsafe-audit.md`](unsafe-audit.md). It defines how vulnerability reports are
received, triaged, fixed, disclosed, and attached to CVE identifiers, and how
release rollback/yank interacts with advisories.

## Intake

* Preferred channel: the repository's private GitHub Security Advisory form
  ("Report a vulnerability"). Do not open a public issue or PR for an
  unpatched vulnerability.
* Fallback: the maintainer contact listed on the repository profile or in
  [`CODE_OF_CONDUCT.md`](../../CODE_OF_CONDUCT.md). Encrypt sensitive report
  details with the maintainer key published out of band; never paste signing
  private keys or CI secrets into an advisory.
* Reports should include `aegir version --json`/commit, command line, minimal
  input, observed output/exit code/sanitizer report, and impact assessment.
  Maintainers acknowledge receipt within 5 business days and keep the reporter
  informed at triage and remediation milestones.
* A report affecting a release artifact, signing key, CI workflow, or supply
  chain is routed to the release owner immediately and treated as at least P1.

## Severity and response targets

Severity uses CVSS 4.0 where practical plus the impact table below. Targets
are goals for a confirmed issue on a supported version; complex fixes may
take longer with reporter agreement on the disclosure date.

| Priority | Definition | Triage target | Fix/release target |
|---|---|---|---|
| P0 (Critical) | Release signing key compromise, published malicious/incorrect artifact, remote code execution or memory corruption reachable from a normal `aegir` invocation on untrusted input, universal miscompilation of safety checks | Immediate | Emergency advisory and replacement release as soon as a fix is validated; yank/yank-note published. |
| P1 (High) | Compiler crash/ASan/UBSan/UB on untrusted source or bytecode, `aegir verify` false `proved`/unsound waiver, sandbox/path escape or arbitrary file write from tools/cache/vendor/LSP, auth/integrity bypass in packages | 2 business days | 30 days; coordinated advisory and regression tests. |
| P2 (Medium) | Resource-limit bypass with bounded attacker input, diagnostic/tool correctness bug with security impact, denial of service in a long-running LSP/doc/test path, signature/checksum verification hole | 5 business days | 60 days. |
| P3 (Low) | Defense-in-depth weakness, hardening gap without an exploit path, documentation/process gap in security guidance | 10 business days | Next milestone or agreed window. |

## Coordination and CVE assignment

1. Maintainers reproduce on a supported Tier 1 platform (see
   [`platforms.md`](platforms.md)), classify severity, and open a private
   advisory draft with affected versions, root cause, fix branch, and tests.
2. Request a CVE ID through the GitHub Security Advisory workflow (or the
   maintainer's CNA/MITRE route if GHSA CVE assignment is unavailable). Store
   the CVE identifier in the advisory and in `CHANGELOG.md` once assigned.
3. Prepare the fix with a regression test in the appropriate suite
   (conformance, security, unit, fuzz corpus, or verifier soundness test) and,
   for language/runtime behavior changes, the normal spec/grammar/features
   updates in the same change.
4. Embargo: default coordinated disclosure is up to 90 days from confirmation
   or until a fixed release is available, whichever comes first. Simple issues
   may be disclosed sooner by mutual agreement. Reporters are credited unless
   they request anonymity.
5. If the issue is already public or under active exploitation, publish a
   minimal mitigation/advisory immediately and ship the fix without waiting
   for the full window.

## Advisory publication

Each advisory contains:

* CVE (when assigned), severity/CVSS, affected versions, and fixed version.
* Summary and root cause, attack preconditions, and affected components
  (compiler/VM/native/runtime/verify/packages/tools/LSP/bootstrap/release).
* Impact on users and workarounds or configuration mitigations if they exist.
* Fixed release/commit, regression test names, and checksum/verification
  details for the replacement artifact.
* Disclosure timeline and credits.

Advisories are published through GitHub Security Advisories and summarized in
`CHANGELOG.md` under the fixed version. Signed release artifacts and their
SBOM/provenance files are published alongside the advisory; verification uses
[`scripts/verify-release.sh`](../../scripts/verify-release.sh).

## Rollback and yank procedure

* Never delete or force-move a release tag. If an artifact is defective or
  vulnerable, mark the release **yanked** in the advisory and `CHANGELOG.md`,
  remove the affected download/checksum from the release page, and publish a
  new patch/milestone with the fix.
* Users are told to verify the replacement artifact signature/checksum with
  `scripts/verify-release.sh <dir> --pubkey <release-key.pem>` and to rebuild
  native artifacts when the runtime ABI (`AEGIR_RT_ABI_VERSION`) or bytecode
  version changes.
* If a signing key is suspected compromised: stop publishing with that key,
  publish an advisory, rotate to a newly generated key, and re-sign only a new
  version (never re-sign old tags in place). A P0 key compromise is disclosed
  as soon as the replacement key is ready.
* If a self-hosted bootstrap stage is broken in a release, the rollback path
  is to use the previous pinned `stage0` source/tag and the last known-good
  host-built release as documented in
  [`bootstrap.md`](bootstrap.md) §"Host compiler retirement criteria".

## Release signing key handling

* Signing is performed locally with an OpenSSL private key supplied through
  `--sign-key <pem>` or `AEGIR_SIGNING_KEY`; private keys are never committed
  or uploaded as CI secrets for public release workflows.
* Published artifacts include `aegir-<version>.tar.gz`, its `.sha256`,
  `aegir-<version>.sbom.cdx.json`, `aegir-<version>.provenance.json`,
  `SHA256SUMS`, and `SHA256SUMS.sig` (SHA-256 signature over `SHA256SUMS`).
* The public verification key is published in the repository/release notes out
  of band. Verification is fail-closed: `scripts/verify-release.sh` rejects
  unsigned artifacts unless `--allow-unsigned` is explicitly given for local
  testing.

## Continuous security work and audit status

* Default CI (`ci.yml`, `scripts/ci-local.sh`) runs the security regression
  suite, forbidden-call scan, unit/conformance/ASan/UBSan matrix, TSan
  concurrency suite, fuzz smoke targets, property tests, and release artifact
  tests.
* Nightly CI runs extended libFuzzer campaigns, ASan/UBSan security and full
  gates, extended property seeds, the full conformance mutation harness
  (`make mutation-full`), and release/bootstrap reproducibility.
* Current status for Phase 4: continuous CI fuzzing/sanitizers and the
  disclosure process are in place, and the Phase 0 unsafe/`unchecked`
  inventory plus sanitizer/fuzzer/property/mutation coverage record is in
  [`unsafe-audit.md`](unsafe-audit.md) §"Phase 0 safety baseline"; a
  long-running dedicated fuzzing cluster and independent external security
  audit remain open production-readiness items.
