# Aegir M2 optimizer notes

The normative rules for the M2 optimizer are in
[`spec/runtime.md` §12.3](../../spec/runtime.md). This page records the
implementation, assumptions, and verification strategy in
[`src/ir/optimize.c`](../../src/ir/optimize.c).

## Pipeline

`optimize_module(mod, opt_level, check_elision, &stats, &err)`:

1. Runs `bc_verify` on the input module.
2. For each defined (non-extern) function, repeats up to 8 rounds:
   * **Peephole pass** (`pass_peephole`): constant folding, push/pop removal,
     NOP removal, and optional identity check elision. Jump-target indices are
     marked so rewrites never enter the middle of a multi-instruction pattern;
     all jump operands are remapped to the rebuilt instruction array.
   * `bc_verify` on the module.
   * **DCE pass** (`pass_dce`): reachability from pc 0 following jumps and
     fallthrough, dropping unreachable instructions/NOPs and remapping jumps.
   * `bc_verify` on the module.
   Stops when neither instruction count nor removed-count changes.
3. Final `bc_verify`; returns `OptStats {folded, elided, removed}`.

`opt_level <= 0` is a no-op after front-end verification is done by the driver.
`-O1`/`-O2` run the pipeline; `-O2` is the default for `lang build` and
`--release`. `-O3` runs the same verified front-end passes and only raises the
host C compiler flag to `-O3` (no unverified/unsafe front-end passes).

## Pass assumptions and proofs

### Constant folding

* **Assumption:** folding a unary/binary/cast/compare over two adjacent
  constant `push_*` instructions is equivalent to executing them at runtime.
* **Trap preservation:** signed add/sub/mul folding uses `__builtin_*_overflow`
  and only replaces the sequence when the mathematical result is in range;
  signed/unsigned div/mod only folds when the divisor is nonzero and (for
  signed) not `min / -1`/`min % -1`. Otherwise the original instructions are
  kept so the runtime trap occurs exactly as before. `BC_PUSH_I32` constants
  are emitted sign-extended 64-bit bit patterns matching the verifier's
  `i32` range check.
* **Control flow:** patterns require that none of the consuming instructions
  (or intermediate pushes) is a jump target, so no branch can observe a
  partially folded stack. If the first instruction is a target, jump mapping
  points to the replacement push (same stack effect +1), which is valid.

### Dead code and push/pop elimination

* Unreachable instructions cannot affect observable output/traps/diagnostics;
  removing them is semantics-preserving. Jump targets are restricted to
  reachable instructions from reachable jumps: an unreachable target cannot
  be reached from the entry, so mapping/deletion is safe.
* `push const; pop` has no side effect beyond computing a constant; removing
  both preserves stack state and cannot remove a trap (constants never trap).
* `BC_NOP` has no observable effect.

### Identity check elision (`--no-check-elision` disables)

| Sequence | Rewrite | Proof |
|---|---|---|
| `x + 0`, `x - 0` (same integer type) | remove `push 0; op` | exact identity, no possible overflow |
| `x * 1`, `x / 1` | remove `push 1; op` | exact identity; divisor `1` cannot be zero or `min / -1` |
| `x * 0` | `pop x; push 0` | annihilator; `0` has no overflow; stack effect same |
| `x % 1` | `pop x; push 0` | divisor `1` cannot trap; remainder is `0` |

`x / 0`, `x % 0`, signed `x / -1`, signed `x % -1` are **never** elided (they
may trap `R0001`/`R0002`). The unit test suite verifies both an elided
identity and preserved `1 / 0` trap, and conformance tests run with elision
enabled and disabled.

## Limits / deferred

The M2 optimizer does not perform inlining, loop-invariant code motion,
auto-vectorization, type/range propagation beyond constant folding, or global
alias analysis. The system C compiler handles local optimization; generated C
uses direct typed locals/stack slots, inline runtime helpers, and simple
control flow to avoid defeating it. Incremental/package caches, SMT-backed
proof elision, and aggressive `-O3` passes are deferred.

## Verification gates

* Verifier before/after every pass (`bc_verify`), including unit tests with
  malformed/trap-preserving IR.
* Host unit tests in `tests/unit/test_core.c` for folding, elision, trap
  preservation, and deterministic IR/C output.
* Golden IR/C snapshots in `tests/golden/`.
* Full conformance suite runs under VM, reference interpreter, and native
  `-O2` (with elision) and native `-O0` parity through `make test`/unit tests.
* Benchmarks (`make bench --check --compile`) enforce transitional runtime
  regression ceilings and compile-time budgets, report remaining strict-target
  gaps, and `make bench-strict` enforces the production C/Rust runtime targets.
