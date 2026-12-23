# Aegir Verified Core (`verification/lean`)

This directory contains the first machine-checked Lean 4 kernel for
proof-carrying Aegir compilation. It is a **verified core** prototype: a small
typed IR, its checked semantics, a certified optimizer, a proof-carrying bounds
certificate, and a verified lowering to an abstract target machine. It does not
yet model all of Aegir, the C emitter, or hardware machine code.

## Build and audit

Requirements: Lean 4 toolchain matching `lean-toolchain`
(`leanprover/lean4:v4.10.0`) and `lake` on `PATH` (for example via
[elan](https://github.com/leanprover/elan)).

```sh
# from the repository root
make lean-check
# or directly:
cd verification/lean && lake build
```

`make lean-check` (via `scripts/lean-check.sh`) performs three checks:

1. Rejects proof escapes (`sorry`, `admit`, custom `axiom`) in Lean sources.
2. Builds the full Lean library.
3. Runs the axiom audit (`Aegir/Audit.lean`) and verifies that every audited
   theorem depends only on Lean's standard axioms (`propext`, `Quot.sound`,
   `Classical.choice`) and that `sorryAx` is absent.

## Modules and proved properties

| Module | Contents | Key theorem |
|---|---|---|
| `Aegir/Basic.lean` | Checked `i64`, booleans, traps, checked arithmetic | `i64*` helpers |
| `Aegir/IR.lean` | Typed core expressions, checked evaluation | `eval`, `eval_i64_bounded` |
| `Aegir/Machine.lean` | Abstract target stack machine and verified lowering | `compile_sound` |
| `Aegir/StackVerify.lean` | Stack bytecode verifier (typed stack/CFG/jumps) and execution model | `verify_sound`, `preservation`, `progress`, `verify_no_typeMismatch` |
| `Aegir/Ownership.lean` | Linear ownership, move/reinit/drop, lexical shared/mutable borrows | `check_sound`, `no_use_after_move`, `no_borrow_conflict`, `mut_borrow_unique`, `preservation` |
| `Aegir/Wave2Ownership.lean` | NLL borrow release (with pinned borrows), 16-field partial moves, field-level reinitialization | `check_sound`, `nll_release_preserves_wf`, `partial_move_no_use_after_move`, `partial_move_sibling_safe`, `field_reinit_restores_live`, `no_borrow_conflict` |
| `Aegir/Optimize.lean` | Constant folding, interval analysis, bounds certificate | `fold_sound`, `rangeI_sound`, `range_cert_sound`, `arrGet_elide_sound` |
| `Aegir/Wave2Optimize.lean` | Short-circuit `&&`/`||`/`!` range refinement, branch folding, uniform-phi constant prop, LICM, SROA, proof-certificate verifier | `refine_and_or_not_sound`, `and_false_unsound_counterexample`, `branch_fold_sound`, `phi_const_sound`, `licm_hoist_sound`, `sroa_sound`, `verify_cert_sound` |
| `Aegir/Certificate.lean` | End-to-end folding + lowering soundness | `compile_fold_sound` |
| `Aegir/Examples.lean` | Concrete lowering/certificate examples | compiled by `lake build` |
| `Aegir/Audit.lean` | `#print axioms` audit of all core theorems | checked by `lean-check.sh` |

The main results:

- **`compile_sound`**: if the verifier/lowering accepts an expression (`compile
  e = some code`), executing the emitted stack-machine code on any input stack
  produces exactly the IR evaluation result, including trap codes. Programs
  outside the verified subset (for example branches) are rejected with `none`.
- **`fold_sound` / `compile_fold_sound`**: constant folding preserves checked
  semantics, including overflow traps; compiling the folded expression is sound.
- **`rangeI_sound`**: the interval analysis over-approximates every successful
  `i64` result.
- **`checkBounds_sound` / `range_cert_sound`**: accepting the small boolean
  bounds certificate implies `0 ≤ index < arraySize`.
- **`arrGet_elide_sound`**: with an accepted bounds certificate, the checked
  array read and the unchecked read have identical semantics.
- **`StackVerify`**: the CFG/stack type verifier accepts only programs whose
  execution preserves the inferred stack typing, never produces `typeMismatch`
  or stack-underflow stuck states, and traps only with explicit arithmetic/
  bounds traps.
- **`Ownership`**: the executable ownership/borrow checker accepts only traces
  that never use moved bindings, never create conflicting active borrows, keep
  mutable borrows unique, and preserve the binding/borrow invariant at every
  step.
- The Aegir compiler now emits deterministic proof-carrying check-elision
  certificates with `aegir build --emit=proof` (schema documented in
  `spec/tooling.md` and `docs/internals/optimizer.md`).

## What this means for safety, speed, and compile checking

- **Safety:** the kernel proves properties over a mathematical semantics with
  explicit traps. It can state and mechanically check that every transformation
  preserves those semantics; it removes a class of "optimizer bug" trust from
  the compiler.
- **Performance:** proofs do not directly make generated code faster. Their
  value is enabling *proof-gated* optimizations: a check may be elided only when
  a machine-checked range/alias/ownership proof exists, while the runtime keeps
  all other checks. Performance still comes from the optimizer and backend.
- **Compile speed:** full proof search inside every production build would be
  slow. The scalable design is **proof-carrying compilation**: an untrusted fast
  compiler emits IR/machine code plus small certificates; a tiny verified
  checker validates certificates per changed function and caches results by
  content hash. Proof generation belongs in CI/development; checking stays fast
  and parallelizable.

See `docs/internals/lean-verification.md` for the full architecture, trusted
computing base, integration roadmap, and design assessment.
