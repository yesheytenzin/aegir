/-
Axiom audit for the verified core theorems. The build script
`scripts/check-lean.sh` verifies that no `sorryAx` appears and that only the
standard Lean axioms are used (if any).
-/
import Aegir.IR
import Aegir.Machine
import Aegir.Optimize
import Aegir.Certificate

#print axioms Aegir.compile_sound
#print axioms Aegir.compile_fold_sound
#print axioms Aegir.fold_sound
#print axioms Aegir.rangeI_sound
#print axioms Aegir.checkBounds_sound
#print axioms Aegir.range_cert_sound
#print axioms Aegir.arrGet_elide_sound
