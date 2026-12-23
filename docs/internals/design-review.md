# Design review and simplicity guard

Aegir values a small, orthogonal, C-like language and a deterministic,
inspectable toolchain. Design review is a short gate applied to every proposal
that adds syntax, types, builtins, diagnostics, CLI flags, stdlib items, or
bootstrap features.

## When design review is required

* Any new keyword, grammar production, type, operator, builtin, or statement.
* Any new diagnostic/trap/warning code, CLI subcommand/flag, JSON schema field,
  package manifest key, or stdlib public API.
* Deprecations/removals and compatibility-policy changes.
* Bootstrap subset changes (see `docs/internals/selfhosting-guide.md`).

Small bug fixes and docs corrections do not need a formal review; use the PR
checklist in [CONTRIBUTING.md](../../CONTRIBUTING.md).

## Process

1. **Problem first.** Describe the concrete program or workflow that fails,
   with a minimal example. Prefer extending an existing construct over adding a
   new one; one canonical spelling is the goal (`aegir fmt` must have no
   choices).
2. **Inventory impact.** List every added/removed keyword, production, builtin,
   diagnostic/trap/warning, CLI flag, JSON field, manifest key, and stdlib
   item. Update `tools/complexity-report.py`/`docs/internals/complexity.md`
   when the inventory changes.
3. **Budget check.** `spec/budgets.toml` caps keywords, grammar productions,
   builtins, compile diagnostics, traps, lint warnings, and prelude items.
   Budget increases need explicit justification in the budget file and an
   accepted RFC for non-trivial changes. `spec-check` enforces the caps.
4. **Determinism/agent check.** Does the change preserve deterministic output,
   versioned JSON, stable spans/codes, bounded untrusted input, no hidden
   state/allocations, check-mode non-mutation, and bootstrap subset
   feasibility? Record any deliberate subset/deferred split honestly.
5. **Compatibility check.** Which stability tier does it affect? Is a
   deprecation cycle, migration guide, `aegir fix` rule, compatibility corpus
   fixture, or diagnostic code needed (`spec/compatibility.md` §20)?
6. **RFC decision.** Syntax/semantics/stdlib-breaking/CLI-breaking changes need
   an RFC in `docs/rfcs/` with Motivation, Guide-level explanation, Reference
   specification (sections/productions/diagnostics), Proof obligations/tests,
   Alternatives, and Compatibility/migration. Accepted RFCs land with spec,
   grammar, tests, docs, and CHANGELOG in the same change.
7. **Review outcome.** Accept with required changes, reject with rationale, or
   defer explicitly (add a `deferred.*` row in `spec/features.toml` and
   `spec/00-overview.md` §00.6). Record unresolved questions only for Drafts.

## Review checklist (also in PR template)

- [ ] One problem, one canonical solution; no duplicate spellings or hidden
      control flow; formatter has no discretionary style.
- [ ] Spec/grammar/features/diagnostics/docs/tests/CHANGELOG in lockstep.
- [ ] Budgets respected or explicitly justified; complexity report updated.
- [ ] Diagnostics have stable codes, exact spans, docs anchors/fix examples,
      structured fixes where safe and tested.
- [ ] Determinism, JSON schema, exit codes, non-mutating check modes, and
      offline no-hidden-state behavior tested.
- [ ] Compatibility tier/deprecation/migration/corpus handled; no silent
      breaking change.
- [ ] Verification/security/performance impact considered; no new
      `unchecked` without proof; bootstrap subset impact documented/tested.
