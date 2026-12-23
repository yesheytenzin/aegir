# Aegir optimizer and verified check elision

The normative rules for the optimizer are in
[`spec/runtime.md` §12.3](../../spec/runtime.md). This page records the
implementation, analyses, assumptions, and verification strategy in
[`src/ir/optimize.c`](../../src/ir/optimize.c),
[`src/ir/cfg.c`](../../src/ir/cfg.c), and
[`src/ir/analyze.c`](../../src/ir/analyze.c).

## Pipeline

`optimize_module_ex(mod, opt_level, check_elision, enable_inlining, &stats,
&err)` (and the compatibility wrapper `optimize_module`, which enables
inlining) runs this deterministic pipeline over the typed, verified bytecode
module:

1. **Input verification:** `bc_verify` on the incoming module.
2. **Reachability cleanup:** run the DCE pass over every defined function and
   verify before/after the pass. Keeping only reachable CFG blocks prevents
   unreachable trap blocks from creating stack-depth joins when a callee is
   inlined.
3. **Small-function inlining:** up to three module rounds. Direct `BC_CALL`
   sites to non-extern, non-recursive callees with at most 64 instructions and
   32 locals are inlined when the caller stays within 4096 instructions and 512
   locals. Locals are appended and remapped; jumps are patched; callee returns
   become jumps to the continuation. `--trap-frames` builds disable inlining so
   trap reports retain exact function frames (VM/reference parity). The module
   is verified before and after every round.
4. **Scalar replacement of aggregates** (`pass_sroa`): runs once after
   inlining and before the fixpoint loop (verified before/after). Replaces
   non-parameter, non-escaping local structs (`1..16` scalar fields, no
   `make_ref`/`make_slice`/`array_set_local*`/`exc_take`, every store preceded
   by `struct_new`/`zero` of the struct type, every load followed by
   `field_get`/`pop`, definite initialization verified by forward CFG dataflow,
   at least one `struct_new; store`, and within `IR_SSA_MAX_LOCALS`) with
   per-field scalar locals. `struct_new; store` lowers to reverse-order field
   stores; `zero; store` lowers to per-field `zero; store`; `load; field_get`
   lowers to a field load; `load; pop` is deleted; and `field_set_local`
   lowers to a field store. Counts are recorded in `scalar_replaced`.
5. **Verified module rounds (at most 8):** each pass runs over every defined
   function (skipping exception-capable functions) and the whole module is
   verified before and after the pass. A verification failure returns false
   with an error naming the phase, pass, and function; the driver (and package
   artifact builder) aborts with `E0000` and emits no artifact.
   * **Peephole** (`pass_peephole`): constant folding (with overflow- and
     invalid-shift-count-preserving checks) for integer and IEEE float
     arithmetic/bitwise/shift/unary/cast/comparison operations, including
     boolean equality folding, push/pop removal, NOP removal, and integer
     identity/annihilator elision (`x + 0`, `x - 0`, `x * 1`, `x / 1`,
     `x * 0`, `x % 1`). Float constants are folded with the same
     round-to-nearest-even, canonical NaN, signed-zero, and non-trapping
     division-by-zero helpers as runtime execution; float identities are
     never elided. Two literal string pushes compared with `eq_str`/`ne_str`/
     `lt_str`/`le_str`/`gt_str`/`ge_str` fold to a `push_bool` using the same
     bytewise unsigned lexicographic comparison as runtime; a literal string
     push, constant `i64` index, and `str_get` fold to `push_i32` only when
     the index is in range, so out-of-range literal indexing retains its
     `R0011` trap. A scalar or literal `str` constant push followed by `str_from`
     folds to a module `push_str` using `rt_format_*`/`rt_format_spec_*`
     canonical or formatted/padded text (including packed format specifiers);
     two literal
     `push_str` operands followed by `call_builtin str_concat` fold to one
     `push_str` only when the combined length is `<= 65,535` bytes (larger
     concatenations are never folded so their `R0013` bound trap remains).
     Interpolated literals with no placeholder expressions lower directly to a
     single static `push_str` with no formatting or allocation opcodes.
   * **DCE** (`pass_dce`): reachability from pc 0, removal of unreachable/NOP
     instructions, and jump remapping.
   * **Local copy/constant forwarding and scalar replacement**
     (`pass_local_copy`): within straight-line regions, forwards scalar
     constants and copies through local slots, removes `load; pop`,
     self-copies, and self-stores, and resets at branch targets, joins, calls,
     references, and stores (including local struct-field and array-element
     mutations). This is conservative register-like replacement of scalar
     locals; aggregates are handled by `pass_sroa` and the C compiler.
   * **SSA/CFG constant propagation, copy propagation, and transitive DSE**
     (`pass_ssa_cfg`, `src/ir/cfg.c`): builds and validates the CFG/SSA view
     of each defined function (basic blocks, predecessor/successor edges,
     reverse postorder, immediate dominators, natural loops, SSA versions/
     phis/use counts for non-escaped scalar Copy locals). Loads whose reaching
     SSA version is a constant directly, through copy chains, or across
     uniform phi inputs are rewritten to equivalent constant pushes with the
     load's source span. Copy propagation follows `copy_valid` chains (with a
     cycle guard) and rewrites `load y` to `load root_slot` when the root
     local has matching type and holds `root_v` at the load site
     (`copies_removed`). Liveness is seeded from reachable `load` use versions
     and propagated backward through reachable phis so dead phi webs become
     eligible for elimination. For any dead SSA `store`, a stack-neutral slice
     of strictly pure, unconditionally non-trapping producer ops within the
     same basic block (`nop`, constant pushes, `load`, `not_bool`, `bitnot_*`,
     `neg_f*`, `cast`, `slice_len`, wrapping `add/sub/mul_u*`, bitwise
     `and/or/xor_*`, float `add/sub/mul/div_f*`, and comparisons) is deleted
     with jump-target remapping (`dead_stores`). Trapping ops are never sliced.
     After each sub-phase that mutates bytecode, the CFG/SSA view is rebuilt
     and re-validated.
   * **Dominator-scoped GVN** (`pass_ssa_gvn`): performs an iterative
     dominator-tree DFS over reachable blocks, matching pure non-trapping 1-op
     (`arg0; unop`) and 2-op (`arg0; arg1; binop`, canonicalizing commutative
     integer/bool/str ops) expressions over constants or SSA-eligible `load`s.
     When a dominating `(holder_slot, holder_ver)` exists with matching type
     and live version at the site, the expression is replaced with
     `load holder_slot` (`copies_removed`) with jump-target remapping.
   * **Loop-invariant code motion** (`pass_licm`): iterates `cfg.loops`
     innermost-first, requiring a unique reachable preheader `pre` with
     `pre->nsucc == 1 && pre->succ[0].target == header` and remaining within
     `IR_SSA_MAX_LOCALS` (128). Hoists unconditionally pure non-trapping
     slices of length `>= 2` whose every `load` is SSA-eligible and matches
     `ssa.blocks[pre].exit_vers[ei]`. Inserts `[slice]; store tmp` before
     `pre->end_pc` when `pre` ends in `jmp` to the header, or right after
     `pre->end_pc` on fallthrough (keeping jumps targeting `header->start_pc`
     pointing past the hoisted code), replaces the in-loop slice with
     `load tmp`, and increments `elided`.
   Rounds stop when neither code length nor any optimizer counter changed.
6. **Proof-backed check elision** (`pass_check_elision`, disabled by
   `--no-check-elision`): runs once after the fixpoint loop (verified
   before/after), asking `bc_analyze_checks` for proven-safe sites on the
   final optimized IR and rewriting them to unchecked IR forms (see below).
7. **Final verification:** `bc_verify` on the optimized module.

`opt_level <= 0` is a no-op after front-end verification in the driver.
`-O1`/`-O2` run the pipeline; `-O2` is the default for `aegir build` and
`--release`. `-O3` runs the same verified front-end passes and only raises the
host C compiler flag to `-O3`.

## CFG/SSA IR layer (`src/ir/cfg.c`)

Typed bytecode v9 remains the encoded executable artifact; the CFG/SSA layer
is a deterministic, verifier-checked analysis view constructed from verified
bytecode and consumed by the optimizer and `aegir build --emit=cfg`:

* `IrCfg` partitions the instruction range into basic blocks with explicit
  fallthrough/jump/branch edges, inverse sorted predecessor lists, reachability
  flags, reverse-postorder indices, immediate dominators, and natural loops
  (dominator header, latches, predecessor-closed body, loop depth/header flags).
* `IrSsa` versions scalar Copy locals (`bool`/`i32`/`i64`/`u32`/`u64`/`f32`/
  `f64`/`str`) not escaped by `make_ref`: entry versions, dominance-frontier
  phi nodes with incoming versions aligned to reachable predecessors in sorted
  predecessor order, store definitions, load uses, per-block entry/exit
  versions, version use counts (instruction + phi incoming), and direct
  constant/copy definition metadata. Reference, aggregate, array, and escaped
  locals remain unversioned.
* Structural validation (`ir_cfg_build` and the stricter `ir_cfg_verify`,
  which rebuilds and compares against verified bytecode) checks block/pc
  partition, edge kinds against control instructions, successor/predecessor
  bijection, reachability/RPO, dominator validity and predecessor dominance,
  natural-loop consistency, SSA eligibility/indexing, version uniqueness and
  definition sites, constant/copy metadata, dominance of uses and phi
  operands, entry/exit replay, phi edge consistency, and exact use counts.
  Malformed state fails closed with internal `E0000`.
* SSA construction is bounded (at most 128 locals, 512 blocks, 65,536
  local-block cells, 65,536 instructions, and no incoming edge to the entry
  block); larger functions get `ssa.available = false` with all checks
  retained. CFG construction remains available for any verified function.
* `aegir build --emit=cfg` prints the verified deterministic CFG/SSA dump
  (including per-function blocks, dom/rpo/loops, edge kinds, phis,
  def/use/const/copy annotations, and entry versions) without invoking `cc` or
  the cache; goldens live under `tests/golden/cfg/`.

## Range/flow analysis (`src/ir/analyze.c`)

`bc_analyze_checks(mod, fn, &flags, &err)` computes per-instruction proof bits
for one function:

* **Domain:** signed/unsigned integer intervals for local slots and stack
  values; comparisons carry a refinement fact (`op`, operand intervals, and
  operand local-origin/version when the value came from a local load). Boolean
  stack values additionally carry bounded asymmetric `when_true`/`when_false`
  local-interval bounds (`CondBound`, up to 8 entries per polarity) so
  short-circuit `&&`, `||`, and `!` preserve precise bounds on the active
  branch without leaking symmetric assumptions into the opposite branch.
* **Control flow:** a worklist over the verified CFG with join/widening.
  Branch edges refine intervals on `lt`/`le`/`gt`/`ge`/`eq`/`ne` as well as
  `true_bounds`/`false_bounds`; infeasible edges are dropped. During
  short-circuit joins (`&&`/`||` merging a comparison/boolean value with a
  boolean constant), `merge_state` computes `true_bounds` and `false_bounds`
  before updating local intervals/versions, keeps only the feasible side when
  one incoming value cannot take that polarity, joins matching slot/version
  entries when both can, clears symmetric `has_cmp` so e.g. the `else` branch
  of `if (i >= 0 && i < 4)` never assumes `i >= 4`, and prunes any bound whose
  version no longer matches after the locals merge. `BC_NOT_BOOL` swaps
  extracted `true_bounds` and `false_bounds` and clears `has_cmp`; `BC_STORE`
  strips bounds referencing the overwritten slot. Intervals are clamped to the
  operand type. Memory/alias updates from references remain conservative:
  locals referenced by `&`/`&mut` (`BC_MAKE_REF`) or reference parameters are
  marked escaped and stay at full type range; builtins/calls also never refine
  through escaped state.
* **Transfer functions:** constant pushes, loads/stores, casts, arithmetic,
  bitwise/shift and float operations (conservatively full result intervals,
  never proof-elided), comparisons, arrays (including fixed-length index
  bounds), structs/enums,
  calls/builtins, spawn, contracts, slot operations, and returns.
* **Proof bits:**
  * `BC_PROOF_OVERFLOW` for signed `neg`/`add`/`sub`/`mul` whose operand
    intervals guarantee the mathematical result is in range (computed with
    overflow-checked bounds; no unsafe wrapping is assumed). Unproven signed
    arithmetic uses sign-preserving fallback intervals (nonnegative operands
    stay nonnegative, nonpositive stay nonpositive) so later comparisons and
    modulo ranges remain useful without claiming overflow safety.
  * `BC_PROOF_DIV` for `div`/`mod` whose divisor interval excludes zero and,
    for signed operations, cannot pair `min / -1` or `min % -1`.
  * `BC_PROOF_BOUNDS` for fixed-array `array_get`/`array_set_local` whose
    index interval proves `0 <= i < array_len`.
  * **Div/mod result ranges:** for unsigned and nonnegative signed dividends
    with positive divisors, quotient/remainder result intervals propagate
    (`a/b` in `[a.lo/b.hi, a.hi/b.lo]`, `a%b` in `[0, min(a.hi, b.hi-1)]`).
    Negative signed division/remainder stays conservative (`TID` full range).
  * **Loop fixpoint widening:** backward edges use delayed sign-aware
    widening after 12 visits (`ANALYZE_WIDEN_AFTER`): growing signed upper
    bounds widen to type max (or 0 when both old/joined bounds are
    nonpositive), decreasing lower bounds widen to type min (or 0 when both
    are nonnegative), bounding fixpoint iterations for large induction loops
    while preserving array-index lower bounds. Stack/local origins and
    comparison constraints survive loop joins only when both incoming paths'
    recorded origins are fresh for their local versions; version saturation
    never resurrects stale origins (stores invalidate matching stack origins
    and comparison origins, and non-linear two-store version wraparound is
    replaced by saturation).
  * **Final-state proofs:** per-PC proof bits are cleared whenever an
    instruction is re-evaluated so flags reflect only the converged fixpoint
    state, never an early narrower iteration (regression-covered by wide-loop
    overflow trap fixtures).
* **Limits:** functions over 128 locals, 64 stack slots, or 2,000,000
  state-value cells are skipped (no proofs), and long fixpoint iterations drop
  all proof bits for that function so compile time stays bounded. Skipped
  functions keep every runtime check.

### Proof-carrying IR and verifier checks

Elided arithmetic/division uses the `BC_OPF_NOCHECK` operand flag on the
original instruction. Elided fixed-array accesses use the dedicated
`BC_ARRAY_GET_NC` and `BC_ARRAY_SET_LOCAL_NC` opcodes (still typed by the
array `TypeId`). The opcode names are appended to bytecode v9 (global table/opcodes/flags, make_global_ref, concurrency opcodes/async spawn flag, float opcodes
are also appended); existing opcode numbers and encoded module layout are
unchanged for earlier instructions.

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
frames. The verifier permits reference-typed locals, fields, enum payloads, reference
arrays, and generic reference storage for source-declared references and
inlining temporaries; sema enforces the lexical-origin/lifetime rules of
§07.2 (`E0408`/`E0402`/`E0404`).

`aegir build --emit=proof` exposes the verified elisions as a deterministic,
content-hashed JSON certificate (`src/ir/proof.c`). `aegir build --check-proof <path>`
independently validates a certificate against the re-verified module and
`bc_analyze_checks`, and `aegir build --emit=proof-lean` emits a deterministic
Lean 4 module (`Aegir.Generated.ProofCert`) with decidable `rfl` summary
theorems. After the final `bc_verify`,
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
`scalar_replaced`, `const_propagated`, `dead_stores`) and each `BcFunction`
records the same counters under `opt_*`. `optimize_check_stats` (declared in
`src/ir/optimize.h`) additionally
classifies every final-module check site per function as elided
(`BC_OPF_NOCHECK` overflow/division or `*_NC` fixed-array access) or retained
(checked overflow/division/bounds), giving `overflow`, `div`, and `bounds`
pairs of `_elided`/`_retained` counts.

`aegir build -v` prints deterministic `optimizer: total ...` and per-function
`optimizer: fn=<name> ...` lines to stderr with those check counts and SSA
`const_propagated`/`dead_stores` counters. With
`-v --json`, native builds emit one deterministic optimizer-statistics JSON
object to stderr before the timings JSON object:
`{"schema_version":1,"optimizer":{"totals":{...},"functions":[{"name":
<json-string>,"index":N,...}]}}` in module function order (extern functions
omitted). Statistics never go to stdout and never change emitted artifacts;
they are covered by unit tests, tool tests, conformance/equivalence fixtures,
and golden IR/C/CFG snapshots.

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
* **Aggregate/array access fusion:** the emitter lowers an immediately
  consumed `BC_DEREF_LOAD`/`BC_LOAD` aggregate value plus `FIELD_GET`/`ENUM_TAG`/
  `ENUM_PAYLOAD` into a direct typed field/tag/payload read instead of storing
  a whole union aggregate temporary. Local-array and struct-reference array
  field element reads (`LOAD`/`DEREF_LOAD`+`FIELD_GET`+simple `LOAD`/`PUSH_I64`
  or integer `CAST` index+`ARRAY_GET`/`ARRAY_GET_NC`) likewise lower to a
  direct `ag_lN.d[ag_i]` / `((ag_ty_N *)ptr)->fM.d[ag_i]` expression. These
  fusions preserve stack semantics, bounds-check opcodes, source `#line` for
  the array/trap instruction, and deterministic C; fusions are disabled under
  `--trap-frames` to keep exact source-location tracking simple. Non-fused
  aggregate/array values still copy by value as before.
* **Typed slot wrappers and branch-sentinels:** scalar `slot_load`/`slot_store`
  accesses use typed `ag_slot_*` wrappers with distinct NULL (`R0000`) and
  bounds (`R0010`) trap paths; `slot_get_opt` selects a static empty-buffer
  sentinel branchlessly so read-loop field loads hoist. (A sentinel rewrite for
  `slot_load`/`slot_store` was profiled and reverted because it regressed
  collection scans.)
* **Runtime allocator fast path:** `librt` counters are C11 atomics; when no
  allocator hooks are installed, `rt_alloc`/`rt_free`/zeroed tracked allocation
  bypass the runtime mutex (hook installation switches to the mutex-serialized
  hook path). This preserves hook/counter/NULL semantics and removes global
  allocator lock contention; multi-threaded allocate/free measured ~121 ms to
  ~70 ms locally (4 threads × 1M).
* **GCC codegen pragma:** generated C emits a guarded
  `#pragma GCC optimize ("no-if-conversion", "no-unroll-loops")` for GCC (not
  Clang), keeping tight control-flow guards as branches where conditional
  moves lengthen dependency chains. Other C11 compilers ignore the guarded
  block; the generated C outside the pragma is standard C11.

## Verification gates

* `make unit` covers layout/bytecode/verifier rules, optimizer folding
  (including boolean equality), identity/overflow/division/bounds elision,
  trap preservation, inlining, `--no-check-elision`, invalid-module
  fail-closed diagnostics, check-site elided/retained accounting, aggregate
  field/array mutation invalidation, malicious/forged proof flags rejected by
  the verifier, CFG/SSA structural validation and malformed-view rejection,
  SSA constant propagation/dead-store counters, bounded SSA fallback, forged
  CFG/SSA field rejection, deterministic CFG/SSA dumps, loop widening/modulo-
  range proofs, wide-loop overflow trap preservation, fused array-access
  emission, deterministic IR/C output, and VM execution results.
* Golden IR/C/CFG snapshots include `tests/golden/inputs/optimizer_checks.agr` at
  `-O2`, `-O2 --no-check-elision`, and `-O0` (inlining + proof flags +
  `array_get_nc` vs unoptimized), `tests/golden/inputs/cfg_ssa.agr` at `-O0`
  and `-O2` under `tests/golden/cfg/`, `aggregate_array_access.agr` for fused
  struct-array element access, and the existing hello and `-O0` arithmetic
  snapshots. Optimizer conformance fixtures include `divmod_ranges.agr`,
  `array_field_access.agr`, and `trap_loop_overflow.agr`.
* `tests/optimizer/run-optimizer-tests.sh` (`make optimizer-test`) runs every
  `tests/conformance/optimizer/*.agr` fixture through VM, reference
  interpreter, native `-O0`, `-O2`, `-O2 --no-check-elision`, and
  `-O2 --trap-frames`, enforcing identical stdout/exit status and full
  trap-frame stderr parity (with the exact trap first line preserved by fast
  optimized builds). `tests/tools/run_tool_tests.sh` checks deterministic
  `-v`/`-v --json` optimizer statistics and `--emit=proof` certificates.
* The full conformance and 10-seed property suites cover trap behavior and
  randomized programs across all three engines.
* `make bench` enforces transitional regression ceilings and compile budgets;
  `make bench-strict` enforces the C `-O2` and Rust `-O` production runtime
  targets.

## Limits and deferred work

The optimizer includes a bounded, deterministic CFG/SSA view over verified
stack-machine bytecode with blocks, domination, natural loops, SSA def-use,
dominance-based constant propagation (including copy chains and uniform phis),
SSA copy propagation, transitive dead-phi and multi-op pure dead-store
elimination, dominator-scoped GVN, loop-invariant code motion, local-struct
escape analysis with SROA, and asymmetric short-circuit `&&`/`||`/`!` range
refinement; every pass remains verified before/after with fail-closed `E0000`
diagnostics. It is not a full SSA codegen IR replacement: SSA is versioned
incrementally per pass (derived from and lowered back into bytecode), and
reference, escaping-aggregate, and array storage stays outside SSA. Still
deferred: general alias analysis, SROA for nested/aggregate-field structs,
auto-vectorization, broader cross-block check-elision proofs, ownership-lowering
IR, and cross-function inlining beyond the small-function threshold. Slot
bounds proofs remain limited to fixed arrays; runtime slot buffers stay
capacity-checked. The optional direct verified-bytecode→LLVM IR tier
(`--emit=llvm`/`--backend=llvm`), cross-package/module package LTO, and opt-in
PGO flags are implemented with deterministic cache behavior as documented in
[`backend-tiering.md`](backend-tiering.md); LLVM is still not part of the
default build path, and direct x86-64/ARM64 machine-code emission is
accepted via `--backend=native` (consuming the same verified optimized
bytecode).
