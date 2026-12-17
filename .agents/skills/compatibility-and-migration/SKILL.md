---
name: compatibility-and-migration
description: Manage language evolution, stability guarantees, deprecations, and migrations for a new language — semver/compat policy, deprecation cycles, migration guides, `lang fix` codemods, spec versioning, and feature stabilization. Use when making a breaking change, deprecating syntax/stdlib/CLI, adding a migration tool, or deciding what may change in a release.
license: MIT
---

# Compatibility and Migration

Breaking users' code is allowed only with an explicit policy and an automated path forward. Agents and humans must know what is stable, what is changing, and how to fix it mechanically. The spec version and language version move together (`spec-and-grammar`, `ci-and-release`).

## Stability policy (write it in `docs/reference/stability.md`)

- **What is covered:** syntax/semantics, diagnostics codes/semantics (wording may change; code meaning stable), stdlib public API (stable markers), CLI commands/flags and `--json` schema (versioned), package manifest/lock format, ABI for FFI-exported symbols (`runtime-and-ffi`).
- **What is not:** experimental features/modules, `unchecked`/internal APIs, compiler internals, generated code (`--emit`), diagnostics wording, benchmark numbers, performance (not guaranteed, only gated).
- **Pre-1.0:** `0.x` minor releases may break (documented + migration note + `lang fix` when possible); patch releases never break. **1.0+:** semver semantics: breaking = major; additive = minor; fix = patch. Stdlib aligns with language major/minor.
- **Deprecation cycle:** mark deprecated (spec/feature matrix status + doc comment marker + `CHANGELOG`) → warn at use (registered warning code with suggestion) for at least one minor or a documented window → remove in the next breaking release, with migration note and `lang fix` rule. Deprecated items remain tested until removal; never reuse removed names immediately (reserve for one major cycle where practical).
- **Spec versioning:** `spec/version.md` records spec ↔ language version; breaking changes update spec sections and note superseded text; draft/unstable features clearly marked in `spec/features.toml` status. A released feature's normative behavior does not change in a patch.

## Breaking-change process

1. **RFC/decision** (for syntax/semantics): RFC accepted with compatibility section (`language-docs` templates); `simplicity-guard` review.
2. **Implement in stages:** add new form (or deprecation warning for old), support both where migration requires; update reference interpreter, compiler, diagnostics registry, spec, feature matrix, conformance tests (old behavior tests marked deprecated / new tests added), docs.
3. **Tooling:** `lang fix --rule <name>` (or `lang upgrade`) codemod applies mechanical rewrite using structured diagnostics/fixes (`diagnostics-and-errors`); tested on corpus: run fix on stdlib/examples/conformance (snapshot diffs), result must compile/pass tests; idempotent; refuses ambiguous cases with a diagnostic instead of guessing; `lang fix --check`/dry-run shows diffs.
4. **Migration guide** `docs/guide/migration/<version>.md` per template (Before/After tested snippets, automatic-fix availability, manual steps, list of deprecations/removals). CHANGELOG entry links it.
5. **Release gate:** `lang spec-check`, docs, migration-guide code snippets doc-tested; removed syntax produces a helpful error (not just "unexpected token") pointing to migration guide/`lang fix` rule; old→new diagnostics tested (`tests/conformance/migration/`).
6. **Compatibility tests:** maintain a corpus of programs from previous language versions (`tests/compat/<version>/`) that must keep compiling or fail with the documented migration error; CI checks. Keep golden diagnostics for removed features.

## Tooling behavior

- **`lang fix` / `lang upgrade --to <version>`:** runs fix rules in deterministic order; only touches parseable/typed code (parse errors reported and skipped); atomic writes per file (temp+rename), never corrupts; reports changed files and unresolved diagnostics; `--json` output for editors/agents; rules are unit-tested with before/after conformance cases and must be semantics-preserving (run tests). Shares structured-fix machinery with lint (`formatter-and-lint`) and diagnostic suggestions.
- **Error messages for removed/changed things:** dedicated registered diagnostics (`E-REMOVED-*` or code per feature) with exact migration hint and link to guide; suggest `lang fix --rule` when available. Tests assert span/message.
- **Version checks:** manifest `compiler` constraint enforced (`package-manager`); compiler rejects/accepts features based on edition if editions exist (introduce only if needed — prefer additive evolution + deprecation); `lang --version` includes language/spec version.
- **Editions consideration:** for large syntax changes, an edition mechanism (per-package opt-in language version with per-edition parser/semantics defined in spec) may be added; if adopted, keep two consecutive editions supported, document table, test cross-edition imports via interfaces (interfaces carry edition info), and never create silent semantic differences hidden from the spec. Do not add editions unless a breaking change cannot be migrated mechanically.

## Docs and community

- `docs/reference/stability.md`, `docs/guide/migration/` index, `docs/rfcs/` superseded statuses, `CHANGELOG.md` with Breaking/Added/Deprecated/Removed/Fixed, `CONTRIBUTING.md` "making a breaking change" checklist (`contribution-and-community`).
- Deprecation dashboard/report: script lists deprecated items with removal version (`lang lint --deprecations` optional) for users.
- Announce breaking changes in release notes with the one-line migration command and link to guide.

## Checklist

- [ ] Policy doc updated first: is this breaking? which stability tier? pre-1.0/1.0 rule?
- [ ] Spec/feature matrix/status updated; removed behavior has dedicated diagnostic + migration guide + tests.
- [ ] Deprecation warning (code, span, suggestion) exists for a documented window before removal.
- [ ] `lang fix` rule added/tested (idempotent, deterministic, compiles, tested on corpus) OR guide explains manual steps.
- [ ] `tests/compat/<version>/` corpus + conformance/migration tests cover old/new behavior.
- [ ] Docs snippets doc-tested; CHANGELOG Breaking + link to migration; release notes include fix command.
