---
name: Feature request
about: Propose a language, stdlib, tooling, or process change
labels: needs-rfc
---

## Problem

What problem are you trying to solve? Include a minimal program or workflow
that is currently awkward or impossible.

## Proposed solution

Show before/after examples using explicit Aegir syntax (C-family, no `:=`,
semicolons required) and expected output.

## Alternatives considered

What simpler existing mechanism could solve this? Why is it insufficient?

## Simplicity-guard questions

- Does this add keywords, grammar productions, builtins, diagnostics, traps,
  warnings, CLI flags, or stdlib items? List them and whether existing
  constructs can be extended instead.
- Is there exactly one canonical way to express this? Does `aegir fmt` preserve
  it cleanly?
- What is the compile-time, runtime, and memory cost? Any hidden allocation,
  copy, or global state?
- How does it interact with contracts, verification, diagnostics spans,
  determinism, self-hosting/bootstrap subset, and compatibility tiers?
- Is an RFC in `docs/rfcs/` needed (yes for syntax/semantics/stdlib-breaking
  changes)? Does it include a compatibility/migration section?
