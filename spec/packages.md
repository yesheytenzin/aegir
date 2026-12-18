# Aegir M5 — Packages, Manifests, and Build Cache

M4 added an optional; M5 preserves it, deterministic package layer for projects that want
multiple files, dependencies, a lockfile, and a content-addressed native build
cache. Single-file programs require no manifest (`lang run foo.agr` works
unchanged). The package layer never runs arbitrary build scripts or network
fetches.

## §15.1 Manifest (`lang.toml`)

A package is a directory containing `lang.toml`. The manifest is a strict,
line-oriented TOML subset (not a general TOML parser) with a 1 MiB size limit,
1023-byte line limit, NUL-byte rejection, `#` comments (outside strings), and
double-quoted strings supporting `\n`, `\t`, `\\`, `\"`.

Accepted top-level keys:

| Key | Value | Rules |
|---|---|---|
| `name` | string | required; lowercase `[a-z][a-z0-9_]*`, < 64 bytes |
| `version` | string | `MAJOR.MINOR.PATCH[-suffix]`; defaults to `0.0.0` if omitted |
| `description` | string | optional free text (< 512 bytes) |
| `entry` | string | optional `.agr` path relative to package root; default tries `src/main.agr`, then `main.agr` |
| `compiler` | string | optional constraint: `>=`, `>`, `<=`, `<`, `=`, or `^` followed by `MAJOR.MINOR.PATCH`; checked against the compiler version (failure is `E0346`) |
| `features` | string array | optional feature names (<= 64, each < 64 bytes, valid package-name syntax) |
| `build` | — | forbidden: "build scripts are not allowed in Aegir manifests" (`E0345`) |

Tables:

* `[dependencies]` and `[dev-dependencies]`: each row `name = { path = "...",
  features = ["a", "b"] }`. Dependency names are valid package names and
  unique (max 64 deps); `path` is required and relative to the manifest
  directory (absolute paths are also resolved); `features` is optional. Only
  path dependencies are implemented in M4/M5. The fields `git`, `registry`, and
  `version` inside a dependency table are recognized but rejected as
  deferred beyond M5 with `E0346` ("... sources are deferred beyond M5 (only
  path dependencies are supported)"). Unknown dependency fields are `E0345`.
* `[features]` (and/or the top-level `features` array) declares feature
  names. Feature rows have `name = []` and add the name to the declared set.
  Requesting an undeclared feature with `--features` is `E0346`.

Unknown tables/keys are `E0345` with a Levenshtein suggestion when a close
known key exists (distance < 3). Missing `name`, missing `lang.toml`, bad
syntax, duplicate keys/deps, invalid names/versions, oversized manifests/lines,
and NUL bytes are all `E0345` ("invalid package manifest"). The manifest
parser never executes code and never follows symlinks while reading itself.

## §15.2 Resolution, lockfile, and vendor/offline behavior

* Resolution starts from the package's dependencies and recursively resolves
  transitive path dependencies relative to each owning manifest directory.
  Canonical paths are used for cycle/conflict detection: cycles and nesting
  >= 32 are `E0346`; a name resolved to two different canonical paths is a
  conflict (`E0346`); the same name+canonical path is resolved once. Results
  are sorted by package name for deterministic lock/tree output.
* Each resolved package records: name, version, source (`path`), path as
  written in the manifest, `hash` = SHA-256 tree hash of all package files
  (relative paths sorted, excluding `build`, `vendor`, `.git`, and symlinks),
  `interface` = SHA-256 over declaration signatures of all `.agr` files
  (structs, enums, functions; field/parameter/return types and generic
  parameters; no bodies), and requested features.
* `lang.lock` is generated deterministically with a header comment,
  `version = 1`, and sorted `[[package]]` entries carrying those fields.
  If `lang.lock` exists and differs from the resolved lock text, `lang build`
  / `lang run` / `lang check` and package commands fail with `E0346`
  ("lang.lock is out of date (run 'lang update' or 'lang add')"). `--locked`
  additionally requires the lockfile to exist and match; a missing lockfile
  is `E0346` ("lang.lock is missing (--locked)"). `lang update` (and
  `lang add`/`lang remove`/`lang fetch`/`lang vendor`) regenerate the lock.
* `lang vendor` copies each resolved dependency tree into `vendor/<name>`
  (excluding `build`, `vendor`, `.git`), refuses symlinks (`E0346`), writes
  `vendor/checksums.txt` (`name hash` lines) and regenerates `lang.lock`.
  `lang vendor --check` verifies every `vendor/<name>` tree hash against the
  resolved hash; missing or mismatched trees are `E0346`. With `--offline`,
  resolution prefers `vendor/<name>` when it contains a manifest; path
  dependencies remain usable offline without a vendor tree. Any vendored
  dependency present during build/run has its tree hash verified against the
  locked hash and fails with `E0346` if tampered with.
* `lang fetch` resolves path dependencies and writes/validates the lockfile
  (`--locked` errors on drift/missing lock); no network access occurs because
  git/registry sources are deferred.
* `lang tree [--json] [--offline]` prints the deterministic dependency tree or
  a JSON object `{"schema_version":1,"root":{...},"packages":[...]}`.
* Package commands: `lang add <name> --path <dir> [--features a,b]`,
  `lang remove <name>`, `lang update [--json] [--offline] [--locked]`,
  `lang fetch [--json] [--offline] [--locked]`,
  `lang vendor [--json] [--check] [--offline]`. Errors use `E0345` (manifest)
  or `E0346` (resolution/lock/vendor/feature/compiler-constraint) and
  support `--json` (`{"schema_version":1,"ok":false,"errors":[{"code":...,
  "message":...}]}`). Success JSON objects include `schema_version`, `ok`,
  and command-specific counts/lists; human output is deterministic and
  written to stdout, errors to stderr (human) or stdout (`--json`).
* `lang run`/`build`/`check` accept `--locked`, `--offline`,
  `--features <csv>`, and (for build/run) `--no-cache`. Without a manifest
  and with an input file, single-file mode is used with zero setup.

## §15.3 Deferred package features

Beyond M5 (recorded in `spec/features.toml` as `deferred.package_sources`):
git and registry dependency fetching, version solving/registry protocol,
checksums/signatures for remote artifacts, parallel per-package compilation,
and incremental separate compilation. Only path dependencies, local vendor
trees, lockfile verification, feature selection, and the content-addressed
executable cache are implemented. No network access exists in the package
implementation or tests.

## §15.4 Content-addressed build cache

`lang build` and `lang run --release` use a content-addressed executable cache
when building a single file or package (except `--emit=c|ir`, `--no-cache`,
and output paths under `build/verify`):

* **Cache key:** SHA-256 hex of a deterministic record containing compiler
  version, backend (`c`), optimization level, native flag, config
  (`release`/`debug`), sorted requested features CSV, root package tree hash
  (all non-symlink files excluding `build`, `vendor`, `.git`; for single-file
  mode the single source file hash), dependency-interface hash (sorted
  `name=interface` pairs), and lockfile hash. Every correctness-affecting
  input (compiler/version/options/source tree/deps/lock/features) is included.
* **Location:** `<package-root>/build/<config>/cache/` by default, overridden
  by `$LANG_CACHE`. Files are `<key>.bin` (verified executable) and
  `<key>.meta` (`key`, `sha256`, `features`, `lock`). Writes use a temporary
  file + `rename` (atomic); the compiler only treats a cache hit as valid
  after verifying the stored SHA-256 against the `.bin` contents. Corrupted,
  truncated, or mismatched entries are deleted and treated as a miss, and the
  build recompiles. Cache hits execute the verified cached binary exactly as a
  fresh build would (same stdout/stderr/exit code); `--no-cache` neither reads
  nor writes the cache.
* **Determinism:** cache keys and lockfiles are byte-identical across runs and
  independent of `-j` parallelism; source maps use stable paths. Parallel
  builds (`-j`) are accepted for compatibility with a future per-module
  scheduler but M5 compilation itself is single-compilation-unit and
  deterministic. Body-only changes to a package change the tree hash and
  invalidate the key; dependency interface changes change the interface hash
  (and body changes change the tree hash/lock) so stale binaries are never
  reused.

## §15.6 Compiler version constraint compatibility

`lang.toml` `compiler = ">=0.6.0"` constraints are enforced during package
preparation: a compatible compiler proceeds and an incompatible one exits with
`E0346` naming the compiler version and constraint. The compatibility corpus
(`tests/compat/run_compat_tests.sh`) tests both acceptance and rejection; M5
policy is in `spec/compatibility.md` §20.
