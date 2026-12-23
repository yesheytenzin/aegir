# Aegir release process (M5)

Releases are cut from tagged, clean commits whose version is single-sourced in
[`VERSION`](../../VERSION). The version string is `0.6.0-m5` for M5 and is
compiled into `aegir version` (`aegir 0.6.0-m5`) and referenced consistently in
`spec/version.md`, `spec/features.toml`, `grammar/grammar.ebnf`, README, docs,
and CHANGELOG.

## Versioning and migration policy

* Pre-1.0 versions use `MAJOR.MINOR.PATCH-mN` where `-mN` is the milestone
  lane. Every milestone bumps the version and adds a migration note under
  `docs/guide/migration/<version>.md`.
* Source-incompatible changes or intentionally changed diagnostic/trap/CLI
  output must update the spec, grammar, features, tests, docs, and migration
  note in the same change. M5 adds deprecation/`aegir fix`/`E0347`/`W0200`,
  file/argument builtins, bytecode v9/ABI 7, agent JSON updates, and the
  bootstrap subset lane; see
  [`docs/guide/migration/0.6.0-m5.md`](../guide/migration/0.6.0-m5.md).
* Tags are immutable: `v<version>` points at the release commit. A broken
  release is withdrawn by publishing a new patch/milestone; tags are never
  force-moved. Docs are versioned from the tag in the repository.

## Pre-release checklist

1. `make distclean`, clean debug/release/asan/tsan builds with `-Werror`.
2. `scripts/ci-local.sh` (or the equivalent CI matrix) passes completely:
   unit, spec-check, conformance/VM/ref/native under debug/release/asan,
   concurrency under TSan, verify, security, debug/gdb, examples, stdlib DAG,
   `aegir test` (stdlib/conformance/docs), `aegir doc --check`, fmt/lint corpus,
   tool/package/cache/LSP/tree-sitter tests, native backend tests
   (`make native-backend-test`; no host C compiler for `--backend=native` and
   stage0->stage1), compatibility/fix/agent,
   onboarding, complexity, self-hosting bootstrap stage0->stage1->stage2 and
   fixpoint/selfhost tests, fuzz smoke, property checks, FFI, goldens,
   platform matrix tests, release artifact/signing tests, benchmarks/compile
   budgets, release dry-run, forbidden-call check. For safety/runner changes,
   also run the deterministic mutation harness (`make mutation`, or
   `make mutation-full`); nightly CI runs the full corpus.
3. `CHANGELOG.md` has a non-empty `## [<version>]` section with date.
4. `README.md`, `spec/version.md`, `spec/features.toml`,
   `grammar/grammar.ebnf`, `docs/reference/stdlib/` reference the version and
   are in sync (`aegir doc --check`).
5. Working tree is clean and tagged `v<version>` (checked by release script
   when `--check-tag` is used; clean-tree is enforced for real releases).
6. `SECURITY.md`, threat model, TCB list, security-process/CVE guidance,
   supported platform matrix, and unsafe audit are current for the new
   subsystems (modules/packages/cache/tools/LSP/stdlib/file-args/bootstrap
   subset/`aegir fix`/release verification).
7. The stage0 source pin (`bootstrap/stage0/SOURCES.sha256`) matches `src/` and
   `make bootstrap fixpoint selfhost-test` passes; release artifacts include
   host source, `bootstrap/` source, and the stage0 pin. The stage0 source
   build still requires a host C compiler; stage1 is built with
   `--backend=native` (system `ld`/`librt.a`, no C compiler), while
   stage2/fixpoint compile bootstrap-emitted C with the host `CC`.
8. Verify a staged release artifact set with
   `scripts/verify-release.sh <out-dir> --pubkey <release-key.pem> --extract <tmp>`
   and, for final candidates, add `--bootstrap` to prove offline bootstrap
   from the extracted tarball.

## Reproducible artifacts, SBOM, provenance, and signatures

`scripts/release.sh` supports:

```sh
scripts/release.sh --dry-run                         # version/tarball/SBOM/provenance reproducibility, no publish
scripts/release.sh --check-tag                       # enforce tag v<version> and clean tree
scripts/release.sh --sign-key <pem> --out-dir dist   # signed release artifacts (default dist/)
scripts/release.sh --allow-unsigned --out-dir dist   # explicit local unsigned artifacts only
```

The script:

* Verifies the single-source version against CHANGELOG, spec, grammar,
  features, README, and the built `build/release/aegir version` output.
* Optionally checks the exact git tag `v<version>` and, for non-dry-run,
  requires a clean working tree. Non-dry-run artifacts require
  `--sign-key`/`AEGIR_SIGNING_KEY` unless `--allow-unsigned` is explicitly
  passed; signing uses `openssl dgst -sha256 -sign` over `SHA256SUMS`.
* Builds `aegir-<version>.tar.gz` from a sorted file list (excluding `.git`,
  `build`, `dist`, `.pi`), with fixed `mtime=@0`, uid/gid 0, normalized pax
  headers, `aegir-<version>/` prefix, and gzip `-n`, including `stdlib/`,
  `grammar/tree-sitter/`, `editors/`, `benchmarks/`, and docs. It builds the
  tarball twice to confirm byte-identical SHA-256 before publishing/copying.
* Generates deterministic `aegir-<version>.sbom.cdx.json` (CycloneDX 1.5 with
  per-file SHA-256 components, source-tree hash, stage0 pin, and tarball hash)
  and `aegir-<version>.provenance.json` (in-toto/SLSA-style statement with
  version, source commit, source-tree hash, tarball digest, build parameters,
  and dirty-tree flag) via `scripts/release-metadata.py`; both are generated
  twice and compared byte-for-byte. Timestamps derive from the source commit
  epoch (`SOURCE_DATE_EPOCH`), not wall-clock time.
* Writes `aegir-<version>.tar.gz.sha256`, a `SHA256SUMS` manifest covering the
  tarball, SBOM, and provenance, and `SHA256SUMS.sig` when signing.
* Includes `bootstrap/` source and `bootstrap/stage0/` pin metadata so the
  release can be bootstrapped offline from source (`make bootstrap
  selfhost-test`); no prebuilt stage binary is fetched.
* `scripts/verify-release.sh <dir-or-tarball>` re-checks the checksums,
  verifies the signature against `--pubkey` (fail-closed unless
  `--allow-unsigned`), validates SBOM/provenance consistency and tarball
  member safety (absolute/`..` paths, symlinks, duplicates, hash inventory),
  and with `--extract` checks version/stage0 pin inside the extracted tree;
  `--bootstrap` additionally runs the offline bootstrap lane from the tarball.

Native compiler builds use `-fdebug-prefix-map=<tmpdir>=aegir-build` for
generated C compilation; building from a relative source path yields
reproducible source paths in `#line` directives. Sanitizer/config differences
are not expected to be byte-identical; release binaries built from the same
toolchain and source path are deterministic. Optional `--lto`/`--pgo-*` builds
are reproducible across fresh/cache-hit builds via `-g0`,
`-frandom-seed=aegir-build`, relative prefix maps, and cache keys that include
backend/LTO/PGO/profile inputs and deterministic per-module LTO units; direct
`--emit=llvm` produces deterministic textual LLVM IR in-process (no toolchain)
and optional `--backend=llvm` compiles/links that IR deterministically with
clang/`$LLVM_CC` (never `$CC`). Release
gates continue to exercise the default C `cc -O2` path (`make bench-strict`)
and validate optional-tier flags/determinism in `tests/tools/`.

## Platforms

Tier 1 supported platforms are Linux x86-64 and Linux ARM64 (glibc/Ubuntu
24.04 reference environment); macOS and Windows are not supported, and other
Linux architectures are untested. See [`platforms.md`](platforms.md) for the
matrix, toolchain prerequisites, and CI job mapping.

## Rollback and yank

If a released artifact is defective or vulnerable, do not delete or rewrite
the tag. Mark the release yanked in the advisory (`docs/internals/security-process.md`)
and `CHANGELOG.md`, remove the affected download/checksum from the release page
if applicable, publish a fixed milestone/version with a migration note, and
update `SECURITY.md`/advisory records. If a signing key is compromised, stop
using it, publish a P0 advisory, rotate to a new key, and sign only a new
version; never re-sign old tags. CI artifacts are retained per workflow
retention policy. The full CVE/disclosure/advisory workflow is in
[`security-process.md`](security-process.md).

## CI

`.github/workflows/ci.yml` runs the same make/script gates plus a dedicated
bootstrap/fixpoint/selfhost job and a Linux ARM64 (`ubuntu-24.04-arm`) job on
every push/PR with a `debug`/`release`/`asan` build matrix plus `tsan`,
spec/docs/tool/LSP gates, platform/release artifact tests, fuzz, benchmark,
and release dry-run jobs. `.github/workflows/nightly.yml` runs scheduled
longer fuzz, security, property, full mutation (`make mutation-full`), and
reproducibility/benchmark checks.
Actions are pinned to immutable commits and default permissions are read-only.
`scripts/ci-local.sh` mirrors the full sequence locally including fmt/lint
corpus checks.

## Release communication

Release notes include: the `CHANGELOG.md` section for the version, a one-line
migration command when applicable (`aegir fix --check --json` / `aegir fix`), a
link to the migration guide, deprecation/removal announcements with their
window, and a short contributor thank-you. Breaking changes announce the
deprecation one milestone before removal; security fixes point to
`SECURITY.md` and the advisory process. Announcements never promise stability
beyond [`docs/reference/stability.md`](../reference/stability.md).
