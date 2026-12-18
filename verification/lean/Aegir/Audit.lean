/-
Axiom audit for the verified core theorems. The build script
`scripts/check-lean.sh` verifies that no `sorryAx` appears and that only the
standard Lean axioms are used (if any).
-/
import Aegir.IR
import Aegir.Machine
import Aegir.Optimize
import Aegir.Certificate
import Aegir.StackVerify
import Aegir.Ownership

#print axioms Aegir.compile_sound
#print axioms Aegir.compile_fold_sound
#print axioms Aegir.fold_sound
#print axioms Aegir.rangeI_sound
#print axioms Aegir.checkBounds_sound
#print axioms Aegir.range_cert_sound
#print axioms Aegir.arrGet_elide_sound
#print axioms Aegir.StackVerify.verify_sound
#print axioms Aegir.StackVerify.preservation
#print axioms Aegir.StackVerify.progress
#print axioms Aegir.StackVerify.verify_no_typeMismatch
#print axioms Aegir.Ownership.check_sound
#print axioms Aegir.Ownership.no_use_after_move
#print axioms Aegir.Ownership.no_borrow_conflict
#print axioms Aegir.Ownership.mut_borrow_unique
#print axioms Aegir.Ownership.preservation
