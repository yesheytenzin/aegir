---
name: simplicity-guard
description: Keep a new systems language C-like simple and C-fast to compile by reviewing every proposed syntax/semantic feature against a feature budget, grammar readability, compile-time cost, and "one way to do it" rules. Use when considering or reviewing any new syntax, keyword, type feature, special form, stdlib API, or CLI flag, or when the language starts accumulating overlapping features.
license: MIT
---

# Simplicity Guard

Simplicity is a feature of the language and a prerequisite for compile speed and agent accuracy. This skill is the gate that says no: every addition must pay for its grammar complexity, compile-time cost, and cognitive load. Reference goals: C's small predictable grammar and compile time, Rust's safety with fewer concepts.

## Hard budgets (check before proposing, and in review)

| Budget | Target | Enforced by |
|---|---|---|
| Reserved keywords | ≤ 25 core; additions need removal of one | `spec/01-lexical.md` + `spec-check` count |
| Grammar productions | small, LL(1)-ish; no unbounded lookahead/backtracking | `grammar/grammar.ebnf` review + parser |
| Ways to declare/write the same thing | one (one local declaration, one function syntax, one error-propagation operator, one generic syntax) | `simplicity-guard` review |
| Special forms / magic builtins | explicit list in spec, each justified; prefer library functions | `spec/02-grammar.md` |
| Inference scope | explicit C-like declaration types; no `:=`, no global/HM inference, no type classes, no overload by return type | `type-system` + spec |
| Metaprogramming | no macros in core; comptime limited to constant folding; no build scripts | spec |
| Compile time | C-scale budgets (`lang bench --compile`): cold stdlib seconds, incremental <1s, no superlinear generic explosion | CI |
| Feature overlap | every feature has a unique job; two features covering one use case → keep one | review/RFC |

When a budget is hit, the proponent must **remove an existing feature** or get an explicit, documented exception approved by the maintainer(s) with rationale and a plan (usually a replacement/deprecation per `compatibility-and-migration`).

## Review questions for every proposal (RFC/PR/feature)

1. What user problem does it solve, and can the existing language/stdlib/tooling solve it? Show a realistic program, not a contrived one.
2. What does it add to the grammar, keyword set, type rules, diagnostics, diagnostics registry, and conformance matrix? Count lines/productions/keywords.
3. What is the compile-time cost? Does it require lookahead/backtracking, global inference, monomorphization explosion, extra passes, or heavier error recovery? Benchmark estimate/budget impact.
4. What is the runtime cost and safety story? Does it introduce hidden allocation/copy/boxing/GC/lock, a new `unchecked` surface, or weaken the cost model?
5. How many ways will there now be to do X? Does it unify/remove something? Prefer generalizing an existing form over adding a new one.
6. Is it teachable in one short guide section and documented in one reference page? If it needs a chapter of caveats, it's too big.
7. Can an AI agent/compiler reject misuse with a clear diagnostic and tests? New syntax without diagnostics + conformance tests + doc home is incomplete.
8. What's the migration/backward-compat cost if it is later removed? Prefer the smallest surface that works forever.
9. Can it be a stdlib function/library/tool instead of a language feature? Language features are forever; libraries can evolve evolutions.
10. Is there an existing mechanism (generics, traits/constraints, `match`, `for`, error propagation) that should be extended instead of adding a keyword/special form?

## Patterns to reject by default

- Second syntax for an existing construct (arrow vs `func`, two lambda forms, alternative `if`/`match` sugar, optional semicolons/language modes).
- Feature flags/editions/pragmas in syntax unless an approved migration necessity; contextual keywords that break identifier compatibility.
- Type-system features adding global inference or search (HM, type classes, implicit conversions, operator overloading by user types, default arguments with complex resolution, variadic generics).
- Macros/templates/comptime Turing-complete evaluation; attributes that change semantics invisibly.
- Auto-cloning/auto-heap/GC in the default model; implicit error swallowing; hidden control flow (implicit exceptions, implicit awaits).
- Convenience aliases in the prelude that duplicate stdlib functions or add alternate names for types/ops.
- "Small" additions with big interactions: labeled blocks/goto-like escapes, `defer` + exceptions mix, implicit deref/coercion chains, magic methods via naming conventions.
- Removing safety checks for speed without the `unchecked`/proof path.

## Mechanisms that keep the language simple

- **Prefer generalizing:** e.g., `match` + exhaustiveness instead of many special forms; one iterable protocol for `for`; one error type + `?` operator instead of multiple error mechanisms.
- **Prefer library over syntax:** formatting, collections, math, concurrency helpers, JSON, testing helpers → stdlib/packages; syntax only for control flow, types, declarations, safety.
- **Sugar only for the most frequent, unambiguous patterns** and defined as desugaring in spec with identical diagnostics/cost; count sugar in the grammar budget.
- **Delete as you add:** track deprecated features and remove them on schedule (`compatibility-and-migration`); run a periodic "feature inventory" report (keywords, productions, special forms, prelude items counts over releases).
- **Enforce in CI:** `lang spec-check` reports keyword/production/prelude counts with budgets and fails on unexplained growth (allow explicit budget update committed with an RFC justification). A periodic review of the feature inventory (`docs/internals/complexity-report.md`) shows trends.
- **Simplicity in tooling too:** CLI subcommands/flags follow the same review (no duplicate flags, one way to select output format/threads/colors); manifest stays minimal (`package-manager`).

## Output of a review

- A decision in the RFC/issue: Accept / Reject / Simplify-and-resubmit, with each review question answered explicitly.
- If Accept with budget change: update `spec/features.toml`, spec section, grammar, tests, docs, diagnostic registry, complexity report, CHANGELOG/migration as applicable. No undocumented exceptions.
- Rejected proposals stay in `docs/rfcs/` with status Rejected and reasoning (so the idea isn't re-litigated blindly).

## Checklist

- [ ] Problem and existing alternatives demonstrated; stdlib/tooling solution considered first.
- [ ] Grammar/keyword/type/diagnostic counts and compile-time/runtime costs quantified against budgets.
- [ ] "Ways to do X" count does not grow; any overlap merges or removes something.
- [ ] Teachable in one guide section; reference home agreed; docs/tests/diagnostics planned.
- [ ] If budget/exception approved, recorded with rationale + complexity report updated + spec-check green.
- [ ] Removed/deprecated counterpart has migration path; complexity report trend reviewed at release.
