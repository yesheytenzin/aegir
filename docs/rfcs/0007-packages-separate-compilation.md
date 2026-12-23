# 0007: Packages, Separate Compilation, Caching, and Supply-Chain Security

- **Status:** Accepted
- **Author(s):** Aegir maintainers (production-track RFC set)
- **Date:** 2026-12-21
- **Feature matrix row:** `packages.manifest_lock`, `packages.remote_sources`, `packages.cache`, `packages.separate_compilation`, `semantics.modules`, `types.prelude`, `security.suite`
- **Affects:** modules / packages / CLI / tooling / caching / security / internals

## Summary

The package layer is optional and deterministic. Single-file programs need no
manifest (`aegir run foo.agr` is unchanged). Projects with `lang.toml` get a
bounded strict manifest, path/git/static-registry dependencies with
deterministic semver resolution, checksums and optional Ed25519 signatures,
a byte-stable `lang.lock` (version 1), vendor/offline/audit/fetch commands, no
build scripts, hardened archive extraction, content-addressed executable and
single-file object caches, and per-package interface/IR/monomorphization
artifacts with incremental and `-j` parallel package scheduling. Native
emission and linking remain whole-program deterministic C. This RFC freezes
[`spec/packages.md`](../../spec/packages.md) §15,
[`spec/modules.md`](../../spec/modules.md) §14, and the single-file cache in
[`spec/tooling.md`](../../spec/tooling.md) §17.11, and records deferred
module privacy, hosted registry protocol, semver unions, and distributed/remote
caches.

## Motivation

Production build speed requires content-addressed caching, stable per-package
interfaces, per-package artifacts, monomorphization reuse, and parallel
scheduling; production supply-chain safety requires bounded untrusted-input
parsing, no arbitrary build scripts, checksum/signature verification, archive
hardening, and deterministic lockfiles. The repository already implements
these behaviors and tests them with local fixtures (including adversarial
archive/vendor/cache security tests) without network access. This RFC records
the accepted trust boundaries and cache/interface keys so later optimizations
can extend them without breaking determinism, offline reproducibility, or
security.

## Guide-level explanation

Single-file use needs nothing; a multi-module project adds `lang.toml`:

```toml
name = "demo"
version = "0.1.0"
entry = "main.agr"
compiler = ">=0.5.0"
features = ["fast"]

[dependencies]
util = { path = "../util" }

[features]
fast = []
```

Dependencies support exactly one source each: local `path`, `git = "https://..."`
(or local `file://` fixtures) with optional `rev`, or a static
`registry = "https://..."`/`file://` with an optional semver `version`
constraint. `build` keys/tables are rejected; manifests never execute code.

```sh
aegir build                       # resolve, lock, build with content-addressed cache
aegir build --locked --offline    # require matching lock, use cache/vendor only
aegir update                      # regenerate lang.lock after dependency changes
aegir vendor && aegir vendor --check
aegir audit --json                # verify lock, tree/interface hashes, vendor, symlinks
aegir fetch --locked
aegir tree --json
aegir build -j4                   # compile independent dependency packages in parallel
```

What users should expect:

* `lang.lock` (`version = 1`) records resolved name/version/source/source
  locator (`path`, pinned git `rev`, or registry checksum/optional signature),
  tree `hash`, `interface` hash, and features; any drift is `E0346` until
  `aegir update`/`add`/`remove`/`fetch`/`vendor` regenerates it (`--locked`
  additionally requires the file to exist).
* `vendor/<name>` copies are tree-hash verified; symlinks are refused;
  `--offline` prefers `vendor/` or the local cache and requires a matching lock
  entry for remote sources.
* Registry archives are verified against the index `sha256`; when
  `registry_key`/`$AEGIR_REGISTRY_KEY` pins a PEM Ed25519 key, a signature is
  required and verified with the host `openssl` binary via explicit argv.
* Archives are extracted by a bounded reader that rejects traversal,
  absolute paths, symlinks/hardlinks/devices, and oversized/unbounded entries.
* `aegir build`/`aegir run --release` reuse the content-addressed executable
  cache; single-file builds use an object cache; `--no-cache` bypasses both;
  `--emit=*` never caches; `--link` bypasses the executable cache. Artifacts
  and caches are deterministic and independent of `-j`.
* Module declarations currently share one flat program namespace: there is no
  `pub`/visibility modifier. Missing modules are `E0341`, cycles `E0340`,
  duplicate declarations `E0302`. Module privacy remains deferred.

## Reference-level specification

### Accepted current semantics

Normative rules: [`spec/packages.md`](../../spec/packages.md) §15.1–§15.8,
[`spec/modules.md`](../../spec/modules.md) §14.1–§14.3,
[`spec/tooling.md`](../../spec/tooling.md) §17.11,
[`spec/compatibility.md`](../../spec/compatibility.md) §20,
[`spec/security.md`](../internals/security.md), and
[`docs/internals/packages.md`](../internals/packages.md). Diagnostics `E0345`
(manifest) and `E0346` (resolution/lock/vendor/fetch/checksum/signature/
feature/compiler-constraint/artifact/cache) are registered in
[`spec/diagnostics.md`](../../spec/diagnostics.md) §09.2 and documented at
[`docs/reference/errors.md`](../reference/errors.md#E0345).

1. **Manifest (`lang.toml`).** Strict bounded line-oriented TOML subset: 1 MiB
   file, 1023-byte lines, NUL rejection, `#` comments, double-quoted strings
   with `\n`, `\t`, `\\`, `\"`. Keys: required `name` (`[a-z][a-z0-9_]*`,
   <64 bytes); optional `version` (default `0.0.0`), `description` (<512
   bytes), `entry` (default tries `src/main.agr`, then `main.agr`), `compiler`
   constraint (`>=`, `>`, `<=`, `<`, `=`, or `^` followed by
   `MAJOR.MINOR.PATCH`; violation `E0346`), `registry_key` (PEM path;
   `$AEGIR_REGISTRY_KEY` overrides), `features` (≤64 valid names), and
   `[dependencies]`/`[dev-dependencies]` (≤64 rows, exactly one source:
   `path`, `git` `https://`/`file://` with optional `rev`, or `registry`
   `https://`/`file://` with optional `version`; optional `features`).
   Unknown tables/keys are `E0345` with Levenshtein suggestions (<3);
   duplicate/invalid/oversized/NUL input and `build` keys (forbidden, no
   scripts) are `E0345`. HTTP and other insecure schemes are `E0346`.
2. **Semver and registry index.** Constraints are comma-separated conjunctions
   of `*`, exact versions, `=`, `>=`, `>`, `<=`, `<`, `^`, `~`; precedence is
   semver 2.0 (numeric prerelease comparison, releases after prereleases);
   prereleases satisfy only constraints mentioning a prerelease with the same
   major/minor/patch; duplicate index versions are rejected. A static registry
   base contains `index/<name>.toml` with `[[version]]` rows (`version`,
   `url`, required 64-hex `sha256`, optional `signature`, optional `yanked`);
   archive URLs/paths are validated to reject absolute/`..` escapes. The
   solver picks the highest non-yanked version satisfying all transitive
   constraints; conflicts/unsatisfiable constraints are `E0346`.
3. **Resolution, lock, vendor, offline, audit, fetch.** Path dependencies are
   canonicalized; git dependencies materialize at a pinned 40-hex commit under
   `<root>/build/deps/git/<urlhash>/<commit>`; registry archives cache under
   `<root>/build/deps/registry/<urlhash>/...`; cycles/nesting ≥32/source or
   version conflicts are `E0346`. Resolved packages record name, version,
   source, locator (pinned git rev or archive checksum/optional signature),
   tree `hash` (SHA-256 of sorted relative files excluding `build`, `vendor`,
   `.git`, `lang.lock`, symlinks), `interface` hash, and features. `lang.lock`
   is written deterministically (`version = 1`, sorted `[[package]]` entries);
   byte-for-byte drift or missing `--locked` lock is `E0346`. `aegir vendor`
   copies resolved trees into `vendor/<name>` (excluding `build`/`vendor`/
   `.git`), refuses symlinks, and writes `vendor/checksums.txt`;
   `aegir vendor --check` and any build with vendored deps verify tree hashes
   (`E0346` on mismatch). `--offline` resolves remote dependencies from
   `vendor/<name>` or local source cache with a matching lock entry. `aegir
   fetch` resolves and validates lock/fetches; registry archives verify
   `sha256` and, when a key is configured, Ed25519 signatures via
   `openssl pkeyutl -verify -pubin -rawin` (`E0346` on failure). `aegir audit`
   verifies lock consistency, locked interface/source hashes, vendor checksums
   and every vendored tree hash, and rejects symlinks anywhere in the vendor
   tree. `aegir tree` prints the deterministic dependency tree. Package
   commands `add`, `remove`, `update`, `fetch`, `vendor`, `audit`, `tree`
   emit deterministic human output or `schema_version: 1` JSON
   (`{"ok":false,"errors":[{"code","message"}]}` on `E0345`/`E0346`).
4. **Module loading.** Imports resolve `a/b.agr` or `a/b/mod.agr` (`.agr`
   wins) under entry dir, stdlib root, then sorted dependency roots;
   canonical paths deduplicate; cycles are `E0340`; missing/unreadable modules
   are `E0341`; import paths are identifier-only (≤8 segments, ≤256 nesting);
   all top-level declarations share one namespace (duplicates `E0302`, no
   visibility modifier); the prelude auto-imports `stdlib/prelude.agr` unless
   the entry is that file; module loading has no initializers or build scripts.
   Cross-module constants and generics are visible in the flat namespace.
5. **Separate compilation artifacts.** Every package produces a deterministic
   interface descriptor
   `<root>/build/<config>/artifacts/interfaces/<interface_hash>.iface`
   (schema `aegir-interface 1`) containing package name/version, ABI hash,
   layout hash, target (`lp64`), IR version, and sorted exports (structs/enums
   fields/variants with concrete layout sizes/alignments, generic parameters,
   function signatures including `extern "C"` and generic signatures).
   Interface hash is SHA-256 of the descriptor; layout hash covers exported
   concrete layouts plus the ABI record; descriptor generation caching keys on
   compiler/IR/ABI identity, package identity, and source tree hash (includes
   module constants so constant edits invalidate dependents).
6. **Per-package IR and monomorphization cache.** Each package emits
   `<root>/build/<config>/artifacts/packages/<name>/<key>.ir` plus `.meta`
   where `key` hashes compiler/IR/ABI/target, backend/config/optimization/
   check-elision/trap-frames flags, requested features, package source tree
   hash, and sorted reachable dependency interface hashes. `.ir` holds only
   the package's own verified/optimized functions in canonical symbolic form
   with source locations; `.meta` records key, package identity,
   interface/layout/source hashes, dependency interface descriptor, flags, and
   IR SHA-256. Dependency body-only changes leave dependent artifact keys and
   content unchanged; interface changes invalidate dependents; corrupted or
   missing artifacts rebuild; writes are atomic and skip identical content to
   keep timestamps stable. Root artifacts record only root-owned functions.
   Monomorphization entries live at
   `<root>/build/<config>/artifacts/mono/<key>.mono` keyed by
   compiler/IR/ABI/target/flags, template source slice hash, concrete
   instantiation signature, and concrete type arguments, with a self-describing
   key/length/body-SHA-256 header; corrupted/mismatched entries are rejected
   and re-emitted (RFC [0005](0005-generics-traits.md)).
7. **Incremental/parallel builds and caches.** Dependency packages compile in
   DAG order with up to `-j N` concurrent child processes (default 1); a
   package waits for dependency artifacts. Results are deterministic across
   `-j`; unchanged packages are not reparsed/rebuilt; default native
   emission/linking remains whole-program deterministic C `-O2`; opt-in
   `--lto` package builds partition dependency/root modules into deterministic
   compilation units (C or direct LLVM IR) linked with full LTO bitcode/objects
   (see RFC [0008](0008-backend-strategy.md)). Package `aegir build`/`aegir run
   --release` use `<root>/build/<config>/cache/<key>.{bin,meta}` (override
   `$LANG_CACHE`), keyed by compiler version/identity, host `$CC`
   identity/version, `rt.h` hash, IR version, runtime ABI, target, backend,
   optimization/native/check-elision/trap-frames flags, config, features CSV,
   root package tree hash, dependency-interface hash, and lock hash; `--link`
   bypasses the cache; `--emit=*` never caches; hits re-hash bounded `.bin`
   against `.meta` and require valid root IR; corrupt/symlinked entries are
   deleted/rebuilt; concurrent builds use unique temporary names and atomic
   renames. Single-file builds use the object cache
   `<cwd>/build/<config>/cache/<key>.{o,meta}` keyed by the canonical encoded
   optimized module plus spans, source path, flags, compiler/IR/ABI/target,
   compiler executable identity, host `$CC` identity/`--version`/flags,
   runtime include path, and `rt.h` SHA-256, linking fresh on hits
   ([`spec/tooling.md`](../../spec/tooling.md) §17.11).
8. **Archive/fetch hardening and trust.** Built-in `.tar`/`.tar.gz` extraction
   verifies header checksums, rejects absolute paths, `..`, empty components,
   symlinks/hardlinks/devices, and unsupported entry types before writing;
   enforces 10,000 entries, 16 MiB per entry, and 64 MiB total decompressed
   limits; strips a single top-level archive directory; gzip decompression
   uses argv-only `gzip -dc`. Git/HTTPS fetches use argv-only `git`/`curl`
   (`curl --proto =https --tlsv1.2 --max-time 60`, no shell), reject insecure
   schemes, and cap responses/archives at 64 MiB; `file://` fixtures exercise
   the same code offline. No package-provided scripts or code execute as part
   of resolution, fetch, extraction, audit, or build orchestration; package
   Aegir source is compiled by the same compiler, never run at build time.
   Manifests, lockfiles, archives, registry
   indexes, and vendored trees are untrusted input; caches/artifacts are local
   optimization state verified by content hashes with corrupt entries rebuilt
   (use `--no-cache` in hostile environments). The package engine is in the
   trusted core ([`trusted-core.md`](../internals/trusted-core.md)).

### Deferred items and open policy decisions

Explicitly **not accepted/deferred** today
([`spec/packages.md`](../../spec/packages.md) §15.3;
[`spec/00-overview.md`](../../spec/00-overview.md) §00.6): module
visibility/privacy modifiers, a hosted dynamic registry protocol beyond the
static signed index, semver range unions `||`, and distributed/remote build
caches (cross-package/module LTO is accepted opt-in via `--lto` per RFC
[0008](0008-backend-strategy.md)). Arbitrary build scripts are **forbidden, not
deferred** (manifests reject `build` keys and never execute package code).
Policy decisions requiring maintainer sign-off before future RFCs:

* Module privacy: whether `pub`/visibility modifiers are added, namespace/
  re-export rules, and how interface descriptors expose only public items
  without breaking the flat-namespace current programs.
* Hosted registry: API/protocol, transparency log/revocation/yank semantics,
  key distribution/rotation beyond pinned `registry_key`/`$AEGIR_REGISTRY_KEY`,
  and offline/partial-index behavior.
* Semver range unions `||`, richer constraint expressions, and lockfile
  migration if the solver/format evolves (format is versioned `version = 1`).
* Distributed/remote cache protocol, authentication, and trust model; caches
  are currently local optimization state, not a trust boundary for untrusted
  local attackers.
* Broader cross-package inlining/LTO tuning beyond the accepted deterministic
  opt-in `--lto` per-module unit split (see RFC
  [0008](0008-backend-strategy.md)).

## Proof obligations and tests

Invariants: manifest/lock/archive/index parsing is total and bounded; no
package code or shell executes; resolution/lock/artifacts are deterministic
and independent of `-j`; every correctness-affecting input is in cache keys;
corrupt/symlinked caches/artifacts are detected and rebuilt; vendor trees and
archives cannot escape their roots; checksums/signatures fail closed; body-only
changes do not invalidate dependents while interface changes do.

* Package/cache tests: `tests/tools/run_pkg_cache_tests.py` (manifest, lock
  generation/drift/`--locked`, features, vendor/offline, tree/fetch JSON,
  cache/link cases), `tests/tools/run_pkg_phase3_tests.py` (interface/artifact
  determinism, body vs interface/constant invalidation, flags/features
  invalidation, corruption recovery, monomorphization cache reuse/
  invalidation/recovery, `-j1`/`-j4`, concurrent builds, local git/file
  registry version selection, checksum/signature, tar traversal/symlink
  rejection, offline vendor, audit), and
  `tests/tools/run_native_cache_tests.py` (single-file object cache
  hit/miss/invalidation/corruption/emit/concurrency/debug semantics).
* Security/robustness: `tests/security/run_security_tests.py` under ASan/UBSan
  covers size/nesting limits, hostile inputs, manifest/lock limits,
  build-script rejection, dependency path validation, vendor symlink refusal,
  tar escapes/symlinks, corrupt cache hash hard-fail, proof/cache symlink
  handling, and stray-file checks; `scripts/check-forbidden.sh` static-checks
  forbidden calls; `tests/fuzz/fuzz_pkg_manifest.c` fuzzes manifest parsing
  (`make fuzz`); `tests/unit/test_core.c` covers manifest/lock/SHA-256/frontend
  helpers.
* Compatibility/tooling: `tests/compat/run_compat_tests.sh` checks `compiler`
  constraint acceptance/rejection; `tests/tools/run_tool_tests.sh` covers
  package commands/JSON and `aegir audit`; `tests/run-tests.sh` covers module
  resolution/prelude/parity; `make property`/`make mutation` cover corpus
  parity and mutation detection.
* Compile budgets: `make bench-strict` enforces stdlib/medium/incremental/
  cached/generic compile-time budgets from
  [`spec/budgets.toml`](../../spec/budgets.toml); `tests/tools/` tests assert
  artifact/cache determinism and clean-rebuild equality.

## Alternatives considered

* **General TOML parser / arbitrary build scripts** — rejected: a strict
  bounded subset and forbidden `build` keys keep manifests non-executable and
  auditable; arbitrary build scripts are a supply-chain escape hatch.
* **Hosted registry/API now** — deferred: the static signed index plus
  checksums/pinned keys covers offline and fixture-tested resolution without
  adding network protocol surface; hosted registry needs its own trust/
  revocation design.
* **Module privacy now** — deferred: the flat namespace is simple and the
  interface descriptors already enumerate exports; adding visibility affects
  source compatibility and interface format versioning.
* **Relaxing lock drift** — rejected: deterministic lock verification
  (`--locked`, audit) is central to reproducible/offline builds; drift is a
  hard `E0346` repaired by explicit commands.
* **Whole-program-only caching/artifacts (no separate compilation)** —
  rejected: per-package interfaces/artifacts, monomorphization cache, and `-j`
  scheduling provide the production compile-speed targets while keeping
  whole-program C emission as the deterministic final step.
* **Distributed/remote build cache or cross-package LTO required for
  correctness** — rejected: both are optional performance features; local
  content-addressed caches and whole-program linkage are sufficient and
  deterministic.

## Compatibility and migration

Package formats (`lang.toml`, `lang.lock` version 1, vendor checksums,
`compiler` constraint) are stable-tier and versioned; old lockfiles remain
readable or fail with a migration diagnostic, and format evolution requires a
new version/migration note. Accepted package features
(`packages.remote_sources`, `packages.separate_compilation`) append to M4/M5
without changing existing single-file or path-dependency programs; `E0345`/
`E0346` keep codes/meanings. No keywords or grammar productions are added.
The package engine, archive hardening, and cache checks are covered by the M5
compatibility/security corpus and `docs/guide/migration/0.6.0-m6.md` where
production additions touch package usage. Deferred module privacy, hosted
registry, semver unions, and distributed caches are not accepted syntax/
manifest keys; enabling them later requires a new RFC and spec/format/migration
updates per [`spec/compatibility.md`](../../spec/compatibility.md) §20 and
[`spec/version.md`](../../spec/version.md) §V.3.
