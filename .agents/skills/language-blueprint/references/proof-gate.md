# Proof and Test Gate

The gate exists so an agent (or human) cannot claim a change is correct without a machine checking it. It has two layers: **static proofs** (contracts, types, SMT/Lean-style obligations) and **dynamic evidence** (reference-interpreter differential tests, conformance corpus, fuzzing, property tests, mutation tests).

## 1. Language-level contracts

Function-level contracts written in the language:

```lang
func div(a: Int, b: Int) -> Int
  requires b != 0
  ensures result * b <= a
{
  a / b
}
```

- `requires`/`ensures`/`invariant` (loop invariants with `decreases` for termination) are part of the AST and spec.
- In `lang run`/`lang test` (debug): contracts compile to runtime checks with diagnostic IDs (`E-CONTRACT-REQUIRES`, `E-CONTRACT-ENSURES`), tested by the conformance suite.
- In `lang verify`: each contract becomes an obligation `V<module>.<func>.<clause>.<n>`, checked by an SMT solver (emit SMT-LIB2 to Z3 or use a small built-in solver interface; for richer invariants, emit to Lean/Dafny-style proof files and run the checker). Results are one of:
  - `proved` — solver discharged it under the stated axioms.
  - `runtime-checked` — clause kept as a check because it's outside the decidable fragment; allowed only if the module opts into `verify level runtime`.
  - `unknown`/`failed` — build fails in verified mode.
- **Obligation immutability:** clause IDs + hash recorded in `build/verify/obligations.json`; changing a contract changes its ID, so an agent cannot weaken a proof silently without the diff showing it.
- **Types as proofs:** the type system itself must be sound by construction or checked. Encode key invariants in types (`NonZero[Int]`, bounded ints, `Index[len]`) so fewer SMT obligations are needed. Prove or test progress and preservation (see §4).

## 2. Executable specification (the oracle)

- A **reference interpreter** written in a simple host language (C or Python), kept small and readable, is the normative semantics. Every conformance test runs through it.
- The compiler's output must agree with the interpreter on: stdout, stderr, exit code, and diagnostics (code + span). Any disagreement is a test failure with the input preserved.
- New language feature checklist: spec paragraph → grammar rule → interpreter implementation → conformance tests → compiler implementation → differential test passing → proof obligations for its invariants. The order matters: tests before compiler code, so the agent has an oracle.
- Keep a `spec/features.toml`-style matrix (feature, spec section, grammar production, tests, obligations) and have CI fail if a row is incomplete. This makes "forgotten test" mechanically impossible.

## 3. Test corpus structure

- **Conformance** (`tests/conformance/`): every program is self-describing (`// expect: ...`, `// expect-error: E####`, `// exit: N`, `// args: ...`). Organized by language area (syntax, types, semantics, runtime, stdlib, diagnostics).
- **Differential** (`tests/differential/`): programs run through the reference interpreter, the dev bytecode VM, and the release native backend (C emitter / LLVM) and compared on stdout, stderr, exit code, and diagnostics; includes compiler diagnostics comparison for error cases. Dev and release must agree on every conformance test, and the release build must pass the same verification obligations as debug.
- **Property tests** (`tests/properties/`): random well-typed program generator + small-step interpreter checking:
  - *Progress*: a well-typed program never gets stuck (no UB, no stuck state).
  - *Preservation*: each step preserves typing.
  - *Determinism*: same program + inputs = same output across runs, optimization levels, and parallel builds.
  - *Memory safety witnesses*: allocation/access instrumentation reports no out-of-bounds, use-after-free, or race on generated programs.
- **Fuzzing** (`tests/fuzz/`): libFuzzer/AFL targets for lexer, parser, typechecker, verifier-input parser (SMT emitter), bytecode loader, and interpreter; ASan/UBSan/MSan builds; corpus kept small in repo. Timeouts/OOM are bugs.
- **Mutation testing** on the conformance suite: inject small compiler faults (flip comparison, off-by-one bounds, wrong error code) and require the suite to kill them; track the mutation score as a CI trend, not a vanity number.
- **Snapshot/golden** (`tests/golden/`): AST, typed IR, bytecode disassembly, emitted C; diff on every change and reviewed.

## 4. Soundness of the type system and verifier

- Specify typing rules in `spec/typing/` in a standard format (inference rules as text or a machine-readable file).
- Implement a **reference typechecker** (small, direct) and differential-test the optimized compiler typechecker against it on generated programs.
- If the language has a "verified" subset, prove the verifier sound via a proof assistant (Lean/Coq/F*): theorem `verified_accepts -> safe_execution`. Keep the trusted base small: the proof checker, parser of the proof format, SMT solver assumptions.
- Translation validation: before running generated IR/bytecode, run a **verifier** over it (types, stack/register balance, bounds of local slots, CFG well-formedness). The verifier itself is covered by property/mutation tests; its acceptance of unsafe IR is a P0 bug with a regression test.
- The optimizer is allowed to miscompile only if the post-optimizer verifier and differential tests catch it; every optimization pass must be covered by an equivalence corpus (`tests/golden/opt/`).

## 5. Performance gate

Runtime parity with C/Rust and compile time parity with C/Go are verified, not aspirational:

- **Runtime benchmarks** (`benchmarks/`, with checked-in C and Rust baselines): arithmetic loops, struct/array access, bounds-check elision in hot loops, string processing, generics/dispatch overhead, allocation and RC, channel/thread throughput. `lang bench --check` runs the release binary, compares to baseline (ratio within tolerance, e.g. 1.10x, and absolute floors), and exits nonzero on regression. Results are stored per release under `benchmarks/results/` (summary tracked).
- **Compile-time benchmarks**: cold stdlib build, one-file incremental rebuild, and a generic-heavy package, measured versus C/Go-scale budgets (seconds cold, sub-second incremental) and tracked over time. A feature that breaks the budget fails CI unless the budget is deliberately updated in the same change with justification.
- **Zero-cost checks**: disassembly/size checks or benchmark micro-tests prove that borrowed values add no RC traffic, `Option[T]` for non-recursive T is a tagged value, `for i in 0..len(a)` has no bounds checks, and `unchecked`/`@inline` remove expected overhead. A safety check that cannot be elided when provably safe is a bug in the optimizer, not an accepted cost.
- **Startup and footprint**: release binary startup and memory use measured against the C baseline for hello-world and the JSON-like parser benchmark; no VM/interpreter initialization on the release path.

## 6. Agent "definition of done" command

```sh
lang verify && lang test && lang bench --check && lang fmt --check && lang spec-check
```

Must exit 0 on the final tree before an agent reports completion:

| Step | Fails when |
|---|---|
| `lang verify` | any obligation `failed`/`unknown` in verified modules, or runtime-only when static was promised; debug and release verify results must match |
| `lang test` | conformance, differential (ref interpreter vs dev VM vs release backend), property, or unit tests fail; contract checks trip |
| `lang bench --check` | a runtime benchmark exceeds its tolerance against the C/Rust baseline, or a compile-time budget is exceeded |
| `lang fmt --check` | any source/test file is unformatted |
| `lang spec-check` | a spec section lacks a grammar rule/tests, a diagnostic code is unregistered, oracle and compiler disagree, or a feature-matrix row is incomplete |

Rules:
- No `|| true`, no `--no-verify`, no baseline-suppression file without an explicit user-approved entry and a linked issue. A skipped obligation is reported in the final message as skipped, never as passed.
- Every fixed bug adds a conformance or property test that fails before the fix and passes after.
- Every grammar/diagnostic/contract change updates the feature matrix in the same commit.
- CI runs the gate in `debug` and `asan` configurations on every push, plus a short fuzz run; a scheduled job runs the full property/fuzz/mutation suite.
- On failure, follow the `learn-from-mistakes` skill: fix, verify, record the lesson in `lessons.md`.

## How to introduce this incrementally

1. Reference interpreter + conformance runner + `lang test` first.
2. Differential mode (reference interpreter vs dev VM vs release backend) once a second backend or compiled path exists; add `lang bench` baselines as soon as release codegen works.
3. Runtime contracts, then `lang verify` with SMT on a small decidable subset (linear arithmetic, booleans, equality, option/sum exhaustiveness).
4. Property/fuzz gates; then the verifier-of-generated-IR; then type-system soundness proofs in a proof assistant for the core rules.
5. `lang spec-check` once the feature matrix exists (it can start as a script over `spec/` and `tests/conformance/` before `lang` has the subcommand).
6. Wire `lang bench --check` (runtime vs C/Rust baselines and compile-time budgets) into CI as soon as `lang build --release` emits native code.
