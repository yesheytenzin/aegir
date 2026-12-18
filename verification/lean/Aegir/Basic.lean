/-
Aegir Verified Core — shared values, types, and trap codes.

This module is the bottom layer of the Lean formalization. It mirrors the
observable scalar values and trap categories of Aegir's verified IR:
64-bit signed integers with checked range, booleans, and explicit traps.
-/
namespace Aegir

/-- Inclusive signed 64-bit integer bounds. -/
def i64Min : Int := -9223372036854775808
def i64Max : Int := 9223372036854775807

/-- The Aegir `i64` domain. -/
def InI64 (n : Int) : Prop := i64Min ≤ n ∧ n ≤ i64Max

/-- Boolean decision procedure for the `i64` domain. -/
instance (n : Int) : Decidable (InI64 n) := by
  unfold InI64
  infer_instance

def inI64 (n : Int) : Bool := decide (InI64 n)

theorem inI64_iff (n : Int) : inI64 n = true ↔ InI64 n := by
  simp [inI64]

/-- A checked 64-bit integer value. Constructing one requires a proof that the
mathematical integer is in range. -/
structure I64 where
  val : Int
  bounded : InI64 val

namespace I64

def zero : I64 := ⟨0, by decide⟩
def one : I64 := ⟨1, by decide⟩

@[simp] theorem bounded_val (x : I64) : InI64 x.val := x.bounded

end I64

instance : Repr I64 where
  reprPrec v _ := repr v.val

instance : ToString I64 where
  toString v := toString v.val

/-- Convert an integer into a checked `I64` when it fits. -/
def mkI64 (n : Int) : Option I64 :=
  if h : InI64 n then some ⟨n, h⟩ else none

@[simp] theorem mkI64_some {n : Int} {h : InI64 n} :
    mkI64 n = some ⟨n, h⟩ := by
  simp [mkI64, h]

theorem mkI64_isSome_iff (n : Int) :
    (mkI64 n).isSome = true ↔ InI64 n := by
  unfold mkI64
  split <;> simp_all

/-- Observable scalar types in core Aegir. -/
inductive Ty where
  | i64
  | bool
  deriving DecidableEq, Repr

/-- Values produced by core expressions, indexed by their type. -/
abbrev ValOf : Ty → Type
  | .i64 => I64
  | .bool => Bool

/-- Runtime traps shared by IR and target-machine semantics. `typeMismatch` is
unreachable for verified/compiled code; it exists so the untyped target stack
semantics is total on all syntactically well-formed instruction lists. -/
inductive Trap where
  | overflow
  | divZero
  | bounds
  | typeMismatch
  deriving DecidableEq, Repr

/-- Checked signed 64-bit arithmetic. -/
def i64Add (a b : I64) : Except Trap I64 :=
  match mkI64 (a.val + b.val) with
  | some v => .ok v
  | none => .error .overflow

def i64Sub (a b : I64) : Except Trap I64 :=
  match mkI64 (a.val - b.val) with
  | some v => .ok v
  | none => .error .overflow

def i64Neg (a : I64) : Except Trap I64 :=
  match mkI64 (-a.val) with
  | some v => .ok v
  | none => .error .overflow

def i64Mul (a b : I64) : Except Trap I64 :=
  match mkI64 (a.val * b.val) with
  | some v => .ok v
  | none => .error .overflow

/-- Absolute value as an `Int` helper. -/
def absInt (a : Int) : Int := if a < 0 then -a else a

/-- Truncating integer division (toward zero), matching C/Aegir semantics. -/
def truncDiv (a b : Int) : Int :=
  let q := Int.ediv (absInt a) (absInt b)
  if (a < 0) = (b < 0) then q else -q

/-- Truncating integer remainder with the sign of the dividend. -/
def truncMod (a b : Int) : Int := a - truncDiv a b * b

/-- Checked division with Aegir/C semantics: truncation toward zero, trap on a
zero divisor, and trap on `i64Min / -1`. -/
def i64Div (a b : I64) : Except Trap I64 :=
  if b.val = 0 then
    .error .divZero
  else
    match mkI64 (truncDiv a.val b.val) with
    | some v => .ok v
    | none => .error .overflow

/-- Checked remainder with the sign of the dividend. -/
def i64Mod (a b : I64) : Except Trap I64 :=
  if b.val = 0 then
    .error .divZero
  else
    match mkI64 (truncMod a.val b.val) with
    | some v => .ok v
    | none => .error .overflow

/-- Core array read helper. The checked semantics guards the index before
calling this; the unchecked semantics is justified by a bounds certificate. -/
def arrayRead (arr : Array I64) (i : I64) : I64 :=
  arr.getD i.val.toNat I64.zero

/-- Result combinators used by the proof-carrying certificate checker. -/
def Except.mapOk {α β : Type} (f : α → β) : Except Trap α → Except Trap β
  | .ok a => .ok (f a)
  | .error t => .error t

end Aegir
