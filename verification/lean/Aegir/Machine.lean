/-
Aegir Verified Core — abstract target-machine model and verified lowering.

`MInstr` is the proof-facing target ISA for the verified expression subset.
It is deliberately tiny: a stack machine with checked integer operations,
boolean tests, and checked/unchecked array reads. A lowering certificate is
valid only when `compile` returns `some code`; `compile_sound` proves that the
executed machine code has exactly the IR semantics, including traps.
-/
import Aegir.IR

namespace Aegir

/-- Values living on the abstract target-machine stack. -/
inductive Val where
  | i (v : I64)
  | b (b : Bool)

/-- Abstract machine instructions used by the verified lowering proof. -/
inductive MInstr where
  | pushI (v : I64)
  | pushB (b : Bool)
  | add
  | sub
  | mul
  | div
  | mod
  | neg
  | eq
  | lt
  | arrGet (arr : Array I64) (checked : Bool)

/-- Embed a typed IR value into an untyped machine stack value. -/
def embed : {τ : Ty} → ValOf τ → Val
  | .i64, x => .i x
  | .bool, b => .b b

/-- Single-step target-machine semantics. All operations are checked; ill-typed
stack shapes produce the explicit `typeMismatch` trap (unreachable for the
verified lowering). -/
def execInstr : MInstr → List Val → Except Trap (List Val)
  | .pushI v, st => .ok (.i v :: st)
  | .pushB b, st => .ok (.b b :: st)
  | .add, .i y :: .i x :: st =>
      match i64Add x y with
      | .ok r => .ok (.i r :: st)
      | .error t => .error t
  | .sub, .i y :: .i x :: st =>
      match i64Sub x y with
      | .ok r => .ok (.i r :: st)
      | .error t => .error t
  | .mul, .i y :: .i x :: st =>
      match i64Mul x y with
      | .ok r => .ok (.i r :: st)
      | .error t => .error t
  | .div, .i y :: .i x :: st =>
      match i64Div x y with
      | .ok r => .ok (.i r :: st)
      | .error t => .error t
  | .mod, .i y :: .i x :: st =>
      match i64Mod x y with
      | .ok r => .ok (.i r :: st)
      | .error t => .error t
  | .neg, .i x :: st =>
      match i64Neg x with
      | .ok r => .ok (.i r :: st)
      | .error t => .error t
  | .eq, .i y :: .i x :: st => .ok (.b (x.val == y.val) :: st)
  | .lt, .i y :: .i x :: st => .ok (.b (x.val < y.val) :: st)
  | .arrGet arr true, .i i :: st =>
      if 0 ≤ i.val ∧ i.val < (arr.size : Int) then
        .ok (.i (arrayRead arr i) :: st)
      else
        .error .bounds
  | .arrGet arr false, .i i :: st =>
      .ok (.i (arrayRead arr i) :: st)
  | _, _ => .error .typeMismatch

/-- Straight-line target-machine execution. -/
def exec : List MInstr → List Val → Except Trap (List Val)
  | [], st => .ok st
  | i :: rest, st =>
      match execInstr i st with
      | .ok st' => exec rest st'
      | .error t => .error t

theorem exec_append (c1 c2 : List MInstr) (st : List Val) :
    exec (c1 ++ c2) st =
      match exec c1 st with
      | .ok st' => exec c2 st'
      | .error t => .error t := by
  induction c1 generalizing st with
  | nil => rfl
  | cons i rest ih =>
      simp only [List.cons_append, exec]
      cases h : execInstr i st with
      | ok st' => simp [h, ih]
      | error t => simp [h]

/-- Partial verified lowering from core expressions to machine code.
Unsupported constructs (currently branches/`ite`) return `none` rather than
producing an unverified translation. -/
def compile : {τ : Ty} → Expr τ → Option (List MInstr)
  | _, .litI n h => some [.pushI ⟨n, h⟩]
  | _, .litB b => some [.pushB b]
  | _, .add a b =>
      match compile a, compile b with
      | some ca, some cb => some (ca ++ cb ++ [.add])
      | _, _ => none
  | _, .sub a b =>
      match compile a, compile b with
      | some ca, some cb => some (ca ++ cb ++ [.sub])
      | _, _ => none
  | _, .mul a b =>
      match compile a, compile b with
      | some ca, some cb => some (ca ++ cb ++ [.mul])
      | _, _ => none
  | _, .div a b =>
      match compile a, compile b with
      | some ca, some cb => some (ca ++ cb ++ [.div])
      | _, _ => none
  | _, .mod a b =>
      match compile a, compile b with
      | some ca, some cb => some (ca ++ cb ++ [.mod])
      | _, _ => none
  | _, .neg a =>
      match compile a with
      | some ca => some (ca ++ [.neg])
      | none => none
  | _, .eq a b =>
      match compile a, compile b with
      | some ca, some cb => some (ca ++ cb ++ [.eq])
      | _, _ => none
  | _, .lt a b =>
      match compile a, compile b with
      | some ca, some cb => some (ca ++ cb ++ [.lt])
      | _, _ => none
  | _, .ite .. => none
  | _, .arrGet arr idx =>
      match compile idx with
      | some ci => some (ci ++ [.arrGet arr true])
      | none => none
  | _, .arrGetUnchecked arr idx =>
      match compile idx with
      | some ci => some (ci ++ [.arrGet arr false])
      | none => none

/-- Lowering soundness: every successful compilation produces machine code
whose execution matches core evaluation exactly on every input stack, including
trap codes. -/
theorem compile_sound : {τ : Ty} → (e : Expr τ) → (code : List MInstr) →
    compile e = some code → ∀ st : List Val,
      exec code st =
        match eval e with
        | .ok v => .ok (embed (τ := τ) v :: st)
        | .error t => .error t := by
  intro τ e
  induction e with
  | litI n h =>
      intro code hc st
      simp [compile] at hc
      subst hc
      simp [exec, execInstr, eval, embed]
  | litB b =>
      intro code hc st
      simp [compile] at hc
      subst hc
      simp [exec, execInstr, eval, embed]
  | add a b iha ihb =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          cases hbc : compile b with
          | none => simp [hac, hbc] at hc
          | some cb =>
              simp [hac, hbc] at hc
              subst hc
              rw [exec_append, iha ca hac st]
              cases ha : eval a with
              | error t => simp [eval, ha]
              | ok x =>
                  simp
                  rw [exec_append, ihb cb hbc (embed x :: st)]
                  cases hb : eval b with
                  | error t => simp [eval, ha, hb]
                  | ok y =>
                      simp [eval, ha, hb, exec, execInstr, embed, i64Add]
                      cases _h : mkI64 (x.val + y.val) <;> simp_all
  | sub a b iha ihb =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          cases hbc : compile b with
          | none => simp [hac, hbc] at hc
          | some cb =>
              simp [hac, hbc] at hc
              subst hc
              rw [exec_append, iha ca hac st]
              cases ha : eval a with
              | error t => simp [eval, ha]
              | ok x =>
                  simp
                  rw [exec_append, ihb cb hbc (embed x :: st)]
                  cases hb : eval b with
                  | error t => simp [eval, ha, hb]
                  | ok y =>
                      simp [eval, ha, hb, exec, execInstr, embed, i64Sub]
                      cases _h : mkI64 (x.val - y.val) <;> simp_all
  | mul a b iha ihb =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          cases hbc : compile b with
          | none => simp [hac, hbc] at hc
          | some cb =>
              simp [hac, hbc] at hc
              subst hc
              rw [exec_append, iha ca hac st]
              cases ha : eval a with
              | error t => simp [eval, ha]
              | ok x =>
                  simp
                  rw [exec_append, ihb cb hbc (embed x :: st)]
                  cases hb : eval b with
                  | error t => simp [eval, ha, hb]
                  | ok y =>
                      simp [eval, ha, hb, exec, execInstr, embed, i64Mul]
                      cases _h : mkI64 (x.val * y.val) <;> simp_all
  | div a b iha ihb =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          cases hbc : compile b with
          | none => simp [hac, hbc] at hc
          | some cb =>
              simp [hac, hbc] at hc
              subst hc
              rw [exec_append, iha ca hac st]
              cases ha : eval a with
              | error t => simp [eval, ha]
              | ok x =>
                  simp
                  rw [exec_append, ihb cb hbc (embed x :: st)]
                  cases hb : eval b with
                  | error t => simp [eval, ha, hb]
                  | ok y =>
                      simp [eval, ha, hb, exec, execInstr, embed, i64Div]
                      by_cases hz : y.val = 0
                      · simp [hz]
                      · simp [hz]
                        cases _h : mkI64 (truncDiv x.val y.val) <;> simp_all
  | mod a b iha ihb =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          cases hbc : compile b with
          | none => simp [hac, hbc] at hc
          | some cb =>
              simp [hac, hbc] at hc
              subst hc
              rw [exec_append, iha ca hac st]
              cases ha : eval a with
              | error t => simp [eval, ha]
              | ok x =>
                  simp
                  rw [exec_append, ihb cb hbc (embed x :: st)]
                  cases hb : eval b with
                  | error t => simp [eval, ha, hb]
                  | ok y =>
                      simp [eval, ha, hb, exec, execInstr, embed, i64Mod]
                      by_cases hz : y.val = 0
                      · simp [hz]
                      · simp [hz]
                        cases _h : mkI64 (truncMod x.val y.val) <;> simp_all
  | neg a iha =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          simp [hac] at hc
          subst hc
          rw [exec_append, iha ca hac st]
          cases ha : eval a with
          | error t => simp [eval, ha]
          | ok x =>
              simp [eval, ha, exec, execInstr, embed, i64Neg]
              cases _h : mkI64 (-x.val) <;> simp_all
  | eq a b iha ihb =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          cases hbc : compile b with
          | none => simp [hac, hbc] at hc
          | some cb =>
              simp [hac, hbc] at hc
              subst hc
              rw [exec_append, iha ca hac st]
              cases ha : eval a with
              | error t => simp [eval, ha]
              | ok x =>
                  simp
                  rw [exec_append, ihb cb hbc (embed x :: st)]
                  cases hb : eval b with
                  | error t => simp [eval, ha, hb]
                  | ok y =>
                      simp [eval, ha, hb, exec, execInstr, embed]
  | lt a b iha ihb =>
      intro code hc st
      simp only [compile] at hc
      cases hac : compile a with
      | none => simp [hac] at hc
      | some ca =>
          cases hbc : compile b with
          | none => simp [hac, hbc] at hc
          | some cb =>
              simp [hac, hbc] at hc
              subst hc
              rw [exec_append, iha ca hac st]
              cases ha : eval a with
              | error t => simp [eval, ha]
              | ok x =>
                  simp
                  rw [exec_append, ihb cb hbc (embed x :: st)]
                  cases hb : eval b with
                  | error t => simp [eval, ha, hb]
                  | ok y =>
                      simp [eval, ha, hb, exec, execInstr, embed]
  | ite c t e _ _ _ =>
      intro code hc st
      simp [compile] at hc
  | arrGet arr idx ihi =>
      intro code hc st
      simp only [compile] at hc
      cases hic : compile idx with
      | none => simp [hic] at hc
      | some ci =>
          simp [hic] at hc
          subst hc
          rw [exec_append, ihi ci hic st]
          cases hi : eval idx with
          | error t => simp [eval, hi]
          | ok i =>
              by_cases hbounds : 0 ≤ i.val ∧ i.val < arr.size
              · simp [eval, hi, hbounds, exec, execInstr, embed]
              · simp [eval, hi, hbounds, exec, execInstr, embed]
  | arrGetUnchecked arr idx ihi =>
      intro code hc st
      simp only [compile] at hc
      cases hic : compile idx with
      | none => simp [hic] at hc
      | some ci =>
          simp [hic] at hc
          subst hc
          rw [exec_append, ihi ci hic st]
          cases hi : eval idx with
          | error t => simp [eval, hi]
          | ok i => simp [eval, hi, exec, execInstr, embed]

end Aegir