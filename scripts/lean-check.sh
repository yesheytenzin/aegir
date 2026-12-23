#!/bin/sh
# Build and audit the Lean 4 verified Aegir core.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$ROOT/verification/lean"

LAKE=${LAKE:-lake}
if ! command -v "$LAKE" >/dev/null 2>&1; then
    if [ -x "$HOME/.elan/bin/lake" ]; then
        LAKE="$HOME/.elan/bin/lake"
        PATH="$HOME/.elan/bin:$PATH"
        export PATH
    else
        echo "lean-check: Lean 4 toolchain not found (install elan/lake or set LAKE)" >&2
        echo "lean-check: see verification/lean/README.md" >&2
        exit 2
    fi
fi

# Reject proof escapes in the source before building.
if grep -RInE '(^|[^[:alnum:]_])(sorry|admit|axiom)([^[:alnum:]_]|$)' Aegir Aegir.lean; then
    echo "lean-check: forbidden proof escape (sorry/admit/axiom) in Lean sources" >&2
    exit 1
fi

out=$("$LAKE" build 2>&1) || {
    printf '%s\n' "$out"
    exit 1
}
printf '%s\n' "$out"

audit=$("$LAKE" env lean Aegir/Audit.lean 2>&1) || {
    printf '%s\n' "$audit"
    exit 1
}
printf '%s\n' "$audit"

if printf '%s\n' "$audit" | grep -q "sorryAx"; then
    echo "lean-check: audit found sorryAx" >&2
    exit 1
fi

bad=$(printf '%s\n' "$audit" | grep "depends on axioms" | grep -vE "depends on axioms: \[(propext|Quot\.sound|Classical\.choice)(, (propext|Quot\.sound|Classical\.choice))*\]" || true)
if [ -n "$bad" ]; then
    echo "lean-check: unexpected axioms used:" >&2
    printf '%s\n' "$bad" >&2
    exit 1
fi

for theorem_name in \
    compile_sound compile_fold_sound fold_sound rangeI_sound \
    checkBounds_sound range_cert_sound arrGet_elide_sound \
    StackVerify.verify_sound StackVerify.preservation \
    StackVerify.progress StackVerify.verify_no_typeMismatch \
    Ownership.check_sound Ownership.no_use_after_move \
    Ownership.no_borrow_conflict Ownership.mut_borrow_unique \
    Ownership.preservation \
    Wave2Ownership.check_sound Wave2Ownership.nll_release_preserves_wf \
    Wave2Ownership.partial_move_no_use_after_move \
    Wave2Ownership.partial_move_sibling_safe \
    Wave2Ownership.field_reinit_restores_live \
    Wave2Ownership.no_borrow_conflict \
    Wave2Optimize.refine_and_or_not_sound \
    Wave2Optimize.and_false_unsound_counterexample \
    Wave2Optimize.branch_fold_sound \
    Wave2Optimize.phi_const_sound \
    Wave2Optimize.licm_hoist_sound \
    Wave2Optimize.sroa_sound \
    Wave2Optimize.verify_cert_sound; do
    if ! printf '%s\n' "$audit" | grep -q "'Aegir.$theorem_name'"; then
        echo "lean-check: missing axiom audit for $theorem_name" >&2
        exit 1
    fi
done

echo "lean-check: OK (no sorry/admit/custom axioms; standard Lean axioms only)"
