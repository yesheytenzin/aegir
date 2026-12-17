---
name: spec-and-grammar
description: Write and maintain the normative specification and machine-readable grammar for a new language — spec sections, EBNF, tree-sitter grammar, typing rules, feature matrix, RFC lifecycle. Use when adding or changing syntax, semantics, typing rules, or diagnostics; when starting spec/ and grammar/; or when a grammar/spec/test change must land together.
license: MIT
---

# Specification and Grammar

The spec and grammar are the language's source of truth. Code, docs, and tests may not disagree with them; when they do, either the spec is updated first or the implementation is wrong. Every behavior change is a spec change in the same commit.

## Repository contract

```text
spec/
  00-overview.md        # model, goals, non-goals, conformance levels
  01-lexical.md         # chars, identifiers, keywords, literals, comments, newlines
  02-grammar.md         # prose grammar summary pointing to grammar/
  03-types.md           # type rules, inference scope
  04-expressions.md     # evaluation order, operators, coercions
  05-statements.md      # control flow, scoping, loops, invariants
  06-declarations.md    # packages, functions, structs, enums, generics, imports
  07-memory.md          # ownership/RC/values, `unchecked`, cost model
  08-concurrency.md     # spawn/channels/mutex, Send/Share
  09-modules.md         # package resolution, stdlib visibility
  10-errors.md          # Result/Option, traps, propagation
  diagnostics.md        # normative diagnostic code registry (IDs, class, meaning)
  features.toml         # feature matrix: feature -> spec section, grammar rule, tests, RFC
  version.md            # spec <-> language version alignment
grammar/
  grammar.ebnf          # normative EBNF (LL(1)-friendly, precedence-climbing for exprs)
  tree-sitter/          # editor grammar, queries, syntax tests
  syntax/               # parser-vs-grammar test inputs
```

## Rules for the specification

1. **Normative language.** Use MUST/SHOULD/MAY, never "should probably". A section says what is guaranteed, what is a compile error (with code), and what is undefined or `unchecked`.
2. **Numbered, stable sections.** Sections have IDs (`§07.3`) so diagnostics, tests, and RFCs cite them. Do not renumber accepted sections; append new ones or mark superseded text.
3. **One behavior, one place.** Each rule lives in exactly one section; other sections link to it. Avoid duplicating semantics between `spec/` and `docs/reference/` — docs summarize and link, spec is normative.
4. **Operational semantics for anything untrusted or agent-relevant.** Define evaluation order, short-circuiting, overflow/bounds/division traps, and the exact cost model (`--release` copies, allocations, checks) in spec terms. Ambiguity becomes a divergence between backends.
5. **Typing rules in a standard notation** for types/semantics (premise/conclusion blocks or a machine-readable rules file) and keep them in sync with the type checker: each rule names the implementation function and the tests.
6. **Feature matrix is the checklist.** Every language feature gets a row in `features.toml`: `id`, `spec`, `grammar_rules`, `tests` (conformance + property), `obligations` (proof IDs, may be empty), `rfc`, `status` (draft/accepted/stabilized). `lang spec-check` fails on incomplete rows, missing spec sections, or grammar rules without tests.
7. **Diagnostics are registered before emitted.** Every code in `spec/diagnostics.md` has a stable ID (`E####`, `W####`), class, meaning, fix, and docs anchor. The compiler's diagnostic table is generated from or checked against this file; no ad-hoc error strings with codes that are not registered.
8. **Version everything.** A change that breaks programs gets a compatibility note and (if released) a spec version bump + migration note per `compatibility-and-migration`. Draft features are marked Draft in the spec and matrix until stabilized.

## Rules for the grammar

1. **`grammar.ebnf` is authoritative**; `spec/02-grammar.md` and `grammar/tree-sitter/` must match it. A grammar edit updates all three plus a grammar test (`grammar/syntax/`).
2. **Keep it LL(1)-ish and small, C-family style.** Semicolon-terminated statements, braces, explicit C-like declarations, newlines carry no semantic meaning (no ASI); no contextual keywords unless unavoidable. Add a production only after a `simplicity-guard` review: does it add a way to do the same thing, or force lookahead/backtracking?
3. **Document precedence and associativity explicitly** in one precedence table; expressions use precedence climbing (Pratt) and the table is shared with the parser (prefer generating/checking parser against the table).
4. **Every production has a name and an example**; names are stable (used in spec-check coverage and error references).
5. **Reserve syntax deliberately:** list reserved keywords and future-reserved tokens in `spec/01-lexical.md`; do not silently repurpose an identifier form.
6. **Lexical rules are total:** define behavior for invalid UTF-8, NUL bytes, CRLF, BOM, unterminated literals/comments, nesting depth limits, and line/column conventions for diagnostics (bytes vs chars, 1-based lines).

## RFC workflow

- Proposals live in `docs/rfcs/NNNN-title.md` using the template in `language-docs`; statuses Draft → Accepted/Rejected/Superseded. Accepted RFCs are immutable (corrections noted).
- To implement an accepted RFC: update `spec/` + `grammar/` + `features.toml` + `grammar/tree-sitter/` + diagnostics registry first; then reference interpreter + conformance tests; then compiler/backend; then docs (reference/guide) + CHANGELOG; run the full gate (`language-blueprint`).
- If the implementation reveals the spec is wrong, amend the RFC (new status note) and the spec in the same change — never let code and spec drift.

## Checklist when adding/changing a language feature

- [ ] `spec/NN-*.md`: normative paragraph + evaluation/trap/cost rules; section ID assigned.
- [ ] `grammar/grammar.ebnf` production + precedence table entry (if syntax).
- [ ] `grammar/tree-sitter` updated and syntax corpus added.
- [ ] `spec/features.toml` row complete.
- [ ] New diagnostic codes registered in `spec/diagnostics.md` before emitting.
- [ ] Type rules written and mapped to checker function + tests.
- [ ] Reference interpreter + conformance tests (`test-and-conformance-harness`).
- [ ] Proof obligations / `unchecked` rules (`contracts-and-proofs`).
- [ ] `lang spec-check` passes; docs updated (`language-docs`); CHANGELOG/migration note.

## Do not

- Do not implement a syntax/semantic change "quickly" and write the spec later; the spec edit is the first file in the change.
- Do not keep semantics in a comment in `parser.c` or a design doc that is not `spec/`.
- Do not add a keyword or production without updating the keyword/production coverage map and `simplicity-guard` review.
- Do not leave a `TODO` in normative text or an unregistered diagnostic code. Use `language-blueprint` for the definition of done and `learn-from-mistakes` after any spec/impl disagreement.
