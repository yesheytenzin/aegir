# Aegir — Packages, Separate Compilation, and Build Cache

The package layer is optional and deterministic for projects that want
multiple files, dependencies, a lockfile, per-package build artifacts, and a
content-addressed native build cache. Single-file programs require no manifest
(`aegir run foo.agr` works unchanged). The package layer never runs arbitrary
build scripts. Path dependencies are local; git and registry dependencies are
fetched only into an explicit cache/vendor tree and verified by checksum and
optional Ed25519 signature. Registry fetches use HTTPS with system TLS
verification (optional pinned CA file), optional bearer-token authentication,
bounded redirects restricted to HTTPS, and content-integrity checks on cached
index/source metadata. Arbitrary or declarative build scripts/hooks are
forbidden.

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
| `registry_key` | string | optional path to a PEM Ed25519 public key (relative to the package root) used to verify signed registry index entries; `$AEGIR_REGISTRY_KEY` overrides it |
| `features` | string array | optional feature names (<= 64, each < 64 bytes, valid package-name syntax) |
| `build` | — | forbidden: "build scripts are not allowed in Aegir manifests" (`E0345`); so are `build_script`/`build-script`/`buildscript`, `scripts`, `hooks`, `preinstall`, `postinstall`, and any `[build]`/`[scripts]`/`[hooks]` table |

Tables:

* `[dependencies]` and `[dev-dependencies]`: each row `name = { ... }`.
  Dependency names are valid package names and unique (max 64 deps). Exactly
  one source field is required:
  * `path = "..."` — path relative to the manifest directory (absolute paths
    are also resolved);
  * `git = "..."` — `https://` or `file://` git URL, with optional
    `rev = "..."` (tag, branch, or commit-ish; default remote HEAD);
  * `registry = "..."` — `https://` or `file://` static registry base URL,
    with `version = "<semver constraint>"` (default `*`).
  Optional `features = ["a", "b"]` requests manifest-declared features on the
  dependency. `version` may also constrain a `path` or `git` dependency.
  `rev` is only valid with `git`. `http://` and other insecure schemes are
  rejected with `E0346`. Insecure/malformed/unknown fields and multiple
  sources are `E0345`. Remote sources require HTTPS (or `file://` for local
  fixtures/tests); fetches never execute package-provided code and no
  package-provided build scripts exist.
* `[features]` (and/or the top-level `features` array) declares feature
  names. Feature rows have `name = []` and add the name to the declared set.
  Requesting an undeclared feature with `--features` is `E0346`.
* **Build-script policy (normative):** Aegir packages never execute
  package-provided code during resolution, fetching, extraction, compilation,
  or auditing. There is no declarative or sandboxed build hook in manifest
  version 1: any `build`/`build_script`/`scripts`/`hooks` key on a root or
  dependency manifest, or any `[build]`/`[scripts]`/`[hooks]` table in a
  manifest or dependency archive, is rejected with `E0345` before any fetch
  or execution. Build/link inputs remain explicit CLI `--link` objects or
  `lang.toml` source/dependency metadata only; package code is ordinary
  compiled `.agr` source governed by the language model.

Unknown tables/keys are `E0345` with a Levenshtein suggestion when a close
known key exists (distance < 3). Missing `name`, missing `lang.toml`, bad
syntax, duplicate keys/deps, invalid names/versions/constraints, oversized
manifests/lines, and NUL bytes are all `E0345` ("invalid package manifest").
The manifest parser never executes code and never follows symlinks while
reading itself.

### Semver constraints

Version constraints are deterministic and support comma-separated conjunctions
of `*` (any), exact versions, `=`, `>=`, `>`, `<=`, `<`, `^` (compatible
major/minor), and `~` (compatible minor). Precedence follows semver 2.0
(numeric prerelease identifiers compare numerically and sort before
alphanumeric identifiers; a release sorts after its prereleases). Prerelease
versions only satisfy constraints that explicitly mention a prerelease with
the same major/minor/patch. Duplicate versions in an index are rejected.

### Registry index format (protocol v1)

A registry base URL (`https://` for hosted registries; `file://` for local
offline fixtures/tests) contains `index/<name>.toml` and package archives:

```toml
schema = 1                       # optional registry index schema (default 1; other values rejected)
name = "name"                    # optional metadata; if present must match requested package name

[[version]]
version = "1.2.0"
url = "pkg/name-1.2.0.tar.gz"   # relative (no leading '/', '.'/'..'/empty segments) or https:// / file:// URL
sha256 = "<64 lowercase hex>"    # required archive digest
signature = "<128 hex>"          # optional Ed25519 signature over archive bytes (64 bytes)
yanked = false                   # optional; yanked versions are never selected
```

Index parsing is strict: unknown top-level or version fields, duplicate
fields/versions, unsupported schema values, name mismatches, malformed
`yanked` flags, non-lowercase-64-hex `sha256`, malformed signatures, and
traversal/credential-bearing URLs are `E0346` before selection. A maximum of
1024 version entries is accepted per package index. Archive URLs and `url`
paths are validated to reject absolute/`/../` escapes and URL userinfo
(`user:pass@host`) or control characters. Resolution selects the highest
non-yanked version satisfying all transitive constraints; conflicts or
unsatisfiable constraints are `E0346`.

### Hosted registry transport, authentication, and TLS

* **HTTPS only:** `https://` URLs are fetched via argv-only `curl` with
  `--fail --silent --show-error --location --max-redirs 5 --proto =https
  --proto-redir =https --tlsv1.2 --max-time 60 --max-filesize 67108864`.
  Redirects must remain HTTPS (cross-protocol redirect fails); response
  archives are bounded to 64 MiB. `file://` fixtures bypass network transfer.
* **TLS verification:** system CA trust is used by default; setting
  `$AEGIR_REGISTRY_CA_FILE` to a regular non-symlink file adds
  `--cacert <file>` so private/local CAs can be pinned without disabling
  verification.
* **Bearer authentication:** `$AEGIR_REGISTRY_TOKEN` (non-empty) or
  `$AEGIR_REGISTRY_TOKEN_FILE` (bounded <=4096-byte regular non-symlink file;
  one trailing CR/LF stripped) supplies a printable-ASCII token (0x21..0x7E,
  no whitespace/control/newlines). It is sent only over HTTPS as
  `Authorization: Bearer <token>` via a transient mode-0600 `curl --config`
  file (unlinked after the subprocess), never in argv, URLs, lockfiles, or
  diagnostics. Missing/wrong credentials fail the fetch with `E0346`
  (e.g. HTTP 401/403); tokens are never forwarded across redirects.
* **Index/archive cache:** registry files and indexes are cached under
  `<root>/build/deps/registry/<urlhash>/`; fetched cache files have a
  `.sha256` sidecar verified on reuse. A corrupted/missing-sidecar cache entry
  is refetched online and is a hard `E0346` offline. `aegir update` (online),
  `aegir fetch` (online), and `aegir vendor` (online) refresh the index/cache;
  ordinary builds use verified cached metadata deterministically. Extracted
  registry sources are checked against the locked tree `hash` before offline
  use (`E0346` on tamper).
* **Failure/rollback:** fetch writes use unique temporary files created with
  `mkstemp`, verify regular-file/size bounds, and install atomically by
  rename; failed downloads/checksum/signature/extraction leave prior cached
  files and `lang.lock` unchanged. A failed `aegir update`/`fetch` never
  rewrites the lockfile; a failed checksum/signature deletes the rejected
  archive and returns `E0346`.

## §15.2 Resolution, lockfile, vendor/offline, fetch, and audit

* Resolution starts from the package's dependencies and recursively resolves
  path, git, and registry dependencies. Path dependencies are canonicalized
  (`realpath`) relative to each owning manifest. Git dependencies are
  materialized at a pinned 40-hex commit under
  `<root>/build/deps/git/<urlhash>/<commit>` (mirrors at
  `<urlhash>/mirror`). Registry archives are cached under
  `<root>/build/deps/registry/<urlhash>/{index,files,download,src}` and
  extracted with the hardened archive reader (§15.7). Registry/git sources
  are sorted by package name for deterministic lock/tree output.
* Cycles and nesting >= 32 are `E0346`; a name resolved to conflicting
  sources/versions is `E0346`; the same name+canonical source+chosen version
  is resolved once. For registry dependencies, constraints from all
  dependents are combined deterministically (iterative fixed point, bounded),
  choosing the highest satisfying non-yanked version.
* Each resolved package records: name, version, source (`path`, `git`, or
  `registry`), source locator (`path`, `git` URL, or `registry` URL), git
  pinned `rev` or archive `checksum`/optional `signature`, `hash` = SHA-256
  tree hash of all package files (relative paths sorted, excluding `build`,
  `vendor`, `.git`, `lang.lock`, and symlinks), `interface` = SHA-256 of the
  package interface descriptor (§15.5), and requested features.
* `lang.lock` is generated deterministically with a header comment,
  `version = 1`, and sorted `[[package]]` entries carrying those fields.
  Path-dependency entries preserve the original field set. If `lang.lock`
  exists and differs from the resolved lock text, `aegir build` / `aegir run` /
  `aegir check` and package commands fail with `E0346` ("lang.lock is out of
  date (run 'aegir update' or 'aegir add')"). `--locked` additionally requires
  the lockfile to exist and match; a missing lockfile is `E0346`
  ("lang.lock is missing (--locked)"). `aegir update` (and `aegir add`/`remove`/
  `fetch`/`vendor`) regenerate the lock.
* `aegir vendor` copies each resolved dependency tree into `vendor/<name>`
  (excluding `build`, `vendor`, `.git`), refuses symlinks (`E0346`), writes
  `vendor/checksums.txt` (`name hash` lines) and regenerates `lang.lock`.
  `aegir vendor --check` verifies every `vendor/<name>` tree hash against the
  resolved hash; missing or mismatched trees are `E0346`. With `--offline`,
  resolution prefers `vendor/<name>` when it contains a manifest; remote
  sources require a matching lockfile entry. Any vendored dependency present
  during build/run has its tree hash verified against the locked hash and
  fails with `E0346` if tampered with.
* `aegir fetch` resolves all dependency sources (performing git/registry
  fetches and online index refresh unless `--offline`) and writes/validates
  the lockfile (`--locked` errors on drift/missing lock). Registry archives
  are verified against the index `sha256`; when a `registry_key`/
  `$AEGIR_REGISTRY_KEY` is configured, an Ed25519 signature is required and
  verified with `openssl pkeyutl -verify -pubin -rawin` (hex signature over
  archive bytes). Checksum/signature failures are `E0346`. Offline registry
  resolution uses `vendor/<name>` or the cached extracted source and verifies
  its tree hash against the lock entry (`E0346` on mismatch). `aegir update`
  refreshes registries online and rewrites `lang.lock` atomically only after
  successful resolution; failed updates leave the existing lock intact.
* `aegir audit [--json] [--offline]` verifies that `lang.lock` exists and
  matches resolution, verifies every locked package's interface/source hashes
  and, when `vendor/` exists, verifies `vendor/checksums.txt`, every vendored
  tree hash, and rejects symlinks anywhere in the vendor tree. Success JSON is
  `{"schema_version":1,"ok":true,"checked":N,"lock":true,"vendor":bool}`;
  errors use the standard package JSON error object and `E0346`.
* `aegir tree [--json] [--offline]` prints the deterministic dependency tree or
  a JSON object `{"schema_version":1,"root":{...},"packages":[...]}`.
* Package commands: `aegir add <name> --path <dir> [--features a,b]`,
  `aegir remove <name>`, `aegir update [--json] [--offline] [--locked]`,
  `aegir fetch [--json] [--offline] [--locked]`,
  `aegir vendor [--json] [--check] [--offline]`,
  `aegir audit [--json] [--offline]`. Errors use `E0345` (manifest) or `E0346`
  (resolution/lock/vendor/fetch/checksum/signature/feature/compiler-constraint)
  and support `--json` (`{"schema_version":1,"ok":false,"errors":[{"code":...,
  "message":...}]}`). Success JSON objects include `schema_version`, `ok`,
  and command-specific counts/lists; human output is deterministic and
  written to stdout, errors to stderr (human) or stdout (`--json`).
* `aegir run`/`build`/`check` accept `--locked`, `--offline`,
  `--features <csv>`, and (for build/run) `--no-cache`, `-j N`. Without a
  manifest and with an input file, single-file mode is used with zero setup.

## §15.3 Deferred package features

Beyond the production package layer (recorded in `spec/features.toml` as
`packages.manifest_lock`, `packages.remote_sources`,
`packages.registry_protocol`, `packages.separate_compilation`, and
`packages.no_build_scripts`), the remaining deferred items are: semver range
unions `||` beyond comma-separated conjunctions, distributed/remote build
caches, publisher-side registry APIs/dynamic package publication and
advisory feeds beyond the signed static index protocol v1, and any
declarative/sandboxed build hooks (currently forbidden outright rather than
deferred). Packages support path, git, and registry sources (protocol v1
index metadata, HTTPS/TLS, optional bearer auth, strict checksums and
Ed25519 signatures), deterministic version solving, lock/vendor/offline/audit,
archive hardening, explicit `pub` module visibility (E0368), separate
per-package artifacts/interfaces, monomorphization caching, incremental
rebuilds, and parallel package scheduling.

## §15.4 Content-addressed build cache

`aegir build` and `aegir run --release` use a content-addressed executable cache
when building a package (except `--emit=c|ir|header|proof|cfg`, `--no-cache`, and
output paths under `build/verify`). Single-file (non-package) native builds
use the separate object cache in `spec/tooling.md` §17.11:

* **Cache key:** SHA-256 hex of a deterministic record containing compiler
  version, compiler executable content identity (ELF build-id, falling back to
  a SHA-256 of the executable), selected compiler (`$CC` or `$LLVM_CC`/`clang`)
  identity plus `--version` output and `rt.h` SHA-256, IR version, runtime ABI
  version, target identifier, backend (`c`/`llvm`), LTO flag, PGO generate/use
  paths and `--pgo-use` profile SHA-256, optimization level, native flag,
  check-elision flag, trap-frames flag, config (`release`/`debug`), sorted
  requested features CSV, entry file path below the package root, root package
  tree hash (all non-symlink files
  excluding `build`, `vendor`, `.git`, `lang.lock`), dependency-interface hash
  (sorted `name=interface` pairs), and lockfile hash. Every correctness-affecting input (compiler/CC/runtime
  header/IR/ABI/target/options/source tree/deps/lock/features) is included;
  builds with `--link` inputs, and builds of an entry file outside the package
  root, bypass the executable cache because those files are not in the key.
* **Location:** `<package-root>/build/<config>/cache/` by default, overridden
  by `$LANG_CACHE`. Files are `<key>.bin` (verified executable) and
  `<key>.meta` (`schema`, `key`, `sha256`). Reads and writes use `O_NOFOLLOW`
  regular-file checks with bounded metadata/binary sizes and a temporary file
  + atomic `rename`; the compiler only treats a cache hit as valid after
  re-hashing the bounded `.bin` contents against the `.meta` SHA-256. Corrupted,
  truncated, symlinked, or mismatched entries are deleted and treated as a
  miss, and the build recompiles. Cache hits execute the verified cached
  binary exactly as a fresh build would, including forwarded `--` program
  arguments and `--json` capture (same stdout/stderr/exit code); `--no-cache`
  neither reads nor writes the cache.
* **Determinism:** cache keys and lockfiles are byte-identical across runs and
  independent of `-j` parallelism; source maps use stable paths. Body-only
  changes to a dependency change its tree hash and lock, invalidating the
  executable key, while dependency interface changes change the interface hash
  and package artifact keys. `--lto` builds use deterministic per-module
  compilation units (C or direct LLVM IR) with deterministic unit names/order
  and full LTO bitcode/object linking; fresh and cache-hit binaries are
  byte-identical and LTO cache keys remain isolated from default keys.
  Concurrent builds sharing a cache or artifact directory use per-process
  temporary names and atomic renames so readers see complete files; corruption
  tests recover by rebuilding.

## §15.5 Separate compilation, interfaces, artifacts, and monomorphizations

* **Stable interface descriptor:** every package (root and dependencies) has a
  deterministic text descriptor
  `<root>/build/<config>/artifacts/interfaces/<interface_hash>.iface`
  (schema `aegir-interface 1`) containing package name/version, ABI hash,
  layout hash, target (`lp64`), IR version, and sorted exports of `pub`
  declarations only (non-`pub` structs/enums/functions/constants/globals/
  traits/impls are module-private and excluded): structs/enums with
  fields/variants and concrete layout sizes/alignments, generic parameters,
  function signatures (params/return/type parameters, `extern "C"`), and
  generic signatures. The interface hash is SHA-256 of the descriptor;
  changing a declaration between `pub` and private changes the descriptor/
  interface hash and invalidates dependents, while private-only changes
  leave it stable;
  the layout hash covers all exported concrete type layouts plus the ABI
  record. Descriptor generation is cached by compiler/IR/ABI identity, package identity,
  and source tree hash, so unchanged packages are not reparsed and compiler
  changes invalidate cached descriptors.
* **Per-package IR artifacts:** each package produces a deterministic
  normalized link-ready IR artifact at
  `<root>/build/<config>/artifacts/packages/<name>/<key>.ir` with metadata
  `<key>.meta`. The artifact key is SHA-256 over compiler/IR/ABI/target,
  backend/config/optimization/check-elision/trap-frame flags (optional
  clang/LTO/PGO flags are reflected in the backend selector and executable
  cache key; IR artifacts remain flag-independent), requested features,
  package source tree hash, and sorted reachable dependency interface hashes
  (`name=interface` pairs). Artifacts contain only the
  package's own verified/optimized IR functions in canonical symbolic form
  (structural type keys, callee signatures, literal strings, source
  locations); `.meta` records the key, package identity, interface/layout/
  source hashes, dependency interface descriptor, flags, and the artifact's
  SHA-256. Dependency body-only changes therefore leave interface hashes and
  dependent artifact keys/content unchanged; interface changes invalidate only
  dependents. Corrupted or missing artifacts are rebuilt; writes are atomic
  and skip identical content to keep timestamps stable.
* **Monomorphization cache:** generic function instances are keyed by
  SHA-256 over compiler/IR/ABI/target/flags, template source slice hash,
  concrete instantiation signature, and concrete type arguments; entries live
  at `<root>/build/<config>/artifacts/mono/<key>.mono` and contain the
  normalized instance IR with a self-describing header recording the key,
  byte length, and SHA-256 of the entry body; malformed or corrupted entries
  are rejected and re-emitted. Reused instantiations do not re-emit IR;
  template body changes or new type arguments produce new keys.
* **Incremental and parallel builds:** dependency packages are compiled to
  artifacts only when their key is missing/invalid; the package DAG is
  scheduled in dependency order with up to `-j N` concurrent compilations
  (`-j` defaults to 1). Independent packages may build in parallel while a
  package waits for its dependencies' interfaces; results are deterministic
  regardless of `-j`. Root package artifacts are recorded from the verified
  optimized program restricted to root-owned functions. Default native code
  emission and linking remain whole-program deterministic C `-O2`; opt-in
  `--lto` package builds partition the verified module into deterministic
  per-module compilation units (dependency/root modules; entry unit owns
  `main` and globals, other units declare cross-module definitions and spawn
  trampolines external) and compile/link all units with full LTO bitcode/objects
  (host `-flto` for C, or direct LLVM IR units with `clang -flto` for
  `--backend=llvm`), preserving multi-module symbol resolution, deterministic
  binaries, and cache correctness. Stdlib/runtime
  interface descriptors and artifacts are cached by the same content-addressed
  keys across builds, and repeated module loads within a compilation are
  deduplicated by canonical path while stdlib/entry directories are resolved
  once per compilation.

## §15.6 Compiler version constraint compatibility

`lang.toml` `compiler = ">=0.6.0"` constraints are enforced during package
preparation: a compatible compiler proceeds and an incompatible one exits with
`E0346` naming the compiler version and constraint. The compatibility corpus
(`tests/compat/run_compat_tests.sh`) tests both acceptance and rejection; M5
policy is in `spec/compatibility.md` §20.

## §15.7 Archive, fetch, and no-build-script hardening

* Archives (`.tar` and `.tar.gz`) are extracted by a bounded built-in reader:
  header checksums are verified; absolute paths, `..` components, empty
  components, symlinks/hardlinks/devices, and unsupported entry types are
  rejected (`E0346`) before writing outside the extraction directory; entry
  count (10,000), per-entry (16 MiB), and total decompressed (64 MiB) limits
  are enforced; a single top-level archive directory is stripped. Gzip
  decompression uses argv-only `gzip -dc` with bounded streaming.
* HTTPS registry fetches and git operations use argv-only `curl`/`git`
  subprocesses (no shell), reject insecure schemes/URL credentials/control
  characters, require HTTPS for registry and restrict HTTPS redirects
  (`--proto =https --proto-redir =https --max-redirs 5 --tlsv1.2
  --max-time 60 --max-filesize 67108864`), support optional pinned CA
  verification (`$AEGIR_REGISTRY_CA_FILE`), optional bearer auth from env/
  bounded non-symlink token file via mode-0600 `curl --config` (never argv/
  logs), and bound response/archive sizes (64 MiB). `curl`/file fetch temp
  files use `mkstemp` + regular-file checks + atomic rename. Local `file://`
  fixtures exercise the same resolution/verification code without network
  access.
* Package manifests (including extracted dependency manifests) never allow
  `build`/`build_script`/`scripts`/`hooks` keys, `[build]`/`[scripts]`/
  `[hooks]` tables, or any script execution hook; `E0345` is emitted before
  fetch/execution. No package-provided code is executed during resolution,
  fetching, extraction, or auditing. Registry index/cache integrity sidecars
  and locked tree hashes are verified before use.

## §15.8 Cache and artifact trust model

Caches and artifacts are local optimization state, not trust boundaries for
untrusted local attackers; executable cache hits are integrity-checked against
their recorded SHA-256 and root artifact validity, and corrupted entries are
rebuilt. Registry index/archive cache files carry `.sha256` sidecars checked
on reuse (online refetch recovers corruption; offline fails `E0346`), and
offline extracted registry sources verify the locked tree hash. Lockfiles,
manifests, registry indexes, archives, and vendored trees are untrusted input
and are parsed/extracted with the bounds and hardening rules above. Auth
tokens are secrets: they are read from environment/token file, never logged/
stored, and passed to curl through a mode-0600 transient config file.
