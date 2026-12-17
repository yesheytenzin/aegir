---
name: ci-and-release
description: Set up CI/CD and release engineering for a new language — matrix builds (debug/release/asan/tsan), test/verify/bench/docs gates, fuzz schedule, reproducible artifacts, checksums, versioning and changelog checks, docs deploy, and rollback. Use when adding or changing CI workflows, release scripts, versioning policy, or the build matrix.
license: MIT
---

# CI and Release Engineering

CI enforces the gates that keep agents honest: every push must run the full definition-of-done, and releases must be reproducible, versioned, and gated. Keep workflows thin (call `make` targets/scripts that mirror local commands) so CI never tests a different pipeline than developers run.

## CI pipeline (`.github/workflows/` or equivalent)

- **On every push/PR (`ci.yml`), in parallel where independent:**
  1. **Build matrix:** `debug`, `release`, `asan` (ASan+UBSan, `-fno-sanitize-recover=all`), `tsan` (concurrency suite); GCC and Clang where cheap; `make -j` with warnings as errors.
  2. **Gates:** `lang test` (conformance + differential + property smoke + tools/CLI), `lang verify`, `lang bench --check` (release; on dedicated/stable runner or tolerance-adjusted), `lang docs --check`, `lang fmt --check`, `lang spec-check`, `lang lint` (per `formatter-and-lint`).
  3. **Sanitizer/fuzz smoke:** short libFuzzer runs (`-max_total_time`), MSan job if infra supports.
  4. **Generated-C check:** emitted C for goldens compiles warning-free, `_Static_assert` layout checks pass.
  5. **Bootstrap job** (when applicable): stage0→stage1→stage2 fixpoint.
  6. **Docs build:** generate docs site/headings, link checker (offline internal links; external links on schedule/cached).
- **Nightly/scheduled (`fuzz.yml`, `perf.yml`):** longer fuzz/property/mutation runs, benchmark trend across hardware class, external link check, dependency/security audits, MSan, valgrind. Failures open/annotate issues rather than blocking PRs except regressions in tracked baselines.
- **Determinism/parallelism:** CI must not depend on wall-clock ordering; use pinning (toolchain versions, container image/runner version) and cache keys that include compiler/OS/arch; cache brokenness must only slow CI (never fail or skip a gate incorrectly) and be bypassable (`--no-cache` job on main/nightly).
- **Jobs fail loudly:** no `continue-on-error` on gates; matrix excludes only explicitly documented platform combos with an issue link; timeouts set per job/step and on tests (`test-and-conformance-harness`); upload logs/goldens/diffs on failure; secrets not exposed to PR jobs.
- **Required status checks** configured in the repo docs (`CONTRIBUTING.md`) matching the gate names; branch protection documented.

## Versioning and release

- **Versioning:** language/compiler semver aligned with stdlib; pre-1.0 policy documented (`0.x` minor may break with migration notes); `VERSION` single source read by build and `lang --version`; `lang` version includes compiler git hash + spec version + backend (human and `--json`). Breaking changes require spec/CHANGELOG/migration note (`compatibility-and-migration`) before release.
- **Release checklist (script in `scripts/release.sh`):**
  1. Clean tree, tag `vX.Y.Z`, `CHANGELOG.md` section matches version/date (script verifies), no `TODO`/unreleased entries missing.
  2. Full gate on release tag: debug/release/asan tests, verify, bench --check, docs, spec-check, bootstrap fixpoint; CI release workflow runs the same and is the only source of published artifacts.
  3. **Reproducible artifacts:** build twice (or verify against rebuilt hash); tarballs contain source + pinned bootstrap + stdlib + LICENSE + README + CHANGELOG; no build paths/timestamps (fixed mtimes, `--file-prefix-map`, sorted tar); checksums (SHA-256) + optional minisign/GPG signature; SBOM/provenance (artifact attestation) where cheap.
  4. Binaries per supported OS/arch (Linux/glibc or musl policy documented; macOS/Windows only if CI supports/tests them — no untested binaries published). Static vs dynamic runtime policy documented.
  5. Publish: tagged release with notes generated from CHANGELOG (links to migration/spec diffs), docs site version deployed from the same commit, checksums/attestations attached; registry/site updated only after successful gate.
  6. **Rollback:** previous release artifacts retained; yank policy documented (`lang` prints yank notice for affected versions); roll back by re-tagging/reverting commit + re-running release with incremented version — never mutate a published tag/artifact (publish a new patch).
- **Post-release verification:** from a clean container/VM, download artifacts by checksum, verify signature, `lang run hello.lang`, `lang build --release`, `lang test` on examples, bootstrap build from source tarball; smoke script in `scripts/verify-release.sh` usable locally/CI.
- **Docs deploy:** docs built from tag commit, versioned paths (`/docs/X.Y/` + `/latest`), old versions retained; links to errors anchors stable.

## Tests and docs for the process

- Workflow YAML is reviewed like code; `make ci-local`/`scripts/ci-local.sh` mirrors the main CI gates locally (same flags) and is documented in `CONTRIBUTING.md`.
- Release script tested with dry-run (`--dry-run`) on a throwaway version/tag in CI; checksum/provenance generation tested; reproducibility test (two clean builds → identical sha256) runs in nightly.
- `docs/internals/release-process.md` documents branching/tagging, gate list, yanking/rollback, artifact matrix, and who/what may publish; `CHANGELOG.md` + `CONTRIBUTING.md` link to it.
- Keep action versions/toolchains pinned (Dependabot/renovate or manual with review); no unpinned third-party actions with repo write access.

## Checklist

- [ ] Gate set in CI matches `language-blueprint` definition-of-done exactly (same commands, no weaker variants); local mirror script works.
- [ ] Build matrix debug/release/asan/tsan + sanitizers green; failures upload artifacts and block merge.
- [ ] Release script: version consistency, reproducible tarballs, checksums/signatures, pinned bootstrap, clean-container verify; dry-run tested.
- [ ] Versioning policy + migration requirement documented; `lang --version` single-source; spec version linked.
- [ ] Tag immutability/rollback/yank policy documented and followed; docs deploy versioned from tag.
- [ ] Pinned toolchains/actions, cache correctness non-blocking, secrets scoped; nightly fuzz/perf schedule documented.
