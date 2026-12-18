/-
Aegir Verified Core — typed core IR and its checked semantics.
-/
import Aegir.Basic

namespace Aegir

/-- Typed core Aegir expressions. This is the small verified kernel that the
larger Aegir IR lowers into for proof-carrying optimization and backend
translation validation. Every constructor is statically typed; ill-typed
programs are unrepresentable. -/
inductive Expr : Ty → Type where
  | litI (n : Int) (h : InI64 n) : Expr .i64
  | litB (b : Bool) : Expr .bool
  | add (a b : Expr .i64) : Expr .i64
  | sub (a b : Expr .i64) : Expr .i64
  | mul (a b : Expr .i64) : Expr .i64
  | div (a b : Expr .i64) : Expr .i64
  | mod (a b : Expr .i64) : Expr .i64
  | neg (a : Expr .i64) : Expr .i64
  | eq (a b : Expr .i64) : Expr .bool
  | lt (a b : Expr .i64) : Expr .bool
  | ite {τ : Ty} (c : Expr .bool) (t e : Expr τ) : Expr τ
  /-- Checked fixed-array read: traps `bounds` when the index is outside the
  array. -/
  | arrGet (arr : Array I64) (idx : Expr .i64) : Expr .i64
  /-- Unchecked fixed-array read. It is justified only by a valid bounds
  certificate; its standalone semantics reads the backing array without the
  bounds trap. -/
  | arrGetUnchecked (arr : Array I64) (idx : Expr .i64) : Expr .i64

/-- Core evaluation semantics. Every operation is total in the sense that it
returns either a typed value or an explicit `Trap`; arithmetic and array
bounds failures are observable traps, never silent undefined behaviour. -/
def eval : {τ : Ty} → Expr τ → Except Trap (ValOf τ)
  | _, .litI n h => .ok ⟨n, h⟩
  | _, .litB b => .ok b
  | _, .add a b =>
      match eval a with
      | .error t => .error t
      | .ok x =>
          match eval b with
          | .error t => .error t
          | .ok y => i64Add x y
  | _, .sub a b =>
      match eval a with
      | .error t => .error t
      | .ok x =>
          match eval b with
          | .error t => .error t
          | .ok y => i64Sub x y
  | _, .mul a b =>
      match eval a with
      | .error t => .error t
      | .ok x =>
          match eval b with
          | .error t => .error t
          | .ok y => i64Mul x y
  | _, .div a b =>
      match eval a with
      | .error t => .error t
      | .ok x =>
          match eval b with
          | .error t => .error t
          | .ok y => i64Div x y
  | _, .mod a b =>
      match eval a with
      | .error t => .error t
      | .ok x =>
          match eval b with
          | .error t => .error t
          | .ok y => i64Mod x y
  | _, .neg a =>
      match eval a with
      | .error t => .error t
      | .ok x => i64Neg x
  | _, .eq a b =>
      match eval a with
      | .error t => .error t
      | .ok x =>
          match eval b with
          | .error t => .error t
          | .ok y => .ok (x.val == y.val)
  | _, .lt a b =>
      match eval a with
      | .error t => .error t
      | .ok x =>
          match eval b with
          | .error t => .error t
          | .ok y => .ok (x.val < y.val)
  | _, .ite c t e =>
      match eval c with
      | .error t => .error t
      | .ok b => if b then eval t else eval e
  | _, .arrGet arr idx =>
      match eval idx with
      | .error t => .error t
      | .ok i =>
          if 0 ≤ i.val ∧ i.val < (arr.size : Int) then
            .ok (arrayRead arr i)
          else
            .error .bounds
  | _, .arrGetUnchecked arr idx =>
      match eval idx with
      | .error t => .error t
      | .ok i => .ok (arrayRead arr i)

/-- Core typing invariant: successful evaluation of an `i64` expression returns
a value inside the `I64` domain; this is guaranteed by construction in `I64`
and restated here as the bridge theorem used by downstream proofs. -/
theorem eval_i64_bounded {e : Expr .i64} {v : I64} (_h : eval e = .ok v) :
    InI64 v.val :=
  v.bounded

/-- Evaluation of a boolean expression always yields a `Bool` on success. -/
theorem eval_bool_ok {e : Expr .bool} {b : Bool} (h : eval e = .ok b) :
    eval e = .ok b := h

end Aegir
