/-
Aegir Verified Core — Wave 2 ownership extensions:
non-lexical lifetime (NLL) borrow release after last use (with pinned borrows)
and 16-field partial moves with field-level reinitialization.
-/
import Aegir.Basic

namespace Aegir
namespace Wave2Ownership

/-- Local variable identifiers. -/
abbrev Var := Nat

/-- Struct field identifiers for up to 16 tracked fields. -/
abbrev FieldId := Fin 16

/-- State of an individual struct field. -/
inductive FieldState where
  | uninit
  | live
  | moved
  deriving DecidableEq, Repr

/-- Borrow permissions. -/
inductive BorrowKind where
  | shared
  | mutable
  deriving DecidableEq, Repr

/-- An active borrow. `pinned = true` models borrows that must survive until
lexical scope exit (for example unused/defer-pinned borrows); `pinned = false`
borrows may be released early at their last use. -/
structure Borrow where
  handle : Var
  target : Var
  kind : BorrowKind
  depth : Nat
  pinned : Bool
  deriving DecidableEq, Repr

/-- Ownership and borrow state tracking per-field initialization/move state,
active borrows, and lexical scope depth. -/
structure State where
  fields : Var → FieldId → FieldState
  borrows : List Borrow
  depth : Nat

/-- Imperative statements covering 16-field partial moves, field
reinitialization, whole-value operations, pinned/unpinned borrows, NLL
`lastUse` release, and lexical scopes. -/
inductive Stmt where
  | initStruct (x : Var)
  | readField (x : Var) (f : FieldId)
  | moveField (x : Var) (f : FieldId)
  | reinitField (x : Var) (f : FieldId)
  | readWhole (x : Var)
  | moveWhole (x : Var)
  | borrow (x h : Var) (kind : BorrowKind) (pinned : Bool)
  | lastUse (h : Var)
  | enterScope
  | exitScope
  deriving Repr

/-- Fresh initial state: all fields uninitialized, no active borrows. -/
def initialState : State :=
  { fields := fun _ _ => .uninit, borrows := [], depth := 0 }

/-- All 16 fields of `x` are currently live. -/
def allFieldsLive (s : State) (x : Var) : Prop :=
  ∀ f : FieldId, s.fields x f = .live

/-- All 16 fields of `x` are currently uninitialized. -/
def allFieldsUninit (s : State) (x : Var) : Prop :=
  ∀ f : FieldId, s.fields x f = .uninit

/-- Explicit list of all 16 field identifiers. -/
def allFieldIds : List FieldId :=
  [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]

private theorem mem_allFieldIds : ∀ f : FieldId, f ∈ allFieldIds
  | ⟨0, _⟩ => by simp [allFieldIds]
  | ⟨1, _⟩ => by simp [allFieldIds]
  | ⟨2, _⟩ => by simp [allFieldIds]
  | ⟨3, _⟩ => by simp [allFieldIds]
  | ⟨4, _⟩ => by simp [allFieldIds]
  | ⟨5, _⟩ => by simp [allFieldIds]
  | ⟨6, _⟩ => by simp [allFieldIds]
  | ⟨7, _⟩ => by simp [allFieldIds]
  | ⟨8, _⟩ => by simp [allFieldIds]
  | ⟨9, _⟩ => by simp [allFieldIds]
  | ⟨10, _⟩ => by simp [allFieldIds]
  | ⟨11, _⟩ => by simp [allFieldIds]
  | ⟨12, _⟩ => by simp [allFieldIds]
  | ⟨13, _⟩ => by simp [allFieldIds]
  | ⟨14, _⟩ => by simp [allFieldIds]
  | ⟨15, _⟩ => by simp [allFieldIds]
  | ⟨_ + 16, h⟩ => by omega

/-- Decidable check that all 16 fields of `x` are live. -/
def allFieldsLiveB (s : State) (x : Var) : Bool :=
  allFieldIds.all (fun f => s.fields x f == .live)

/-- Decidable check that all 16 fields of `x` are uninitialized. -/
def allFieldsUninitB (s : State) (x : Var) : Bool :=
  allFieldIds.all (fun f => s.fields x f == .uninit)

theorem allFieldsLiveB_eq_true {s : State} {x : Var} :
    allFieldsLiveB s x = true ↔ allFieldsLive s x := by
  constructor
  · intro h f
    have hf := List.all_eq_true.mp h f (mem_allFieldIds f)
    simpa [beq_iff_eq] using hf
  · intro h
    unfold allFieldsLiveB
    apply List.all_eq_true.mpr
    intro f _
    simp [h f]

theorem allFieldsUninitB_eq_true {s : State} {x : Var} :
    allFieldsUninitB s x = true ↔ allFieldsUninit s x := by
  constructor
  · intro h f
    have hf := List.all_eq_true.mp h f (mem_allFieldIds f)
    simpa [beq_iff_eq] using hf
  · intro h
    unfold allFieldsUninitB
    apply List.all_eq_true.mpr
    intro f _
    simp [h f]

/-- No two distinct active borrows of the same target conflict. -/
def ConflictFree (bs : List Borrow) : Prop :=
  ∀ a ∈ bs, ∀ b ∈ bs,
    a.target = b.target → a.handle ≠ b.handle →
      a.kind = .shared ∧ b.kind = .shared

/-- Active borrow handles are unique. -/
def HandlesUnique (bs : List Borrow) : Prop :=
  ∀ a ∈ bs, ∀ b ∈ bs, a.handle = b.handle → a = b

/-- State well-formedness invariant. -/
structure WF (s : State) : Prop where
  conflictFree : ConflictFree s.borrows
  handlesUnique : HandlesUnique s.borrows
  borrowedLive : ∀ b ∈ s.borrows, allFieldsLive s b.target
  depthBound : ∀ b ∈ s.borrows, b.depth ≤ s.depth

def hasAnyBorrowB (s : State) (x : Var) : Bool :=
  s.borrows.any (fun b => b.target == x)

def hasMutBorrowB (s : State) (x : Var) : Bool :=
  s.borrows.any (fun b => b.target == x && b.kind == .mutable)

def hasHandleB (s : State) (h : Var) : Bool :=
  s.borrows.any (fun b => b.handle == h)

def hasUnpinnedHandleB (s : State) (h : Var) : Bool :=
  s.borrows.any (fun b => b.handle == h && !b.pinned)

theorem no_any_of_hasAnyBorrowB_eq_false {s : State} {x : Var}
    (h : hasAnyBorrowB s x = false) :
    ∀ b ∈ s.borrows, b.target ≠ x := by
  intro b hb htarget
  have ht : hasAnyBorrowB s x = true := by
    simp [hasAnyBorrowB, List.any_eq_true]
    exact ⟨b, hb, htarget⟩
  rw [h] at ht
  exact Bool.noConfusion ht

theorem no_mut_of_hasMutBorrowB_eq_false {s : State} {x : Var}
    (h : hasMutBorrowB s x = false) :
    ∀ b ∈ s.borrows, b.target = x → b.kind ≠ .mutable := by
  intro b hb htarget hkind
  have ht : hasMutBorrowB s x = true := by
    simp [hasMutBorrowB, List.any_eq_true]
    exact ⟨b, hb, htarget, hkind⟩
  rw [h] at ht
  exact Bool.noConfusion ht

theorem no_handle_of_hasHandleB_eq_false {s : State} {h : Var}
    (hh : hasHandleB s h = false) :
    ∀ b ∈ s.borrows, b.handle ≠ h := by
  intro b hb hhandle
  have ht : hasHandleB s h = true := by
    simp [hasHandleB, List.any_eq_true]
    exact ⟨b, hb, hhandle⟩
  rw [hh] at ht
  exact Bool.noConfusion ht

/-- Update all fields of `x` to `st`. -/
def setAllFields (s : State) (x : Var) (st : FieldState) : State :=
  { s with fields := fun y f => if y = x then st else s.fields y f }

/-- Update a single field `(x, f)` to `st`, leaving all sibling fields and
other variables unchanged. -/
def setField (s : State) (x : Var) (f : FieldId) (st : FieldState) : State :=
  { s with
    fields := fun y g =>
      if y = x ∧ g = f then st else s.fields y g }

@[simp] theorem setField_same (s : State) (x : Var) (f : FieldId) (st : FieldState) :
    (setField s x f st).fields x f = st := by
  simp [setField]

theorem setField_sibling (s : State) (x : Var) (f g : FieldId) (st : FieldState)
    (hfg : g ≠ f) :
    (setField s x f st).fields x g = s.fields x g := by
  simp [setField, hfg]

theorem setField_other_var (s : State) (x y : Var) (f g : FieldId) (st : FieldState)
    (hxy : y ≠ x) :
    (setField s x f st).fields y g = s.fields y g := by
  simp [setField, hxy]

theorem WF_initialState : WF initialState := by
  refine ⟨?_, ?_, ?_, ?_⟩ <;> simp [initialState, ConflictFree, HandlesUnique]

theorem WF_setAllFields_live {s : State} {x : Var} (h : WF s) :
    WF (setAllFields s x .live) := by
  refine ⟨h.conflictFree, h.handlesUnique, ?_, h.depthBound⟩
  intro b hb f
  by_cases htx : b.target = x
  · simp [setAllFields, htx]
  · simpa [setAllFields, htx] using h.borrowedLive b hb f

theorem WF_setAllFields_moved_of_noBorrow {s : State} {x : Var}
    (h : WF s) (hno : hasAnyBorrowB s x = false) :
    WF (setAllFields s x .moved) := by
  refine ⟨h.conflictFree, h.handlesUnique, ?_, h.depthBound⟩
  intro b hb f
  have hne : b.target ≠ x := no_any_of_hasAnyBorrowB_eq_false hno b hb
  simpa [setAllFields, hne] using h.borrowedLive b hb f

theorem WF_setField_live {s : State} {x : Var} {f : FieldId} (h : WF s) :
    WF (setField s x f .live) := by
  refine ⟨h.conflictFree, h.handlesUnique, ?_, h.depthBound⟩
  intro b hb g
  by_cases hc : b.target = x ∧ g = f
  · simp [setField, hc]
  · simpa [setField, hc] using h.borrowedLive b hb g

theorem WF_setField_moved_of_noBorrow {s : State} {x : Var} {f : FieldId}
    (h : WF s) (hno : hasAnyBorrowB s x = false) :
    WF (setField s x f .moved) := by
  refine ⟨h.conflictFree, h.handlesUnique, ?_, h.depthBound⟩
  intro b hb g
  have hne : b.target ≠ x := no_any_of_hasAnyBorrowB_eq_false hno b hb
  have hc : ¬ (b.target = x ∧ g = f) := fun hp => hne hp.1
  simpa [setField, hc] using h.borrowedLive b hb g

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
  | .initStruct x => allFieldsUninitB s x && !hasAnyBorrowB s x
  | .readField x f => s.fields x f == .live && !hasMutBorrowB s x
  | .moveField x f => s.fields x f == .live && !hasAnyBorrowB s x
  | .reinitField x f => s.fields x f == .moved && !hasAnyBorrowB s x
  | .readWhole x => allFieldsLiveB s x && !hasMutBorrowB s x
  | .moveWhole x => allFieldsLiveB s x && !hasAnyBorrowB s x
  | .borrow x h k _pinned =>
      allFieldsLiveB s x && allFieldsUninitB s h && !hasHandleB s h &&
        (match k with
         | .shared => !hasMutBorrowB s x
         | .mutable => !hasAnyBorrowB s x)
  | .lastUse h => hasUnpinnedHandleB s h
  | .enterScope => true
  | .exitScope => s.depth != 0

/-- Operational transition of a statement when `stepOK` holds. -/
def applyStmt (s : State) : Stmt → State
  | .initStruct x => setAllFields s x .live
  | .readField _ _ => s
  | .moveField x f => setField s x f .moved
  | .reinitField x f => setField s x f .live
  | .readWhole _ => s
  | .moveWhole x => setAllFields s x .moved
  | .borrow x h k pinned =>
      { s with borrows := s.borrows ++ [⟨h, x, k, s.depth, pinned⟩] }
  | .lastUse h =>
      { s with borrows := s.borrows.filter (fun b => b.handle != h) }
  | .enterScope => { s with depth := s.depth + 1 }
  | .exitScope =>
      let d := s.depth - 1
      { s with
        depth := d
        borrows := s.borrows.filter (fun b => decide (b.depth ≤ d)) }

/-- One operational step, returning `none` if preconditions fail. -/
def step (s : State) (stmt : Stmt) : Option State :=
  if stepOK s stmt then some (applyStmt s stmt) else none

theorem stepOK_moveField_spec {s : State} {x : Var} {f : FieldId}
    (h : stepOK s (.moveField x f) = true) :
    s.fields x f = .live ∧ hasAnyBorrowB s x = false := by
  simpa [stepOK, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq] using h

theorem stepOK_reinitField_spec {s : State} {x : Var} {f : FieldId}
    (h : stepOK s (.reinitField x f) = true) :
    s.fields x f = .moved ∧ hasAnyBorrowB s x = false := by
  simpa [stepOK, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq] using h

theorem stepOK_readField_spec {s : State} {x : Var} {f : FieldId}
    (h : stepOK s (.readField x f) = true) :
    s.fields x f = .live ∧ hasMutBorrowB s x = false := by
  simpa [stepOK, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq] using h

theorem stepOK_readWhole_spec {s : State} {x : Var}
    (h : stepOK s (.readWhole x) = true) :
    allFieldsLive s x ∧ hasMutBorrowB s x = false := by
  simp only [stepOK, Bool.and_eq_true, Bool.not_eq_true'] at h
  exact ⟨allFieldsLiveB_eq_true.mp h.1, h.2⟩

theorem stepOK_moveWhole_spec {s : State} {x : Var}
    (h : stepOK s (.moveWhole x) = true) :
    allFieldsLive s x ∧ hasAnyBorrowB s x = false := by
  simp only [stepOK, Bool.and_eq_true, Bool.not_eq_true'] at h
  exact ⟨allFieldsLiveB_eq_true.mp h.1, h.2⟩

theorem stepOK_borrow_spec {s : State} {x h : Var} {k : BorrowKind} {pinned : Bool}
    (hok : stepOK s (.borrow x h k pinned) = true) :
    allFieldsLive s x ∧ allFieldsUninit s h ∧ hasHandleB s h = false ∧
      (match k with
       | .shared => hasMutBorrowB s x = false
       | .mutable => hasAnyBorrowB s x = false) := by
  cases k with
  | shared =>
      simp only [stepOK, Bool.and_eq_true, Bool.not_eq_true'] at hok
      exact ⟨allFieldsLiveB_eq_true.mp hok.1.1.1,
        allFieldsUninitB_eq_true.mp hok.1.1.2, hok.1.2, hok.2⟩
  | mutable =>
      simp only [stepOK, Bool.and_eq_true, Bool.not_eq_true'] at hok
      exact ⟨allFieldsLiveB_eq_true.mp hok.1.1.1,
        allFieldsUninitB_eq_true.mp hok.1.1.2, hok.1.2, hok.2⟩

theorem applyStmt_preserves_wf {s : State} {stmt : Stmt}
    (hwf : WF s) (hok : stepOK s stmt = true) :
    WF (applyStmt s stmt) := by
  cases stmt with
  | initStruct x =>
      exact WF_setAllFields_live hwf
  | readField _ _ =>
      exact hwf
  | moveField x f =>
      exact WF_setField_moved_of_noBorrow hwf (stepOK_moveField_spec hok).2
  | reinitField x f =>
      exact WF_setField_live hwf
  | readWhole _ =>
      exact hwf
  | moveWhole x =>
      exact WF_setAllFields_moved_of_noBorrow hwf (stepOK_moveWhole_spec hok).2
  | borrow x h k pinned =>
      have hspec := stepOK_borrow_spec hok
      let nb : Borrow := ⟨h, x, k, s.depth, pinned⟩
      change WF { s with borrows := s.borrows ++ [nb] }
      have hcf : ConflictFree (s.borrows ++ [nb]) := by
        apply conflictFree_add hwf.conflictFree
        intro b hb htarget
        cases k with
        | shared =>
            have hnoMut : hasMutBorrowB s x = false := hspec.2.2.2
            constructor
            · intro _
              cases hbk : b.kind with
              | shared => rfl
              | mutable =>
                  exact False.elim
                    ((no_mut_of_hasMutBorrowB_eq_false hnoMut b hb htarget) hbk)
            · intro hc; cases hc
        | mutable =>
            have hnoAny : hasAnyBorrowB s x = false := hspec.2.2.2
            constructor
            · intro hc; cases hc
            · intro _
              exact False.elim
                ((no_any_of_hasAnyBorrowB_eq_false hnoAny b hb) htarget)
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
  | lastUse h =>
      apply WF_of_borrows_subset hwf
      intro b hb
      exact (List.mem_filter.mp hb).1
  | enterScope =>
      refine ⟨hwf.conflictFree, hwf.handlesUnique, hwf.borrowedLive, ?_⟩
      intro b hb
      exact Nat.le_trans (hwf.depthBound b hb) (Nat.le_succ s.depth)
  | exitScope =>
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

/-- Execute a list of statements sequentially. -/
def exec : List Stmt → State → Option State
  | [], s => some s
  | stmt :: rest, s =>
      match step s stmt with
      | some s' => exec rest s'
      | none => none

/-- Executable Wave 2 ownership/borrow checker. -/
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

theorem check_prefix_wf {prog : List Stmt} (hcheck : check prog = true)
    (pre post : List Stmt) (hprog : prog = pre ++ post) :
    ∃ s, exec pre initialState = some s ∧ WF s := by
  obtain ⟨sf, hsf, _⟩ := check_exec hcheck
  rw [hprog, exec_append] at hsf
  cases hp : exec pre initialState with
  | none => simp [hp] at hsf
  | some s => exact ⟨s, rfl, exec_preserves_wf pre initialState s hp WF_initialState⟩

theorem check_prefix_step_ok {prog : List Stmt} (hcheck : check prog = true)
    {pre post : List Stmt} {stmt : Stmt}
    (hprog : prog = pre ++ stmt :: post)
    {s : State} (hs : exec pre initialState = some s) :
    stepOK s stmt = true := by
  obtain ⟨sf, hsf, _⟩ := check_exec hcheck
  rw [hprog, exec_append, hs] at hsf
  simp only [exec] at hsf
  cases hst : step s stmt with
  | none => simp [hst] at hsf
  | some s1 =>
      unfold step at hst
      by_cases hok : stepOK s stmt = true
      · exact hok
      · simp [hok] at hst

/-- Soundness of the Wave 2 executable checker. -/
theorem check_sound {prog : List Stmt} (hcheck : check prog = true) :
    ∃ s, exec prog initialState = some s ∧ s.depth = 0 ∧ WF s := by
  obtain ⟨s, hs, hd⟩ := check_exec hcheck
  exact ⟨s, hs, hd, exec_preserves_wf prog initialState s hs WF_initialState⟩

/-- NLL borrow release after last use preserves state well-formedness, removes
the released handle from active borrows, and is rejected for pinned borrows. -/
theorem nll_release_preserves_wf {s s' : State} {h : Var}
    (hwf : WF s) (hstep : step s (.lastUse h) = some s') :
    WF s' ∧ hasHandleB s' h = false ∧
      (∀ b ∈ s.borrows, b.handle = h → b.pinned = false) := by
  unfold step at hstep
  by_cases hok : stepOK s (.lastUse h) = true
  · rw [if_pos hok] at hstep
    simp only [Option.some.injEq] at hstep
    have hwf' : WF s' := by
      rw [← hstep]
      exact applyStmt_preserves_wf hwf hok
    have hno : hasHandleB s' h = false := by
      rw [← hstep]
      unfold hasHandleB applyStmt
      dsimp only
      cases hval : (s.borrows.filter (fun b => b.handle != h)).any (fun b => b.handle == h) with
      | false => rfl
      | true =>
          exfalso
          rw [List.any_eq_true] at hval
          obtain ⟨b, hb, hbh⟩ := hval
          have hne : (b.handle != h) = true := (List.mem_filter.mp hb).2
          have hbeq : b.handle = h := by simpa [beq_iff_eq] using hbh
          have hne' : b.handle ≠ h := by simpa [bne_iff_ne] using hne
          exact hne' hbeq
    have hpin : ∀ b ∈ s.borrows, b.handle = h → b.pinned = false := by
      intro b hb hbh
      simp only [stepOK, hasUnpinnedHandleB, List.any_eq_true, Bool.and_eq_true,
        beq_iff_eq, Bool.not_eq_true'] at hok
      obtain ⟨c, hc, hch, hcp⟩ := hok
      have hcb : c = b := hwf.handlesUnique c hc b hb (hch.trans hbh.symm)
      rw [← hcb]
      exact hcp
    exact ⟨hwf', hno, hpin⟩
  · rw [if_neg hok] at hstep
    cases hstep

/-- Requirement predicate for value accesses in Wave 2 statements. -/
def accessLiveReq (s : State) : Stmt → Prop
  | .readField x f => s.fields x f = .live ∧ s.fields x f ≠ .moved
  | .moveField x f => s.fields x f = .live ∧ s.fields x f ≠ .moved
  | .readWhole x => allFieldsLive s x
  | .moveWhole x => allFieldsLive s x
  | .borrow x _ _ _ => allFieldsLive s x
  | _ => True

/-- No use after move for both individual fields and whole structs: every
accepted field read/move executes while that field is `.live` (never `.moved`),
and every whole-struct read/move/borrow executes while all 16 fields are live. -/
theorem partial_move_no_use_after_move {prog : List Stmt} (hcheck : check prog = true)
    {pre post : List Stmt} {stmt : Stmt}
    (hprog : prog = pre ++ stmt :: post) :
    ∃ s, exec pre initialState = some s ∧ accessLiveReq s stmt := by
  obtain ⟨s, hs, _⟩ := check_prefix_wf hcheck pre (stmt :: post) hprog
  have hok := check_prefix_step_ok hcheck hprog hs
  refine ⟨s, hs, ?_⟩
  cases stmt with
  | initStruct _ => trivial
  | readField x f =>
      have hl := (stepOK_readField_spec hok).1
      exact ⟨hl, by rw [hl]; decide⟩
  | moveField x f =>
      have hl := (stepOK_moveField_spec hok).1
      exact ⟨hl, by rw [hl]; decide⟩
  | reinitField _ _ => trivial
  | readWhole x => exact (stepOK_readWhole_spec hok).1
  | moveWhole x => exact (stepOK_moveWhole_spec hok).1
  | borrow x h k pinned => exact (stepOK_borrow_spec hok).1
  | lastUse _ => trivial
  | enterScope => trivial
  | exitScope => trivial

/-- Moving one field leaves every distinct sibling field unchanged and safe to
read immediately afterwards. -/
theorem partial_move_sibling_safe {s s' : State} {x : Var} {f g : FieldId}
    (hwf : WF s) (hstep : step s (.moveField x f) = some s')
    (hfg : g ≠ f) (hgLive : s.fields x g = .live) :
    WF s' ∧ s'.fields x g = .live ∧ stepOK s' (.readField x g) = true := by
  unfold step at hstep
  by_cases hok : stepOK s (.moveField x f) = true
  · rw [if_pos hok] at hstep
    simp only [Option.some.injEq] at hstep
    have hnoAny : hasAnyBorrowB s x = false := (stepOK_moveField_spec hok).2
    have hnoMut : hasMutBorrowB s x = false := by
      unfold hasMutBorrowB
      cases hval : s.borrows.any (fun b => b.target == x && b.kind == .mutable) with
      | false => rfl
      | true =>
          exfalso
          rw [List.any_eq_true] at hval
          obtain ⟨b, hb, hcond⟩ := hval
          simp only [Bool.and_eq_true, beq_iff_eq] at hcond
          exact (no_any_of_hasAnyBorrowB_eq_false hnoAny b hb) hcond.1
    rw [← hstep]
    refine ⟨applyStmt_preserves_wf hwf hok, ?_, ?_⟩
    · simp [applyStmt, setField_sibling, hfg, hgLive]
    · simp [stepOK, applyStmt, setField_sibling, hfg, hgLive]
      simpa [hasMutBorrowB, setField] using hnoMut
  · rw [if_neg hok] at hstep
    cases hstep

/-- Field-level reinitialization marks the target field live, preserves every
sibling field, and preserves `WF`. -/
theorem field_reinit_restores_live {s s' : State} {x : Var} {f : FieldId}
    (hwf : WF s) (hstep : step s (.reinitField x f) = some s') :
    WF s' ∧ s'.fields x f = .live ∧
      (∀ g : FieldId, g ≠ f → s'.fields x g = s.fields x g) := by
  unfold step at hstep
  by_cases hok : stepOK s (.reinitField x f) = true
  · rw [if_pos hok] at hstep
    simp only [Option.some.injEq] at hstep
    rw [← hstep]
    refine ⟨applyStmt_preserves_wf hwf hok, ?_, ?_⟩
    · simp [applyStmt]
    · intro g hgf
      simp [applyStmt, setField_sibling, hgf]
  · rw [if_neg hok] at hstep
    cases hstep

/-- In every intermediate state of an accepted program, active borrows never
conflict, handles are unique, and every borrowed struct has all 16 fields live. -/
theorem no_borrow_conflict {prog : List Stmt} (hcheck : check prog = true)
    {pre post : List Stmt} (hprog : prog = pre ++ post) :
    ∃ s, exec pre initialState = some s ∧
      ConflictFree s.borrows ∧ HandlesUnique s.borrows ∧
      (∀ b ∈ s.borrows, allFieldsLive s b.target) := by
  obtain ⟨s, hs, hwf⟩ := check_prefix_wf hcheck pre post hprog
  exact ⟨s, hs, hwf.conflictFree, hwf.handlesUnique, hwf.borrowedLive⟩

end Wave2Ownership
end Aegir
