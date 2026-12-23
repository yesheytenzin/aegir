# Aegir Versions and Compatibility

This file aligns the specification, grammar, implementation, and CLI version
strings for M5 and defines the compatibility policy for pre-1.0 milestones.
The user-facing policy is [`docs/reference/stability.md`](../docs/reference/stability.md)
and the normative compatibility rules are [`spec/compatibility.md`](compatibility.md) §20.

## §V.1 Current version

| Artifact | Version |
|---|---|
| Aegir language version | `0.6.0-m5` |
| Specification version (`spec/`) | `0.6.0-m5` |
| Grammar version (`grammar/grammar.ebnf`) | `0.6.0-m5` |
| Compiler/CLI version (`aegir version`) | `aegir 0.6.0-m5` |
| Milestone | M5 (maturity) |
| Feature statuses in `spec/features.toml` | `accepted` (implemented in M5) or `deferred` (not in M5) |
| Bytecode/IR version | `9` |
| Runtime ABI version | `6` |

`aegir version` MUST print eyactly one line to standard output:

```text
aegir 0.6.0-m5
```

and exit with code 0. `aegir version --json` MUST print one deterministic JSON
line `{"schema_version":1,"version":"0.6.0-m5","compiler":"aegir 0.6.0-m5"}`
and exit 0. The string is the compiler version; the language and specification
versions match it for M5. The repo root `VERSION` file is the single source for
the compiler build (`AEGIR_VERSION`), and `aegir version`, this file, the feature
matrix header, grammar header, docs, CHANGELOG, and bootstrap stage0 pin
(`bootstrap/stage0/VERSION`) are kept in lockstep. There is no separate
`--version` flag (unknown flags are usage errors, exit 2).

## §V.2 Version scheme

Versions use `MAJOR.MINOR.PATCH-mN` for pre-1.0 milestone builds:

* `MAJOR.MINOR.PATCH` follows semantic versioning intent for the language and
  toolchain (`0.y.z` before 1.0 is explicitly unstable; 1.0+ follows semver).
* `-mN` denotes the milestone lane (`-m0` for M0, ..., `-m5` for M5).
* A change to observable language behavior or accepted syntax updates the
  language/spec/grammar version together in one change; docs state the version
  they apply to when behavior is versioned.
* `spec/features.toml` rows use status `accepted` when the feature is
  normative in the current milestone and implemented, and `deferred` when it is
  explicitly out of scope for the milestone.

## §V.3 Compatibility policy for M5

* M5 is a **pre-release** dialect on top of M4 (`0.5.0-m4`). There are no
  cross-milestone source guarantees without a migration note, but M5
  intentionally preserves all M0–M4 language syntax and semantics. It adds:
  * **Five bounded runtime builtins** (`fs_read_file`, `fs_write_file`,
    `fs_exists`, `arg_count`, `arg_at`) for the self-hosting bootstrap lane;
    args after `--` in `aegir run` are exposed through `arg_count`/`arg_at`.
    M5 initially added no keywords/grammar; production safety extends the
    surface, deferred declarations add module-scope and block-scope `const` declarations, the
    float slice adds `f32`/`f64` types and float literals, deferred loop
    forms add `loop`/`do`, labeled loops, and `E0354`/`E0355`, match
    extensions add match expressions, wildcard/bool/integer patterns, and
    guards, the defer/for-contracts slice adds `defer`, `defer_stmt`, and
    `E0357`, the restricted declarations slice adds `global`, `global_decl`,
    non-extern prototypes, and `E0358`/`E0359`, interpolation format specifiers
    add `format_spec` and `E0360`, `goto`/general statement labels add `goto`,
    `goto_stmt`, `labeled_stmt`, and `E0361`, the trait/constraint slice adds
    `trait`/`impl`, `trait_decl`/`impl_decl`/`bound_list`/`method_call`, and
    `E0362`–`E0367`, the slices/raw-pointers slice adds `&[T]`/`&mut [T]`,
    `*T`/`*mut T`, `a[lo..hi]`, slice literals, `slice_len`, `E0368`, and trap
    `R0014`, the error-values slice adds `fn`/`throw`/`try`/`catch`,
    `function_type`/`throw_stmt`/`try_stmt` (later extended by the
    error-values completion slice with `lambda_expr`, generic trait
    declarations/arguments and generic `From[E]` impls, first-class
    function values/closures, Option/custom `?`, cross-thread exception
    propagation/backtraces, `E0409`–`E0411`, and type conversion via `From`),
    typed `Error` exceptions, `E0369`/`E0370`, and `R0015`, the
    production Phase 3 package/ecosystem slice adds `pub`, module privacy
    `E0371`, registry protocol/auth/TLS hardening, and explicit build-script
    rejection, and the concurrency extension adds keywords
    `select`/`scope`/`async`, productions `scope_stmt`/`select_stmt`/
    `select_arm`, 19 builtins, and `E0372`/`E0373`; the concurrency-advanced
    slice adds 19 timer/raw-pointer/per-thread-allocator builtins, `E0439`–
    `E0441`, and Send/Share marker impls/`@thread_local`/stackful tasks; the
    error-values completion slice adds first-class function
    values/lambdas/closures, Option/custom `?` with `From` conversion,
    cross-thread exception propagation/backtraces, `lambda_expr`, and
    `E0409`–`E0411` (51 keywords, 102 grammar productions, 82 builtins, 100
    compile diagnostics, 16 traps, 22 prelude items), with 331 feature rows
    (328 accepted / 3 deferred).
  * **Diagnostics/warnings:** `E0347` ("removed or changed syntax") with a
    migration hint for M0–M3 identifiers `for`/`import` reserved in
    `0.5.0-m4`; lint warning `W0200` ("use of deprecated item") with structured
    fixes driven by `// @deprecated <since> <replacement>` doc markers.
  * **Deprecation:** the `os_channel_*` stdlib wrappers are deprecated in M5 in
    favor of the existing `chan_*` builtins; they remain accepted and tested
    for the deprecation window (`aegir lint --fix` / `aegir fix --rule
    deprecated-item` migrate mechanically).
  * **Tooling:** `aegir fix`, `aegir version --json`, `aegir run --json` result
    envelopes, lint JSON `endLine`/`endCol`/`notes`/`help`, unknown
    command/flag suggestions, deterministic JSON/emission/cache guarantees,
    `make gate` definition-of-done, and the agent evaluation harness.
  * **Self-hosting:** a real bootstrap subset compiler in `bootstrap/` with
    pinned host stage0 (`bootstrap/stage0/`), stage1/stage2/stage3 fixpoint
    equality, deterministic C emission, dual stdlib subset compilation, and
    parity tests. Full-language self-hosting remains deferred
    (`spec/bootstrap.md` §19).
  * **Bytecode/IR is version 9** (v8 and older modules are rejected by the
    decoder; the header adds hidden `init_index`/`fini_index`, the global
    table records `type`/`flags`/canonical `init_bits`, `make_global_ref` is
    appended, hidden `__ag_init`/`__ag_fini` functions carry runtime global
    initialization/cleanup, concurrency `scope_enter`/`scope_exit`/
    `scope_track` and `select_begin`/`select_arm`/`select_run` opcodes and the
    spawn async flag plus generic-handle/ordering builtin imm encoding are
    appended, and error-value `throw`/`exc_check`/`exc_take`/`zero` opcodes
    are appended); runtime ABI is version **6** (typed/generic channel,
    mutex, atomic, select, scope, wait/wake, and FIFO M:N task entry points
    plus additive runtime helpers for global synchronization/float-bit atoms
    and `rt_exc_*` TLS exception state). Recompile stale artifacts.
* Within `0.6.0-m5`, implementations MUST conform exactly to this
  specification. Any divergence is an implementation bug and MUST be fixed in
  the implementation or, if the spec is defective, the spec must be amended
  with a version note in the same change.
* M5 MUST NOT add syntax or semantics not in `spec/` and
  `grammar/grammar.ebnf`. Deferred features in §00.6 MUST NOT be accepted; the
  deferred probes in `tools/spec-check/check_spec.py` verify representative
  rejections.
* Diagnostic IDs `E####`, trap IDs `R####`, and warning IDs `W####` are
  stable and MUST NOT be repurposed. New codes append to
  `spec/diagnostics.md` (`E0347`, `W0200` in M5).
* CLI surface in M5 is the M4 surface plus `fix` and `version --json`/
  `run --json` / lint JSON field additions, as documented in
  `docs/reference/cli.md` and `spec/tooling.md` §17.
* Pre-1.0 rule: milestone/minor releases may break with a migration guide and
  `aegir fix` when mechanical; patch releases never break. 1.0+ follows semver
  (breaking = major, additive = minor, fix = patch). Deprecation cycle, `aegir
  fix` semantics, compatibility corpus, and stability tiers are normative in
  `spec/compatibility.md` §20 and `docs/reference/stability.md`.

Production-track Phase 1 (M6 safety model) is implemented on top of the
`0.6.0-m5` language lane in this branch: it adds `?` error propagation, `drop`
destructors/RAII, move-out of aggregate fields, annotated `unchecked` blocks
with `aegir audit`/waivers, `@repr(c)` layout attributes, exported `extern "C"`
definitions with generated C headers, and `stdlib/sync` RAII guards. The
version string remains `0.6.0-m5` until the milestone integration bumps the
lane; diagnostics `E0348`–`E0373`, keywords `drop`/`unchecked`/`const`/`global`/
`f32`/`f64`/`loop`/`do`/`defer`/`goto`/`trait`/`impl`/`fn`/`throw`/`try`/`catch`/`pub`/
`select`/`scope`/`async`,
and grammar productions
`attribute`/`drop_decl`/`unchecked_stmt`/`const_decl`/`global_decl`/`float_literal`/
`match_expr`/`match_expr_arm`/`loop_label`/`loop_stmt`/`do_stmt`/`defer_stmt`/
`format_spec`/`goto_stmt`/`labeled_stmt`/`trait_decl`/`impl_decl`/`bound_list`/
`method_call`/`function_type`/`throw_stmt`/`try_stmt`/`scope_stmt`/`select_stmt`/
`select_arm` are recorded in
`spec/diagnostics.md`, `spec/01-lexical.md`, and `grammar/grammar.ebnf`.
The deferred declarations feature accepts immutable module-scope and lexically
scoped block-scope `const NAME: Type = expr;` declarations, the float vertical
slice adds IEEE-754 `f32`/`f64` types, decimal float literals,
arithmetic/comparison/cast semantics, FFI/layout support, and `print_f32`/
`print_f64`; the declarations slice accepts explicit module globals
`global NAME: Type = expr;` (atomic scalar/float, runtime dependency-ordered
initialization, synchronized non-scalar values, reverse-order drop cleanup,
restricted single-thread borrows/reference aliases) and non-extern prototypes
including generic templates and contract-bearing matching forms
(completing the former `deferred.globals_ext` slice), the deferred loop-forms
slice accepts `loop statement`, `do block while (condition);`, and loop labels
with labeled `break`/`continue` on `while`/`for`/`loop`/`do`
(`spec/05-statements.md` §05.8, §05.15–§05.16), the defer/for-contracts slice
accepts `defer statement` as a direct block item (`spec/02-grammar.md` §02.15,
`spec/05-statements.md` §05.17) and `invariant`/`decreases` clauses on `for`
loops (`spec/05-statements.md` §05.13, `spec/contracts.md` §13.3), and the
goto/general-label slice accepts function-scoped `goto label;` and
`label: statement` with scope/initialization/cleanup validation (`E0361`),
label resolution (`E0354`), backward-goto move barriers (`E0401`), and
defer-bounded rejection (`E0357`) (`spec/05-statements.md` §05.18), while the
bootstrap subset still excludes loop/general labels, `goto`, `loop`/`do`,
`defer`, `for` contracts, mutable globals, and prototypes. Match extensions accept match expressions, wildcard `_`/bool/
integer patterns, and guards with `E0356` for match-expression arm type
mismatches (`spec/03-types.md` §03.9, `spec/04-expressions.md` §04.14,
`spec/05-statements.md` §05.12). The deferred string slice accepts byte
indexing `s[i]` (`i64` index, `i32` byte result, `R0011` bounds), bytewise
lexicographic ordering `< <= > >=` on `str` (reusing `E0344`/`E0314`), and
`$"..."` string interpolation with canonical print-style scalar formatting,
per-placeholder format specifiers (`{expr:spec}`, §01.12/§02.16/§03.21/§04.22,
`E0360` for malformed/type-incompatible specifiers), typed placeholders
(`E0306` for unsupported types), static literal/entry limits, and `R0013`
runtime length/allocation bounds; no separate printf-style format macros are
added. The production-track tooling
slice adds the versioned `lang.fmt.toml` formatter config (`schema = 1`,
optional `line_width`, discovery/precedence per `spec/tooling.md` §17.1) and
updated source-only editor packages (Vim syntax, Helix, VS Code TextMate
fallback, Zed, Emacs) covering the current language surface; see
`spec/06-declarations.md` §06.13, `spec/04-expressions.md` §04.21, and
`spec/diagnostics.md`. The concurrency extension accepts generic payload
handles (`chan[T]`/`mutex[T]`/`atomic[T]`), explicit atomic orderings/fences
via `*_ord` builtins, channel `select`, scoped threads via `scope { ... }`,
FIFO M:N `async`/`await` tasks with cooperative cancellation, and
unchecked-gated futex-style `atomic_wait`/`atomic_wake_*`
(`spec/concurrency.md` §10.6–§10.11).

## §V.4 Change history

| Version | Date | Change |
|---|---|---|
| `0.1.0-m0` | M0 | Initial normative M0 specification, grammar, CLI reference, diagnostic registry, feature matrix, and documentation. |
| `0.2.0-m1` | 2026-12-17 | M1: structs and enums with Copy scalar fields/payloads, exhaustive `match` statements, `as` casts, parameter-only shared/mutable references, moves and borrow checking, 17 new diagnostic codes, bytecode v2 with type table and aggregate/reference/cast ops, spec-check/simplicity budgets, updated grammar/docs. |
| `0.3.0-m2` | 2026-12-17 | M2: verified bytecode/IR v3 with function names/flags and place-stores, native AOT C backend (`aegir build`, `aegir run --release`, `--emit=c|ir`, `--link`), `librt` runtime ABI, `extern "C"` value-only FFI (E0330), OS-thread concurrency (`spawn`/`Thread`/`chan`/`mutex`/`atomic`, E0331–E0332, R0004–R0005), cheap verified optimizer with identity check elision, fuzzing/property/golden/benchmark/TSan gates, 25 keywords/21 builtins/52 diagnostics/6 traps, updated grammar/spec/docs. |
| `0.4.0-m3` | 2026-12-18 | M3: contracts (`requires`/`ensures`/`invariant`/`decreases`, E0333, R0006–R0009) with source-located trap stack frames, bytecode v4 line/col tables and `contract_check`, `aegir verify` with built-in/external solver, obligation IDs/hashes, waivers, cache, counterexamples, JSON output; `#line`/DWARF debug info and gdb tooling, `-v`/JSON stage timing, JSON diagnostics, security threat model/limits/regression suite, CI/release engineering and mirrored local gates; 29 keywords/58 grammar productions/53 diagnostics/10 traps, updated grammar/spec/docs. |
| `0.5.0-m4` | 2026-12-18 | M4: modules/imports and package loader, prelude `Option`/`Result`, arrays/indexing, `for`, string builtins, `assert`, `buf`/slot primitives, generics, nested aggregates, E0340–E0346, R0010–R0013; in-language stdlib (`core`, `io`, `math`, `os`, `testing`, `text::string`, `collections::{vec,map,set}`); tools `fmt`/`lint`/`doc`/`test`/`lsp`/`bench` and package commands (`add`/`remove`/`update`/`tree`/`fetch`/`vendor`) with manifest/lock/vendor/offline and content-addressed build cache; lint warnings W0101–W0106/W0199; tree-sitter grammar + editor configs; examples/benchmarks/docs/CI updates; 31 keywords/63 grammar productions/34 builtins/60 diagnostics/14 traps/7 warnings. |
| `0.6.0-m5` | 2026-12-18 | M5: stability policy (`docs/reference/stability.md`, `spec/compatibility.md`), deprecation marker/`W0200`/`E0347`, `aegir fix` codemods, compatibility corpus, migration 0.6.0-m5; agent ergonomics (uniform JSON diagnostics, `version`/`run --json` envelopes, determinism/suggestions/agent harness, complexity report); community/process docs/templates and tested onboarding; five file/arg builtins (39 total), bytecode v6/ABI 4; real self-hosting subset compiler `bootstrap/` with pinned stage0, stage1/stage2/stage3 fixpoint equality, dual stdlib subset, parity tests, and retirement criteria (`spec/bootstrap.md`); production-track M6 additions on the same `0.6.0-m5` lane (safety/declarations/loops/interpolation, goto/labels, static-dispatch traits/bounds, static `fn` parameters and typed exceptions, slices/pointers, module privacy, registry protocol, and the concurrency extension: generic payload handles, explicit atomic orderings/fences, channel `select`, scoped threads, FIFO M:N async tasks with cancellation, unchecked-gated wait/wake; the error-values completion slice adds first-class function values/lambdas/closures, generic traits/`From` conversion, Option/custom `?`, cross-thread exception propagation/backtraces, `lambda_expr`, and `E0409`–`E0411`): 51 keywords, 102 grammar productions (including match expressions/guards, loop forms, interpolation/format_spec, defer_stmt, global_decl, goto/labels, trait/impl declarations, bounds, method calls, function_type, lambda_expr, throw_stmt/try_stmt, scope_stmt/select_stmt/select_arm, and in-place slice/pointer/handle type_args/spawn async forms), 82 builtins, 100 compile diagnostics (E0348–E0441 including E0409–E0411 and E0419–E0441), 16 traps, 8 warnings, 22 prelude items, 331 feature rows (328 accepted / 3 deferred), bytecode v9, runtime ABI 7; string interpolation/format specifiers are accepted (`{expr:spec}` with align/sign/zero/width/precision/radix/notation, `R0013` bounds) and uncaught `R0015` reports structured throw-site backtraces. |

## §V.5 Section numbering stability

Specification sections use stable `§NN.M` identifiers (`§00`–`§08` existing
files, `§10` `spec/concurrency.md`, `§11` `spec/ffi.md`, `§12`
`spec/runtime.md`, `§13` `spec/contracts.md`, `§14` `spec/modules.md`, `§15`
`spec/packages.md`, `§16` `spec/style.md`, `§17` `spec/tooling.md`, `§18`
`spec/stdlib.md`, `§19` `spec/bootstrap.md`, `§20` `spec/compatibility.md`,
registry `§09` of `spec/diagnostics.md`, version `§V` of this file). Do not
renumber sections within the M5 line; append new sections or mark text
superseded when amending the spec.
`grammar/grammar.ebnf` production names are stable identifiers used by
`spec/02-grammar.md`, `spec/features.toml`, and conformance tests; production-
track additions append productions/keywords without renumbering existing
procedures or sections.
