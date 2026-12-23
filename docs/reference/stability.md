# Stability and compatibility policy

This page describes what Aegir promises across releases, how deprecations and
removals work, and how migrations are automated. The normative companion is
[`spec/compatibility.md`](../../spec/compatibility.md) (§20) and
[`spec/version.md`](../../spec/version.md).

## Stability tiers

| Surface | Tier | Guarantee |
|---|---|---|
| Language syntax and semantics marked `accepted` in `spec/features.toml` | **Stable** | Changes follow the version rules below; breaking changes ship with a migration guide and `aegir fix` where mechanical |
| Diagnostic, trap, and warning codes (`E####`, `R####`, `W####`) | **Stable identifiers** | Codes are never reused for a different condition. Base messages and span locations are part of the contract; extra wording/detail may improve in minor releases |
| Standard library public items (`stdlib/`, `Stability: stable`) | **Stable API** | Tracks the language major/minor version; removal requires a deprecation window |
| CLI commands, flags, exit codes (`0/1/2/101`), `--json` schemas with `schema_version: 1` | **Stable** | Additive fields may appear in minor releases; removing/renaming fields requires a major release and migration |
| Package manifest `lang.toml`, lockfile `lang.lock`, vendor checksums, `compiler` constraint | **Stable format** | New versions remain readable or fail with a migration diagnostic |
| `extern "C"` C FFI ABI (values, `ag_str`/`ag_slice`, pointers/refs, callback typedefs, ownership helpers) and `AEGIR_RT_ABI_VERSION` | **Stable ABI** | ABI/version bumps are documented in `CHANGELOG.md`; rebuild native artifacts when bumped |
| Bytecode/IR format (`BC_VERSION`) | **Versioned** | Modules from older versions are rejected with a clear decode error; recompile stale artifacts |
| Compiler internals (`src/`, `bootstrap/` layout, helper names, generated C/IR text) | **Not stable** | May change in any release; golden snapshots exist to detect unintended drift, not as a compatibility promise |
| Diagnostic wording, benchmark numbers, performance, `unchecked`/internal names, deferred features | **Not stable** | May change without notice; performance is gated, not guaranteed |
| Release artifact set (`aegir-<version>.tar.gz`, `.sha256`, CycloneDX SBOM, provenance JSON, `SHA256SUMS`, `SHA256SUMS.sig`) | **Stable format** | Checksums/SBOM/provenance/signature formats and verification fail-closed policy follow `docs/internals/release-process.md`; signing keys rotate via a new version, never by re-signing old tags |

## Versioning

Aegir uses `MAJOR.MINOR.PATCH-mN` for pre-1.0 milestones (`-m0` = M0, ...,
`-m5` = M5). Before 1.0:

* Minor/milestone releases may make breaking changes, but only with a
  migration note under [`docs/guide/migration/`](../guide/migration/README.md)
  and an `aegir fix` rule when a safe mechanical rewrite exists.
* Patch releases do not break source compatibility or accepted semantics.
* Diagnostic/trap/warning codes and meanings are never silently repurposed.
* `VERSION`, `aegir version`, `spec/version.md`, `spec/features.toml`,
  `grammar/grammar.ebnf`, README/docs, and `CHANGELOG.md` move together.
* A released feature's normative behavior does not change in a patch.

At 1.0 and later, semantic versioning applies: breaking changes require a
major bump, additive changes a minor bump, fixes a patch bump. The standard
library aligns with the language major/minor version. Editions are not used in
M5; additive evolution plus deprecation and `aegir fix` cover the documented
changes.

## Deprecation cycle

1. Mark the declaration with `// @deprecated <since> <replacement> <reason>`,
   update the spec/feature matrix and docs, and record it in `CHANGELOG.md`.
2. `aegir lint` reports `W0200` ("use of deprecated item") with the replacement
   in the detail and a structured `fix` when the signature matches. Deprecated
   items remain accepted and tested for at least one minor milestone.
3. Remove only in a breaking release, with a migration guide, helpful removed/
   changed diagnostics (for example `E0347` for identifiers reserved by a later
   milestone), and an `aegir fix` rule or explicit manual steps.
4. Avoid reusing removed names for different meanings in the same major cycle.

M5 deprecates the `os_channel_create`, `os_channel_send`, `os_channel_recv`,
and `os_channel_close` stdlib wrappers in favor of the `chan_create`,
`chan_send`, `chan_recv`, and `chan_close` builtins. They remain accepted in
M5; apply `aegir fix --rule deprecated-item` (or `aegir fix`) to migrate.

## Automated migrations (`aegir fix`)

`aegir fix` shares structured fixes with `aegir lint --fix`. Rules are
deterministic and idempotent:

| Rule | Warning | Rewrite |
|---|---|---|
| `deprecated-item` | `W0200` | replace deprecated callee with its documented replacement |
| `redundant-cast` | `W0104` | remove `x as T` when `x` is already `T` |
| `unreachable-statement` | `W0102` | remove statements after a terminating statement |

```sh
aegir fix --check --json src/            # dry-run, non-mutating, machine-readable
aegir fix --rule deprecated-item file.agr
aegir fix file.agr --write               # explicit write form (default)
```

`--check` never writes and exits 1 if changes are pending. Parse/type errors
are preflighted across all inputs before any write (atomic all-or-nothing
preflight), so a broken file never leaves other files partially edited. Writes
use temp+rename. `--json` emits `schema_version: 1` with per-file `changed`,
`ok`, and `fixes` counts. Unknown rule names and option conflicts are usage
errors (exit 2). Renames with ambiguous replacements (such as `E0347` reserved
keywords) are intentionally not automated. A deterministic deprecation
dashboard is available via `python3 tools/deprecations.py --json` (lists
`@deprecated` markers, since versions, and replacements).

## Compatibility corpus and manifest versions

`tests/compat/<version>/` contains representative programs from every released
milestone. The gate (`tests/compat/run_compat_tests.sh`) verifies that old
programs still compile/run or fail with their documented migration diagnostic
and hint, that deprecated fixtures migrate via `aegir fix` and still behave
identically, and that package `compiler` constraints accept compatible
versions and reject incompatible ones with `E0346`.

## Migrating

* Start with the latest migration note in
  [`docs/guide/migration/`](../guide/migration/README.md).
* Run `aegir fix --check --json` to see mechanical changes, then `aegir fix`.
* For removed syntax, follow the diagnostic hint and guide; update
  `lang.toml` `compiler` constraints as needed.
* Re-run the gate after migration: `make gate` (or `scripts/ci-local.sh`/CI).
