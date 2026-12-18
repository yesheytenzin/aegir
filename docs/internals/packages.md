# Internals: packages, lockfile, vendor, and build cache

Implementation lives in `src/tools/pkg.c`; normative behavior is in
`spec/packages.md` (§15). This page explains the mechanics and trust
boundaries.

## Flow

1. `pkg_prepare(input, opts, ctx, ...)` locates `lang.toml` in the input's
   directory or the current directory. Without a manifest it enters
   **single-file mode** (no cache, no dependency roots) so `lang run file.agr`
   remains zero-setup.
2. Manifest parsing is a strict bounded TOML-subset parser (1 MiB file, 1023
   byte lines, 64 deps, 64 features, NUL rejection, unknown-key Levenshtein
   suggestions). It never executes anything; `build` keys are rejected and
   `git`/`registry`/`version` dependency sources report deferred `E0346`.
3. The resolver walks path dependencies relative to each owner's manifest
   directory, canonicalizing paths (`realpath`), rejecting cycles/conflicts/
   nesting > 32, and sorting results by name. `--offline` prefers a
   `vendor/<name>` tree only when the source path is missing or has no `.agr`
   files (so tampered vendor trees are still hash-checked against source).
4. The lockfile text is generated deterministically (`version = 1`,
   `[[package]]` entries with name, version, source, path, `hash` tree hash,
   `interface` declaration-signature hash, features). Existing locks must
   match byte-for-byte; `--locked` additionally requires existence. `lang
   update`/`add`/`remove`/`fetch`/`vendor` regenerate the lock atomically.
5. If a `vendor` tree exists, tree hashes are verified against the resolved
   source hash; mismatches fail `E0346` before compilation. `lang vendor`
   refuses symlinks and skips `build`, `vendor`, `.git`; it writes
   `vendor/checksums.txt`.
6. Dependency roots are passed to the front end (`aegir_set_dependency_roots`)
   in sorted name order; module imports search entry dir, stdlib, then these
   roots (`spec/modules.md` §14.1).

## Content-addressed cache

In package mode, `lang build` / `lang run --release` computes a SHA-256 key
over compiler version, backend, optimization level, native flag, config,
features CSV, package tree hash (excluding `build`, `vendor`, `.git`, and
symlinks), dependency-interface hash, and lock hash. Cache entries live in
`<root>/build/<config>/cache/<key>.{bin,meta}` (override with `LANG_CACHE`)
and use temporary file + rename writes. Hits verify the stored SHA-256 of the
binary before executing/copying; corrupted entries are deleted and rebuilt.
`--no-cache` bypasses reads/writes; `--emit` never caches.

Trust boundaries: manifests, lockfiles, dependency trees, and vendored files
are untrusted input. The parser accepts no build scripts, no network, no
symlink traversal in vendor copies, and bounds all sizes/counts. The cache is
not a trust boundary for untrusted local attackers (a writable cache can
receive arbitrary binaries, but hits are integrity-checked against their
recorded SHA-256 and key; use `--no-cache` in hostile environments).
