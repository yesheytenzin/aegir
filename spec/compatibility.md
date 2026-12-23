# Aegir M5 — Compatibility, Deprecation, and Migration

This section defines the M5 stability policy, deprecation mechanism, `aegir
fix`, compatibility corpus, and removed-syntax diagnostics. Section number
`§20`; the user-facing policy is documented in `docs/reference/stability.md`.

## §20.1 Stability tiers

| Tier | Covered | Policy |
|---|---|---|
| Stable syntax/semantics | `spec/` accepted features, `spec/features.toml` status `accepted` | Breaking changes require a major (1.0+) or minor (pre-1.0) release, migration guide, and `aegir fix` where mechanical |
| Stable diagnostics | `E####`/`R####`/`W####` codes and meanings; diagnostic wording may improve | Codes are never reused for a different condition; required base messages and spans remain stable |
| Stable stdlib | `stdlib/` public items documented with `Stability: stable` | Follows language major/minor; deprecation cycle required before removal |
| Stable CLI/JSON | subcommands, flags, `--json` schemas versioned `schema_version: 1`, exit codes 0/1/2/101 | Additive fields allowed in minor; removing/renaming fields needs major + migration |
| Stable package formats | `lang.toml`, `lang.lock`, vendor checksums, manifest `compiler` constraint | Format versioned; old lockfiles remain readable or have migration errors |
| Stable FFI ABI | `extern "C"` C ABI (scalars, flat/`@repr(c)` structs, `ag_str`, `ag_slice`, pointers/refs, `ag_cbtype_*` callback pointers, ownership helpers), `AEGIR_RT_ABI_VERSION` | Version bump documented; runtime ABI changes require rebuild |
| Not stable | compiler internals, generated C/IR text beyond golden tests, diagnostic wording, benchmark numbers/performance, `unchecked`/internal names, deferred features | May change any release |

Pre-1.0 (`0.y.z-mN`): minor/milestone releases may break with migration notes
and `aegir fix`; patch releases never break. 1.0+: semver (breaking = major,
additive = minor, fix = patch); stdlib aligns with language major/minor. Spec
version and language version move together (`spec/version.md`).

## §20.2 Deprecation cycle

An item is deprecated by (1) a doc marker `// @deprecated <since>
<replacement> <reason>` on the declaration, (2) the feature matrix/spec/doc
notes, and (3) a registered warning `W0200` ("use of deprecated item") emitted
by `aegir lint` at each use, with message naming the replacement and a
structured fix replacing the callee when the replacement has an identical
signature. Deprecated items remain compiled and tested for at least one minor
milestone (documented window) before removal; removal requires a breaking
release, migration guide, and `aegir fix` rule or manual steps. Removed names
are not reused for a different meaning without an RFC. M5 marks the
`os_channel_create`/`os_channel_send`/`os_channel_recv`/`os_channel_close`
wrappers deprecated in favor of the `chan_*` builtins; they remain accepted
in M5.

## §20.3 `aegir fix`

`aegir fix [files...] [--rule <name>] [--check] [--json] [--write]` applies
deterministic structured-fix rules shared with `aegir lint` (`W0102`, `W0104`,
`W0200`). Rules: `unreachable-statement`, `redundant-cast`,
`deprecated-item`; unknown rules are usage errors (exit 2). Behavior:

* Preflight every file (load + typecheck); on parse/type errors emit the
  standard diagnostic (human stderr or JSON diagnostics schema on stdout) and
  exit 1 **without modifying any file**. Unreadable files exit 2.
* Apply selected fixes sorted by `(fix_start, fix_end, code)`; overlapping
  later fixes are skipped deterministically; writes are atomic (temp file +
  rename) and preserve permissions. `--check` never writes (exit 1 when a
  change would be made, 0 when clean); `--write` is the explicit default form
  and conflicts with `--check` (exit 2).
* Idempotent: running again yields `changed: false` and exit 0. Fixed output
  must still parse, typecheck, and preserve program behavior.
* `--json` emits one deterministic object:
  `{"schema_version":1,"files":[{"path":"...","changed":bool,"ok":bool,
  "fixes":N}],"changed":bool,"ok":bool,"diagnostics":[]}`. Human output prints
  `fixed <path> (<N> replacement(s))` or `would fix <path> (<N>
  replacement(s))`.

## §20.4 Removed and changed syntax

Prior-version source that is no longer accepted receives a dedicated
diagnostic where mechanical detection is possible. `E0347` ("removed or
changed syntax") is emitted when an M0–M3 identifier position contains the
M4-reserved keywords `for` or `import` (e.g., `i32 for = 1;`); the detail
names the version (`0.5.0-m4`), tells the user to rename the identifier, and
links `docs/guide/migration/0.5.0-m4.md`. Other changed behavior is documented
in migration notes; if no safe mechanical rewrite exists, `aegir fix` does not
guess (manual steps in the guide). Manifest `compiler` constraints are
enforced at package preparation with `E0346` (satisfied constraints proceed)
and are covered by compatibility tests.

## §20.5 Compatibility corpus

`tests/compat/<version>/` holds representative programs from every released
milestone `0.1.0-m0`..`0.5.0-m4`. `tests/compat/run_compat_tests.sh` (gate:
`make compat-test`, CI mirror/local gate) requires each program to compile and
run with expected stdout, or fail with its documented migration diagnostic and
hint; deprecation fixtures must also apply `aegir fix` in a temporary copy,
run with identical output, and lint clean afterwards. The script also checks
manifest compiler-constraint acceptance and rejection. Tests are offline and
deterministic.

## §20.7 Production-track safety additions (M5 -> M6 work)

The production-track Phase 1 safety additions append syntax and diagnostics
without changing existing programs: new keywords `drop` and `unchecked`
(reserved in all positions; migration guide
`docs/guide/migration/0.6.0-m6.md`), postfix `?`, attribute `@repr(c)`,
`extern "C"` definitions, and new diagnostics `E0348`–`E0351`; deferred
declarations add module/block `const` declarations and `E0352` (`const` is a
newly reserved keyword); floats add `f32`/`f64`/`E0353`; loop forms add
`loop`/`do`/labels/`E0354`–`E0355`; match extensions add `E0356`; and
`defer`/`for` loop contracts add the reserved keyword `defer`, `defer_stmt`,
and `E0357`; declarations add `global`, `global_decl`, non-extern prototypes (including generic/contract-bearing matching), runtime-initialized/non-scalar/reference globals, borrows/aliases, and `E0358`/`E0359`; reference storage accepts references in struct fields/enum payloads/reference arrays/generic arguments under the conservative lexical-origin rules of §07.2 (no new syntax/keyword; `E0327` is narrowed to remaining cast/constant/global/slot-type positions); interpolation format specifiers add `format_spec` and `E0360`; `goto`/general statement labels add the reserved keyword `goto`, `goto_stmt`, `labeled_stmt`, and `E0361`; static-dispatch traits/implementations/bounds/method calls add `trait`/`impl`, `trait_decl`, `impl_decl`, `bound_list`, `method_call`, and `E0362`–`E0367`; slices/raw pointers add slice/pointer type forms, range slicing, dynamic-array literals, unchecked-gated pointer operations, `..`, `slice_len`, and `E0368` (43 keywords, 89 grammar productions, 44 builtins, 83 compile diagnostics, 15 traps). `E0330`,
`E0401`, `E0347` keep their codes; new CLI surfaces are `aegir audit` and
`aegir build --emit=header`. Existing identifiers named `drop` or `unchecked`
must be renamed when migrating (no automatic rename). The M5 compatibility
corpus remains valid; `spec/version.md` records the lane.

## §20.6 Spec versioning and editions

`spec/version.md` aligns spec, grammar, language, compiler, bytecode, and
runtime ABI versions per release and records superseded behavior in change
history. Released normative behavior does not change in a patch release.
Editions are not introduced in M5: additive evolution plus deprecation/fix
suffices for the documented changes.
