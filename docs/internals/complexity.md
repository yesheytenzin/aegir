# Complexity and feature inventory (M5 + production safety)

Aegir tracks surface complexity with explicit budgets enforced by
`tools/spec-check/check_spec.py` and reported deterministically by
`tools/complexity-report.py --json --check` (`make spec-check` and the agent
harness run the checks). Budget increases require explicit justification in
[`spec/budgets.toml`](../../spec/budgets.toml) and design review
([`design-review.md`](design-review.md)).

The concurrency-advanced slice adds no keywords or grammar productions
(`impl !Trait` extends `impl_decl` in place; `@thread_local` extends
`attribute` with an optional argument), 19 builtins (timers/clock/timeouts,
raw allocation/pointer atomics, per-thread allocator setup/count/reset),
three compile diagnostics (`E0439` invalid Send/Share marker impl, `E0440`
conflicting Send/Share impl, `E0441` invalid thread-local declaration), and
no traps, lint warnings, or prelude items. Runtime ABI bumps to 7 with
additive runtime entry points; bytecode remains v9 with an additive global
`BC_GLOBAL_TLS` flag. `stdlib/collections::lockfree` adds eight annotated
`unchecked` sites reported by `aegir audit` (total 11 sites: 10 annotated,
1 waived). `deferred.concurrency_advanced` is narrowed to forced preemption of
pure-compute task loops and distributed/remote task surfaces; detailed
justification is recorded in `spec/budgets.toml`.

## Current inventory (0.6.0-m5)

| Metric | M3 | M4 | M5 | Current | Budget |
|---|---|---|---|---|---|
| Keywords | 29 | 31 | 31 | 51 | 51 |
| Grammar productions | 61 | 63 | 63 | 102 | 102 |
| Builtin functions | 22 | 34 | 39 | 82 | 82 |
| Compile diagnostics (`E####`) | 53 | 60 | 61 | 100 | 100 |
| Runtime traps (`R####`) | 10 | 14 | 14 | 16 | 16 |
| Lint warnings (`W####`) | 0 | 7 | 8 | 8 | 8 |
| Prelude stdlib items | 0 | 8 | 8 | 22 | 22 |
| Stdlib declarations | 0 | 88 | 88 | 114 | tracked |
| Feature rows (accepted / deferred) | - | 195 / 18 | 205 / 18 | 328 / 3 (331 total) | tracked |

The ARM64 target of the direct backend (`--target=aarch64-linux`) adds no rows,
keywords, productions, builtins, diagnostics, or traps: it extends
`backend.native_machine` and narrows `deferred.self_hosting` to full-language
self-hosting and full host C compiler retirement.

The direct machine-code backend slice adds accepted feature rows
`backend.native_machine` (direct x86-64 Linux bytecode→ELF64 machine-code
backend `--backend=native`, system `ld`/CRT/libc linking without a C compiler,
deterministic objects/executables, full opcode/runtime/trap/frame coverage)
and `tooling.native_emit` (`--emit=obj|asm` deterministic in-process previews),
and narrows `deferred.self_hosting` to full-language self-hosting, full host C
compiler retirement, and ARM64 direct codegen. It adds **zero** keywords,
grammar productions, builtins, compile diagnostics, runtime traps, lint
warnings, or prelude items: the new CLI/backend surface reuses existing
bytecode v9 semantics and exit-1 toolchain diagnostics, and additive
`rt_native_*`/`rt_exc_pending_any` runtime symbols do not bump the ABI.
Justification is recorded in `spec/budgets.toml`.

The concurrency-advanced slice adds accepted feature rows
`concurrency.send_share_markers`, `concurrency.thread_local`,
`concurrency.stackful_timers`, `concurrency.raw_lockfree`, and
`diag.E0439`–`diag.E0441`; it adds 19 builtins (82 total) and three compile
diagnostics (97 total) with no keywords, grammar productions, traps, lint
warnings, or prelude items, narrows `deferred.concurrency_advanced` to forced
preemption of pure-compute task loops and distributed/remote task surfaces,
keeps bytecode v9 (`BC_GLOBAL_TLS` flag), and bumps runtime ABI to 7.
Justification is recorded in `spec/budgets.toml`.

The error-values completion slice adds accepted feature rows
`types.function_values`, `errors.try_option_custom`, `errors.error_conversion`,
`errors.cross_thread_exceptions`, `errors.exception_backtraces`, and
`diag.E0409`–`diag.E0411`; it adds one grammar production (`lambda_expr` =>
102) and three compile diagnostics (`E0409`–`E0411` => 100) with no keywords,
builtins, traps, lint warnings, or prelude items, removes
`deferred.error_values`, narrows `deferred.generic_constraints` to trait
objects/dynamic dispatch, blanket impls over bare type parameters, operator
overloading/where clauses, and unsupported higher-order HKT forms, keeps
bytecode v9 (`TY_FN`, `make_closure`/`call_fn`) and runtime ABI 7 (additive
exception-frame/thread-exception helpers). Justification is recorded in
`spec/budgets.toml`.

Production-track Phase 1 (safety) adds two keywords (`drop`, `unchecked`),
three grammar productions (`attribute`, `drop_decl`, `unchecked_stmt`), four
compile diagnostics (`E0348`–`E0351`), and the `sync` stdlib module; `?` and
`@repr(c)` reuse existing/member syntax and no builtins, traps, warnings, or
prelude items are added. Compound assignment adds one grammar production
(`compound_op`) and reuses `E0314`/`E0317` plus the existing `R0001`/`R0002`
traps. The reference-storage slice accepts lexically scoped reference locals,
non-escaping reference returns, and stored references in fields/payloads/
arrays/generic aggregates under the lexical-origin/lifetime rules of §07.2,
adding one compile diagnostic (`E0408`) and three accepted feature rows while
reusing existing `&`/`&mut` syntax and `E0401`–`E0407` (no keyword/grammar/builtin/diagnostic/trap/warning/prelude budget
increase; one accepted `memory.reference_storage` row replaces the deferred
row). The float slice adds two keywords
(`f32`/`f64`), two print builtins (`print_f32`/`print_f64`), one diagnostic
(`E0353`), one grammar production (`float_literal`), and four accepted feature
rows while removing `deferred.floats`; budget justification is recorded in
`spec/budgets.toml`.

Module and block-scope constants (deferred declarations feature) add one
keyword (`const`), one grammar production (`const_decl`, reused as a top-level
item and a `block_item`), and one compile diagnostic (`E0352` invalid constant
declaration or use); constants reuse existing literal/type/expression
productions and `E0302`/`E0303`/`E0304`/`E0317`/`E0319`/`E0327`/`E0405`/
`E0329`, with no new builtins, traps, lint warnings, or prelude items. Block
constants add lexical scoping/shadowing and ordered evaluation semantics on
the same syntax without additional grammar, keyword, diagnostic, or runtime
surface. The declarations slices added explicit mutable globals and
prototypes: one keyword (`global`), one grammar production (`global_decl`), and
two compile diagnostics (`E0358` invalid global declaration/use, `E0359`
invalid function prototype), with prototyped `function_decl` extended in place.
The completed `globals_ext` scope adds no keywords/grammar/diagnostic/trap/
builtin budget: it extends `global_decl` types/initializers (atomic scalar
floats, runtime dependency-ordered initialization, `str`/handles/Copy
arrays/Send aggregates/reference aliases, runtime-lock synchronization,
reverse-order drop cleanup, single-thread borrows), extends
`function_decl` prototypes to generic templates and contract clauses,
appends bytecode v9 global flags/hidden init-fini indices/`make_global_ref`,
and adds additive runtime global-lock/float-atomic helpers (ABI 6).
Justification is recorded in `spec/budgets.toml`.

The trait/constraint slice adds only explicit static constructs: two keywords
(`trait`, `impl`), four productions (`trait_decl`, `impl_decl`, `bound_list`,
`method_call`), and six diagnostics (`E0362`–`E0367`), with no builtin/trap/
warning/prelude growth and no bytecode/ABI change; associated types, higher-
kinded generics, trait objects, and inherent methods remain deferred, while
generic trait declarations/arguments and generic impls (including `From[E]`)
are accepted by the error-values completion slice.

The earlier error-values slice accepted typed scoped exceptions and
Option/Result combinators: four keywords (`fn`, `throw`, `try`, `catch`; 47
total), three grammar productions (`function_type`, `throw_stmt`, `try_stmt`),
two compile diagnostics (`E0369` invalid exception operation, `E0370` invalid
function type parameter), one runtime trap (`R0015` uncaught exception; 16
total), and 14 prelude items (`Error` plus 13 combinators; 22 total), with no
builtin or lint-warning budget change. `throw`/`try`/`catch` append additive
bytecode v9 opcodes (`throw`, `exc_check`, `exc_take`, `zero`), per-thread
runtime exception state, and verifier checks, while optimizer passes skip
exception-containing functions.

The error-values completion slice completes the remaining
`deferred.error_values` items and removes that deferred row: it adds one
grammar production (`lambda_expr`; 102 total after the concurrency/generic
additions, budget 102) and three compile diagnostics (`E0409` invalid error
conversion, `E0410` invalid function value, `E0411` invalid lambda expression;
100 total after the generic/concurrency additions, budget 100), with no new
keywords, builtins, traps, lint warnings, or prelude items. It accepts first-class Copy
function values (`types.function_values`), lambdas/closures with Copy-value
captures and indirect calls, generic trait declarations/arguments and generic
`From[E]` impls (`errors.error_conversion`), `?` on `Option`/custom
result-like enums (`errors.try_option_custom`), cross-thread exception
propagation through join/await/scope (`errors.cross_thread_exceptions`), and
structured throw-site backtraces (`errors.exception_backtraces`). Bytecode v9
appends `make_closure`/`call_fn` with `TY_FN` type definitions; runtime ABI 7
includes the additive exception-frame/thread-exception helpers and tracked
closure environment allocation; VM, C emitter, verifier, optimizer, Python
reference, fmt/LSP/lint/corpus/docs and conformance suites cover the slice. The
feature matrix now has 331 rows (328 accepted / 3 deferred:
`deferred.generic_constraints` narrowed to trait objects/dynamic dispatch,
blanket impls over bare type parameters, operator overloading/where clauses,
and unsupported higher-order HKT forms, plus `deferred.self_hosting` and
`deferred.concurrency_advanced`).
Justification is recorded in `spec/budgets.toml`.

The deferred string-index/ordering slice accepts `s[i]` and `str` ordering
comparisons with zero keyword/grammar/builtin/diagnostic/trap/warning/prelude
budget change: it reuses `postfix_expr`/`relational_expr`, `E0344`/`E0314`,
and `R0011`, adds one accepted feature row, and leaves interpolation/format
specifiers in `deferred.string_index_ops` (completed by the format-specifier
slice below). Justification is recorded in `spec/budgets.toml`.

The string-interpolation slice accepts `$"..."` with literal chunks/brace
escapes, `{expression}` placeholders, canonical print-style formatting for
`str`/`bool`/integer/float values, untyped literal defaults, `E0306` for
unsupported placeholder types, literal-only static lowering, and `R0013`
length/allocation bounds. It adds two grammar productions
(`interpolated_string`, `interpolation`, reaching the 80 budget), one appended
bytecode opcode (`str_from`), and additive runtime helpers (`rt_format_*`/
`rt_str_from_*`) with no keyword, builtin, diagnostic, trap, warning, or
prelude budget change. `deferred.string_index_ops` shrinks to printf-style
format macros/specifiers (completed by the format-specifier slice below), and
the bootstrap subset continues to exclude interpolation. Justification is
recorded in `spec/budgets.toml`.

The string format-specifier slice accepts `{expr:spec}` placeholders with
alignment (`<`/`>`/`^`), sign (`+`/`-`), zero/space padding, width `1..65535`,
float precision `0..64`, integer radix/uppercase (`d`/`x`/`X`/`o`/`b`), float
notation (`f`/`e`/`E`/`g`/`G`), canonical special values, single evaluation,
and `R0013` bounds. It adds one grammar production (`format_spec`, total 83)
and one compile diagnostic (`E0360` invalid format specifier, total 75) with
no keyword, builtin, runtime trap, lint warning, or prelude budget change;
bytecode stays at the current version (`str_from` imm carries packed spec bits) and runtime ABI
is 6 with additive `rt_format_spec_*`/`rt_str_fmt_*` helpers. It adds
`semantics.string_format_specifiers` and `diag.E0360` rows and removes
`deferred.string_index_ops`; the bootstrap subset still excludes
interpolation. Justification is recorded in `spec/budgets.toml`.

The deferred loop-forms slice adds two keywords (`loop`, `do`), three grammar
productions (`loop_label`, `loop_stmt`, `do_stmt`), and two compile diagnostics
(`E0354` invalid loop label, `E0355` contracts only on while/for loops), plus
accepted rows for `loop`, `do ... while`, labeled loops, and runtime semantics;
`while`/`for` productions are extended in place and no builtins, traps,
warnings, or prelude items are added. The defer/for-contracts slice adds one
keyword (`defer`), one grammar production (`defer_stmt`, 81 total before
`global_decl`; 82 total with it), and one compile diagnostic (`E0357` invalid
defer statement; 74 total with `E0358`/`E0359`), extends
`for_stmt` in place with `{ loop_clause }`, and accepts defer runtime semantics
and for loop contracts. The `goto`/general-label slice completes the deferred
loop-forms row: it adds one keyword (`goto`), two grammar productions
(`goto_stmt`, `labeled_stmt`; 85 total), one compile diagnostic (`E0361`
invalid goto statement; 76 total), and function-scoped label resolution with
scope/declaration/cleanup validation; labels remain contextual `IDENT ":"`
prefixes, cleanup reuses existing drop/defer lowering, and no bytecode opcode
or trap is added. Budget justification is recorded in `spec/budgets.toml`.

The trait/constraint slice accepts static-dispatch traits, implementations,
generic bounds, supertraits, generic implementations, method-level type
parameters, and method calls. It adds two keywords (`trait`, `impl` => 42),
four grammar productions (`trait_decl`, `impl_decl`, `bound_list`,
`method_call` => 86), and six compile diagnostics (`E0362`–`E0367` => 80),
with `generic_params`/`postfix_expr` extended in place and trait/impl methods
reusing `function_decl`; lowering emits ordinary direct calls with no new
bytecode opcode, builtin, trap, lint warning, or prelude item. The generic
constraints completion adds six grammar productions (`assoc_type_decl`,
`assoc_type_binding`, `trait_item`, `impl_item`, `bound`, `generic_param` =>
101) and six compile diagnostics (`E0419`–`E0424` => 94) for associated
types/projections, generic trait arguments, practical higher-kinded
constructor parameters, and inherent methods; it adds no keywords, builtins,
traps, warnings, prelude items, or bytecode opcodes (the existing type table
records an opaque constructor descriptor), and narrows
`deferred.generic_constraints` to trait objects/dynamic dispatch, blanket
impls over bare type parameters, operator overloading/where clauses, and
unsupported higher-order HKT forms. Budget justification is recorded in
`spec/budgets.toml`.
The error-values completion slice builds on these accepted generic trait
declarations/arguments and generic impls for prelude `From[E]` error
conversion. Budget justification is recorded in `spec/budgets.toml`.

Phase 2 items 1–2 add no language syntax, grammar production, builtin,
diagnostic, trap, warning, or prelude budget change: the verifier-checked
CFG/SSA IR layer (`src/ir/cfg.c`), dominance-based constant propagation and
dead-store elimination, `--emit=cfg` dump, and the accepted
`tooling.ir_cfg_ssa` row (`tooling.optimizer`/`tooling.cli_build` updated) are
compiler/tooling capabilities over existing bytecode v9 and runtime ABI 7.

Match extensions (deferred match feature) add no keywords and two grammar
productions (`match_expr`, `match_expr_arm`; `pattern` and `match_arm` are
extended in place), plus one compile diagnostic (`E0356` match arm type
mismatch); guards reuse `E0307`, pattern integer range reuses `E0317`, wrong
enum patterns reuse `E0323`, duplicate/unreachable/incompatible arms and
binding arity reuse `E0326`, non-exhaustiveness reuses `E0325`, duplicate
bindings reuse `E0302`, and no builtins, traps, lint warnings, or prelude items
are added. The deferred `deferred.match_extensions` row is removed and
replaced by accepted rows; justification is recorded in `spec/budgets.toml`.

The concurrency extension adds three keywords (`select`, `scope`, `async`),
three grammar productions (`scope_stmt`, `select_stmt`, `select_arm`), and 19
builtins (payload channel/mutex/atomic operations, ordered atomic/fence
variants, wait/wake, task/await/scope helpers), plus `E0372`/`E0373`
diagnostics; it reuses existing types/move/Send/borrow rules and traps, and
keeps bytecode v9 (v9 scope/select opcodes and the async spawn flag; runtime
ABI 6 at this slice, ABI 7 after concurrency advanced) and new runtime entry
points. Together with the generic-constraints and error-values completion
slices, this yields budgets of 51 keywords, 102 grammar productions, 82
builtins, and 100 compile diagnostics; justification is recorded in
`spec/budgets.toml`.

M5 adds zero keywords and zero grammar productions: all M5 language additions
are five runtime builtins (`fs_read_file`, `fs_write_file`, `fs_exists`,
`arg_count`, `arg_at`) for the bootstrap lane, one compile diagnostic (`E0347`
removed/changed syntax), and one lint warning (`W0200` use of deprecated item).
The self-hosting subset compiler reuses the existing language surface inside
`bootstrap/`. The deferred `compat_tooling` slice (versioned `lang.fmt.toml`
formatter configuration and refreshed/extra editor packages) adds one accepted
feature row (`tooling.fmt_config`), updates `tooling.tree_sitter_editors`, and
removes `deferred.compat_tooling` with zero keyword/grammar/builtin/
diagnostic/trap/warning/prelude budget change: the formatter config is a
bounded strict schema-1 file (`line_width` only; canonical style otherwise
fixed) validated as a CLI usage/environment error, and editor syntax/LSP
packages are source-only configs checked by `tests/tools/check_corpus.py`.
Full counts and versioned JSON are available from:

```sh
python3 tools/complexity-report.py --json --check
python3 tools/complexity-report.py --markdown
```

The production Phase 3 package/ecosystem privacy slice adds one keyword
(`pub` => 44), no grammar production (`top_decl` extended with optional
`pub`), and one compile diagnostic (`E0368` module-private declaration => 83)
with no builtin, trap, warning, prelude, bytecode, or ABI change. Registry
protocol/auth/TLS hardening and explicit build-script rejection reuse
`E0345`/`E0346` and add no language surface. Justification is recorded in
`spec/budgets.toml`.


The direct LLVM IR lowering and cross-package/module LTO slice adds no
keywords, grammar productions, builtins, compile diagnostics, runtime traps,
lint warnings, or prelude items: `backend.direct_llvm` lowers the existing
verified bytecode v9 / runtime ABI 7 directly to deterministic textual LLVM
IR, and `backend.cross_package_lto` partitions package builds into deterministic
per-module compilation units (C or direct LLVM IR) linked with full LTO
bitcode/objects. Together with the direct machine-code rows
(`backend.native_machine`, `tooling.native_emit`) and the concurrency-advanced
rows, the matrix has 324 rows (320 accepted / 4 deferred),
`deferred.self_hosting` narrows to full-language self-hosting, full host C
compiler retirement, and ARM64 direct codegen, and the budgets are 51
keywords, 101 grammar productions, 82 builtins, 97 compile diagnostics, 16
traps, 8 warnings, and 22 prelude items (runtime ABI 7).
Justification is recorded in `spec/budgets.toml`.

## Trend notes

* M2 added concurrency handles/builtins; M3 stayed additive for contracts/debug
  without new keywords. M4 spent its budget on the minimum module/loop syntax
  (`import`, `for`), array/generic/production extensions, and stdlib builtins.
* M5 deliberately adds no syntax: compatibility tooling, agent-facing JSON, and
  the bootstrap lane reuse existing language constructs. The warning and
  diagnostic budgets grew by exactly one code each, and prelude items were
  eight at the M5 base (Option, Result, and six helpers) before the
  production-track Error/From/combinator additions raised the current count to
  22.

The M6 slices/pointers slice (types.slices, types.raw_pointers,
memory.dynamic_array_literals, diag.E0368, diag.R0014) adds no reserved
keywords and no grammar productions: `&[T]`/`&mut [T]` and `*T`/`*mut T`
extend the existing `type` production in place, `a[lo..hi]` adds the `..`
punctuation token to `postfix_expr`, and pointer dereference lvalues reuse
`lvalue`/`unary_expr`; the final merged grammar total is 102 after the
error-values completion (`lambda_expr`), concurrency, and generic-constraints
additions. It adds one builtin (`slice_len`), one compile
diagnostic (`E0368` operation requires unchecked), and one runtime trap
(`R0014` null pointer dereference), with no lint warnings or prelude items;
slice/pointer
misuse reuses `E0304`–`E0344`/`E0402`–`E0408`/`E0306`/`E0314`/`E0324`/`E0327`/
`E0329` and slice bounds/allocation reuse `R0010`/`R0013`. The deferred
`deferred.slices_pointers` row is removed; five accepted feature rows are
added (the final merged matrix has 331 rows: 328 accepted / 3 deferred).
Bytecode v9 appends
four type kinds and nine opcodes to the existing 24-byte instruction/header
encoding without a version bump; the bootstrap subset still excludes slices,
range slicing, dynamic-array literals, and raw pointer operations. Budget
justification is recorded in `spec/budgets.toml`.

The error-values slice spends four keywords, three grammar productions,
two diagnostics, one trap (`R0015`), and 14 prelude items (`Error` plus 13
combinators) to narrow `deferred.error_values` exceptions/combinators;
runtime-exception state is per-thread and cleanup stays total, yielding the
current 51 keywords, 101 grammar productions, 82 builtins, 97 compile
diagnostics, 16 traps, 8 warnings, and 22 prelude items.

The extended C FFI slice (`ffi.pointer_slice_ref_abi`, `ffi.string_cstr`,
`ffi.callbacks`, `ffi.ownership_alloc`) completes the former
`deferred.ffi_pointers` row with zero keyword/grammar/builtin/diagnostic/trap/
warning/prelude budget growth: raw pointers/references/slices/`str`/callbacks
reuse existing type syntax, E0330/E0351/E0368/E0369 are updated/reused, and
bytecode v9 gains only additive `TY_FN_PTR` metadata plus
`push_fn`/`call_indirect` opcodes; runtime ABI remains 7 with additive
`rt_ffi_alloc`/`rt_ffi_free`/`rt_ffi_strlen`/`rt_ffi_str_copy`/
`rt_ffi_str_to_cstr` helpers exposed through generated-header `ag_alloc`/
`ag_free`/C-string helpers. Four accepted FFI feature rows replace the
deferred row, yielding 320 accepted / 4 deferred rows (324 total), with 51
keywords, 101 grammar productions, 82 builtins, 97 compile diagnostics, 16
runtime traps, 8 lint warnings, 22 prelude items, and 114 stdlib declarations.

The error-values completion slice spends one grammar production
(`lambda_expr` => 102) and three compile diagnostics (`E0409`–`E0411` => 100)
with no keyword, builtin, trap, lint, or prelude budget growth, removes
`deferred.error_values`, and narrows `deferred.generic_constraints` to trait
objects/dynamic dispatch, blanket impls over bare type parameters, operator
overloading/where clauses, and unsupported higher-order HKT forms. The merged
inventory is 51 keywords, 102 grammar productions, 82 builtins, 100 compile
diagnostics, 16 traps, 8 lint warnings, 22 prelude items, 114 stdlib
declarations, and 331 feature rows (328 accepted / 3 deferred).
