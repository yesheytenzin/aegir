/-
Aegir Verified Core — proof-carrying module pipeline.

A production compiler produces an untrusted optimized IR and machine code plus
a small certificate (accepted-interval booleans and a compile result). The
theorems below show that accepting the certificate guarantees:

* the optimized expression has the same checked semantics as the source
  expression (`compile_fold_sound`);
* the emitted target machine code refines the optimized expression semantics
  on every input stack, preserving trap codes (`compile_sound`); and
* an accepted range certificate justifies eliding the array bounds check
  (`arrGet_elide_sound`).

These are proof-carrying translation-validation statements: proof search stays
in the untrusted compiler, while the Lean kernel (or an extracted checker)
checks the proof/certificate in near-linear time.
-/
import Aegir.Machine
import Aegir.Optimize

namespace Aegir

/-- End-to-end soundness of constant folding plus verified machine lowering. -/
theorem compile_fold_sound {τ : Ty} (e : Expr τ) (code : List MInstr)
    (hcompile : compile (fold e) = some code) (st : List Val) :
    exec code st =
      match eval e with
      | .ok v => .ok (embed (τ := τ) v :: st)
      | .error t => .error t := by
  rw [compile_sound (τ := τ) (fold e) code hcompile st, fold_sound (τ := τ) e]
  rfl

end Aegir
