/-
Aegir Verified Core — stack bytecode verifier and soundness proof.

This module models a small stack-machine bytecode subset with a CFG-aware
static verifier. The verifier propagates stack types across jumps, and the
soundness theorems show that verified code never enters a type-mismatch or
stack-underflow state: every step either preserves the inferred stack type,
halts through `ret`, or raises an explicit arithmetic trap (`overflow` or
`divZero`).
-/
import Aegir.Basic

namespace Aegir.StackVerify

open Aegir

/-! ## Typed runtime values and stacks -/

/-- Runtime values of the modelled stack machine. -/
inductive SVal where
  | i (v : I64)
  | b (b : Bool)
  deriving Repr

/-- A value has a given core Aegir type. -/
inductive ValHas : SVal → Ty → Prop where
  | i (v : I64) : ValHas (.i v) .i64
  | b (b : Bool) : ValHas (.b b) .bool

/-- Type tag of a runtime value, used by the untyped local-store check. -/
def SVal.ty : SVal → Ty
  | .i _ => .i64
  | .b _ => .bool

theorem ValHas.ty_eq {v : SVal} {τ : Ty} (h : ValHas v τ) : v.ty = τ := by
  cases h with
  | i _ => rfl
  | b _ => rfl

/-- A runtime stack or local frame matches a list of static types. -/
inductive StackHas : List Ty → List SVal → Prop where
  | nil : StackHas [] []
  | cons {τ : Ty} {ts : List Ty} {v : SVal} {vs : List SVal} :
      ValHas v τ → StackHas ts vs → StackHas (τ :: ts) (v :: vs)

abbrev TyStack := List Ty
abbrev Table := List (Option TyStack)

/-- Read an entry from a partially populated table. -/
def lookup (table : Table) (pc : Nat) : Option TyStack :=
  match table.get? pc with
  | some (some ts) => some ts
  | _ => none

theorem stackHas_cons_inv {τ : Ty} {ts : List Ty} {vs : List SVal}
    (h : StackHas (τ :: ts) vs) :
    ∃ v rest, vs = v :: rest ∧ ValHas v τ ∧ StackHas ts rest := by
  cases h with
  | cons hv hrest => exact ⟨_, _, rfl, hv, hrest⟩

theorem stackHas_i64_inv {ts : List Ty} {vs : List SVal}
    (h : StackHas (.i64 :: ts) vs) :
    ∃ x rest, vs = .i x :: rest ∧ StackHas ts rest := by
  obtain ⟨v, rest, hvs, hv, hrest⟩ := stackHas_cons_inv h
  subst vs
  cases hv with
  | i x => exact ⟨x, rest, rfl, hrest⟩

theorem stackHas_bool_inv {ts : List Ty} {vs : List SVal}
    (h : StackHas (.bool :: ts) vs) :
    ∃ b rest, vs = .b b :: rest ∧ StackHas ts rest := by
  obtain ⟨v, rest, hvs, hv, hrest⟩ := stackHas_cons_inv h
  subst vs
  cases hv with
  | b b => exact ⟨b, rest, rfl, hrest⟩

theorem stackHas_two_i64_inv {ts : List Ty} {vs : List SVal}
    (h : StackHas (.i64 :: .i64 :: ts) vs) :
    ∃ y x rest, vs = .i y :: .i x :: rest ∧ StackHas ts rest := by
  obtain ⟨y, vs1, hvs, hrest1⟩ := stackHas_i64_inv h
  subst vs
  obtain ⟨x, rest, hvs1, hrest⟩ := stackHas_i64_inv hrest1
  subst vs1
  exact ⟨y, x, rest, rfl, hrest⟩

/-! ## Instructions and static stack effects -/

/-- Representative Aegir bytecode shapes. -/
inductive Instr where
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
  | not
  | load (slot : Nat)
  | store (slot : Nat)
  | pop
  | dup
  | jump (target : Nat)
  | jumpIf (target : Nat)
  | ret
  deriving Repr

/-- Static stack effect of one instruction. `none` means a stack-shape,
type, or local-slot error. Control instructions still update the stack type;
their successor entries are checked separately. -/
def typeStep (locals : List Ty) (ts : TyStack) (ins : Instr) : Option TyStack :=
  match ins with
  | .pushI _ => some (.i64 :: ts)
  | .pushB _ => some (.bool :: ts)
  | .add | .sub | .mul | .div | .mod =>
      match ts with
      | .i64 :: .i64 :: rest => some (.i64 :: rest)
      | _ => none
  | .neg =>
      match ts with
      | .i64 :: rest => some (.i64 :: rest)
      | _ => none
  | .eq | .lt =>
      match ts with
      | .i64 :: .i64 :: rest => some (.bool :: rest)
      | _ => none
  | .not =>
      match ts with
      | .bool :: rest => some (.bool :: rest)
      | _ => none
  | .load slot =>
      match locals.get? slot with
      | some τ => some (τ :: ts)
      | none => none
  | .store slot =>
      match locals.get? slot, ts with
      | some τ, t :: rest => if t = τ then some rest else none
      | _, _ => none
  | .pop =>
      match ts with
      | _ :: rest => some rest
      | [] => none
  | .dup =>
      match ts with
      | t :: rest => some (t :: t :: rest)
      | [] => none
  | .jump _ => some ts
  | .jumpIf _ =>
      match ts with
      | .bool :: rest => some rest
      | _ => none
  | .ret =>
      match ts with
      | .i64 :: rest => some rest
      | _ => none

/-- Static successor program counters of an instruction at `pc`. -/
def succs (pc : Nat) (ins : Instr) : List Nat :=
  match ins with
  | .jump target => [target]
  | .jumpIf target => [target, pc + 1]
  | .ret => []
  | _ => [pc + 1]

/-! ## Verifier: entry-type table inference and validation -/

/-- Set entry `i` of a table. -/
def setEntry : Table → Nat → TyStack → Table
  | [], _, _ => []
  | _ :: rest, 0, ts => some ts :: rest
  | head :: rest, n + 1, ts => head :: setEntry rest n ts

/-- Worklist propagation. `none` reports a conflict (two different stack
types flowing into the same program point), an out-of-range program counter,
or an invalid instruction effect. -/
def runWork (locals : List Ty) (prog : List Instr) :
    Nat → Table → List (Nat × TyStack) → Option Table
  | 0, _, _ => none
  | _ + 1, table, [] => some table
  | fuel + 1, table, (pc, ts) :: work =>
      match prog.get? pc with
      | none => none
      | some ins =>
          match lookup table pc with
          | some ts0 =>
              if ts0 = ts then
                runWork locals prog fuel table work
              else
                none
          | none =>
              match typeStep locals ts ins with
              | none => none
              | some ts' =>
                  let table' := setEntry table pc ts
                  let next := (succs pc ins).map (fun s => (s, ts'))
                  runWork locals prog fuel table' (next ++ work)

/-- Infer a candidate entry-type table starting from `init` at program
counter 0. Every program point is assigned at most once, and each assignment
enqueues at most two successors, so `2 * n + 2` units of fuel suffice for a
conflict-free program of length `n`. -/
def inferTable (locals : List Ty) (init : TyStack) (prog : List Instr) :
    Option Table :=
  let table := List.replicate prog.length none
  runWork locals prog (2 * prog.length + 2) table [(0, init)]

/-- Check the instruction effect and successor entries at one program counter. -/
def entryOK (locals : List Ty) (prog : List Instr) (table : Table)
    (pc : Nat) (ins : Instr) : Bool :=
  match lookup table pc with
  | none => true
  | some ts =>
      match typeStep locals ts ins with
      | none => false
      | some ts' =>
          (succs pc ins).all (fun s =>
            decide (s < prog.length ∧ lookup table s = some ts'))

/-- Check every instruction in a program suffix. -/
def checkProgFrom (locals : List Ty) (prog : List Instr) (table : Table) :
    Nat → List Instr → Bool
  | _, [] => true
  | pc, ins :: rest =>
      entryOK locals prog table pc ins &&
        checkProgFrom locals prog table (pc + 1) rest

/-- Validate a candidate entry-type table against the whole program. -/
def checkTable (locals : List Ty) (init : TyStack)
    (prog : List Instr) (table : Table) : Bool :=
  decide (table.length = prog.length) &&
    decide (lookup table 0 = some init) &&
    checkProgFrom locals prog table 0 prog

/-- Verify a program from an initial stack type, returning the verified
entry-type table on success. -/
def verify (locals : List Ty) (init : TyStack) (prog : List Instr) :
    Option Table :=
  match inferTable locals init prog with
  | none => none
  | some table =>
      if checkTable locals init prog table then some table else none

/-- Verify a program that starts with an empty operand stack. -/
def verifyClosed (locals : List Ty) (prog : List Instr) : Option Table :=
  verify locals [] prog

/-! ## Soundness of the table validation predicate -/

theorem get?_some_lt {α : Type} {l : List α} {i : Nat} {a : α}
    (h : l.get? i = some a) : i < l.length := by
  by_cases hlt : i < l.length
  · exact hlt
  · have hlen : l.length ≤ i := Nat.le_of_not_lt hlt
    rw [List.get?_eq_none.mpr hlen] at h
    cases h

theorem lookup_some_lt {table : Table} {pc : Nat} {ts : TyStack}
    (h : lookup table pc = some ts) : pc < table.length := by
  unfold lookup at h
  cases hget : table.get? pc with
  | none =>
      rw [hget] at h
      simp at h
  | some entry =>
      cases entry with
      | none =>
          rw [hget] at h
          simp at h
      | some ts0 => exact get?_some_lt hget

theorem entryOK_sound {locals : List Ty} {prog : List Instr} {table : Table}
    {pc : Nat} {ins : Instr} {ts : TyStack}
    (hOK : entryOK locals prog table pc ins = true)
    (hpc : lookup table pc = some ts) :
    ∃ ts', typeStep locals ts ins = some ts' ∧
      ∀ s ∈ succs pc ins, s < prog.length ∧ lookup table s = some ts' := by
  unfold entryOK at hOK
  rw [hpc] at hOK
  cases hstep : typeStep locals ts ins with
  | none => simp [hstep] at hOK
  | some ts' =>
      refine ⟨ts', rfl, ?_⟩
      have hall : (succs pc ins).all (fun s =>
          decide (s < prog.length ∧ lookup table s = some ts')) = true := by
        simpa [hstep] using hOK
      intro s hs
      exact of_decide_eq_true ((List.all_eq_true.mp hall) s hs)

theorem checkProgFrom_sound {locals : List Ty} {prog : List Instr}
    {table : Table} :
    ∀ (rest : List Instr) (pc k : Nat) (ins : Instr),
      checkProgFrom locals prog table pc rest = true →
      rest.get? k = some ins →
      entryOK locals prog table (pc + k) ins = true := by
  intro rest
  induction rest with
  | nil =>
      intro pc k ins _ hget
      cases k <;> simp at hget
  | cons head tail ih =>
      intro pc k ins hcheck hget
      simp only [checkProgFrom, Bool.and_eq_true] at hcheck
      cases k with
      | zero =>
          simp only [List.get?_cons_zero, Option.some.injEq] at hget
          subst ins
          simpa using hcheck.1
      | succ k =>
          simp only [List.get?_cons_succ] at hget
          have := ih (pc + 1) k ins hcheck.2 hget
          simpa [Nat.add_assoc, Nat.add_comm, Nat.add_left_comm] using this

theorem checkTable_spec {locals : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (h : checkTable locals init prog table = true) :
    table.length = prog.length ∧
    lookup table 0 = some init ∧
    ∀ pc ins ts, prog.get? pc = some ins → lookup table pc = some ts →
      ∃ ts', typeStep locals ts ins = some ts' ∧
        ∀ s ∈ succs pc ins, s < prog.length ∧ lookup table s = some ts' := by
  unfold checkTable at h
  simp only [Bool.and_eq_true, decide_eq_true_eq] at h
  refine ⟨h.1.1, h.1.2, ?_⟩
  intro pc ins ts hins htable
  have hOK := checkProgFrom_sound prog 0 pc ins h.2 hins
  have hOK' : entryOK locals prog table pc ins = true := by
    simpa using hOK
  exact entryOK_sound hOK' htable

theorem verify_check {locals : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify locals init prog = some table) :
    checkTable locals init prog table = true := by
  unfold verify at hv
  split at hv
  · simp at hv
  · rename_i _candidate _hcheck
    split at hv
    · rename_i hok
      simp at hv
      subst hv
      exact hok
    · simp at hv

/-! ## Runtime semantics -/

/-- Machine state: program counter, operand stack (top at head), locals. -/
structure State where
  pc : Nat
  stack : List SVal
  locals : List SVal

/-- One execution step outcome. -/
inductive ExecResult where
  | running (st : State)
  | halted (v : I64)
  | trapped (t : Trap)

/-- Update the runtime local at `i`; `none` means out of bounds. -/
def setAt : List SVal → Nat → SVal → Option (List SVal)
  | [], _, _ => none
  | _ :: rest, 0, v => some (v :: rest)
  | x :: rest, n + 1, v => (setAt rest n v).map (x :: ·)

/-- Checked binary i64 operation. The deeper operand is `x`, the top is `y`. -/
def binOp (f : I64 → I64 → Except Trap I64) (pc : Nat)
    (stack locals : List SVal) : ExecResult :=
  match stack with
  | .i y :: .i x :: rest =>
      match f x y with
      | .ok r => .running ⟨pc, .i r :: rest, locals⟩
      | .error t => .trapped t
  | _ => .trapped .typeMismatch

/-- i64 comparison producing a bool. -/
def cmpOp (f : I64 → I64 → Bool) (pc : Nat)
    (stack locals : List SVal) : ExecResult :=
  match stack with
  | .i y :: .i x :: rest =>
      .running ⟨pc, .b (f x y) :: rest, locals⟩
  | _ => .trapped .typeMismatch

/-- Execute a single instruction at program counter `pc`. -/
def execInstr (pc : Nat) (ins : Instr) (stack locals : List SVal) : ExecResult :=
  match ins with
  | .pushI v => .running ⟨pc + 1, .i v :: stack, locals⟩
  | .pushB b => .running ⟨pc + 1, .b b :: stack, locals⟩
  | .add => binOp i64Add (pc + 1) stack locals
  | .sub => binOp i64Sub (pc + 1) stack locals
  | .mul => binOp i64Mul (pc + 1) stack locals
  | .div => binOp i64Div (pc + 1) stack locals
  | .mod => binOp i64Mod (pc + 1) stack locals
  | .neg =>
      match stack with
      | .i x :: rest =>
          match i64Neg x with
          | .ok r => .running ⟨pc + 1, .i r :: rest, locals⟩
          | .error t => .trapped t
      | _ => .trapped .typeMismatch
  | .eq => cmpOp (fun x y => x.val == y.val) (pc + 1) stack locals
  | .lt => cmpOp (fun x y => x.val < y.val) (pc + 1) stack locals
  | .not =>
      match stack with
      | .b b :: rest => .running ⟨pc + 1, .b (!b) :: rest, locals⟩
      | _ => .trapped .typeMismatch
  | .load slot =>
      match locals.get? slot with
      | some v => .running ⟨pc + 1, v :: stack, locals⟩
      | none => .trapped .bounds
  | .store slot =>
      match locals.get? slot with
      | none => .trapped .bounds
      | some old =>
          match stack with
          | v :: rest =>
              if old.ty = v.ty then
                match setAt locals slot v with
                | some locals' => .running ⟨pc + 1, rest, locals'⟩
                | none => .trapped .bounds
              else
                .trapped .typeMismatch
          | [] => .trapped .typeMismatch
  | .pop =>
      match stack with
      | _ :: rest => .running ⟨pc + 1, rest, locals⟩
      | [] => .trapped .typeMismatch
  | .dup =>
      match stack with
      | v :: rest => .running ⟨pc + 1, v :: v :: rest, locals⟩
      | [] => .trapped .typeMismatch
  | .jump target => .running ⟨target, stack, locals⟩
  | .jumpIf target =>
      match stack with
      | .b b :: rest =>
          .running ⟨if b then target else pc + 1, rest, locals⟩
      | _ => .trapped .typeMismatch
  | .ret =>
      match stack with
      | .i v :: _ => .halted v
      | _ => .trapped .typeMismatch

/-- Fetch and execute one instruction. Out-of-range program counters are an
explicit `bounds` trap; verified programs never reach one. -/
def step (prog : List Instr) (st : State) : ExecResult :=
  match prog.get? st.pc with
  | none => .trapped .bounds
  | some ins => execInstr st.pc ins st.stack st.locals

/-! ## Arithmetic trap classification -/

theorem i64Add_error {a b : I64} {t : Trap}
    (h : i64Add a b = .error t) : t = .overflow := by
  unfold i64Add at h
  split at h <;> cases h <;> rfl

theorem i64Sub_error {a b : I64} {t : Trap}
    (h : i64Sub a b = .error t) : t = .overflow := by
  unfold i64Sub at h
  split at h <;> cases h <;> rfl

theorem i64Mul_error {a b : I64} {t : Trap}
    (h : i64Mul a b = .error t) : t = .overflow := by
  unfold i64Mul at h
  split at h <;> cases h <;> rfl

theorem i64Neg_error {a : I64} {t : Trap}
    (h : i64Neg a = .error t) : t = .overflow := by
  unfold i64Neg at h
  split at h <;> cases h <;> rfl

theorem i64Div_error {a b : I64} {t : Trap}
    (h : i64Div a b = .error t) : t = .overflow ∨ t = .divZero := by
  unfold i64Div at h
  by_cases hb : b.val = 0
  · simp [hb] at h
    cases h
    exact Or.inr rfl
  · simp only [hb, if_false] at h
    split at h <;> cases h <;> exact Or.inl rfl

theorem i64Mod_error {a b : I64} {t : Trap}
    (h : i64Mod a b = .error t) : t = .overflow ∨ t = .divZero := by
  unfold i64Mod at h
  by_cases hb : b.val = 0
  · simp [hb] at h
    cases h
    exact Or.inr rfl
  · simp only [hb, if_false] at h
    split at h <;> cases h <;> exact Or.inl rfl

/-! ## Local-frame lemmas -/

theorem stackHas_get? {ts : List Ty} {vs : List SVal}
    (h : StackHas ts vs) :
    ∀ {i : Nat} {τ : Ty}, ts.get? i = some τ →
      ∃ v, vs.get? i = some v ∧ ValHas v τ := by
  induction h with
  | nil =>
      intro i τ hi
      cases i <;> simp at hi
  | cons hv _hrest ih =>
      intro i τ hi
      cases i with
      | zero =>
          simp only [List.get?_cons_zero, Option.some.injEq] at hi
          subst τ
          exact ⟨_, by rw [List.get?_cons_zero], hv⟩
      | succ i =>
          simp only [List.get?_cons_succ] at hi
          obtain ⟨v, hvget, hvt⟩ := ih hi
          exact ⟨v, by rw [List.get?_cons_succ, hvget], hvt⟩

theorem stackHas_setAt {ts : List Ty} {vs : List SVal}
    (h : StackHas ts vs) :
    ∀ {i : Nat} {τ : Ty} {v : SVal}, ts.get? i = some τ → ValHas v τ →
      ∃ vs', setAt vs i v = some vs' ∧ StackHas ts vs' := by
  induction h with
  | nil =>
      intro i τ w hi _hw
      cases i <;> simp at hi
  | cons hv0 hrest ih =>
      intro i τ w hi hw
      cases i with
      | zero =>
          simp only [List.get?_cons_zero, Option.some.injEq] at hi
          subst τ
          exact ⟨w :: _, rfl, StackHas.cons hw hrest⟩
      | succ i =>
          simp only [List.get?_cons_succ] at hi
          obtain ⟨vs', hset, hty⟩ := ih hi hw
          refine ⟨_ :: vs', ?_, StackHas.cons hv0 hty⟩
          simp only [setAt, hset]
          rfl

/-! ## Per-instruction soundness -/

/-- Result shape guaranteed by a typed instruction execution. -/
def SoundResult (successors : List Nat) (localsTys : List Ty)
    (ts' : TyStack) : ExecResult → Prop
  | .running st =>
      st.pc ∈ successors ∧
        StackHas ts' st.stack ∧
        StackHas localsTys st.locals
  | .halted _ => True
  | .trapped t => t = .overflow ∨ t = .divZero

theorem binOp_sound {f : I64 → I64 → Except Trap I64} {pc : Nat}
    {localsTys rest : List Ty} {restStack locals : List SVal}
    (hls : StackHas localsTys locals)
    (hts : StackHas (.i64 :: .i64 :: rest) restStack)
    (hf : ∀ x y t, f x y = .error t → t = .overflow ∨ t = .divZero) :
    SoundResult [pc] localsTys (.i64 :: rest) (binOp f pc restStack locals) := by
  obtain ⟨y, x, tail, rfl, hrest⟩ := stackHas_two_i64_inv hts
  unfold binOp
  cases hfxy : f x y with
  | ok r =>
      simp [hfxy, SoundResult, StackHas.cons (ValHas.i r) hrest, hls]
  | error t =>
      have ht := hf x y t hfxy
      simp [hfxy, SoundResult, ht]

theorem cmpOp_sound {f : I64 → I64 → Bool} {pc : Nat}
    {localsTys rest : List Ty} {restStack locals : List SVal}
    (hls : StackHas localsTys locals)
    (hts : StackHas (.i64 :: .i64 :: rest) restStack) :
    SoundResult [pc] localsTys (.bool :: rest)
      (cmpOp f pc restStack locals) := by
  obtain ⟨y, x, tail, rfl, hrest⟩ := stackHas_two_i64_inv hts
  simp [cmpOp, SoundResult, StackHas.cons (ValHas.b (f x y)) hrest, hls]

theorem execInstr_sound {localsTys ts ts' : List Ty}
    {restStack locals : List SVal} {ins : Instr} {pc : Nat}
    (hls : StackHas localsTys locals)
    (hts : StackHas ts restStack)
    (hstep : typeStep localsTys ts ins = some ts') :
    SoundResult (succs pc ins) localsTys ts'
      (execInstr pc ins restStack locals) := by
  cases ins with
  | pushI v =>
      have hstep' : .i64 :: ts = ts' := by simpa [typeStep] using hstep
      subst ts'
      simp [execInstr, succs, SoundResult,
        StackHas.cons (ValHas.i v) hts, hls]
  | pushB b =>
      have hstep' : .bool :: ts = ts' := by simpa [typeStep] using hstep
      subst ts'
      simp [execInstr, succs, SoundResult,
        StackHas.cons (ValHas.b b) hts, hls]
  | add =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 ts1 =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              cases ts1 with
              | nil => simp [typeStep] at hstep
              | cons τ2 rest =>
                  cases τ2 with
                  | bool => simp [typeStep] at hstep
                  | i64 =>
                      have hstep' : .i64 :: rest = ts' := by
                        simpa [typeStep] using hstep
                      subst ts'
                      simpa [execInstr, succs] using
                        binOp_sound (f := i64Add) (pc := pc + 1)
                          hls hts (fun _ _ _ ht => Or.inl (i64Add_error ht))
  | sub =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 ts1 =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              cases ts1 with
              | nil => simp [typeStep] at hstep
              | cons τ2 rest =>
                  cases τ2 with
                  | bool => simp [typeStep] at hstep
                  | i64 =>
                      have hstep' : .i64 :: rest = ts' := by
                        simpa [typeStep] using hstep
                      subst ts'
                      simpa [execInstr, succs] using
                        binOp_sound (f := i64Sub) (pc := pc + 1)
                          hls hts (fun _ _ _ ht => Or.inl (i64Sub_error ht))
  | mul =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 ts1 =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              cases ts1 with
              | nil => simp [typeStep] at hstep
              | cons τ2 rest =>
                  cases τ2 with
                  | bool => simp [typeStep] at hstep
                  | i64 =>
                      have hstep' : .i64 :: rest = ts' := by
                        simpa [typeStep] using hstep
                      subst ts'
                      simpa [execInstr, succs] using
                        binOp_sound (f := i64Mul) (pc := pc + 1)
                          hls hts (fun _ _ _ ht => Or.inl (i64Mul_error ht))
  | div =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 ts1 =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              cases ts1 with
              | nil => simp [typeStep] at hstep
              | cons τ2 rest =>
                  cases τ2 with
                  | bool => simp [typeStep] at hstep
                  | i64 =>
                      have hstep' : .i64 :: rest = ts' := by
                        simpa [typeStep] using hstep
                      subst ts'
                      simpa [execInstr, succs] using
                        binOp_sound (f := i64Div) (pc := pc + 1)
                          hls hts (fun _ _ _ ht => i64Div_error ht)
  | mod =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 ts1 =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              cases ts1 with
              | nil => simp [typeStep] at hstep
              | cons τ2 rest =>
                  cases τ2 with
                  | bool => simp [typeStep] at hstep
                  | i64 =>
                      have hstep' : .i64 :: rest = ts' := by
                        simpa [typeStep] using hstep
                      subst ts'
                      simpa [execInstr, succs] using
                        binOp_sound (f := i64Mod) (pc := pc + 1)
                          hls hts (fun _ _ _ ht => i64Mod_error ht)
  | eq =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 ts1 =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              cases ts1 with
              | nil => simp [typeStep] at hstep
              | cons τ2 rest =>
                  cases τ2 with
                  | bool => simp [typeStep] at hstep
                  | i64 =>
                      have hstep' : .bool :: rest = ts' := by
                        simpa [typeStep] using hstep
                      subst ts'
                      simpa [execInstr, succs] using
                        cmpOp_sound (f := fun x y => x.val == y.val)
                          (pc := pc + 1) hls hts
  | lt =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 ts1 =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              cases ts1 with
              | nil => simp [typeStep] at hstep
              | cons τ2 rest =>
                  cases τ2 with
                  | bool => simp [typeStep] at hstep
                  | i64 =>
                      have hstep' : .bool :: rest = ts' := by
                        simpa [typeStep] using hstep
                      subst ts'
                      simpa [execInstr, succs] using
                        cmpOp_sound (f := fun x y => x.val < y.val)
                          (pc := pc + 1) hls hts
  | neg =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 rest =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              have hstep' : .i64 :: rest = ts' := by
                simpa [typeStep] using hstep
              subst ts'
              obtain ⟨x, tail, rfl, hrest⟩ := stackHas_i64_inv hts
              unfold execInstr
              cases hneg : i64Neg x with
              | ok r =>
                  simp [SoundResult, succs, hneg,
                    StackHas.cons (ValHas.i r) hrest, hls]
              | error t =>
                  simp [SoundResult, hneg, i64Neg_error hneg]
  | not =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 rest =>
          cases τ1 with
          | i64 => simp [typeStep] at hstep
          | bool =>
              have hstep' : .bool :: rest = ts' := by
                simpa [typeStep] using hstep
              subst ts'
              obtain ⟨b, tail, rfl, hrest⟩ := stackHas_bool_inv hts
              simp [execInstr, succs, SoundResult,
                StackHas.cons (ValHas.b (!b)) hrest, hls]
  | load slot =>
      cases hloc : localsTys.get? slot with
      | none =>
          simp only [typeStep, hloc] at hstep
      | some τ =>
          have hstep' : τ :: ts = ts' := by
            simp only [typeStep, hloc, Option.some.injEq] at hstep
            exact hstep
          subst ts'
          obtain ⟨v, hvget, hvt⟩ := stackHas_get? hls hloc
          simp only [execInstr, hvget]
          simp [succs, SoundResult, StackHas.cons hvt hts, hls]
  | store slot =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons t rest =>
          obtain ⟨top, tail, rfl, hvtop, hrest⟩ := stackHas_cons_inv hts
          cases hloc : localsTys.get? slot with
          | none =>
              simp only [typeStep, hloc] at hstep
          | some τ =>
              by_cases hteq : t = τ
              · have hstep' : rest = ts' := by
                  simp only [typeStep, hloc, hteq, if_true,
                    Option.some.injEq] at hstep
                  exact hstep
                subst ts'
                obtain ⟨old, holdget, holdty⟩ := stackHas_get? hls hloc
                have hvty : ValHas top τ := by
                  simpa [hteq] using hvtop
                obtain ⟨locals', hset, htylocals⟩ :=
                  stackHas_setAt hls hloc hvty
                have htyeq : old.ty = top.ty := by
                  calc old.ty = τ := ValHas.ty_eq holdty
                    _ = t := hteq.symm
                    _ = top.ty := (ValHas.ty_eq hvtop).symm
                simp only [execInstr, holdget, if_pos htyeq, hset]
                simp [succs, SoundResult, hrest, htylocals]
              · simp only [typeStep, hloc, hteq, if_false] at hstep
  | pop =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons t rest =>
          have hstep' : rest = ts' := by
            simpa [typeStep] using hstep
          subst ts'
          obtain ⟨top, tail, rfl, _hv, hrest⟩ := stackHas_cons_inv hts
          simp [execInstr, succs, SoundResult, hrest, hls]
  | dup =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons t rest =>
          have hstep' : t :: t :: rest = ts' := by
            simpa [typeStep] using hstep
          subst ts'
          obtain ⟨top, tail, rfl, hv, hrest⟩ := stackHas_cons_inv hts
          simp [execInstr, succs, SoundResult,
            StackHas.cons hv (StackHas.cons hv hrest), hls]
  | jump target =>
      have hstep' : ts = ts' := by
        simpa [typeStep] using hstep
      subst ts'
      simp [execInstr, succs, SoundResult, hts, hls]
  | jumpIf target =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 rest =>
          cases τ1 with
          | i64 => simp [typeStep] at hstep
          | bool =>
              have hstep' : rest = ts' := by
                simpa [typeStep] using hstep
              subst ts'
              obtain ⟨b, tail, rfl, hrest⟩ := stackHas_bool_inv hts
              cases b <;> simp [execInstr, succs, SoundResult, hrest, hls]
  | ret =>
      cases ts with
      | nil => simp [typeStep] at hstep
      | cons τ1 rest =>
          cases τ1 with
          | bool => simp [typeStep] at hstep
          | i64 =>
              have hstep' : rest = ts' := by
                simpa [typeStep] using hstep
              subst ts'
              obtain ⟨v, tail, rfl, _hrest⟩ := stackHas_i64_inv hts
              simp [execInstr, succs, SoundResult]

/-! ## Verifier soundness, preservation, and progress -/

/-- A runtime state respects a verified table when its program counter has an
inferred stack type and both stack and locals match that typing. -/
def StateTyped (localsTys : List Ty) (_prog : List Instr) (table : Table)
    (st : State) : Prop :=
  ∃ ts, lookup table st.pc = some ts ∧
    StackHas ts st.stack ∧ StackHas localsTys st.locals

/-- Main soundness theorem: from any state whose stack matches the inferred
entry type, one verified step either keeps the state typed at the next
inferred entry, halts, or raises an explicit arithmetic trap. -/
theorem verify_sound {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {st : State} (htyped : StateTyped localsTys prog table st) :
    match step prog st with
    | .running st' => StateTyped localsTys prog table st'
    | .halted _ => True
    | .trapped t => t = .overflow ∨ t = .divZero := by
  obtain ⟨hlen, _hinit, hentry⟩ := checkTable_spec (verify_check hv)
  obtain ⟨ts, htable, hstack, hlocals⟩ := htyped
  have hpc_lt : st.pc < prog.length := by
    rw [← hlen]
    exact lookup_some_lt htable
  cases hins : prog.get? st.pc with
  | none =>
      have hlenle : prog.length ≤ st.pc := List.get?_eq_none.mp hins
      exact absurd hpc_lt (Nat.not_lt.mpr hlenle)
  | some ins =>
      obtain ⟨ts', htype, hsucc⟩ := hentry st.pc ins ts hins htable
      have hsnd := execInstr_sound (pc := st.pc) (ins := ins)
        (localsTys := localsTys) (ts := ts) (ts' := ts') hlocals hstack htype
      unfold SoundResult at hsnd
      have hgoal :
          match execInstr st.pc ins st.stack st.locals with
          | .running st' => StateTyped localsTys prog table st'
          | .halted _ => True
          | .trapped t => t = .overflow ∨ t = .divZero := by
        cases hres : execInstr st.pc ins st.stack st.locals with
        | running st' =>
            rw [hres] at hsnd
            obtain ⟨hpc_succ, hstack', hlocals'⟩ := hsnd
            have hnext := (hsucc st'.pc hpc_succ).2
            exact ⟨ts', hnext, hstack', hlocals'⟩
        | halted v => trivial
        | trapped t =>
            rw [hres] at hsnd
            exact hsnd
      simpa only [step, hins] using hgoal

/-- Preservation: a non-trapping, non-halting verified step reaches a state
typed at the inferred next entry. -/
theorem preservation {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {st st' : State}
    (htyped : StateTyped localsTys prog table st)
    (hstep : step prog st = .running st') :
    StateTyped localsTys prog table st' := by
  have hs := verify_sound hv htyped
  simpa only [hstep] using hs

/-- Progress: every step of a locally typed verified state either runs to a
typed successor, halts through `ret`, or raises an explicit arithmetic trap.
There is no type-mismatch, stack-underflow, or bounds-trap outcome. -/
theorem progress {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {st : State} (htyped : StateTyped localsTys prog table st) :
    (∃ st', step prog st = .running st' ∧
        StateTyped localsTys prog table st') ∨
    (∃ v, step prog st = .halted v) ∨
    (∃ t, step prog st = .trapped t ∧
        (t = .overflow ∨ t = .divZero)) := by
  have hs := verify_sound hv htyped
  cases hstep : step prog st with
  | running st' =>
      left
      refine ⟨st', rfl, ?_⟩
      simpa only [hstep] using hs
  | halted v =>
      right; left
      exact ⟨v, rfl⟩
  | trapped t =>
      right; right
      refine ⟨t, rfl, ?_⟩
      simpa only [hstep] using hs

/-- Initial machine state for a program. -/
def initialState (stack locals : List SVal) : State :=
  ⟨0, stack, locals⟩

theorem initial_typed {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {stack locals : List SVal}
    (hstack : StackHas init stack)
    (hlocals : StackHas localsTys locals) :
    StateTyped localsTys prog table (initialState stack locals) := by
  have hspec := checkTable_spec (verify_check hv)
  exact ⟨init, hspec.2.1, hstack, hlocals⟩

/-- Soundness from the entry state of a verified program. -/
theorem verified_program_sound {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {stack locals : List SVal}
    (hstack : StackHas init stack)
    (hlocals : StackHas localsTys locals) :
    match step prog (initialState stack locals) with
    | .running st' => StateTyped localsTys prog table st'
    | .halted _ => True
    | .trapped t => t = .overflow ∨ t = .divZero :=
  verify_sound hv (initial_typed hv hstack hlocals)

/-- Verified code never reaches a type-mismatch or stack-underflow trap. -/
theorem verify_no_typeMismatch {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {st : State} (htyped : StateTyped localsTys prog table st) :
    step prog st ≠ .trapped .typeMismatch := by
  have hs := verify_sound hv htyped
  intro hstep
  rw [hstep] at hs
  simp at hs

/-- Verified code never reaches an out-of-bounds local or program-counter
trap. -/
theorem verify_no_bounds {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {st : State} (htyped : StateTyped localsTys prog table st) :
    step prog st ≠ .trapped .bounds := by
  have hs := verify_sound hv htyped
  intro hstep
  rw [hstep] at hs
  simp at hs

/-- Entry-state corollary: no type-mismatch/underflow trap from a verified
program's initial state. -/
theorem verified_initial_no_typeMismatch
    {localsTys : List Ty} {init : TyStack}
    {prog : List Instr} {table : Table}
    (hv : verify localsTys init prog = some table)
    {stack locals : List SVal}
    (hstack : StackHas init stack)
    (hlocals : StackHas localsTys locals) :
    step prog (initialState stack locals) ≠ .trapped .typeMismatch :=
  verify_no_typeMismatch hv (initial_typed hv hstack hlocals)

end Aegir.StackVerify
