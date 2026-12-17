---
name: package-manager
description: Design and implement the package manager and dependency resolution for a new language — optional manifest, pinned dependencies (path/git/registry) with content hashes, interface-based rebuild invalidation, offline/vendoring, integrity and security rules, and semver/compatibility policy. Use when adding a manifest file, dependency resolution, lock behavior, registry/vendoring, or changing `lang` build/run dependence on packages.
license: MIT
---

# Package Manager

Keep packaging optional for local development (`lang run file.lang` still needs nothing) and boring when used: a minimal manifest, explicit pinned dependencies, content-addressed integrity, no network during normal builds once resolved, no hidden code execution at build time (no arbitrary build scripts by default).

## Manifest and package model

- **`lang.toml` is optional metadata at a package root**, fields: `name` (lowercase, valid identifier), `version` (semver), `description`, `entry` (optional), `dependencies` table, `dev-dependencies`, `features` (opt-in experimental flags), `compiler` (min language version). No `[build]` scripts by default; if ever allowed, explicit opt-in with sandbox + documented, otherwise forbidden (build must be `lang build` semantics only).
- **Dependencies** point to:
  - `path = "../lib"` — local path, must be inside workspace or absolute; canonicalized, no cycle allowed;
  - `git = "https://…", rev = "<commit>"` — pinned full commit hash required (tags/branches allowed only as `ref` but lock resolves to commit; manifest may use tag/branch for convenience, lock pins hash);
  - `registry = "<name>", version = "^1.2"` — resolution via registry index (see below), manifest semver ranges, lock pins exact version + content hash.
  - Dependency names unique per package; rename (`alias=`) optional; dependency's public interface only visible (interfaces from `cli-and-build-system`).
- **Resolution:** deterministic resolver (highest compatible version, no dynamic backtracking surprises; if SAT/backtracking needed, deterministic tie-breaks + tested); transitive deps resolved once; version conflicts are errors with the full conflict path rendered. **No transitive dependency on dev-dependencies.** Workspace inheritance/overrides optional later; keep rules in `docs/reference/packages.md` + `spec/packages.md`.
- **Locking (`lang.lock`):** generated for any dependency (including path/git); pins exact versions/commit hashes + content hashes + source URLs; committed to VCS; `lang build` uses lock; updates only via explicit `lang update`/`lang add`; `--locked` fails if lock needs changes (CI default when lock exists). No lockfield changes on normal build. Lockfile is deterministic sorted/format-stable.
- **Vendoring:** `lang vendor` materializes resolved sources into `vendor/` with hashes + license files; `--offline`/`vendor` mode uses it exclusively; build never touches network in offline mode; `lang vendor --check` verifies hashes.
- **Registry (later):** sparse index or local tarball index with signed/checksummed package tarballs; fetch over HTTPS only; cache under `~/.cache/<lang>/pkg` keyed by content hash; integrity verify on every use (hash mismatch = hard error, never warn-and-continue). Publisher auth/signing is out of scope for v1 but document trust model (`security-and-threat-model`).

## Build integration

- **Cache keys** include dependency interfaces hashes, resolved versions, features, compiler version (`cli-and-build-system`); changing a dependency interface invalidates dependents, changing body only doesn't; lockfile changes invalidate the resolution graph cache.
- **Isolation:** native build scripts/libc linking are not allowed in dependencies; generated code cannot `include` arbitrary absolute paths; dependency source is read-only to build. No post-install hooks. Path traversal/zip-slip protection for registry tarballs (validate entry paths on extract, reject absolute/`..` paths, size limits).
- **Security:** manifest/lock parsing is untrusted input → bounds-checked, checked lengths/counts, fuzz parser; network fetch uses explicit TLS validation (system CA or vendored verified store), timeouts, redirect policy (same host/HTTPS only), size limits; no credentials in URLs logged; git clone via `git` subprocess with explicit argv, pinned rev verified after checkout (`git rev-parse` matches lock), shallow fetch where safe; sandbox/manifest path escape prevention. Audit command `lang audit` optional later (advisories).
- **Features:** optional manifest `features` toggles compile-time cfg flags visible to the language (`cfg(feature="x")` or equivalent per spec); features must be additive (no behavior change when off), validated against unknown feature names, and recorded in lock/resolution; feature combinations tested (at least pairwise).
- **CLI (`cli-and-build-system`):** `lang add/remove/update`, `lang tree`, `lang fetch` (resolve + cache), `lang build --locked/--offline`, `lang vendor`; error messages with action guidance and registered codes. All commands honor `--json` for machines.
- **Version/compat policy:** semver meaning documented (`compatibility-and-migration`); yanked versions handled (lint/error unless locked and using same pin with `--allow-yanked`), breaking changes require major bump, 0.x rules stated. Stdlib/runtime are not packages; language version constraint checked at build.

## Tests and gates

- Unit: manifest/lock parser (valid/invalid/golden + fuzz), resolver (version selection, conflicts, cycles, path/git/registry, deterministic output), lockfile round-trip stability, cache key composition, path-escape extraction tests.
- Integration tests (local fixtures, no real network): path deps build, git deps with local repo + pinned rev (CI job), vendored/offline build, `--locked` failure on drift, transitive dep change invalidates only dependents, feature toggle builds, corrupt hash/checksum fails hard, unknown fields/typo in manifest produce clear diagnostic (with suggestion), manifest version constraint mismatch error.
- Security tests: malicious tarball path traversal, symlink escapes, duplicate lock entries, huge dependency counts/limits, untrusted manifest deeply nested → no crash/OOM under ASan/UBSan + fuzz; network fetch tests only against local HTTPS fixture server (no external network in CI).
- Determinism/reproducibility: same manifest+lock resolves identically on Linux and clean cache; vendored tarball build byte-identical per `cli-and-build-system`.
- Docs: `docs/reference/packages.md` with manifest/lock examples doc-tested; `docs/guide/` packaging tutorial; CHANGELOG for changes; errors registered in `spec/diagnostics.md` with docs links.

## Checklist

- [ ] Manifest optional; single-file `lang run` unaffected; no config/build scripts executing arbitrary code.
- [ ] Every dependency kind pinned by content/commit + lockfile committed/deterministic/`--locked`/`--offline` tested.
- [ ] Resolver deterministic; conflicts clear; cycles rejected; features additive + validated.
- [ ] Integrity verification hard-fails; tarball/path extraction hardened; network only over HTTPS with limits; git rev verified.
- [ ] Cache keys include version/interface/feature/lock inputs; incremental invalidation integration tests green.
- [ ] Manifest/lock parser fuzzed + sanitizer clean; CLI docs + doc-tested examples + registered diagnostics updated.
