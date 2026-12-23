## Summary

What problem does this change solve, and why this approach?

## Checklist

- [ ] Scope matches the linked issue/RFC; no unrelated changes; simplicity
      guard considered (`docs/internals/design-review.md`).
- [ ] Spec and grammar updated in lockstep (`spec/`, `grammar/grammar.ebnf`,
      `spec/features.toml`, `spec/diagnostics.md`, `spec/budgets.toml` with
      justification if budgets change).
- [ ] Diagnostics have registered codes, docs anchors/fix examples, and
      conformance/tool tests; reference interpreter parity updated where
      applicable.
- [ ] Tests added/updated (conformance, differential, tool, property/fuzz,
      compat/fix/agent/onboarding/bootstrap as relevant); bug fix has a
      failing-before test; goldens updated via script.
- [ ] Determinism/JSON schemas, check-mode non-mutation, cache/`--no-cache`
      equivalence, and bounded failure behavior preserved.
- [ ] Docs (`docs/reference`, guide, stdlib docs via `aegir doc build`,
      migration/stability notes, CHANGELOG) updated; no TODO/TBD.
- [ ] `make gate` (or documented equivalent) run on the final tree and output
      read; CI green.
- [ ] Bootstrap parity/fixpoint checked (`make bootstrap selfhost-test`) if
      touches syntax, semantics, runtime ABI, or bootstrap; subset/deferred
      scope documented honestly.
- [ ] Lessons registry updated if a process/mistake pattern was learned.

## Gate output

Paste summary of `make gate` (and any focused targets run).
