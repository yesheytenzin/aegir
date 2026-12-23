# Aegir M3 — Contracts, Runtime Checks, and `aegir verify`

This section is normative for M3. It defines the contract surface, runtime
enforcement semantics, proof-obligation extraction, the built-in and optional
external solver paths, waivers, proof caching, and the `aegir verify` CLI.

## §13.1 Scope and design

Aegir contracts are C-family, statement-terminated clauses attached to
function declarations, `while` statements, and C-style `for` statements:

```ebnf
function_decl   = type , identifier , "(" , [ param_list ] , ")" ,
                  { contract_clause } , block ;
contract_clause = ( "requires" | "ensures" ) , expression , ";" ;
while_stmt      = [ loop_label ] , "while" , "(" , expression , ")" ,
                  { loop_clause } , statement ;
for_stmt        = [ loop_label ] , "for" , "(" , ( local_decl | ";" ) ,
                  expression , ";" ,
                  [ ( lvalue , ( "=" | compound_op ) , expression )
                  | expression ] , ")" , { loop_clause } , statement ;
loop_clause     = ( "invariant" | "decreases" ) , expression , ";" ;
```

Loop contracts are syntactically accepted on `while` and `for` statements; an
`invariant`/`decreases` clause on `loop` or `do ... while` is rejected with
`E0355` at the clause keyword (§05.15–§05.16). There is no module attribute or
`verify` declaration in M3: the verification mode is selected by the
`aegir verify` command (§13.6). Runtime contract checks
are configuration-independent (§13.4) so the VM, reference interpreter, and
native backend have identical observable semantics.

## §13.2 Function contracts: `requires` and `ensures`

* `requires <expr>;` clauses appear after the parameter list and before the
  function body block. They are **preconditions**: evaluated on every call
  entry in source order after parameters are bound and before the body runs.
  Each clause expression MUST have type `bool`.
* `ensures <expr>;` clauses also appear after the parameter list. They are
  **postconditions**: evaluated in source order immediately before every
  function return, including implicit fall-through of a `void` function. Each
  expression MUST have type `bool`.
* A function may have zero or more `requires` and `ensures` clauses in any
  source order. All `requires` clauses are checked at entry and all `ensures`
  clauses at exit, in their respective source order regardless of interleaving
  in the declaration.
* Contract clauses are not allowed on `extern` declarations; the grammar
  rejects `extern` clauses (`E0202`).
* Inside `requires`, only function parameters are in scope.
* Inside `ensures`, function parameters (denoting their value at the return
  point), the contextual name `result` (the return value; available only in a
  non-`void` function whose return type is a verified scalar), and
  `old(param)` (the entry value of exactly one parameter, evaluated before
  `requires` checks and before the body) are in scope. `result` always denotes
  the return value inside `ensures`, even if a parameter is named `result`.
  `old` is recognized only in `old(ident)` form inside `ensures`.
* A parameter may be assigned by the body; an `ensures` reference to `p`
  observes the value at return, while `old(p)` observes the value at entry.
* `result` requires a `bool`, `i32`, `i64`, `u32`, or `u64` return type;
  `old(p)` and every contract variable must have one of those scalar types.
  `ensures` on a `void` function may use parameters and `old(p)` but not
  `result`.
* Function parameters are unique (`E0313`); contract clauses do not change
  that rule.

## §13.3 Loop contracts: `invariant` and `decreases`

Loop contract clauses are supported on every `while` and `for` statement,
including nested loops, with the same clause syntax, fragment, types, source
order, and trap codes:

* `invariant <expr>;` clauses MUST have type `bool`. They are evaluated on loop
  entry (before the first condition test) and after every completed or
  `continue`-terminated iteration, before the next condition test, in source
  order among the loop clauses. A false invariant traps `R0008` at the
  `invariant` keyword location.
* `decreases <expr>;` clauses MUST have an integer type (`i32`, `i64`, `u32`,
  or `u64`). On loop entry the measure is evaluated and MUST be `>= 0`; on
  every subsequent iteration step it is re-evaluated and MUST be `>= 0` and
  strictly less than the previous iteration's value. Any violation traps
  `R0009` at the `decreases` keyword location.
* Loop clause expressions may reference parameters and locals visible at the
  loop statement in the current lexical scope; for `for`, the initializer
  variable is also in scope and its value is established by executing `init`
  before entry checks. They MUST NOT reference `result` or `old(...)` (only
  `ensures` has those names). Clause evaluation uses the normal expression
  evaluation order and trapping rules.
* Evaluation points:
  * `while`: on entry before the first condition test; after each normal body
    completion or `continue`, before the next condition test. `break` exits
    without a post-body check.
  * `for`: `init` executes once first; entry checks run after `init` and
    before the first condition test; after each normal body completion or
    `continue`, `step` executes (continue jumps to `step`), then post-iteration
    checks run before the next condition test. `break` exits without post
    checks; condition-false exit also does not run post checks.
* Runtime loop checks execute at entry even if the condition is initially
  false. Deferred statements and destructors on loop exit follow §05.17 and
  §07.9.

## §13.4 Runtime enforcement and configuration behavior

Contracts are **always checked at runtime in M3** for all three execution
engines (dev VM, native C backend, and reference interpreter), at every
optimization level. M3 has no debug-only or release-omitted contract mode;
consequently VM/native/reference parity gates cover contract behavior
identically. Static proof via `aegir verify` is a separate gate and does not
remove runtime checks in M3 (proof-backed check elision remains limited to the
documented optimizer identities in §12.3).

Contract checks trap with the registered runtime codes:

| Code | Base message | Trigger |
|---|---|---|
| `R0006` | `precondition failed` | A `requires` clause evaluated `false` on function entry. |
| `R0007` | `postcondition failed` | An `ensures` clause evaluated `false` before return. |
| `R0008` | `loop invariant failed` | An `invariant` clause evaluated `false` at entry or after an iteration. |
| `R0009` | `decreases violation` | A `decreases` measure was negative or failed to strictly decrease. |

These traps use the standard §08.2 trap report, exit code `101`, stdout
flush, and source-located stack frames. The trap location for a failed contract
clause is the clause keyword (`requires`, `ensures`, `invariant`, or
`decreases`); traps while evaluating a contract expression use the normal
expression operator location.

## §13.5 Contract expression fragment

Contract expressions are ordinary Aegir expression syntax restricted to pure
terms. A clause violating any rule below is rejected at compile time with
`E0333` (`invalid contract`), before the function body is checked:

* Allowed atoms: `bool` literals, integer literals (range-checked in context),
  parenthesized expressions, in-scope contract variables (`requires`: params;
  `ensures`: params/`result`/`old(param)`; loop clauses: visible params and
  locals), and `old(param)` inside `ensures` only.
* Allowed operators: unary `-` on signed integers, unary `!` on `bool`,
  binary `+ - * / %` on the same signed or unsigned integer type, comparisons
  `< <= > >=` on integers, equality `== !=` on `bool` or the same integer
  type, and short-circuit `&&`/`||` on `bool`. Integer literals and negated
  literals are contextually typed exactly as in ordinary expressions, so
  out-of-range literals in contracts are `E0333`.
* Disallowed in contracts (all `E0333` at the offending expression/token):
  function calls (other than `old(param)` in `ensures`), `spawn`, field
  access, struct literals, enum constructors/`match`, borrows `&`/`&mut`,
  references, casts `as`, dereference `*`, strings, and any variable whose
  type is not `bool` or an integer type. Names not visible in the contract
  scope, `result` outside `ensures` or in a `void` function, `old` outside
  `ensures`, and `old` of a non-parameter are `E0333`.
* Evaluation of contract expressions uses the ordinary §04 evaluation and
  trap rules: e.g. a contract expression dividing by zero traps `R0001`, and
  signed overflow traps `R0002`. Such a trap occurs at the expression's
  operator location, not at the clause keyword.
* There are no side effects in the allowed fragment; assignment, `return`, and
  declarations are not expressions and cannot appear in clauses.

## §13.6 Static verification modes and obligations

`aegir verify` extracts proof obligations from a successfully compiled program.
The default mode is **static**: every obligation must be `proved`; any
`failed` or `unknown` obligation, or any unjustified waiver, makes `aegir
verify` exit nonzero. The optional `--allow-runtime` flag is the explicit
runtime-fallback mode: `unknown` obligations are reported as `runtime`
(meaning intentionally left to the always-on runtime checks) and do not fail
the command; `failed` obligations and unjustified waivers still fail.

Obligation kinds and extraction:

1. **`ensures`** (one per `ensures` clause of each defined function, ID
   `V<module>.<func>.ensures.<n>`): under the function's assumed `requires`
   clauses and parameter type ranges, the clause must hold with `result`
   bound to the returned expression and `old(p)` bound to entry parameters on
   every return path whose body is within the verified fragment. Straight-line
   assignments, local declarations with scalar values, `if`/`else`, and
   `return` are analyzed symbolically; an unsupported body is not assumed and
   the verifier only proves clauses valid for arbitrary values (unknown
   otherwise).
2. **`invariant`** (one per `invariant` clause, ID
   `V<module>.<func>.invariant.<n>`): both the entry base case (under requires
   and path conditions) and one-step preservation (assuming the loop's
   invariants and the true condition, then symbolically executing the body)
   must hold. The clause's `n` is a deterministic per-function ordinal over all
   loop invariant clauses in source order.
3. **`decreases`** (one per `decreases` clause, ID
   `V<module>.<func>.decreases.<n>`): the entry measure must be `>= 0`, and
   after one body step the new measure must be `>= 0` and strictly less than
   the entry measure, assuming invariants and the loop condition.
4. **`requires`** (one at each call site for each `requires` clause of the
   callee, ID `V<module>.<caller>.requires.<n>`): the caller's assumed
   preconditions and path conditions at the call must imply the callee's
   clause with call arguments substituted for parameters. Both ordinary calls
   and `spawn` arguments generate these obligations. `n` is a per-caller
   ordinal in deterministic source/evaluation order. A `requires` clause with
   no callers generates no call-site obligation.

Generic function templates (including the prelude combinators with static
`fn` parameters) are not concrete executable functions and generate no
obligations themselves; their monomorphized instances are ordinary concrete
functions and are analyzed like user functions once instantiated.

`<module>` is the basename of the input file without its `.agr` suffix, with
bytes outside `[A-Za-z0-9_]` replaced by `_` (or `module` if empty). Obligation
IDs and ordering are deterministic: functions are processed in module
declaration order; within a function, `ensures`, loop clauses in source loop
and clause order, then call-site `requires` obligations in evaluation order.

Each obligation records a content hash (16 lowercase hex digits, FNV-1a
64-bit over the canonical SMT-LIB2 problem including the axioms version for
supported obligations, or over the clause/callee description for unsupported
obligations). Changing a contract clause, called clause, or analyzed body
changes the hash.

The verified static fragment is linear integer arithmetic over signed `i32`
and `i64` variables with their exact ranges, `bool`, equality/relational
comparison, logical connectives, and linear `+`/`-`/constant multiplication.
Unsigned values are supported in comparisons/equality and ranges but unsigned
wrapping arithmetic, symbolic division/modulo, nonlinear multiplication,
calls, loops inside an `ensures` body, and other constructs are outside the
proved fragment and yield `unknown` (not `proved`) unless the obligation is
vacuously true or a tautology under the assumptions. The verifier never
reports `proved` for a clause violated by a concrete execution; mutating a
clause or a bound changes the obligation from `proved` to `failed` or
`unknown`.

## §13.7 Solvers, budgets, and proof cache

* **Built-in solver** (default, no external dependencies): exact rational
  Fourier-Motzkin elimination over linear integer constraints after
  DNF/NNF boolean splitting, with integer model reconstruction for
  counterexamples. If the constraint/disjunct/variable budget is exceeded or a
  candidate model cannot be reconstructed as integers and validated, the
  obligation is `unknown`, never `proved`. `sat` with a validated integer
  model reports `failed` and renders variable values as a counterexample.
* **External solver** (`--solver <path>`, e.g. `z3`): the verifier emits
  deterministic SMT-LIB2 (`QF_LIA`, `(set-logic QF_LIA)`, declarations, type
  range assertions, one `(assert ...)`, `(check-sat)`), invokes the executable
  with explicit argv `[<path>, "-smt2", "-in"]` using `fork`/`execvp` (never a
  shell), writes the problem to stdin, reads stdout with the per-obligation
  timeout (`--timeout <ms>`, default 2000 ms), and parses `unsat` as `proved`,
  `sat` as `failed` (parsing `(define-fun ...)` model values when present),
  and `unknown`/timeout/crash/unrecognized output as `unknown`. A solver
  plug-in is explicitly not part of the TCB for soundness of the built-in
  solver; external solver results are trusted like any configured proof tool.
* **Proof cache:** keyed by obligation content hash + solver identity/version
  + compiler version + axioms version + cache schema. Default location:
  `build/verify/cache/<key>.txt`. `--no-cache` bypasses both cache reads and
  writes. Cache files are validated against the expected key and schema; a
  missing, truncated, malformed, or key-mismatched entry is treated as a cache
  miss and re-solved (cache corruption never changes a verification result).
  The cache is a local build optimization, not a trust anchor; use
  `--no-cache` in untrusted environments.
* **Budgets:** formula/disjunct/constraint/variable caps protect compile time;
  a blowup yields `unknown` with a note and never silently reports `proved`.

## §13.8 Waivers (`build/verify/waivers.json`)

Every `extern "C"` declaration is recorded as a waiver in
`build/verify/waivers.json` with file, line, column, kind `extern`, its name,
and a justification string. Sema enforces the C-compatible `extern "C"`
signature contract (`E0330`, §11.2–§11.3) including pointers, references,
slices, `str`, and callback function pointers; the verifier re-checks the
declaration's ABI and FFI-safe types and rejects a declaration outside that
contract as `"justified": false`. Pointer/slice/string/callback FFI call
sites, callback invocations, and raw pointer operations require audited
`unchecked` boundaries (§07.11); `aegir audit` separately reports every
`unchecked` site and validates waiver/annotation policy. No silent waivers
exist.
`aegir verify` writes `build/verify/obligations.json` and
`build/verify/waivers.json` (creating `build/verify/` if needed) and never
writes source files outside `build/`.

## §13.9 `aegir verify` CLI and output

```text
aegir verify <file.agr> [--list] [--json] [--no-cache]
            [--timeout <ms>] [--solver <path>] [--allow-runtime] [-v]
```

* `<file.agr>` is lexed, parsed, and semantically checked with the ordinary
  compile diagnostics; a compile error exits 1 (with the JSON diagnostics
  schema on stdout when `--json` is given) and produces no report.
* `--list`: print the deterministic human obligation table (ID, status, kind,
  location/function, callee for call obligations) plus counterexample or note
  lines and summary.
* `--json`: print one versioned JSON object to stdout (no human summary):
  ```json
  {
    "schema_version": 1,
    "tool": "aegir-verify",
    "compiler_version": "0.4.0-m3",
    "mode": "static",
    "source": "<path>",
    "ok": true,
    "summary": {"proved": 0, "failed": 0, "unknown": 0, "runtime": 0,
                "obligations": 0, "waivers": 0},
    "obligations": [
      {"id": "...", "kind": "ensures", "func": "...", "callee": null,
       "file": "...", "line": 1, "col": 1, "status": "proved",
       "hash": "0123456789abcdef", "solver": "builtin",
       "solver_time_ms": 0, "note": null, "counterexample": null}
    ],
    "waivers": [
      {"kind": "extern", "name": "...", "file": "...", "line": 1, "col": 1,
       "justification": "...", "justified": true}
    ],
    "diagnostics": []
  }
  ```
  Statuses are `proved`, `failed`, `unknown`, or `runtime`. `counterexample`
  is an object mapping variable names to decimal string values, or `null`.
* Human output ends with a summary line
  `verify: <module>: <p> proved, <f> failed, <u> unknown, <r> runtime, <n> obligation(s), <w> waiver(s) -> OK|FAILED`.
* Exit codes: `0` when `ok` (no failed/unknown obligations and all waivers
  justified; with `--allow-runtime`, unknown obligations are reported
  `runtime` and `ok` may be true), `1` when any failed/unknown obligation or
  unjustified waiver remains, `2` for CLI usage errors or inability to create
  the report/cache directory. `-v` prints stage timings to stderr in the
  standard §12.8 format (and JSON timings with `--json`).
* Obligations JSON files use deterministic ordering and contain the same
  obligation/waiver fields plus `schema_version` and `compiler_version`.

## §13.10 Runtime trap report and source-location requirement

Because contracts and arithmetic traps can fail in any function, M3 runtime
trap reports include the source location and deterministic stack frames when
native trap-frame tracking is enabled (`-O0` or `--trap-frames`); optimized
native builds without it report the exact trap code/message.
The normative format is in §08.2:

```text
runtime error[R####]: <message>
  at <file>:<line>:<col> in <func>
  ... (innermost to outermost, capped at 32 frames)
```

If more than 32 frames are active the verifier emits exactly 32 `at` lines
followed by `  ... <N> more frames` where `N = total - 32`. Runtime/C frames
are filtered from this report; only Aegir activations appear. The same format
is produced by the VM, native `librt`, and reference interpreter, including
for contract traps and threads. Trap messages themselves remain exact; only
R0000 may append `: <detail>`.
