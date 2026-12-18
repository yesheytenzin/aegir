/-
Aegir Verified Core — ownership, move, and lexical borrow safety.

This module gives a small imperative core with local linear/affine bindings
(initialization, move, consumption, reinitialization, drop) and shared/mutable
borrows with lexical scopes. It defines an executable ownership-and-borrow
state checker (`check`) over an operational state machine, and proves that
accepted programs never use moved bindings, never create conflicting active
borrows, and preserve the binding/borrow well-formedness invariant at every
step.
-/
import Aegir.Basic

namespace Aegir
namespace Ownership

/-- Local variable identifiers. -/
abbrev Var := Nat

/-- State of a local binding. `uninit` is created but not yet initialized;
`live` owns a value; `moved` has been consumed by a move, drop, or consume. -/
inductive BindState where
  | uninit
  | live
  | moved
  deriving DecidableEq, Repr

/-- Borrow permissions. -/
inductive BorrowKind where
  | shared
  | mutable
  deriving DecidableEq, Repr

/-- An active borrow. `depth` records the lexical scope depth at which the
borrow was created; leaving that scope ends the borrow. -/
structure Borrow where
  handle : Var
  target : Var
  kind : BorrowKind
  depth : Nat
  deriving DecidableEq, Repr

/-- Ownership and borrow state: binding states, the list of active borrows,
and the current lexical scope depth. -/
structure State where
  bindings : Var → BindState
  borrows : List Borrow
  depth : Nat

/-- A small imperative statement language. `enterScope`/`exitScope` delimit
lexical scopes; omitting the closing `exitScope` is rejected by `check`. -/
inductive Stmt where
  | init (x : Var)
  | reinit (x : Var)
  | move (x y : Var)
  | consume (x : Var)
  | read (x : Var)
  | borrow (x h : Var) (kind : BorrowKind)
  | endBorrow (h : Var)
  | drop (x : Var)
  | enterScope
  | exitScope
  deriving Repr

/-- Fresh initial state: no bindings initialized and no active borrows. -/
def initialState : State :=
  { bindings := fun _ => .uninit, borrows := [], depth := 0 }

/-- Lexical scope helper: enter, run `body`, then leave the scope. -/
def scope (body : List Stmt) : List Stmt :=
  Stmt.enterScope :: body ++ [Stmt.exitScope]

/-- A borrow is conflict-free when no two distinct active borrows of the same
target have a mutable endpoint: equal-target borrows must all be shared. -/
def ConflictFree (bs : List Borrow) : Prop :=
  ∀ a ∈ bs, ∀ b ∈ bs,
    a.target = b.target → a.handle ≠ b.handle →
      a.kind = .shared ∧ b.kind = .shared

/-- Active borrow handles are unique. -/
def HandlesUnique (bs : List Borrow) : Prop :=
  ∀ a ∈ bs, ∀ b ∈ bs, a.handle = b.handle → a = b

/-- Well-formedness of an ownership/borrow state. Every active borrow targets
a live binding, borrow depth never exceeds the current lexical depth, and
active borrows have no conflicts and unique handles. -/
structure WF (s : State) : Prop where
  conflictFree : ConflictFree s.borrows
  handlesUnique : HandlesUnique s.borrows
  borrowedLive : ∀ b ∈ s.borrows, s.bindings b.target = .live
  depthBound : ∀ b ∈ s.borrows, b.depth ≤ s.depth

/-- Does any active borrow target `x`? -/
def hasAnyBorrowB (s : State) (x : Var) : Bool :=
  s.borrows.any (fun b => b.target == x)

/-- Does a mutable active borrow target `x`? -/
def hasMutBorrowB (s : State) (x : Var) : Bool :=
  s.borrows.any (fun b => b.target == x && b.kind == .mutable)

/-- Is `h` currently an active borrow handle? -/
def hasHandleB (s : State) (h : Var) : Bool :=
  s.borrows.any (fun b => b.handle == h)

theorem hasAnyBorrowB_eq_true {s : State} {x : Var} :
    hasAnyBorrowB s x = true ↔ ∃ b ∈ s.borrows, b.target = x := by
  simp [hasAnyBorrowB, List.any_eq_true]

theorem hasMutBorrowB_eq_true {s : State} {x : Var} :
    hasMutBorrowB s x = true ↔
      ∃ b ∈ s.borrows, b.target = x ∧ b.kind = .mutable := by
  simp [hasMutBorrowB, List.any_eq_true]

theorem hasHandleB_eq_true {s : State} {h : Var} :
    hasHandleB s h = true ↔ ∃ b ∈ s.borrows, b.handle = h := by
  simp [hasHandleB, List.any_eq_true]

theorem no_any_of_hasAnyBorrowB_eq_false {s : State} {x : Var}
    (h : hasAnyBorrowB s x = false) :
    ∀ b ∈ s.borrows, b.target ≠ x := by
  intro b hb htarget
  have ht : hasAnyBorrowB s x = true :=
    hasAnyBorrowB_eq_true.2 ⟨b, hb, htarget⟩
  rw [h] at ht
  exact Bool.noConfusion ht

theorem no_mut_of_hasMutBorrowB_eq_false {s : State} {x : Var}
    (h : hasMutBorrowB s x = false) :
    ∀ b ∈ s.borrows, b.target = x → b.kind ≠ .mutable := by
  intro b hb htarget hkind
  have ht : hasMutBorrowB s x = true :=
    hasMutBorrowB_eq_true.2 ⟨b, hb, htarget, hkind⟩
  rw [h] at ht
  exact Bool.noConfusion ht

theorem no_handle_of_hasHandleB_eq_false {s : State} {h : Var}
    (hh : hasHandleB s h = false) :
    ∀ b ∈ s.borrows, b.handle ≠ h := by
  intro b hb hhandle
  have ht : hasHandleB s h = true := hasHandleB_eq_true.2 ⟨b, hb, hhandle⟩
  rw [hh] at ht
  exact Bool.noConfusion ht

/-- Update one binding while leaving all other bindings unchanged. -/
def setBinding (s : State) (x : Var) (st : BindState) : State :=
  { s with bindings := fun y => if y = x then st else s.bindings y }

@[simp] theorem setBinding_same (s : State) (x : Var) (st : BindState) :
    (setBinding s x st).bindings x = st := by
  simp [setBinding]

theorem setBinding_ne (s : State) (x y : Var) (st : BindState) (hxy : y ≠ x) :
    (setBinding s x st).bindings y = s.bindings y := by
  simp [setBinding, hxy]

theorem WF_initialState : WF initialState := by
  refine ⟨?_, ?_, ?_, ?_⟩ <;> simp [initialState, ConflictFree, HandlesUnique]

theorem WF_setBinding_live {s : State} {x : Var} (h : WF s) :
    WF (setBinding s x .live) := by
  refine ⟨h.conflictFree, h.handlesUnique, ?_, h.depthBound⟩
  intro b hb
  by_cases htx : b.target = x
  · simp [setBinding, htx]
  · have hb' : s.bindings b.target = .live := h.borrowedLive b hb
    have hne : b.target ≠ x := htx
    simpa [setBinding, hne] using hb'

theorem WF_setBinding_moved_of_noBorrow {s : State} {x : Var}
    (h : WF s) (hno : hasAnyBorrowB s x = false) :
    WF (setBinding s x .moved) := by
  refine ⟨h.conflictFree, h.handlesUnique, ?_, h.depthBound⟩
  intro b hb
  have hne : b.target ≠ x := no_any_of_hasAnyBorrowB_eq_false hno b hb
  have hb' : s.bindings b.target = .live := h.borrowedLive b hb
  simpa [setBinding, hne] using hb'

theorem WF_of_borrows_subset {s : State} {bs : List Borrow}
    (h : WF s) (hsub : ∀ b ∈ bs, b ∈ s.borrows) :
    WF { s with borrows := bs } := by
  refine ⟨?_, ?_, ?_, ?_⟩
  · intro a ha b hb ht hh
    exact h.conflictFree a (hsub a ha) b (hsub b hb) ht hh
  · intro a ha b hb hh
    exact h.handlesUnique a (hsub a ha) b (hsub b hb) hh
  · intro b hb
    exact h.borrowedLive b (hsub b hb)
  · intro b hb
    exact h.depthBound b (hsub b hb)

theorem conflictFree_add {bs : List Borrow} {nb : Borrow}
    (hcf : ConflictFree bs)
    (hsame : ∀ b ∈ bs, b.target = nb.target →
      (nb.kind = .shared → b.kind = .shared) ∧
        (nb.kind = .mutable → False)) :
    ConflictFree (bs ++ [nb]) := by
  intro a ha b hb htarget hhandle
  rw [List.mem_append, List.mem_singleton] at ha hb
  rcases ha with ha | rfl
  · rcases hb with hb | rfl
    · exact hcf a ha b hb htarget hhandle
    · have hp := hsame a ha htarget
      cases hk : b.kind with
      | shared => exact ⟨hp.1 hk, rfl⟩
      | mutable => exact False.elim (hp.2 hk)
  · rcases hb with hb | rfl
    · have hp := hsame b hb htarget.symm
      cases hk : a.kind with
      | shared => exact ⟨rfl, hp.1 hk⟩
      | mutable => exact False.elim (hp.2 hk)
    · exact False.elim (hhandle rfl)

theorem handlesUnique_add {bs : List Borrow} {nb : Borrow}
    (hu : HandlesUnique bs)
    (hfresh : ∀ b ∈ bs, b.handle ≠ nb.handle) :
    HandlesUnique (bs ++ [nb]) := by
  intro a ha b hb hhandle
  rw [List.mem_append, List.mem_singleton] at ha hb
  rcases ha with ha | rfl
  · rcases hb with hb | rfl
    · exact hu a ha b hb hhandle
    · exact False.elim (hfresh a ha hhandle)
  · rcases hb with hb | rfl
    · exact False.elim (hfresh b hb hhandle.symm)
    · rfl

/-- Boolean local safety preconditions for a statement. -/
def stepOK (s : State) : Stmt → Bool
  | .init x => s.bindings x == .uninit
  | .reinit x => s.bindings x == .moved
  | .move x y =>
      s.bindings x == .live && !hasAnyBorrowB s x &&
        s.bindings y == .uninit && !hasAnyBorrowB s y && x != y
  | .consume x => s.bindings x == .live && !hasAnyBorrowB s x
  | .read x => s.bindings x == .live && !hasMutBorrowB s x
  | .borrow x h k =>
      s.bindings x == .live && s.bindings h == .uninit &&
        !hasHandleB s h &&
        (match k with
         | .shared => !hasMutBorrowB s x
         | .mutable => !hasAnyBorrowB s x)
  | .endBorrow h => hasHandleB s h
  | .drop x => s.bindings x == .live && !hasAnyBorrowB s x
  | .enterScope => true
  | .exitScope => s.depth != 0

theorem stepOK_move_spec {s : State} {x y : Var}
    (h : stepOK s (.move x y) = true) :
    s.bindings x = .live ∧ hasAnyBorrowB s x = false ∧
      s.bindings y = .uninit ∧ hasAnyBorrowB s y = false ∧ x ≠ y := by
  simp only [stepOK, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq,
    bne_iff_ne] at h
  exact ⟨h.1.1.1.1, h.1.1.1.2, h.1.1.2, h.1.2, h.2⟩

theorem stepOK_consume_spec {s : State} {x : Var}
    (h : stepOK s (.consume x) = true) :
    s.bindings x = .live ∧ hasAnyBorrowB s x = false := by
  simpa [stepOK, Bool.and_eq_true, Bool.not_eq_true'] using h

theorem stepOK_drop_spec {s : State} {x : Var}
    (h : stepOK s (.drop x) = true) :
    s.bindings x = .live ∧ hasAnyBorrowB s x = false := by
  simpa [stepOK, Bool.and_eq_true, Bool.not_eq_true'] using h

theorem stepOK_borrow_spec {s : State} {x h : Var} {k : BorrowKind}
    (hok : stepOK s (.borrow x h k) = true) :
    s.bindings x = .live ∧ s.bindings h = .uninit ∧
      hasHandleB s h = false ∧
      (match k with
       | .shared => hasMutBorrowB s x = false
       | .mutable => hasAnyBorrowB s x = false) := by
  cases k with
  | shared =>
      simp only [stepOK, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq] at hok
      exact ⟨hok.1.1.1, hok.1.1.2, hok.1.2, hok.2⟩
  | mutable =>
      simp only [stepOK, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq] at hok
      exact ⟨hok.1.1.1, hok.1.1.2, hok.1.2, hok.2⟩

/-- State transformation of a statement, meaningful when `stepOK` holds. -/
def applyStmt (s : State) : Stmt → State
  | .init x => setBinding s x .live
  | .reinit x => setBinding s x .live
  | .move x y => setBinding (setBinding s x .moved) y .live
  | .consume x => setBinding s x .moved
  | .read _ => s
  | .borrow x h k =>
      { s with
        borrows := s.borrows ++
          [⟨h, x, k, s.depth⟩] }
  | .endBorrow h =>
      { s with borrows := s.borrows.filter (fun b => b.handle != h) }
  | .drop x => setBinding s x .moved
  | .enterScope => { s with depth := s.depth + 1 }
  | .exitScope =>
      let d := s.depth - 1
      { s with
        depth := d
        borrows := s.borrows.filter (fun b => decide (b.depth ≤ d)) }

/-- One operational step, stuck (`none`) when a local safety precondition
fails. -/
def step (s : State) (stmt : Stmt) : Option State :=
  if stepOK s stmt then some (applyStmt s stmt) else none

/-- Every locally accepted statement preserves the ownership/borrow
well-formedness invariant. -/
theorem applyStmt_preserves_wf {s : State} {stmt : Stmt}
    (hwf : WF s) (hok : stepOK s stmt = true) :
    WF (applyStmt s stmt) := by
  cases stmt with
  | init x =>
      simp only [applyStmt]
      exact WF_setBinding_live hwf
  | reinit x =>
      simp only [applyStmt]
      exact WF_setBinding_live hwf
  | move x y =>
      simp only [applyStmt]
      have hspec := stepOK_move_spec hok
      exact WF_setBinding_live (WF_setBinding_moved_of_noBorrow hwf hspec.2.1)
  | consume x =>
      simp only [applyStmt]
      exact WF_setBinding_moved_of_noBorrow hwf (stepOK_consume_spec hok).2
  | read x =>
      simp only [applyStmt]
      exact hwf
  | borrow x h k =>
      have hspec := stepOK_borrow_spec hok
      let nb : Borrow := ⟨h, x, k, s.depth⟩
      change WF { s with borrows := s.borrows ++ [nb] }
      have hcf : ConflictFree (s.borrows ++ [nb]) := by
        apply conflictFree_add hwf.conflictFree
        intro b hb htarget
        have hbt : b.target = x := htarget
        cases k with
        | shared =>
            have hnoMut : hasMutBorrowB s x = false := hspec.2.2.2
            constructor
            · intro _
              cases hbk : b.kind with
              | shared => rfl
              | mutable =>
                  exact False.elim
                    ((no_mut_of_hasMutBorrowB_eq_false hnoMut b hb hbt) hbk)
            · intro h; cases h
        | mutable =>
            have hnoAny : hasAnyBorrowB s x = false := hspec.2.2.2
            constructor
            · intro h; cases h
            · intro _
              exact False.elim
                ((no_any_of_hasAnyBorrowB_eq_false hnoAny b hb) hbt)
      have hhu : HandlesUnique (s.borrows ++ [nb]) := by
        apply handlesUnique_add hwf.handlesUnique
        intro b hb
        exact no_handle_of_hasHandleB_eq_false hspec.2.2.1 b hb
      refine ⟨hcf, hhu, ?_, ?_⟩
      · intro b hb
        rw [List.mem_append, List.mem_singleton] at hb
        rcases hb with hb | rfl
        · exact hwf.borrowedLive b hb
        · exact hspec.1
      · intro b hb
        rw [List.mem_append, List.mem_singleton] at hb
        rcases hb with hb | rfl
        · exact hwf.depthBound b hb
        · exact Nat.le_refl s.depth
  | endBorrow h =>
      simp only [applyStmt]
      apply WF_of_borrows_subset hwf
      intro b hb
      exact (List.mem_filter.mp hb).1
  | drop x =>
      simp only [applyStmt]
      exact WF_setBinding_moved_of_noBorrow hwf (stepOK_drop_spec hok).2
  | enterScope =>
      simp only [applyStmt]
      refine ⟨hwf.conflictFree, hwf.handlesUnique, hwf.borrowedLive, ?_⟩
      intro b hb
      exact Nat.le_trans (hwf.depthBound b hb) (Nat.le_succ s.depth)
  | exitScope =>
      simp only [applyStmt]
      refine ⟨?_, ?_, ?_, ?_⟩
      · intro a ha b hb ht hh
        exact hwf.conflictFree a (List.mem_filter.mp ha).1
          b (List.mem_filter.mp hb).1 ht hh
      · intro a ha b hb hh
        exact hwf.handlesUnique a (List.mem_filter.mp ha).1
          b (List.mem_filter.mp hb).1 hh
      · intro b hb
        exact hwf.borrowedLive b (List.mem_filter.mp hb).1
      · intro b hb
        exact of_decide_eq_true (List.mem_filter.mp hb).2

/-- Execute a program from a state. A failed step makes the whole execution
fail. -/
def exec : List Stmt → State → Option State
  | [], s => some s
  | stmt :: rest, s =>
      match step s stmt with
      | some s' => exec rest s'
      | none => none

/-- Executable ownership/borrow checker: run the local checker state machine
from the initial state and accept only complete, scope-balanced programs. -/
def check (prog : List Stmt) : Bool :=
  match exec prog initialState with
  | some s => s.depth == 0
  | none => false

theorem step_preserves_wf {s s' : State} {stmt : Stmt}
    (hwf : WF s) (hstep : step s stmt = some s') : WF s' := by
  unfold step at hstep
  by_cases hok : stepOK s stmt = true
  · rw [if_pos hok] at hstep
    simp only [Option.some.injEq] at hstep
    rw [← hstep]
    exact applyStmt_preserves_wf hwf hok
  · rw [if_neg hok] at hstep
    cases hstep

theorem exec_preserves_wf (prog : List Stmt) :
    ∀ (s s' : State), exec prog s = some s' → WF s → WF s' := by
  induction prog with
  | nil =>
      intro s s' hexec hwf
      simp only [exec, Option.some.injEq] at hexec
      rw [← hexec]
      exact hwf
  | cons stmt rest ih =>
      intro s s' hexec hwf
      simp only [exec] at hexec
      cases hs : step s stmt with
      | none => simp [hs] at hexec
      | some s1 =>
          simp only [hs] at hexec
          exact ih s1 s' hexec (step_preserves_wf hwf hs)

theorem exec_append (p q : List Stmt) (s : State) :
    exec (p ++ q) s =
      match exec p s with
      | some s' => exec q s'
      | none => none := by
  induction p generalizing s with
  | nil => simp [exec]
  | cons stmt rest ih =>
      simp only [List.cons_append, exec]
      cases hs : step s stmt with
      | none => simp
      | some s1 => simp [hs, ih]

theorem check_exec {prog : List Stmt} (hcheck : check prog = true) :
    ∃ s, exec prog initialState = some s ∧ s.depth = 0 := by
  unfold check at hcheck
  cases hrun : exec prog initialState with
  | none => simp [hrun] at hcheck
  | some s =>
      simp only [hrun, beq_iff_eq] at hcheck
      exact ⟨s, rfl, hcheck⟩

theorem check_prefix_exec {prog : List Stmt} (hcheck : check prog = true)
    (pre post : List Stmt) (hprog : prog = pre ++ post) :
    ∃ s, exec pre initialState = some s := by
  obtain ⟨sf, hsf, _⟩ := check_exec hcheck
  rw [hprog, exec_append] at hsf
  cases hp : exec pre initialState with
  | none => simp [hp] at hsf
  | some s => exact ⟨s, rfl⟩

theorem check_prefix_wf {prog : List Stmt} (hcheck : check prog = true)
    (pre post : List Stmt) (hprog : prog = pre ++ post) :
    ∃ s, exec pre initialState = some s ∧ WF s := by
  obtain ⟨s, hs⟩ := check_prefix_exec hcheck pre post hprog
  exact ⟨s, hs, exec_preserves_wf pre initialState s hs WF_initialState⟩

/-- Soundness of the executable checker: every accepted program executes
completely, ends at lexical depth zero, and produces a well-formed state. -/
theorem check_sound {prog : List Stmt} (hcheck : check prog = true) :
    ∃ s, exec prog initialState = some s ∧ s.depth = 0 ∧ WF s := by
  obtain ⟨s, hs, hd⟩ := check_exec hcheck
  exact ⟨s, hs, hd, exec_preserves_wf prog initialState s hs WF_initialState⟩

/-- In every intermediate state of an accepted program, active borrows never
conflict and their handles are unique; every active borrow targets a live
binding. -/
theorem no_borrow_conflict {prog : List Stmt} (hcheck : check prog = true)
    {pre post : List Stmt} (hprog : prog = pre ++ post) :
    ∃ s, exec pre initialState = some s ∧
      ConflictFree s.borrows ∧ HandlesUnique s.borrows ∧
      (∀ b ∈ s.borrows, s.bindings b.target = .live) := by
  obtain ⟨s, hs, hwf⟩ := check_prefix_wf hcheck pre post hprog
  exact ⟨s, hs, hwf.conflictFree, hwf.handlesUnique, hwf.borrowedLive⟩

/-- A mutable borrow is unique: in every intermediate state of an accepted
program, if `b` is an active mutable borrow then no other active borrow on
the same target exists. -/
theorem mut_borrow_unique {prog : List Stmt} (hcheck : check prog = true)
    {pre post : List Stmt} (hprog : prog = pre ++ post) :
    ∃ s, exec pre initialState = some s ∧
      ∀ b ∈ s.borrows, b.kind = .mutable →
        ∀ c ∈ s.borrows, c.target = b.target → c = b := by
  obtain ⟨s, hs, hwf⟩ := check_prefix_wf hcheck pre post hprog
  refine ⟨s, hs, ?_⟩
  intro b hb hkind c hc htarget
  have hhandle : c.handle = b.handle := by
    by_cases h : c.handle = b.handle
    · exact h
    · exfalso
      have hne' : b.handle ≠ c.handle := fun hbc => h hbc.symm
      have hconf := hwf.conflictFree b hb c hc htarget.symm hne'
      rw [hkind] at hconf
      cases hconf.1
  exact hwf.handlesUnique c hc b hb hhandle

/-- The variable whose binding a statement accesses as a value (read, move,
consume, borrow target, or drop). Scope delimiters and borrow-ending
operations do not access a value binding. -/
def accessedVar : Stmt → Option Var
  | .move x _ => some x
  | .consume x => some x
  | .read x => some x
  | .borrow x _ _ => some x
  | .drop x => some x
  | _ => none

theorem stepOK_read_spec {s : State} {x : Var}
    (h : stepOK s (.read x) = true) :
    s.bindings x = .live ∧ hasMutBorrowB s x = false := by
  simpa [stepOK, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq] using h

theorem check_prefix_step_ok {prog : List Stmt} (hcheck : check prog = true)
    {pre post : List Stmt} {stmt : Stmt}
    (hprog : prog = pre ++ stmt :: post)
    {s : State} (hs : exec pre initialState = some s) :
    stepOK s stmt = true := by
  obtain ⟨sf, hsf, _⟩ := check_exec hcheck
  rw [hprog] at hsf
  rw [exec_append] at hsf
  rw [hs] at hsf
  simp only [exec] at hsf
  cases hst : step s stmt with
  | none => simp [hst] at hsf
  | some s1 =>
      unfold step at hst
      by_cases hok : stepOK s stmt = true
      · exact hok
      · simp [hok] at hst

theorem accessed_live_of_stepOK {s : State} {stmt : Stmt} {x : Var}
    (hok : stepOK s stmt = true) (haccess : accessedVar stmt = some x) :
    s.bindings x = .live := by
  cases stmt with
  | init y => simp [accessedVar] at haccess
  | reinit y => simp [accessedVar] at haccess
  | move y z =>
      simp only [accessedVar, Option.some.injEq] at haccess
      rw [← haccess]
      exact (stepOK_move_spec hok).1
  | consume y =>
      simp only [accessedVar, Option.some.injEq] at haccess
      rw [← haccess]
      exact (stepOK_consume_spec hok).1
  | read y =>
      simp only [accessedVar, Option.some.injEq] at haccess
      rw [← haccess]
      exact (stepOK_read_spec hok).1
  | borrow y h k =>
      simp only [accessedVar, Option.some.injEq] at haccess
      rw [← haccess]
      exact (stepOK_borrow_spec hok).1
  | endBorrow h => simp [accessedVar] at haccess
  | drop y =>
      simp only [accessedVar, Option.some.injEq] at haccess
      rw [← haccess]
      exact (stepOK_drop_spec hok).1
  | enterScope => simp [accessedVar] at haccess
  | exitScope => simp [accessedVar] at haccess

/-- No use after move: in an accepted program, any statement that reads,
consumes, moves from, borrows, or drops a binding can only do so while that
binding is live (and therefore not moved). -/
theorem no_use_after_move {prog : List Stmt} (hcheck : check prog = true)
    {pre post : List Stmt} {stmt : Stmt} {x : Var}
    (hprog : prog = pre ++ stmt :: post)
    (haccess : accessedVar stmt = some x) :
    ∃ s, exec pre initialState = some s ∧
      s.bindings x = .live ∧ s.bindings x ≠ .moved := by
  obtain ⟨s, hs, _⟩ := check_prefix_wf hcheck pre (stmt :: post) hprog
  have hok := check_prefix_step_ok hcheck hprog hs
  have hlive := accessed_live_of_stepOK hok haccess
  refine ⟨s, hs, hlive, ?_⟩
  rw [hlive]
  intro h
  cases h

/-- Preservation alias for one operational step. -/
theorem preservation {s s' : State} {stmt : Stmt}
    (hwf : WF s) (hstep : step s stmt = some s') : WF s' :=
  step_preserves_wf hwf hstep

end Ownership
end Aegir
