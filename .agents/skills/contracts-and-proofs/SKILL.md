---
name: contracts-and-proofs
description: Build the contract and machine-checked proof system of a new language — requires/ensures/invariant/decreases, obligation IDs and waiver registry, SMT-LIB2/Z3 discharging, runtime-checked fallback, bounded solver budgets, proof coverage reports, and Lean/Dafny export for deep invariants. Use when designing or implementing contracts, verification commands, proof obligations, or the `lang verify` gate.
license: MIT
---

# Contracts and Proofs

The proof system is the language's error-prevention spine for agents and humans: claims about code become machine-checked obligations, and a failure to prove is a visible failure, never a warning to ignore. Build it in stages: runtime contracts first, then a small SMT-checked subset, then proof-assistant export.

## Language surface (`spec/contracts.md`)

- **Contracts on functions** `func f(...) -> T requires <expr> ensures <expr with result>`, on loops `invariant <expr>` + `decreases <expr>` (termination), on types/structs `invariant <expr>` checked at construction/mutation/public boundary. Inside `ensures`, `result`/`old(x)` (entry value) are defined; contract expressions are pure total expressions over primitive/boolean/equality/linear arithmetic/Option-sum fragments in the proven fragment; everything else is checked at runtime or rejected with a registered diagnostic ("not supported in verified mode; use runtime checks or simplify").
- **Syntax/semantics in spec first:** scoping (contracts see params only, plus `old`/`result`), evaluation order, what happens in debug vs release, and which contract failure traps with which code (`R-CONTRACT-*`/`E-CONTRACT-*` registered per `diagnostics-and-errors`).
- **Module verification levels:** `verify` attribute/module setting: `static` (all clauses must be proved or compile fails), `runtime` (clauses become checks in debug/test; release omits checks but they are listed as runtime-checked obligations), default per spec (recommend: `static` for stdlib core, `runtime` for ordinary user modules unless opted in). `lang verify --list` reports counts and IDs.
- **Obligation identity:** each clause gets stable ID `V<module>.<func>.<kind>.<n>` plus content hash recorded in `build/verify/obligations.json` (clauses, axioms, solver version). Changing a contract changes the hash, so weakening a proof is visible in the diff. Never renumber or silently drop an obligation; deletions must show up in the report.
- **Waivers/unchecked:** every `unchecked` block and FFI raw call has `requires`/`invariant` justification; `build/verify/waivers.json` records file/line/checks waived/proof reference per `ownership-and-memory-model`; `lang verify` fails if a waiver lacks discharged obligation or documented invariant+test. No silent waivers in stdlib.

## Proving pipeline (`lang verify`)

1. **Extract obligations** from typed AST: preconditions at call sites (caller must satisfy callee `requires`; checked with param substitution), postconditions assuming preconditions + path conditions, loop invariants (base + preservation + termination via `decreases`), array/slice bounds (`0 <= i < len`), division non-zero, `unchecked` preconditions, refinement/type invariants (`NonZero`, range types), and `ensures` referencing `old`/`result`.
2. **Emit SMT-LIB2** (Z3-compatible): sorts for bool/int/fixed-width bitvectors (use mathematical Int with explicit range checks for bounded ints to keep solver fast; bitvectors only where bit ops required), arrays/functions for slices/structs as uninterpreted+axioms per spec, `Option`/`Result` as datatypes or tag+payload with exhaustiveness axioms, `define-fun` per function body with paths as ite/assert, quantifiers avoided in the default fragment (bounded quantifiers unrolled up to small limits; else runtime-checked).
3. **Invoke solver** (`z3 -smt2 -in` via fork/exec with explicit argv, no shell; timeout per obligation and total budget from config/flag, e.g. 2s/obligation default). Parse `sat/unsat/unknown`; `unsat` of negation = proved; `sat` = counterexample model rendered with variable values ("proof failed: requires at line X fails when n = -1"); `unknown`/timeout = `unknown` result (distinct from failed), causes verified-mode failure unless module allows runtime fallback.
4. **Caching:** proof result cache keyed by obligation hash + solver version + axioms hash + compiler version; never trusted across any of those changes; `--no-cache` bypass (`cli-and-build-system` cache rules).
5. **Reporting:** `lang verify` human summary per module + `--json` obligations list `{id, file, span, kind, status: proved|runtime|failed|unknown, solver_time_ms, counterexample?}`; exit nonzero on failed/unknown/disallowed-runtime; non-zero on waivers without justifications; `lang verify --list` human table. Deterministic ordering.
6. **Budgets & blowup guard:** reject/split obligations larger than limits (quantifier depth, expression size, term count); such clauses fall back to runtime-checked with a visible note or diagnostic saying "simplify to verify statically". Do not silently time out the whole build.

## Reference interpreter, soundness, and proof assistant path

- Runtime contracts in debug/test are evaluated against the reference interpreter behavior and conformance tests; every runtime-checked obligation has a test that triggers it (`tests/conformance/contracts/`), including failure output/exit codes.
- **Soundness tests** (`fuzzing-and-property-tests`): generated well-typed programs with contracts — reference interpreter asserts contracts dynamically; `lang verify` must not report proved for a clause the dynamic run violates (property test); SMT encoding unit tests for each fragment construct, with known-proved/known-failed pairs (mutation).
- **Deep invariants:** provide export to a proof-assistant format (Lean/Dafny-style) for memory-model/type-system/verifier soundness (`type-system`, `ownership-and-memory-model`); theorem statements tracked in `docs/internals/trusted-core.md`/`spec/proofs/`; keep the trusted base explicit: parser, elaboration to SMT, solver assumptions, ABI/runtime.
- **Generation soundness:** use proof obligations to justify `unchecked` elisions; each optimizer elision rule either has its own proof obligation or a tested verifier (`optimizer-and-benchmarks`, `native-codegen`).

## Tests and gates

- Unit: SMT emitter snapshots (inspect emitted SMT-LIB2), solver result parsing (proved/failed/unknown/timeout), counterexample rendering, obligation ID/hash stability, waiver detection, solve budget.
- Conformance: contracts pass/fail at runtime with exact codes; statically proved/checked cases annotated (`// verify: proved|runtime|failed` + `// expect-verify: ...`) and compared in CI; mutation pairs (weakened `requires`, off-by-one bounds) must become `failed`/`unknown` not `proved`.
- `lang verify` joins the definition-of-done gate (`language-blueprint`); CI runs it in debug+release and reports proved/runtime/failed/unknown counts; no `--no-verify`, no baseline suppression without user-approved entry linked to an issue.

## Checklist

- [ ] `spec/contracts.md` defines syntax, scoping, fragments, levels, failure semantics, runtime vs static behavior, unconditional failure rules.
- [ ] Each new obligation kind has extractor + SMT encoding + unit tests (proved and failed examples) + counterexample rendering.
- [ ] Obligation IDs stable/hashed; report/JSON schema documented + tested; changes visible in diffs.
- [ ] Runtime contract checks in debug use registered codes and conformance tests; release behavior matches spec.
- [ ] Waivers (`unchecked`/FFI) require proof/invariant+test and are reported; verifier fails otherwise.
- [ ] Solver invoked safely (argv, timeouts, parse, budget), results cached with correct keys, no silent unknown.
- [ ] Deep invariants documented/exported; trusted core list updated; prove-then-mutate tests guard against false `proved`.
