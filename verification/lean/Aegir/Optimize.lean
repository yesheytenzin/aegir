/-
Aegir Verified Core — certified optimization and check elision.
-/
import Aegir.IR

namespace Aegir

/-- Parse a core `i64` expression that is already a literal. -/
def asLitI : Expr .i64 → Option I64
  | .litI n h => some ⟨n, h⟩
  | _ => none

theorem eval_asLitI {e : Expr .i64} {v : I64} (h : asLitI e = some v) :
    eval e = .ok v := by
  cases e <;> simp [asLitI] at h
  case litI n hlit =>
    cases h
    rfl

/-- Certified constant folding. Constant arithmetic is folded only when the
result remains inside `i64`; otherwise the original trapping expression is
kept. -/
def fold : {τ : Ty} → Expr τ → Expr τ
  | _, .litI n h => .litI n h
  | _, .litB b => .litB b
  | _, .add a b =>
      match asLitI (fold a), asLitI (fold b) with
      | some x, some y =>
          match mkI64 (x.val + y.val) with
          | some v => .litI v.val v.bounded
          | none => .add (fold a) (fold b)
      | _, _ => .add (fold a) (fold b)
  | _, .sub a b =>
      match asLitI (fold a), asLitI (fold b) with
      | some x, some y =>
          match mkI64 (x.val - y.val) with
          | some v => .litI v.val v.bounded
          | none => .sub (fold a) (fold b)
      | _, _ => .sub (fold a) (fold b)
  | _, .mul a b =>
      match asLitI (fold a), asLitI (fold b) with
      | some x, some y =>
          match mkI64 (x.val * y.val) with
          | some v => .litI v.val v.bounded
          | none => .mul (fold a) (fold b)
      | _, _ => .mul (fold a) (fold b)
  | _, .neg a =>
      match asLitI (fold a) with
      | some x =>
          match mkI64 (-x.val) with
          | some v => .litI v.val v.bounded
          | none => .neg (fold a)
      | none => .neg (fold a)
  | _, .div a b => .div (fold a) (fold b)
  | _, .mod a b => .mod (fold a) (fold b)
  | _, .eq a b => .eq (fold a) (fold b)
  | _, .lt a b => .lt (fold a) (fold b)
  | _, .ite c t e => .ite (fold c) (fold t) (fold e)
  | _, .arrGet arr idx => .arrGet arr (fold idx)
  | _, .arrGetUnchecked arr idx => .arrGetUnchecked arr (fold idx)

theorem fold_sound : {τ : Ty} → (e : Expr τ) → eval (fold e) = eval e := by
  intro τ e
  induction e with
  | litI n h => simp [fold]
  | litB b => simp [fold]
  | add a b iha ihb =>
      simp only [fold]
      cases hfa : asLitI (fold a) with
      | none => simp [eval, iha, ihb, hfa]
      | some x =>
          cases hfb : asLitI (fold b) with
          | none => simp [eval, iha, ihb, hfa, hfb]
          | some y =>
              have ha : eval a = .ok x := by
                rw [← iha]
                exact eval_asLitI hfa
              have hb : eval b = .ok y := by
                rw [← ihb]
                exact eval_asLitI hfb
              cases hm : mkI64 (x.val + y.val) with
              | none => simp [eval, iha, ihb, hfa, hfb, ha, hb, i64Add, hm]
              | some v => simp [eval, iha, ihb, hfa, hfb, ha, hb, i64Add, hm]
  | sub a b iha ihb =>
      simp only [fold]
      cases hfa : asLitI (fold a) with
      | none => simp [eval, iha, ihb, hfa]
      | some x =>
          cases hfb : asLitI (fold b) with
          | none => simp [eval, iha, ihb, hfa, hfb]
          | some y =>
              have ha : eval a = .ok x := by
                rw [← iha]
                exact eval_asLitI hfa
              have hb : eval b = .ok y := by
                rw [← ihb]
                exact eval_asLitI hfb
              cases hm : mkI64 (x.val - y.val) with
              | none => simp [eval, iha, ihb, hfa, hfb, ha, hb, i64Sub, hm]
              | some v => simp [eval, iha, ihb, hfa, hfb, ha, hb, i64Sub, hm]
  | mul a b iha ihb =>
      simp only [fold]
      cases hfa : asLitI (fold a) with
      | none => simp [eval, iha, ihb, hfa]
      | some x =>
          cases hfb : asLitI (fold b) with
          | none => simp [eval, iha, ihb, hfa, hfb]
          | some y =>
              have ha : eval a = .ok x := by
                rw [← iha]
                exact eval_asLitI hfa
              have hb : eval b = .ok y := by
                rw [← ihb]
                exact eval_asLitI hfb
              cases hm : mkI64 (x.val * y.val) with
              | none => simp [eval, iha, ihb, hfa, hfb, ha, hb, i64Mul, hm]
              | some v => simp [eval, iha, ihb, hfa, hfb, ha, hb, i64Mul, hm]
  | neg a iha =>
      simp only [fold]
      cases hfa : asLitI (fold a) with
      | none => simp [eval, iha, hfa]
      | some x =>
          have ha : eval a = .ok x := by
            rw [← iha]
            exact eval_asLitI hfa
          cases hm : mkI64 (-x.val) with
          | none => simp [eval, iha, hfa, ha, i64Neg, hm]
          | some v => simp [eval, iha, hfa, ha, i64Neg, hm]
  | div a b iha ihb =>
      simp only [fold, eval]
      rw [iha, ihb]
  | mod a b iha ihb =>
      simp only [fold, eval]
      rw [iha, ihb]
  | eq a b iha ihb =>
      simp only [fold, eval]
      rw [iha, ihb]
  | lt a b iha ihb =>
      simp only [fold, eval]
      rw [iha, ihb]
  | ite c t e ihc iht ihe =>
      simp only [fold, eval]
      rw [ihc]
      simp [iht, ihe]
  | arrGet arr idx ihi =>
      simp only [fold, eval]
      rw [ihi]
  | arrGetUnchecked arr idx ihi =>
      simp only [fold, eval]
      rw [ihi]

/-- Inclusive closed interval over `Int`. -/
structure Interval where
  lo : Int
  hi : Int

/-- The whole `i64` range. -/
def Interval.top : Interval := ⟨i64Min, i64Max⟩

/-- Sound interval analysis for `i64` expressions. Arithmetic bounds are
computed in mathematical `Int`; when no precise rule exists the analyzer
returns `top`. -/
def rangeI : Expr .i64 → Interval
  | .litI n _ => ⟨n, n⟩
  | .add a b =>
      let ra := rangeI a
      let rb := rangeI b
      ⟨ra.lo + rb.lo, ra.hi + rb.hi⟩
  | .sub a b =>
      let ra := rangeI a
      let rb := rangeI b
      ⟨ra.lo - rb.hi, ra.hi - rb.lo⟩
  | .neg a =>
      let ra := rangeI a
      ⟨-ra.hi, -ra.lo⟩
  | .ite _ t e =>
      let rt := rangeI t
      let re := rangeI e
      ⟨min rt.lo re.lo, max rt.hi re.hi⟩
  | _ => Interval.top

theorem i64Add_val {a b r : I64} (h : i64Add a b = .ok r) :
    r.val = a.val + b.val := by
  unfold i64Add at h
  cases hm : mkI64 (a.val + b.val) with
  | none => simp [hm] at h
  | some v =>
      simp [hm] at h
      cases h
      unfold mkI64 at hm
      split at hm
      · rename_i hc
        simp at hm
        cases hm
        rfl
      · simp at hm

theorem i64Sub_val {a b r : I64} (h : i64Sub a b = .ok r) :
    r.val = a.val - b.val := by
  unfold i64Sub at h
  cases hm : mkI64 (a.val - b.val) with
  | none => simp [hm] at h
  | some v =>
      simp [hm] at h
      cases h
      unfold mkI64 at hm
      split at hm
      · rename_i hc
        simp at hm
        cases hm
        rfl
      · simp at hm

theorem i64Neg_val {a r : I64} (h : i64Neg a = .ok r) :
    r.val = -a.val := by
  unfold i64Neg at h
  cases hm : mkI64 (-a.val) with
  | none => simp [hm] at h
  | some v =>
      simp [hm] at h
      cases h
      unfold mkI64 at hm
      split at hm
      · rename_i hc
        simp at hm
        cases hm
        rfl
      · simp at hm

theorem rangeI_sound : (e : Expr .i64) → ∀ {v : I64}, eval e = .ok v →
    (rangeI e).lo ≤ v.val ∧ v.val ≤ (rangeI e).hi
  | .litI n h, v, he => by
      simp [eval] at he
      subst he
      simp [rangeI, InI64]
  | .add a b, v, he => by
      simp [eval] at he
      cases ha : eval a with
      | error t => simp [ha] at he
      | ok x =>
          cases hb : eval b with
          | error t => simp [ha, hb] at he
          | ok y =>
              simp [ha, hb] at he
              have hv : v.val = x.val + y.val := i64Add_val he
              have hxa := rangeI_sound a (v := x) ha
              have hyb := rangeI_sound b (v := y) hb
              simp [rangeI]
              omega
  | .sub a b, v, he => by
      simp [eval] at he
      cases ha : eval a with
      | error t => simp [ha] at he
      | ok x =>
          cases hb : eval b with
          | error t => simp [ha, hb] at he
          | ok y =>
              simp [ha, hb] at he
              have hv : v.val = x.val - y.val := i64Sub_val he
              have hxa := rangeI_sound a (v := x) ha
              have hyb := rangeI_sound b (v := y) hb
              simp [rangeI]
              omega
  | .neg a, v, he => by
      simp [eval] at he
      cases ha : eval a with
      | error t => simp [ha] at he
      | ok x =>
          simp [ha] at he
          have hv : v.val = -x.val := i64Neg_val he
          have hxa := rangeI_sound a (v := x) ha
          simp [rangeI]
          omega
  | .mul a b, v, _he => by
      simp [rangeI]
      exact ⟨v.bounded.1, v.bounded.2⟩
  | .div a b, v, _he => by
      simp [rangeI]
      exact ⟨v.bounded.1, v.bounded.2⟩
  | .mod a b, v, _he => by
      simp [rangeI]
      exact ⟨v.bounded.1, v.bounded.2⟩
  | .ite c t e, v, he => by
      simp [eval] at he
      cases hc : eval c with
      | error t => simp [hc] at he
      | ok b =>
          simp [hc] at he
          cases b
          · have h := rangeI_sound e (v := v) he
            simp [rangeI]
            constructor <;> omega
          · have h := rangeI_sound t (v := v) he
            simp [rangeI]
            constructor <;> omega
  | .arrGet arr idx, v, _he => by
      simp [rangeI]
      exact ⟨v.bounded.1, v.bounded.2⟩
  | .arrGetUnchecked arr idx, v, _he => by
      simp [rangeI]
      exact ⟨v.bounded.1, v.bounded.2⟩

/-- Certificate checker for a closed interval that must lie inside a fixed
array of `size` elements. -/
def checkBounds (lo hi : Int) (size : Nat) : Bool :=
  decide (0 ≤ lo ∧ hi < (size : Int))

theorem checkBounds_sound {lo hi : Int} {size : Nat}
    (h : checkBounds lo hi size = true) :
    0 ≤ lo ∧ hi < (size : Int) := by
  simp [checkBounds] at h
  exact h

/-- Package an interval check with the range soundness theorem. -/
theorem range_cert_sound {e : Expr .i64} {v : I64}
    (he : eval e = .ok v)
    (hc : checkBounds (rangeI e).lo (rangeI e).hi size = true) :
    0 ≤ v.val ∧ v.val < (size : Int) := by
  have hr := rangeI_sound e (v := v) he
  have hb := checkBounds_sound hc
  omega

/-- Proof-carrying bounds check elimination: when the checker accepts the
range certificate for `idx`, the unchecked array read has exactly the same
semantics as the checked read on every successful evaluation. -/
theorem arrGet_elide_sound (arr : Array I64) (idx : Expr .i64)
    (hc : checkBounds (rangeI idx).lo (rangeI idx).hi arr.size = true) :
    eval (.arrGet arr idx) = eval (.arrGetUnchecked arr idx) := by
  unfold eval
  cases hi : eval idx with
  | error t => rfl
  | ok i =>
      have hb := range_cert_sound hi hc
      simp [hi, hb]

/-- A complete proof-carrying optimized program: folding plus bounds
certificate acceptance is recorded explicitly. -/
structure CertifiedExpr where
  expr : Expr .i64
  folded : Bool
  boundsOk : Bool

def verifyCertified (c : CertifiedExpr) (size : Nat) : Bool :=
  checkBounds (rangeI c.expr).lo (rangeI c.expr).hi size

end Aegir
