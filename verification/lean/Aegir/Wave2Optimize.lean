/-
Aegir Verified Core — Wave 1 & Wave 2 optimizer and certificate soundness:
short-circuit `&&`/`||`/`!` asymmetric interval refinement, constant branch
folding, SSA uniform-phi constant propagation, pure LICM hoisting, SROA scalar
replacement of 2-field structs, and proof-certificate verification.
-/
import Aegir.Optimize

namespace Aegir
namespace Wave2Optimize

/-- Variable identifiers for path-sensitive interval refinement. -/
abbrev Var := Nat

/-- Concrete integer valuation environment. -/
abbrev Env := Var → Int

/-- Abstract interval environment. -/
abbrev IntervalEnv := Var → Interval

/-- `env` satisfies `ie` when every variable lies inside its abstract interval. -/
def EnvSat (env : Env) (ie : IntervalEnv) : Prop :=
  ∀ x, (ie x).lo ≤ env x ∧ env x ≤ (ie x).hi

/-- Lower-bound refinement `x ≥ c` on an interval environment. -/
def refineGe (ie : IntervalEnv) (x : Var) (c : Int) : IntervalEnv :=
  fun y => if y = x then ⟨max (ie y).lo c, (ie y).hi⟩ else ie y

/-- Upper-bound refinement `x < c` (i.e. `x ≤ c - 1`) on an interval environment. -/
def refineLt (ie : IntervalEnv) (x : Var) (c : Int) : IntervalEnv :=
  fun y => if y = x then ⟨(ie y).lo, min (ie y).hi (c - 1)⟩ else ie y

/-- Short-circuit boolean condition expressions over integer comparisons. -/
inductive Cond where
  | geConst (x : Var) (c : Int)
  | ltConst (x : Var) (c : Int)
  | and (a b : Cond)
  | or (a b : Cond)
  | not (a : Cond)
  deriving Repr

/-- Concrete evaluation of a short-circuit boolean condition. -/
def evalCond : Cond → Env → Bool
  | .geConst x c, env => decide (c ≤ env x)
  | .ltConst x c, env => decide (env x < c)
  | .and a b, env => evalCond a env && evalCond b env
  | .or a b, env => evalCond a env || evalCond b env
  | .not a, env => !(evalCond a env)

/-- Asymmetric interval refinement along a branch (`polarity = true` for the
true branch, `polarity = false` for the false branch). -/
def refineBranch (polarity : Bool) : Cond → IntervalEnv → IntervalEnv
  | .geConst x c, ie => if polarity then refineGe ie x c else refineLt ie x c
  | .ltConst x c, ie => if polarity then refineLt ie x c else refineGe ie x c
  | .and a b, ie =>
      if polarity then refineBranch true b (refineBranch true a ie) else ie
  | .or a b, ie =>
      if polarity then ie else refineBranch false b (refineBranch false a ie)
  | .not a, ie => refineBranch (!polarity) a ie

/-- Asymmetric interval refinement along the true branch. -/
def refineTrue (c : Cond) (ie : IntervalEnv) : IntervalEnv :=
  refineBranch true c ie

/-- Asymmetric interval refinement along the false branch. -/
def refineFalse (c : Cond) (ie : IntervalEnv) : IntervalEnv :=
  refineBranch false c ie

private theorem envSat_refineGe {env : Env} {ie : IntervalEnv} {x : Var} {c : Int}
    (hsat : EnvSat env ie) (hc : c ≤ env x) :
    EnvSat env (refineGe ie x c) := by
  intro y
  have hy := hsat y
  unfold refineGe
  split
  · rename_i heq
    subst heq
    dsimp only
    omega
  · exact hy

private theorem envSat_refineLt {env : Env} {ie : IntervalEnv} {x : Var} {c : Int}
    (hsat : EnvSat env ie) (hc : env x < c) :
    EnvSat env (refineLt ie x c) := by
  intro y
  have hy := hsat y
  unfold refineLt
  split
  · rename_i heq
    subst heq
    dsimp only
    omega
  · exact hy

private theorem refineBranch_sound (c : Cond) (env : Env) :
    ∀ ie : IntervalEnv, EnvSat env ie →
      ∀ p : Bool, evalCond c env = p → EnvSat env (refineBranch p c ie) := by
  induction c with
  | geConst x k =>
      intro ie hsat p hp
      cases p
      · have hk : env x < k := by
          simp only [evalCond, decide_eq_false_iff_not] at hp
          omega
        simpa [refineBranch] using envSat_refineLt hsat hk
      · have hk : k ≤ env x := by simpa [evalCond] using hp
        simpa [refineBranch] using envSat_refineGe hsat hk
  | ltConst x k =>
      intro ie hsat p hp
      cases p
      · have hk : k ≤ env x := by
          simp only [evalCond, decide_eq_false_iff_not] at hp
          omega
        simpa [refineBranch] using envSat_refineGe hsat hk
      · have hk : env x < k := by simpa [evalCond] using hp
        simpa [refineBranch] using envSat_refineLt hsat hk
  | and a b iha ihb =>
      intro ie hsat p hp
      cases p
      · simpa [refineBranch] using hsat
      · simp only [evalCond, Bool.and_eq_true] at hp
        have hsatA := iha ie hsat true hp.1
        simpa [refineBranch] using ihb (refineBranch true a ie) hsatA true hp.2
  | or a b iha ihb =>
      intro ie hsat p hp
      cases p
      · simp only [evalCond, Bool.or_eq_false_iff] at hp
        have hsatA := iha ie hsat false hp.1
        simpa [refineBranch] using ihb (refineBranch false a ie) hsatA false hp.2
      · simpa [refineBranch] using hsat
  | not a iha =>
      intro ie hsat p hp
      cases p
      · have ha : evalCond a env = true := by simpa [evalCond] using hp
        simpa [refineBranch] using iha ie hsat true ha
      · have ha : evalCond a env = false := by simpa [evalCond] using hp
        simpa [refineBranch] using iha ie hsat false ha

/-- Soundness of asymmetric short-circuit `&&` / `||` / `!` range refinement. -/
theorem refine_and_or_not_sound (c : Cond) (env : Env) :
    ∀ ie : IntervalEnv, EnvSat env ie →
      (evalCond c env = true → EnvSat env (refineTrue c ie)) ∧
      (evalCond c env = false → EnvSat env (refineFalse c ie)) := by
  intro ie hsat
  exact ⟨fun ht => refineBranch_sound c env ie hsat true ht,
    fun hf => refineBranch_sound c env ie hsat false hf⟩

/-- Separation counterexample: when `x >= 0 && x < 4` evaluates to `false`,
the second conjunct `x < 4` can still hold (e.g. at `x = -1`), so the false
branch of `&&` must not assume the negation of the second conjunct. -/
theorem and_false_unsound_counterexample :
    ∃ env : Env,
      evalCond (.and (.geConst 0 0) (.ltConst 0 4)) env = false ∧
      evalCond (.ltConst 0 4) env = true := by
  refine ⟨fun _ => -1, ?_, ?_⟩ <;> decide

/-- Constant conditional branch folding over core typed expressions. -/
def foldBranch : {τ : Ty} → Expr τ → Expr τ
  | _, .litI n h => .litI n h
  | _, .litB b => .litB b
  | _, .add a b => .add (foldBranch a) (foldBranch b)
  | _, .sub a b => .sub (foldBranch a) (foldBranch b)
  | _, .mul a b => .mul (foldBranch a) (foldBranch b)
  | _, .neg a => .neg (foldBranch a)
  | _, .div a b => .div (foldBranch a) (foldBranch b)
  | _, .mod a b => .mod (foldBranch a) (foldBranch b)
  | _, .eq a b => .eq (foldBranch a) (foldBranch b)
  | _, .lt a b => .lt (foldBranch a) (foldBranch b)
  | _, .ite c t e =>
      match foldBranch c with
      | .litB true => foldBranch t
      | .litB false => foldBranch e
      | c' => .ite c' (foldBranch t) (foldBranch e)
  | _, .arrGet arr idx => .arrGet arr (foldBranch idx)
  | _, .arrGetUnchecked arr idx => .arrGetUnchecked arr (foldBranch idx)

/-- Constant branch folding preserves checked semantics including traps. -/
theorem branch_fold_sound : {τ : Ty} → (e : Expr τ) → eval (foldBranch e) = eval e := by
  intro τ e
  induction e with
  | litI n h => rfl
  | litB b => rfl
  | add a b iha ihb => simp only [foldBranch, eval, iha, ihb]
  | sub a b iha ihb => simp only [foldBranch, eval, iha, ihb]
  | mul a b iha ihb => simp only [foldBranch, eval, iha, ihb]
  | neg a iha => simp only [foldBranch, eval, iha]
  | div a b iha ihb => simp only [foldBranch, eval, iha, ihb]
  | mod a b iha ihb => simp only [foldBranch, eval, iha, ihb]
  | eq a b iha ihb => simp only [foldBranch, eval, iha, ihb]
  | lt a b iha ihb => simp only [foldBranch, eval, iha, ihb]
  | ite c t e ihc iht ihe =>
      simp only [foldBranch]
      cases hfc : foldBranch c with
      | litB b =>
          have hc : eval c = .ok b := by
            rw [← ihc, hfc]
            rfl
          cases b <;> simp [eval, hc, iht, ihe]
      | eq a b =>
          have hc : eval (Expr.eq a b) = eval c := by rw [← hfc, ihc]
          rw [show eval (Expr.ite (Expr.eq a b) (foldBranch t) (foldBranch e)) =
                match eval (Expr.eq a b) with
                | .error tr => .error tr
                | .ok bv => if bv = true then eval (foldBranch t) else eval (foldBranch e)
              from rfl]
          rw [hc, iht, ihe]
          rfl
      | lt a b =>
          have hc : eval (Expr.lt a b) = eval c := by rw [← hfc, ihc]
          rw [show eval (Expr.ite (Expr.lt a b) (foldBranch t) (foldBranch e)) =
                match eval (Expr.lt a b) with
                | .error tr => .error tr
                | .ok bv => if bv = true then eval (foldBranch t) else eval (foldBranch e)
              from rfl]
          rw [hc, iht, ihe]
          rfl
      | ite c' t' e' =>
          have hc : eval (Expr.ite c' t' e') = eval c := by rw [← hfc, ihc]
          rw [show eval (Expr.ite (Expr.ite c' t' e') (foldBranch t) (foldBranch e)) =
                match eval (Expr.ite c' t' e') with
                | .error tr => .error tr
                | .ok bv => if bv = true then eval (foldBranch t) else eval (foldBranch e)
              from rfl]
          rw [hc, iht, ihe]
          rfl
  | arrGet arr idx ihi => simp only [foldBranch, eval, ihi]
  | arrGetUnchecked arr idx ihi => simp only [foldBranch, eval, ihi]

/-- Evaluate an SSA phi node selecting incoming predecessor edge `edge`. -/
def evalPhi (preds : List I64) (edge : Nat) : Option I64 :=
  preds.get? edge

/-- Check whether every incoming operand of an SSA phi node equals `c`. -/
def uniformPhiConst (preds : List I64) (c : I64) : Bool :=
  preds.all (fun v => decide (v.val = c.val))

private theorem i64_ext {a b : I64} (h : a.val = b.val) : a = b := by
  cases a
  cases b
  simp only at h
  subst h
  rfl

private theorem mem_of_get?_eq_some {α : Type} :
    ∀ (xs : List α) (n : Nat) (v : α), xs.get? n = some v → v ∈ xs
  | [], _, _, h => by simp [List.get?] at h
  | x :: _, 0, v, h => by
      simp [List.get?] at h
      subst h
      exact List.Mem.head _
  | _ :: xs, n + 1, v, h =>
      List.Mem.tail _ (mem_of_get?_eq_some xs n v (by simpa [List.get?] using h))

/-- Soundness of SSA uniform-phi constant propagation. -/
theorem phi_const_sound {preds : List I64} {c v : I64} {edge : Nat}
    (hunif : uniformPhiConst preds c = true)
    (heval : evalPhi preds edge = some v) :
    v = c := by
  have hmem : v ∈ preds := mem_of_get?_eq_some preds edge v heval
  have hv := List.all_eq_true.mp hunif v hmem
  exact i64_ext (of_decide_eq_true hv)

/-- Unhoisted counted loop recomputing pure invariant `inv x` each iteration. -/
def runLoop {α β γ : Type} (n : Nat) (inv : α → β) (stepBody : β → γ → γ)
    (x : α) (acc : γ) : γ :=
  match n with
  | 0 => acc
  | n + 1 => runLoop n inv stepBody x (stepBody (inv x) acc)

private def runLoopWith {β γ : Type} (n : Nat) (stepBody : β → γ → γ)
    (v : β) (acc : γ) : γ :=
  match n with
  | 0 => acc
  | n + 1 => runLoopWith n stepBody v (stepBody v acc)

/-- Hoisted counted loop computing `inv x` once before entering the loop. -/
def runLoopHoisted {α β γ : Type} (n : Nat) (inv : α → β) (stepBody : β → γ → γ)
    (x : α) (acc : γ) : γ :=
  let v := inv x
  runLoopWith n stepBody v acc

/-- Soundness of pure loop-invariant code motion (LICM). -/
theorem licm_hoist_sound {α β γ : Type} (n : Nat) (inv : α → β)
    (stepBody : β → γ → γ) (x : α) (acc : γ) :
    runLoopHoisted n inv stepBody x acc = runLoop n inv stepBody x acc := by
  unfold runLoopHoisted
  dsimp only
  induction n generalizing acc with
  | zero => rfl
  | succ _ ih => exact ih (stepBody (inv x) acc)

/-- Non-escaping 2-field aggregate used to model SROA. -/
structure Struct2 where
  f0 : I64
  f1 : I64
  deriving Repr

/-- Operations over a non-escaping 2-field struct. -/
inductive StructOp where
  | set0 (v : I64)
  | set1 (v : I64)
  | swap
  deriving Repr

/-- Execute operations directly on the aggregate. -/
def execStruct : List StructOp → Struct2 → Struct2
  | [], s => s
  | .set0 v :: rest, s => execStruct rest { s with f0 := v }
  | .set1 v :: rest, s => execStruct rest { s with f1 := v }
  | .swap :: rest, s => execStruct rest ⟨s.f1, s.f0⟩

/-- Execute the same operations after scalar replacement into two locals. -/
def execScalar : List StructOp → I64 × I64 → I64 × I64
  | [], p => p
  | .set0 v :: rest, p => execScalar rest (v, p.2)
  | .set1 v :: rest, p => execScalar rest (p.1, v)
  | .swap :: rest, p => execScalar rest (p.2, p.1)

/-- Abstraction map from a 2-field struct to its two scalarized components. -/
def toPair (s : Struct2) : I64 × I64 := (s.f0, s.f1)

/-- Soundness of scalar replacement of aggregates (SROA). -/
theorem sroa_sound (ops : List StructOp) (s : Struct2) :
    toPair (execStruct ops s) = execScalar ops (toPair s) := by
  induction ops generalizing s with
  | nil => rfl
  | cons op rest ih =>
      cases op with
      | set0 v => exact ih { s with f0 := v }
      | set1 v => exact ih { s with f1 := v }
      | swap => exact ih ⟨s.f1, s.f0⟩

/-- Check-elision proof certificates emitted by `--emit=proof` and checked by
`--check-proof`. -/
inductive Cert where
  | bounds (lo hi : Int) (size : Nat)
  | addNoOverflow (aLo aHi bLo bHi : Int)
  | subNoOverflow (aLo aHi bLo bHi : Int)
  | mulNoOverflow (aLo aHi bLo bHi : Int)
  | divSafe (aLo aHi bLo bHi : Int)
  deriving Repr

/-- Executable proof-certificate verifier. -/
def verifyCert : Cert → Bool
  | .bounds lo hi size => checkBounds lo hi size
  | .addNoOverflow aLo aHi bLo bHi =>
      inI64 (aLo + bLo) && inI64 (aHi + bHi)
  | .subNoOverflow aLo aHi bLo bHi =>
      inI64 (aLo - bHi) && inI64 (aHi - bLo)
  | .mulNoOverflow aLo aHi bLo bHi =>
      inI64 (aLo * bLo) && inI64 (aLo * bHi) &&
      inI64 (aHi * bLo) && inI64 (aHi * bHi)
  | .divSafe aLo _aHi bLo bHi =>
      decide ((0 < bLo ∨ bHi < 0) ∧ (i64Min < aLo ∨ bHi < -1 ∨ -1 < bLo))

/-- Semantic obligation established when a certificate is accepted. -/
def certHolds : Cert → Prop
  | .bounds lo hi size =>
      ∀ i : I64, lo ≤ i.val → i.val ≤ hi → 0 ≤ i.val ∧ i.val < (size : Int)
  | .addNoOverflow aLo aHi bLo bHi =>
      ∀ a b : I64, aLo ≤ a.val → a.val ≤ aHi → bLo ≤ b.val → b.val ≤ bHi →
        ∃ r : I64, i64Add a b = .ok r ∧ r.val = a.val + b.val
  | .subNoOverflow aLo aHi bLo bHi =>
      ∀ a b : I64, aLo ≤ a.val → a.val ≤ aHi → bLo ≤ b.val → b.val ≤ bHi →
        ∃ r : I64, i64Sub a b = .ok r ∧ r.val = a.val - b.val
  | .mulNoOverflow aLo aHi bLo bHi =>
      ∀ a b : I64, aLo ≤ a.val → a.val ≤ aHi → bLo ≤ b.val → b.val ≤ bHi →
        ∃ r : I64, i64Mul a b = .ok r ∧ r.val = a.val * b.val
  | .divSafe aLo aHi bLo bHi =>
      ∀ a b : I64, aLo ≤ a.val → a.val ≤ aHi → bLo ≤ b.val → b.val ≤ bHi →
        ∃ r : I64, i64Div a b = .ok r ∧ r.val = truncDiv a.val b.val

private theorem mul_in_corners {aLo aHi bLo bHi a b : Int}
    (haLo : aLo ≤ a) (haHi : a ≤ aHi) (hbLo : bLo ≤ b) (hbHi : b ≤ bHi) :
    (aLo * bLo ≤ a * b ∨ aLo * bHi ≤ a * b ∨ aHi * bLo ≤ a * b ∨ aHi * bHi ≤ a * b) ∧
    (a * b ≤ aLo * bLo ∨ a * b ≤ aLo * bHi ∨ a * b ≤ aHi * bLo ∨ a * b ≤ aHi * bHi) := by
  have step1 : (aLo * b ≤ a * b ∧ a * b ≤ aHi * b) ∨
               (aHi * b ≤ a * b ∧ a * b ≤ aLo * b) := by
    by_cases hb : 0 ≤ b
    · left
      exact ⟨Int.mul_le_mul_of_nonneg_right haLo hb,
        Int.mul_le_mul_of_nonneg_right haHi hb⟩
    · right
      have hbn : b ≤ 0 := by omega
      exact ⟨Int.mul_le_mul_of_nonpos_right haHi hbn,
        Int.mul_le_mul_of_nonpos_right haLo hbn⟩
  have boundX (x : Int) :
      (x * bLo ≤ x * b ∨ x * bHi ≤ x * b) ∧
      (x * b ≤ x * bLo ∨ x * b ≤ x * bHi) := by
    by_cases hx : 0 ≤ x
    · exact ⟨Or.inl (Int.mul_le_mul_of_nonneg_left hbLo hx),
        Or.inr (Int.mul_le_mul_of_nonneg_left hbHi hx)⟩
    · have hxn : x ≤ 0 := by omega
      exact ⟨Or.inr (Int.mul_le_mul_of_nonpos_left hxn hbHi),
        Or.inl (Int.mul_le_mul_of_nonpos_left hxn hbLo)⟩
  have hlo := boundX aLo
  have hhi := boundX aHi
  rcases step1 with ⟨h1, h2⟩ | ⟨h1, h2⟩
  · constructor
    · rcases hlo.1 with hl | hl
      · exact Or.inl (Int.le_trans hl h1)
      · exact Or.inr (Or.inl (Int.le_trans hl h1))
    · rcases hhi.2 with hh | hh
      · exact Or.inr (Or.inr (Or.inl (Int.le_trans h2 hh)))
      · exact Or.inr (Or.inr (Or.inr (Int.le_trans h2 hh)))
  · constructor
    · rcases hhi.1 with hh | hh
      · exact Or.inr (Or.inr (Or.inl (Int.le_trans hh h1)))
      · exact Or.inr (Or.inr (Or.inr (Int.le_trans hh h1)))
    · rcases hlo.2 with hl | hl
      · exact Or.inl (Int.le_trans h2 hl)
      · exact Or.inr (Or.inl (Int.le_trans h2 hl))

private theorem absInt_nonneg (a : Int) : 0 ≤ absInt a := by
  unfold absInt
  split <;> omega

private theorem ediv_le_self_of_pos : ∀ {a b : Int}, 0 ≤ a → 0 < b →
    Int.ediv a b ≤ a
  | .ofNat m, .ofNat n, _, _ => by
      have : Int.ediv (Int.ofNat m) (Int.ofNat n) = Int.ofNat (m / n) := rfl
      rw [this]
      exact Int.ofNat_le.mpr (Nat.div_le_self m n)
  | .negSucc _, _, ha, _ => by cases ha
  | _, .negSucc _, _, hb => by cases hb

private theorem ediv_le_half_of_ge_two : ∀ {a b : Int}, 0 ≤ a → 2 ≤ b →
    Int.ediv a b * 2 ≤ a
  | .ofNat m, .ofNat n, _, hb => by
      have hn : 2 ≤ n := Int.ofNat_le.mp hb
      have h1 : m / n * 2 ≤ m / n * n := Nat.mul_le_mul_left (m / n) hn
      have h2 : m / n * n ≤ m := Nat.div_mul_le_self m n
      have : Int.ediv (Int.ofNat m) (Int.ofNat n) * 2 = Int.ofNat (m / n * 2) := rfl
      rw [this]
      exact Int.ofNat_le.mpr (Nat.le_trans h1 h2)
  | .negSucc _, _, ha, _ => by cases ha
  | _, .negSucc _, _, hb => by cases hb

private theorem truncDiv_inI64 {a b : I64}
    (hbnz : b.val ≠ 0)
    (hnoOvf : ¬ (a.val = i64Min ∧ b.val = -1)) :
    InI64 (truncDiv a.val b.val) := by
  have habsA_nn : 0 ≤ absInt a.val := absInt_nonneg a.val
  have habsB_pos : 0 < absInt b.val := by
    unfold absInt
    split <;> omega
  have habsA_le : absInt a.val ≤ -i64Min := by
    have h1 := a.bounded.1
    have h2 := a.bounded.2
    unfold absInt i64Min i64Max at *
    split <;> omega
  have hq_nn : 0 ≤ Int.ediv (absInt a.val) (absInt b.val) :=
    Int.ediv_nonneg habsA_nn (by omega)
  have hq_le_a : Int.ediv (absInt a.val) (absInt b.val) ≤ absInt a.val :=
    ediv_le_self_of_pos habsA_nn habsB_pos
  have hq_le_negMin : Int.ediv (absInt a.val) (absInt b.val) ≤ -i64Min :=
    Int.le_trans hq_le_a habsA_le
  have hq_le_max_when_not_min_neg1 :
      ¬ (a.val = i64Min ∧ b.val = -1) →
      truncDiv a.val b.val ≤ i64Max := by
    intro hne
    unfold truncDiv
    dsimp only
    split
    · rename_i hsign
      by_cases h1 : a.val = i64Min
      · have hbne : b.val ≠ -1 := fun hb => hne ⟨h1, hb⟩
        have hbge2 : 2 ≤ absInt b.val := by
          have : b.val < 0 := by
            have : a.val < 0 := by
              rw [h1]
              decide
            simp [this] at hsign
            exact hsign
          unfold absInt
          split <;> omega
        have hhalf := ediv_le_half_of_ge_two habsA_nn hbge2
        unfold i64Min i64Max at *
        omega
      · have hle : absInt a.val ≤ i64Max := by
          have ha1 := a.bounded.1
          have ha2 := a.bounded.2
          unfold absInt i64Min i64Max at *
          split <;> omega
        exact Int.le_trans hq_le_a hle
    · unfold i64Max
      omega
  unfold InI64
  constructor
  · unfold truncDiv
    dsimp only
    split <;> omega
  · exact hq_le_max_when_not_min_neg1 hnoOvf

/-- Soundness of the proof-certificate verifier: every accepted certificate
guarantees the corresponding runtime check can be elided without altering
observable semantics or introducing traps. -/
theorem verify_cert_sound (c : Cert) (h : verifyCert c = true) : certHolds c := by
  cases c with
  | bounds lo hi size =>
      have hb := checkBounds_sound h
      intro i hlo hhi
      omega
  | addNoOverflow aLo aHi bLo bHi =>
      simp only [verifyCert, Bool.and_eq_true, inI64_iff, InI64] at h
      intro a b haLo haHi hbLo hbHi
      have hin : InI64 (a.val + b.val) := by
        unfold InI64
        omega
      refine ⟨⟨a.val + b.val, hin⟩, ?_, rfl⟩
      simp [i64Add, hin]
  | subNoOverflow aLo aHi bLo bHi =>
      simp only [verifyCert, Bool.and_eq_true, inI64_iff, InI64] at h
      intro a b haLo haHi hbLo hbHi
      have hin : InI64 (a.val - b.val) := by
        unfold InI64
        omega
      refine ⟨⟨a.val - b.val, hin⟩, ?_, rfl⟩
      simp [i64Sub, hin]
  | mulNoOverflow aLo aHi bLo bHi =>
      simp only [verifyCert, Bool.and_eq_true, inI64_iff, InI64] at h
      intro a b haLo haHi hbLo hbHi
      have hbounds := mul_in_corners haLo haHi hbLo hbHi
      have hlo : i64Min ≤ a.val * b.val := by
        rcases hbounds.1 with hc | hc | hc | hc <;> omega
      have hhi : a.val * b.val ≤ i64Max := by
        rcases hbounds.2 with hc | hc | hc | hc <;> omega
      have hin : InI64 (a.val * b.val) := ⟨hlo, hhi⟩
      refine ⟨⟨a.val * b.val, hin⟩, ?_, rfl⟩
      simp [i64Mul, hin]
  | divSafe aLo aHi bLo bHi =>
      simp only [verifyCert, decide_eq_true_eq] at h
      intro a b haLo _haHi hbLo hbHi
      have hbnz : b.val ≠ 0 := by omega
      have hnoOvf : ¬ (a.val = i64Min ∧ b.val = -1) := by omega
      have hin : InI64 (truncDiv a.val b.val) := truncDiv_inI64 hbnz hnoOvf
      refine ⟨⟨truncDiv a.val b.val, hin⟩, ?_, rfl⟩
      simp [i64Div, hbnz, hin]

end Wave2Optimize
end Aegir
