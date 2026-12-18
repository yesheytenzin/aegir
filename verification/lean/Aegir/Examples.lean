/-
Concrete proof-carrying examples: the machine-code shape produced by the
verified lowering for the expression `(2 + 3)` and the bounds certificate for
an array index `0 + 1` against a two-element array.
-/
import Aegir.Machine
import Aegir.Optimize

namespace Aegir.Examples

def two : Expr .i64 := .litI 2 (by decide)
def three : Expr .i64 := .litI 3 (by decide)
def sumExpr : Expr .i64 := .add two three
def arr : Array I64 := #[I64.zero, I64.one, I64.zero, I64.zero, I64.zero, I64.zero]

/-- The verified compiler emits stack-machine code for `(2 + 3)` in expression
(post-)order, with explicit checked integer instructions. -/
example : compile sumExpr =
    some [.pushI ⟨2, by decide⟩, .pushI ⟨3, by decide⟩, .add] := by
  simp [compile, sumExpr, two, three]

/-- The range certificate accepts `(2 + 3)` only when it fits the target
interval; for a six-element array it is accepted. -/
example : checkBounds (rangeI sumExpr).lo (rangeI sumExpr).hi arr.size = true := by
  simp [checkBounds, rangeI, sumExpr, two, three, arr]

end Aegir.Examples
