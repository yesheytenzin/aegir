# Aegir RFCs

Requests for comments (RFCs) document normative language, stdlib, tooling,
package, or process changes before or with their implementation.

## Status values

* **Draft** — open for discussion; not normative. Drafts may leave Unresolved
  questions.
* **Accepted** — approved and normative; the matching `spec/` sections,
  `grammar/grammar.ebnf`, `spec/features.toml`, diagnostics registry, docs,
  and tests MUST land in lockstep with the implementation.
* **Rejected** — decided against; kept for history.
* **Superseded by NNNN** — replaced by a later RFC.

## Process

1. Copy [`0000-template.md`](0000-template.md) to `NNNN-slug.md` (next free
   number).
2. Fill in Motivation, Guide-level explanation, Reference-level specification
   (name changed `spec/` sections, grammar productions, diagnostics/traps,
   stdlib/CLI/package behavior), proof obligations/tests, and alternatives.
3. Update the feature matrix (`spec/features.toml`, `deferred.*` when scope is
   explicitly postponed) and budgets (`spec/budgets.toml`) justification.
4. A change is acceptable only when `make spec-check`, `make test`,
   `make CONFIG=asan test`, `make bench`, and the docs gates pass from a clean
   tree. Prefer one-way-to-do-things designs per `simplicity-guard`.
5. Record accepted decisions in `spec/version.md` change history and migration
   notes when user-visible behavior changes.

## Index

| RFC | Status | Topic |
|---|---|---|
| [0000-template](0000-template.md) | template | RFC template |
