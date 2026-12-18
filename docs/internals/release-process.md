# Aegir release process (M5)

Releases are cut from tagged, clean commits whose version is single-sourced in
[`VERSION`](../../VERSION). The version string is `0.6.0-m5` for M5 and is
compiled into `lang version` (`aegir 0.6.0-m5`) and referenced consistently in
`spec/version.md`, `spec/features.toml`, `grammar/grammar.ebnf`, README, docs,
and CHANGELOG.

## Versioning and migration policy

* Pre-1.0 versions use `MAJOR.MINOR.PATCH-mN` where `-mN` is the milestone
  lane. Every milestone bumps the version and adds a migration note under
  `docs/guide/migration/<version>.md`.
* Source-incompatible changes or intentionally changed diagnostic/trap/CLI
  output must update the spec, grammar, features, tests, docs, and migration
  note in the same change. M5 adds deprecation/`lang fix`/`E0347`/`W0200`,
  file/argument builtins, bytecode v6/ABI 4, agent JSON updates, and the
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
   `lang test` (stdlib/conformance/docs), `lang doc --check`, fmt/lint corpus,
   tool/package/cache/LSP/tree-sitter tests, compatibility/fix/agent,
   onboarding, complexity, self-hosting bootstrap stage0->stage1->stage2 and
   fixpoint/selfhost tests, fuzz smoke, property checks, FFI, goldens,
   benchmarks/compile budgets, release dry-run, forbidden-call check.
3. `CHANGELOG.md` has a non-empty `## [<version>]` section with date.
4. `README.md`, `spec/version.md`, `spec/features.toml`,
   `grammar/grammar.ebnf`, `docs/reference/stdlib/` reference the version and
   are in sync (`lang doc --check`).
5. Working tree is clean and tagged `v<version>` (checked by release script
   when `--check-tag` is used; clean-tree is enforced for real releases).
6. `SECURITY.md`, threat model, TCB list, and unsafe audit are current for the
   new subsystems (modules/packages/cache/tools/LSP/stdlib/file-args/bootstrap
   subset/`lang fix`).
7. The stage0 source pin (`bootstrap/stage0/SOURCES.sha256`) matches `src/` and
   `make bootstrap fixpoint selfhost-test` passes; release artifacts include
   host source, `bootstrap/` source, and the stage0 pin.

## Reproducible artifacts and checksums

`scripts/release.sh` supports:

```sh
scripts/release.sh --dry-run          # version check + reproducible tarball check, no publish
scripts/release.sh --check-tag        # enforce tag v<version> and clean tree
scripts/release.sh --out-dir dist     # write tarball + .sha256 (default dist/)
```

The script:

* Verifies the single-source version against CHANGELOG, spec, grammar,
  features, README, and the built `build/release/lang version` output.
* Optionally checks the exact git tag `v<version>` and, for non-dry-run,
  requires a clean working tree.
* Builds `aegir-<version>.tar.gz` from a sorted file list (excluding `.git`,
  `build`, `dist`, `.pi`), with fixed `mtime=@0`, uid/gid 0, normalized pax
  headers, `aegir-<version>/` prefix, and gzip `-n`, including `stdlib/`,
  `grammar/tree-sitter/`, `editors/`, `benchmarks/`, and docs. It builds the
  tarball twice to confirm byte-identical SHA-256 before publishing/copying.
* Writes `aegir-<version>.tar.gz.sha256` alongside the tarball.
* Includes `bootstrap/` source and `bootstrap/stage0/` pin metadata so the
  release can be bootstrapped offline from source (`make bootstrap
  selfhost-test`); no prebuilt stage binary is fetched.

Native compiler builds use `-fdebug-prefix-map=<tmpdir>=aegir-build` for
generated C compilation; building from a relative source path yields
reproducible source paths in `#line` directives. Sanitizer/config differences
are not expected to be byte-identical; release binaries built from the same
toolchain and source path are deterministic.

## Rollback and yank

If a released artifact is defective, do not delete or rewrite the tag. Add a
CHANGELOG "yanked" note, remove the affected download checksum from the
release page if applicable, and publish a fixed milestone/version with a
migration note. CI artifacts are retained per workflow retention policy.

## CI

`.github/workflows/ci.yml` runs the same make/script gates plus a dedicated
bootstrap/fixpoint/selfhost job on every push/PR
with a `debug`/`release`/`asan` build matrix plus `tsan`, spec/docs/tool/LSP
gates, fuzz, benchmark, and release dry-run jobs. `.github/workflows/
nightly.yml` runs scheduled longer fuzz, security, property, and
reproducibility/benchmark checks. Actions are pinned to immutable commits and
default permissions are read-only. `scripts/ci-local.sh` mirrors the full
sequence locally including fmt/lint corpus checks.

## Release communication

Release notes include: the `CHANGELOG.md` section for the version, a one-line
migration command when applicable (`lang fix --check --json` / `lang fix`), a
link to the migration guide, deprecation/removal announcements with their
window, and a short contributor thank-you. Breaking changes announce the
deprecation one milestone before removal; security fixes point to
`SECURITY.md` and the advisory process. Announcements never promise stability
beyond [`docs/reference/stability.md`](../reference/stability.md).
