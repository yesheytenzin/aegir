# Lean formal verification and proof-carrying Aegir

Status: **initial verified core landed** in `verification/lean/`; this is a
kernel prototype, not yet a full compiler-correctness proof.

## Motivation and honest assessment

The goal is a production Aegir whose safety floor is Rust-class, runtime is
C/Rust-class, and compile speed is C/Go-class. Lean 4 helps with the first and
can *enable* the second and third; it is not a switch that delivers them:

- **Safety:** Lean can mechanically prove semantics-preservation of the
  verifier, optimizer, and backend, turning "the optimizer is probably correct"
  into a checked theorem. This is the strongest direct benefit.
- **Performance:** proofs do not remove bounds/overflow checks by themselves.
  They let an optimizer remove a check only when a proof certificate justifies
  it, and let more aggressive transformations (range/alias/ownership-guided
  check elision, scalar replacement, vectorization) be trusted. Runtime speed
  still comes from IR design, codegen quality, and benchmarks.
- **Compile speed:** proving a theorem from scratch during every build would
  hurt compile speed. The scalable architecture is **proof-carrying
  compilation** with a small checker and content-addressed caching. Lean is the
  specification and proof kernel; production checking uses per-function
  certificates, proof erasure, parallel verification, and extracted/compact
  checkers.

## The system: Aegir Verified Core (AVC)

`verification/lean/` defines a small, mathematically explicit core:

1. **Semantics with explicit failures.** `Aegir/Basic.lean` defines checked
   `I64`, traps (`overflow`, `divZero`, `bounds`, `typeMismatch`), and checked
   arithmetic. `Aegir/IR.lean` defines typed expressions and total evaluation
   returning either a typed value or an explicit trap. There is no silent
   undefined behaviour in the model.
2. **Optimizer soundness.** `Aegir/Optimize.lean` defines constant folding,
   interval analysis, and a boolean bounds certificate checker. It proves
   `fold_sound` (overflow-trap preservation), `rangeI_sound` (sound interval
   over-approximation), `checkBounds_sound`, `range_cert_sound`, and
   `arrGet_elide_sound` (checked and unchecked array reads agree when the
   certificate is accepted).
3. **Backend soundness.** `Aegir/Machine.lean` defines an abstract target stack
   machine with explicit checks and a partial compiler for the verified
   expression subset. `compile_sound` proves that accepted machine code refines
   IR evaluation on every input stack, preserving trap codes. Unsupported
   constructs are rejected rather than translated unverified.
4. **Stack verifier soundness.** `Aegir/StackVerify.lean` models an Aegir-style
   stack bytecode verifier with CFG block-entry type propagation and proves
   `verify_sound`, `preservation`, `progress`, and `verify_no_typeMismatch`:
   verified blocks preserve stack/local typing and never hit type-mismatch or
   stack-underflow stuck states.
5. **Ownership and lexical borrows.** `Aegir/Ownership.lean` models linear
   bindings with init/move/reinit/drop and shared/mutable borrows with lexical
   scopes. It proves `check_sound`, `no_use_after_move`, `no_borrow_conflict`,
   `mut_borrow_unique`, and `preservation`. `Aegir/Wave2Ownership.lean` extends
   this with non-lexical lifetime (NLL) borrow release after last use
   (respecting pinned borrows) and 16-field partial moves with field-level
   reinitialization (`check_sound`, `nll_release_preserves_wf`,
   `partial_move_no_use_after_move`, `partial_move_sibling_safe`,
   `field_reinit_restores_live`, `no_borrow_conflict`).
   `Aegir/Wave2Optimize.lean` extends optimizer and certificate soundness to
   asymmetric short-circuit `&&`/`||`/`!` interval refinement
   (`refine_and_or_not_sound`, `and_false_unsound_counterexample`), constant
   branch folding (`branch_fold_sound`), SSA uniform-phi constant propagation
   (`phi_const_sound`), pure LICM hoisting (`licm_hoist_sound`), SROA scalar
   replacement of non-escaping 2-field structs (`sroa_sound`), and
   proof-certificate verification (`verify_cert_sound`).
6. **Proof-carrying pipeline.** `Aegir/Certificate.lean` combines folding and
   lowering (`compile_fold_sound`). The Aegir compiler emits deterministic
   proof-carrying check-elision certificates (`aegir build --emit=proof`,
   independently checked by `aegir build --check-proof <path>`, and exported as
   `rfl`-checked Lean 4 modules by `aegir build --emit=proof-lean` and
   `aegir verify --emit-lean`, documented in `spec/tooling.md`). The proof terms/certificates are checked
   by the Lean kernel. `Aegir/Audit.lean` plus `scripts/lean-check.sh` enforce
   that no `sorry`/`admit`/custom axiom is used and only standard Lean axioms
   are present (`propext`, `Quot.sound`, `Classical.choice`).
7. **Reproducible toolchain.** `lean-toolchain` pins Lean `v4.10.0`; run
   `make lean-check` (requires `lake`).

## Trusted computing base (current)

The current proof trust boundary is deliberately small: the Lean kernel and
`Init` libraries (standard axioms listed above), definitions in
`verification/lean/Aegir/`, and the abstract array/`Int` primitives. It does not
yet include or verify:

- the Aegir lexer/parser/typechecker/contract solver or bytecode encoder;
- local variables, mutation, control flow/loops, calls, generics, ownership,
  borrows, `drop`, references, strings, concurrency, FFI, or the runtime;
- the real C emitter, system `cc -O2`, linker, OS, or hardware machine model;
- serialized certificate encoding/decoding and an extracted fast checker.

Those omissions are deliberate: they define the next milestones rather than
being assumed true.

## Proposed integration path for Aegir

### Milestone 0 — Lean core in CI (done)

Keep `make lean-check` as an independent proof gate with no `sorry` and an
axiom audit. Add an optional CI job that installs the pinned Lean toolchain.
The default C build path does not depend on Lean.

### Milestone 1 — Verified bytecode/IR verifier and optimizer contracts

- Export Aegir typed IR/bytecode into a canonical Lean-friendly format (or
  generate Lean data modules); prove the structural/type invariants checked by
  `bc_verify` in Lean (well-typed stack, valid jumps, slot-type discipline,
  layout/ABI invariants).
- Formalize each optimization already in `src/ir/optimize.c` — constant folding,
  copy forwarding, DCE, scalar replacement, inlining, overflow/division/array
  check elision — as a relation between source and optimized IR, and prove or
  translation-validate preservation of values, traps, and spans.
- Attach certificates to elided checks: e.g. `(op, proven-range, proof-term)`.
  The production compiler emits the fast IR and certificate; a checker validates
  it. Missing or invalid certificates fall back to the checked instruction.

### Milestone 2 — Target semantics and verified C / machine lowering

The current default backend emits C and invokes system `cc -O2`; a proof of
machine-code safety cannot close over an untrusted C compiler. Practical tiers:

- **Certified C tier:** formalize a verified subset of C (or a small C-like
  backend AST with memory model, integer traps and layout) and prove the
  Aegir-IR → C-subset emitter simulates IR semantics. Continue using the fast C
  compiler as a trusted TCB item, documented explicitly.
- **Machine-code tier:** use a proof-carrying native backend or translation
  validation (for example CompCert for the C subset, or an LLVM/LLVM-MCA-style
  verified bridge where feasible), with a Lean machine semantics for the target
  ISA subset. Certificates record register/stack/layout mappings and trap
  edges; a checker validates them. Keep this optional behind a flag so the
  default build stays fast.
- **SMT/bit-vector bridge:** use Lean's `bv_decide`/SMT or per-function
  translation validation for range/overflow/bitwise obligations, keeping proof
  checking separate from proof search.

### Milestone 3 — Ownership, memory model, and concurrency

Rust-class safety needs more than arithmetic/array checks:

- Formalize Aegir's ownership/move/drop rules and borrow/lifetime checking as a
  typing/effect system; prove progress/preservation and that well-typed safe
  code never violates alias/memory rules.
- State the memory model (allocation, `unchecked`, FFI boundaries) and prove
  the runtime/allocator discipline, or isolate them as audited TCB axioms.
- Formalize Send/Share, channel/mutex/atomic semantics and prove data-race
  freedom under the concrete memory model; keep TSan and litmus tests as
  empirical backstops.
- Verify `aegir verify` contract obligations and `drop`/RAII trace behavior in
  the same semantics so safety proofs cover the whole lifecycle.

### Milestone 4 — Fast checking in production

- Define a small serializable certificate format (versioned, content-hashed,
  per-function). The Lean kernel checks the proof object; a checker extracted
  from Lean to native code (or a tiny verified checker with a Lean soundness
  theorem) validates it in production.
- Cache certificates by normalized IR hash, compiler version, and ABI/target;
  re-check only changed functions/packages. Use parallel checking where
  independent.
- Offer compilation modes: `check` (fast dev, no proofs), `certify` (emit and
  check certificates on changed functions), `prove` (full CI/audit build).
  Proof generation and full Lean elaboration live in CI; runtime and normal
  builds stay fast.

## Better ideas / design refinements

1. **Proof-carrying code over whole-compiler proof.** Do not wait for a
   CompCert-scale proof of the entire compiler. A small trusted kernel plus
   machine-checked certificates for each optimization/lowering gives most of
   the assurance at much lower cost and integrates with fast parallel builds.
2. **Translation validation with untrusted optimizers.** Let `src/ir/optimize.c`
   stay fast and aggressive; have it emit certificates or validate its own
   output with Lean/SMT. This preserves compile speed while shrinking the
   trusted optimizer core.
3. **Start from the existing verifier and check elision.** Aegir already has a
   bytecode verifier, proof-gated check elision, contract solver, and
   differential VM/reference/native tests. Formalizing those first is the
   highest payoff per proof line.
4. **Make the checker tiny and fast.** Keep Lean for specification and proof
   checking in CI; extract the executable checker to native code and prove its
   correspondence. Avoid running a heavyweight interactive proof assistant on
   every user build.
5. **Explicit TCB and waiver ledger.** Every trusted item (system C compiler,
   loader, allocator, FFI, Lean kernel, unchecked sites) should be listed with
   an owner and rationale, matching the existing `spec/unchecked-waivers.toml`
   discipline. Proofs should reduce the TCB, never hide assumptions.
6. **Use formal semantics to improve the optimizer, not just audit it.** Once
   range/alias/memory invariants are machine-checked, checks and moves that are
   currently conservative can be eliminated safely, which is where Lean
   contributes to performance.
7. **Keep empirical gates in lockstep.** Continue benchmarks, sanitizer/TSan
   runs, fuzzing, differential VM/ref/native testing, and kernel audits; formal
   proofs cover definition-level correctness, while the toolchain and runtime
   still need operational verification.

## Current files

- `verification/lean/Aegir/{Basic,IR,Machine,StackVerify,Ownership,Wave2Ownership,Optimize,Wave2Optimize,Certificate,Examples,Audit}.lean`
- `verification/lean/{lakefile.toml,lean-toolchain,README.md}`
- `scripts/lean-check.sh` and `make lean-check`
