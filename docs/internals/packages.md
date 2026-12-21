# Internals: packages, separate compilation, lockfile, vendor, and cache

Implementation lives in `src/tools/pkg.c`, `src/tools/pkg_artifact.c`,
`src/tools/pkg_archive.c`, and `src/tools/pkg_semver.c`; normative behavior is
in `spec/packages.md` (§15). This page explains the mechanics and trust
boundaries.

## Flow

1. `pkg_prepare(input, opts, ctx, ...)` locates `lang.toml` in the input's
   directory or the current directory. Without a manifest it enters
   **single-file mode** (no package cache, no dependency roots) so
   `lang run file.agr` remains zero-setup; native single-file builds use the
   separate content-addressed object cache in the driver
   (`docs/internals/pipeline.md`, `spec/tooling.md` §17.11).
2. Manifest parsing is a strict bounded TOML-subset parser (1 MiB file, 1023
   byte lines, 64 deps, 64 features, NUL rejection, unknown-key Levenshtein
   suggestions). It never executes anything. `build` keys are rejected in both
   root and extracted dependency manifests. Dependencies support one source:
   `path`, `git` (HTTPS/`file://`, optional `rev`), or `registry`
   (HTTPS/`file://`, optional `version` constraint); `registry_key` pins a
   PEM Ed25519 public key for registry archive signatures.
3. The resolver walks dependencies recursively: path dependencies are
   canonicalized (`realpath`); git dependencies are materialized at a pinned
   40-hex commit under `<root>/build/deps/git/`; registry dependencies load
   the static `index/<name>.toml` from the registry/cache, select the highest
   non-yanked version satisfying all transitive constraints (deterministic
   semver solver, bounded restarts on conflicts), verify the archive `sha256`
   and optional Ed25519 signature, and extract into
   `<root>/build/deps/registry/`. Cycles, nesting >= 32, version/source
   conflicts, and unsatisfied constraints are `E0346`.
4. Each package's interface descriptor is generated (cached by package
   identity + source tree hash) from its `.agr` declarations: exports, types,
   generic signatures, ABI hash, and layout hash. The descriptor hash is the
   package `interface` recorded in the lockfile.
5. The lockfile text is generated deterministically (`version = 1`,
   `[[package]]` entries with name, version, source, source locator
   `path`/`git`+`rev`/`registry`+`checksum`(+`signature`), `hash` tree hash,
   `interface`, features). Existing locks must match byte-for-byte; `--locked`
   additionally requires existence. `lang update`/`add`/`remove`/`fetch`/
   `vendor` regenerate the lock atomically. `lang audit` checks lock
   consistency plus vendor checksums and symlink absence.
6. If a `vendor` tree exists, tree hashes are verified against the resolved
   lock hash; mismatches fail `E0346` before compilation. `lang vendor`
   refuses symlinks and skips `build`, `vendor`, `.git`; it writes
   `vendor/checksums.txt`. `--offline` resolves remote dependencies from
   `vendor/<name>` (or the local source cache) using the matching lock entry.
7. Dependency roots are passed to the front end (`aegir_set_dependency_roots`)
   in sorted name order; module imports search entry dir, stdlib, then these
   roots (`spec/modules.md` §14.1). Within a compilation the stdlib/entry
   directories are resolved once and module files are deduplicated by
   canonical path.

## Separate compilation artifacts

Under `<root>/build/<config>/artifacts/`:

* `interfaces/<hash>.iface` — content-addressed interface descriptors
  (`aegir-interface 1`, exports/type layouts/generic signatures/ABI/layout
  hashes); the descriptor-generation cache key includes compiler version,
  IR version, runtime ABI, target, package identity, and source tree hash so
  compiler/IR/ABI changes invalidate cached parses.
* `packages/<name>/<key>.{ir,meta}` — per-package normalized link-ready IR
  artifacts and metadata. The key hashes compiler/IR/ABI/target, backend,
  config, optimization/check-elision/trap-frames flags, features, package
  source hash (tree hash excluding `build`/`vendor`/`.git`/`lang.lock`/
  symlinks), and sorted reachable dependency interface hashes. `.ir` contains
  only the package's own verified/optimized functions in canonical symbolic
  form (structural type keys, callee signatures, literal strings); `.meta`
  records all inputs and the `.ir` SHA-256. Writes skip identical content so
  timestamps stay stable across no-op/cache-hit builds; corrupted artifacts
  are detected by hash and rebuilt.
* `mono/<key>.mono` — monomorphization cache keyed by compiler/IR/ABI/target/
  flags, template source slice hash, concrete instantiation signature, and
  concrete type arguments. Header records key, body length, and body SHA-256
  (`mono <key> <len> <sha256>`); corrupted/mismatched entries are re-emitted.
  Unrelated source edits reuse entries; template body or type-argument changes
  create new keys.

Dependency packages are compiled in a DAG scheduler with up to `-j N`
concurrent child processes (default 1); a package waits for its dependency
artifacts before compiling. Root package artifacts are recorded from the
verified optimized program restricted to root-owned functions. Native
emission/linking remains whole-program deterministic C (`cc -O2`); cross-
package inlining/LTO is optional and not required for correctness.

## Content-addressed executable cache

In package mode, `lang build` / `lang run --release` computes a SHA-256 key
over compiler version, compiler executable identity, host `$CC` identity and
`--version`, `rt.h` hash, IR version, runtime ABI version, target, backend,
optimization level, native/check-elision/trap-frames flags, config, features
CSV, package tree hash (excluding `build`, `vendor`, `.git`, `lang.lock`, and
symlinks), dependency-interface hash, and lock hash. `--link` builds bypass
the executable cache. Cache entries live in
`<root>/build/<config>/cache/<key>.{bin,meta}` (override with `LANG_CACHE`)
and use `O_NOFOLLOW` bounded reads plus temporary file + rename writes. Hits
re-hash the bounded `.bin` contents against `.meta` before executing/copying,
and require the root package IR artifact to be valid (a corrupted artifact
forces recompilation to repair it); corrupted or symlinked cache entries are
deleted and rebuilt. Cache hits preserve forwarded `--` program arguments.
Concurrent builds sharing cache or artifact directories rely on unique
per-process temporary names and atomic renames. `--no-cache` bypasses
reads/writes; `--emit` never caches.

## Single-file native object cache

Non-package builds (no `lang.toml`) cache compiled objects rather than final
executables in `src/driver/driver.c`:
`<cwd>/build/<config>/cache/<key>.{o,meta}` (override `LANG_CACHE`). The key
hashes the canonical encoded optimized module plus line/column spans, source
path used for `#line`/trap frames, optimization/check-elision/trap-frames/
config flags, compiler version/IR version/runtime ABI/target, the compiler
executable's identity (ELF build-id, falling back to SHA-256), host `$CC`
identity and `--version` output, `cc` compile flags (including sanitizer and
normalized temp-prefix mapping), absolute runtime include directory, and
`rt.h` SHA-256. A hit verifies regular
non-symlink metadata and object SHA-256/size (`O_NOFOLLOW`), skips C emission
and `cc -c`, links the cached object with fresh runtime/link inputs, and
atomically installs the result. Misses and corrupt/unreadable/symlinked cache
entries recompile; writes use unique temp files plus `rename`. `--no-cache`
bypasses the cache and `--emit` modes never consult it.

Trust boundaries: manifests, lockfiles, archives, registry indexes, and
vendored files are untrusted input. The manifest/archive parsers accept no
build scripts, bound all sizes/counts, reject `..`/absolute archive paths and
links/symlinks, validate URL schemes (`https://` or local `file://`),
checksum archives, and verify Ed25519 signatures when a registry key is
configured. External commands (`git`, `curl`, `gzip`, `openssl`) are invoked
with fork/execvp argument arrays and never through a shell. Caches and
artifacts are local optimization state; use `--no-cache` in hostile
environments.
