# Aegir optimizer and verified check elision

The normative rules for the optimizer are in
[`spec/runtime.md` §12.3](../../spec/runtime.md). This page records the
implementation, analyses, assumptions, and verification strategy in
[`src/ir/optimize.c`](../../src/ir/optimize.c) and
[`src/ir/analyze.c`](../../src/ir/analyze.c).

## Pipeline

`optimize_module_ex(mod, opt_level, check_elision, enable_inlining, &stats,
&err)` (and the compatibility wrapper `optimize_module`, which enables
inlining) runs this deterministic pipeline over the typed, verified bytecode
module:

1. **Input verification:** `bc_verify` on the incoming module.
2. **Reachability cleanup:** run the DCE pass over every defined function and
   verify. Keeping only reachable CFG blocks prevents unreachable trap blocks
   from creating stack-depth joins when a callee is inlined.
3. **Small-function inlining:** up to three module rounds. Direct `BC_CALL`
   sites to non-extern, non-recursive callees with at most 64 instructions and
   32 locals are inlined when the caller stays within 4096 instructions and 512
   locals. Locals are appended and remapped; jumps are patched; callee returns
   become jumps to the continuation. `--trap-frames` builds disable inlining so
   trap reports retain exact function frames (VM/reference parity). The module
   is verified after every round.
4. **Per-function verified rounds (at most 8):**
   * **Peephole** (`pass_peephole`): constant folding (with overflow-preserving
     checks), push/pop removal, NOP removal, and identity/annihilator elision
     (`x + 0`, `x - 0`, `x * 1`, `x / 1`, `x * 0`, `x % 1`).
   * `bc_verify`.
   * **DCE** (`pass_dce`): reachability from pc 0, removal of unreachable/NOP
     instructions, and jump remapping.
   * `bc_verify`.
   * **Local copy/constant forwarding and scalar replacement**
     (`pass_local_copy`): within straight-line regions, forwards scalar
     constants and copies through local slots, removes `load; pop`,
     self-copies, and self-stores, and resets at branch targets, joins, calls,
     references, and stores. This is conservative register-like replacement of
     scalar locals; aggregates are handled by the C compiler.
   * `bc_verify`.
   * **Proof-backed check elision** (`pass_check_elision`, disabled by
     `--no-check-elision`): asks `bc_analyze_checks` for proven-safe sites and
     rewrites them to unchecked IR forms (see below).
   * `bc_verify`.
   Rounds stop when neither code length nor any optimizer counter changed.
5. **Final verification:** `bc_verify` on the optimized module.

`opt_level <= 0` is a no-op after front-end verification in the driver.
`-O1`/`-O2` run the pipeline; `-O2` is the default for `lang build` and
`--release`. `-O3` runs the same verified front-end passes and only raises the
host C compiler flag to `-O3`.

## Range/flow analysis (`src/ir/analyze.c`)

`bc_analyze_checks(mod, fn, &flags, &err)` computes per-instruction proof bits
for one function:

* **Domain:** signed/unsigned integer intervals for local slots and stack
  values; comparisons carry a refinement fact (`op`, operand intervals, and
  operand local-origin/version when the value came from a local load).
* **Control flow:** a worklist over the verified CFG with join/widening.
  Branch edges refine intervals on `lt`/`le`/`gt`/`ge`/`eq`/`ne`; infeasible
  edges are dropped. Intervals are clamped to the operand type. Memory/alias
  updates from references remain conservative: locals referenced by `&`/`&mut`
  (`BC_MAKE_REF`) or reference parameters are marked escaped and stay at full
  type range; builtins/calls also never refine through escaped state.
* **Transfer functions:** constant pushes, loads/stores, casts, arithmetic,
  comparisons, arrays (including fixed-length index bounds), structs/enums,
  calls/builtins, spawn, contracts, slot operations, and returns.
* **Proof bits:**
  * `BC_PROOF_OVERFLOW` for signed `neg`/`add`/`sub`/`mul` whose operand
    intervals guarantee the mathematical result is in range (computed with
    overflow-checked bounds; no unsafe wrapping is assumed).
  * `BC_PROOF_DIV` for `div`/`mod` whose divisor interval excludes zero and,
    for signed operations, cannot pair `min / -1` or `min % -1`.
  * `BC_PROOF_BOUNDS` for fixed-array `array_get`/`array_set_local` whose
    index interval proves `0 <= i < array_len`.
* **Limits:** functions over 128 locals, 64 stack slots, or 2,000,000
  state-value cells are skipped (no proofs), and long fixpoint iterations drop
  all proof bits for that function so compile time stays bounded. Skipped
  functions keep every runtime check.

### Proof-carrying IR and verifier checks

Elided arithmetic/division uses the `BC_OPF_NOCHECK` operand flag on the
original instruction. Elided fixed-array accesses use the dedicated
`BC_ARRAY_GET_NC` and `BC_ARRAY_SET_LOCAL_NC` opcodes (still typed by the
array `TypeId`). The opcode names are appended to bytecode v6; existing opcode
numbers and encoded module layout are unchanged.

`bc_verify` does not trust the flag: whenever a function contains any flagged
instruction or `*_NC` array opcode, it re-runs `bc_analyze_checks` on the
function and requires the matching proof bit at that program counter. Missing
or forged proofs fail verification with an internal `E0000` (`"unproven check
elision"`), so the C emitter and VM only execute verified elisions. The VM
still performs its checked operation for defense in depth; the C emitter emits
the unchecked form, using defined unsigned wrapping for signed `neg`/`add`/
`sub`/`mul` and direct `/`/`%` only after the verifier has accepted the
nonzero/`min / -1` proof. Unproven overflow, division, and bounds operations
retain their checked helpers/traps (`R0001`/`R0002`/`R0010`).

Inlining preserves traps and contracts: trap instructions are never moved
past observable operations, `BC_TRAP_INTERNAL` discards the operand stack (it
is terminal), and `--trap-frames` builds skip inlining to keep exact stack
frames. The verifier permits reference-typed locals created by inlining
(source sema still rejects user-declared reference locals with `E0327`).

`lang build --emit=proof` exposes the verified elisions as a deterministic,
content-hashed JSON certificate (`src/ir/proof.c`). After the final `bc_verify`,
the emitter re-runs `bc_analyze_checks` for each function and refuses to emit
if any elided `*_NC`/`BC_OPF_NOCHECK` instruction lacks its required proof bit.
The certificate records compiler/IR identity, the SHA-256 of the encoded
optimized module, optimization settings, summary counts, and each elided site
(function, pc, emitted and checked opcode, proof class, elision mechanism,
operand, source line/column). It never invokes `cc` or creates temporary
binaries; `-O0`/`--no-check-elision` produce a valid zero-site certificate.

### Per-function statistics

`OptStats` reports module totals (`inlined`, `folded`, `elided`, `removed`,
`overflow_elided`, `div_elided`, `bounds_elided`, `copies_removed`,
`scalar_replaced`). Each `BcFunction` records the same counters under
`opt_*`; `lang build -v` prints `optimizer: fn=<name> ...` lines to stderr
(never to stdout or `--json -v` timings JSON). These counters account for
removed checks and are checked by unit, conformance, property, and golden
tests.

## C emitter quality and runtime lowering

The default release backend remains the C emitter (`src/codegen/emit_c.c`)
compiled by the host C compiler. Recent lowering improvements:

* **Direct scalar slot stride:** `RtBuf` reserves 16 bytes per capacity slot,
  while generated accesses use `sizeof(T)` as the stride (`8` for `i64`, `4`
  for `i32`, `1` for `bool`, `16` for `str`). Scalar collections therefore use
  compact 8-byte (or smaller) strides within the reserved capacity; `Vec[str]`
  and `Map[str, ...]` keys remain correct with 16-byte `str` slots.
* **Lazy zeroing:** `rt_buf_reserve` allocates new storage with the runtime's
  default `calloc` zero path (or hook + zeroing when a custom allocator hook is
  installed) instead of a separate `malloc` + memset pass, and copies old
  slots on growth.
* **Combined bounds checks:** `rt_buf_get_fast`/`rt_buf_set_fast` use one
  unsigned comparison (`(uint64_t)index >= cap`) and rely on the maintained
  invariant `cap > 0 => slots != NULL`; null/destination/size checks are
  compile-time folded for generated slot operations. `vec_get` uses an
  equivalent early `len <= 0` check plus unsigned `index >= len` compare.
* **Option/copy overhead:** inlining plus local forwarding exposes `Option`
  tags/payloads and small wrapper functions to the C compiler; `vec_push` uses
  a local `len`/`cap` fast path whose signed `len + 1` is proven non-overflowing
  and emitted as unsigned wrap. `vec_get` avoids constructing an out-of-range
  copy on the fast path.
* **GCC codegen pragma:** generated C emits a guarded
  `#pragma GCC optimize ("no-if-conversion", "no-unroll-loops")` for GCC (not
  Clang), keeping tight control-flow guards as branches where conditional
  moves lengthen dependency chains. Other C11 compilers ignore the guarded
  block; the generated C outside the pragma is standard C11.

## Verification gates

* `make unit` covers layout/bytecode/verifier rules, optimizer folding,
  identity/overflow/division/bounds elision, trap preservation, inlining,
  `--no-check-elision`, malicious/forged proof flags rejected by the
  verifier, deterministic IR/C output, and VM execution results.
* Golden IR/C snapshots include `tests/golden/inputs/optimizer_checks.agr`
  (inlining + proof flags + `array_get_nc`) as well as the existing hello and
  `-O0` arithmetic snapshots.
* `tests/conformance/optimizer/check_elision.agr` runs under VM, reference
  interpreter, and native `-O2` parity; the full conformance and 10-seed
  property suites cover trap behavior and randomized programs across all
  three engines.
* `make bench` enforces transitional regression ceilings and compile budgets;
  `make bench-strict` enforces the C `-O2` and Rust `-O` production runtime
  targets.

## Limits and deferred work

The optimizer remains a bounded, deterministic stack-machine CFG optimizer
rather than a full SSA/global optimizer: there is no loop-invariant code
motion, global value numbering, auto-vectorization, cross-function inlining
beyond the small-function threshold, or general slot-capacity proof analysis
across aggregate/alias state (slot accesses keep checked runtime helpers).
Slot-bounds proofs are limited to fixed arrays; runtime slot buffers remain
capacity-checked. The optional heavier backend/PGO/LTO tiering design is
documented in [`backend-tiering.md`](backend-tiering.md); LLVM is not part of
the default build path.
