# Aegir M3 compiler pipeline

This page explains how an M3 `.agr` source file becomes observable program
behavior: the stages, module boundaries, IR/bytecode v4, native C backend,
runtime, optimizer, diagnostics/traps, and test gates. The normative
specification is [`spec/`](../../spec/00-overview.md).

## Invariants

The M3 implementation preserves these properties on every input within the
normative limits:

- **Fixed phase order.** Driver/read → lex → parse → semantic check →
  lower/verify/optimize (verified) → dev VM (`lang run`) or C emission → host
  `cc` → link `librt` (`lang build`, `lang run --release`). `lang verify`
  runs the front end, extracts contract obligations, solves/caches them, and
  writes reports under `build/verify/`. See
  [`spec/00-overview.md` §00.4](../../spec/00-overview.md) and
  [`spec/08-errors.md` §08.1](../../spec/08-errors.md).
- **At most one diagnostic per invocation.** Lexical errors take precedence
  over syntax over semantic; each phase stops at its first error.
- **Deterministic diagnostics and artifacts.** Same input/flags produce the
  same diagnostic code/line/byte column and byte-identical IR, emitted C, and
  installed native program (golden gate).
- **No safe-code undefined behavior.** Well-typed programs either have a
  defined result or trap with a registered `R####` code; moves/borrows forbid
  use-after-move/dangling/exclusive mutable aliases, and Send/Share + moved
  values + synchronized handles forbid data races in safe code. Generated C is
  compiled with `-Wall -Wextra -Werror` and tested under ASan/UBSan/TSan.
- **Observable behavior is exactly stdout bytes, stderr bytes, and exit code.**
  VM, reference interpreter, and native backend agree for all conformance
  programs (except documented `R0005` on VM `extern` calls).
- **Limits enforced before host exhaustion.** Source/lexical/parameter/
  aggregate/nesting/call-depth limits produce the specified diagnostics/traps;
  decoder/verifier/fuzz harnesses are bounds-checked on untrusted data.
- **No hidden GC/RC/clone/locks.** Moves, borrows, field access, casts are O(1)
  semantic operations; runtime threads/locks initialize only on explicit
  concurrency operations.

## End-to-end flow

```text
  .agr bytes
      │
      ▼
  [driver] ── CLI args, .agr extension, read file, file-size limit (E0205)
      │
      ▼
  [lexer] ── UTF-8/BOM/NUL, 29 keywords, tokens/literals, E01xx
      │  token stream (1-based line, byte column)
      ▼
  [parser] ── recursive descent + precedence climbing; struct/enum/match/cast/
      │      borrow/extern/spawn AST; requires/ensures/invariant/decreases
      │      contracts; limits E0205; E02xx
      ▼
  [sema] ── type decls → signatures (incl. extern FFI-safe, Thread, contract
      │      clause types/purity E0333) → main check → body pass (types,
      │      moves/borrows, Send/FFI rules, loop clauses); E03xx/E04xx;
      │      lang check stops here
      ▼
  [ir/lower] ── BcModule v4 (type table incl. 11 builtins, function names/
      │         flags, line/col tables, contract checks R0006-R0009,
      │         aggregate/ref/cast/place-store/spawn ops)
      ├── dev path (`lang run`): encode → bounds-checked decode → verify →
      │      stack VM (aggregate arena, runtime concurrency/printing/traps
      │      with source-located frames)
      ├── verify path (`lang verify`): obligation extraction (requires/
      │      ensures/loop invariants/decreases + callsite preconditions) →
      │      built-in linear/bool solver or external `--solver` SMT-LIB2
      │      (argv exec + timeout) → cache/waiver/report writes under
      │      build/verify → exit status by default static policy
      └── native path (`lang build`/`run --release`):
             verify → cheap optimizer (verify before/after each pass) →
             emit deterministic C11 with layout _Static_asserts, `#line`/
             rt_set_loc/rt_frame_enter → fork/execvp cc -g -O2 -Wall
             -Wextra -Werror + librt + -pthread → atomic rename → executable
      ▼
  exit code: main's i32 & 0xFF, or 101 on trap (with frame report)
```

## Module boundaries

| Module | Responsibility | May depend on |
|---|---|---|
| Driver / CLI | `run` (VM or `--release`), `build` (emit C/IR, cc driver, temp/atomic install, `--link`), `check`, `verify` (options/JSON/exit policy/report paths), `version`, `--help`; `-v` timings, `--json` diagnostics, streams/exit codes, E0000 context. | Common, front end, IR, VM, Codegen, Verify, Runtime locating |
| Common | Source spans/positions, diagnostic registry/base messages/render, internal error format, arenas, checked size arithmetic, I/O write-all. | Host C library |
| Lexer | UTF-8/BOM/NUL validation; whole-file tokenization; 29 keywords and M2 punctuation; `E01xx`/file-size `E0205`. | Common |
| Parser / AST | Recursive descent + precedence climbing against `grammar.ebnf`; struct/enum/match/cast/borrow/extern/spawn/contract AST; limits `E0205`. | Lexer tokens, Common, AST |
| Semantic checker (sema) | Type/signature/main/body passes; TypeIds including chan/mutex/atomic/Thread and interned refs; moves/borrows; FFI-safe signature check (`E0330`); spawn/Send (`E0331`/`E0332`); contract clause checking/pure fragment (`E0333`) and `result`/`old` scoping; builtins/ref args. | AST, Common |
| Typed IR / lowering | Lower typed AST to `BcModule` v3 with types, names/flags, aggregate/reference/cast/place-store/spawn ops; internal errors `E0000`. | Typed AST, Common |
| Bytecode encoder/decoder/verifier | Deterministic v3 encoding (magic `AGRM`, version 4), bounds-checked total decode of untrusted bytes, structural/CFG/abstract-stack verifier including M2 ops/extern shapes/spawn. | Typed IR, Common |
| Layout (`ir/layout.c`) | Shared LP64 sizes/alignments for builtins/strings/structs/enums/refs/handles; C emitter asserts them with `_Static_assert`; unit tests assert host C matches. | Bytecode types, Common |
| Optimizer (`ir/optimize.c`) | Verified cheap passes: constant fold (trap-preserving), push/pop/NOP/DCE removal, identity check elision (`--no-check-elision`); jump-target remap; stats. | Bytecode, verifier, Common |
| C emitter (`codegen/emit_c.c`) | Deterministic plain C11 from verified IR; stack-slot analysis/emitter, `_Static_assert` layouts/ABI v2, extern prototypes, spawn trampolines, `#line`/`rt_set_loc`/`rt_frame_enter`, runtime/trap calls; stable IR text dump with `@line:col` (`--emit=ir`). | Bytecode, layout, sema builtins |
| Runtime (`src/runtime/rt.c`, `librt.a`) | Compiler-independent C11 runtime: print/IO, frame/trap reports (`R0000`–`R0009`), allocator hooks/counters, checked slice/cstr helpers, inline checked arithmetic/frame depth, pthread/C11-atomic concurrency primitives. | libc/pthreads only |
| VM (`src/vm/`) | Execute verified bytecode; arena values/refs; line/col frame stack; runtime concurrency/printing/traps with source frames; interp parity with reference/native. | Bytecode, sema builtins, Runtime |
| Verify (`src/verify/`) | Obligation extraction/hashes, built-in linear/bool solver, external SMT solver argv+timeout, waivers, cache, reports/JSON. | Front end/IR, Common, Runtime locating |
| Reference interpreter (`tools/reference/refinterp.py`) | Independent executable semantics oracle including concurrency/FFI/type checks, contracts/traps/frames and `--verify` annotations; stdlib-only Python. | Python stdlib |
| Spec-check (`tools/spec-check/`) | Validate feature matrix, grammar/diag coverage, docs anchors, budgets, orphan tests, deferred probes. | Python stdlib |
| Bench/fuzz/property/security/debug tools | `tools/bench/run_bench.py`, `tests/fuzz/*`, `tests/properties/*`, `tests/ffi/*`, `tests/golden/*`, `tests/verify/*`, `tests/security/*`, `tests/debug/*`, `tests/examples/*`, `scripts/*`. | cc/rustc/clang/python/gdb |

## Diagnostics and traps

- Compile-time diagnostics (`E####`) use the M1 three-line format
  `<path>:<line>:<col>: error[E####]: <message>` + source + caret (byte
  columns; tabs preserved). `E0000` uses
  `lang: internal error[E0000]: <detail>`.
- Registry: 53 compile-time codes and 10 traps: `E0000`,
  `E0101`–`E0107`, `E0201`–`E0205`, `E0301`–`E0333`,
  `E0401`–`E0407`; `R0000`–`R0009`.
- Runtime traps first write `runtime error[R####]: <message>` to stderr,
  followed by `  at <file>:<line>:<col> in <func>` frames innermost→outermost
  (cap 32, then `  ... N more frames`), flush stdout first, and exit 101.
  `R0001` distinguishes `division by zero` vs `modulo by zero`; `R0002`
  `integer overflow`; `R0003` `call depth limit exceeded`; `R0004` `thread
  creation failed`; `R0005` `external call unavailable in VM`; `R0006`
  `precondition failed`; `R0007` `postcondition failed`; `R0008` `loop
  invariant failed`; `R0009` `decreases violation`; `R0000` `internal VM
  error` (optional `: <detail>`). The VM, reference interpreter, and native
  runtime share the same report format; a trap in any thread has the same
  process-wide behavior.
- `--json` compile/check/build/run/verify diagnostics use schema version 1 on
  stdout; `-v` prints stable-order stage timings to stderr. Internal `E0000`
  includes compiler/input/command context lines.
- Native `cc`/link failures print cc diagnostics plus `lang: error: C compiler
  failed` and exit 1.

## Failure modes and debugging

- **Wrong diagnostic phase/position** — lexer scans whole file first; parser
  left-to-right; sema order is type decls, signatures, main, bodies. Check
  byte columns and caret tabs.
- **M0/M1 regressions** — run `tests/run-tests.sh --ref --native build/<config>/lang`;
  every conformance program is compared across VM, reference, and native.
- **C vs Python divergence** — update `src/sema/sema.c` and
  `tools/reference/refinterp.py` together with a conformance test and run
  `--ref --native` (lesson L009).
- **Signed overflow wrapped / trap mismatch** — VM and runtime use checked
  helpers for signed add/sub/mul/neg/div/mod; unsigned wraps; optimizer never
  folds a trapping operation. Native `rt_*` helpers are inline in `rt.h`.
- **Generated C compile warning** — generated C is expected warning-free with
  `-Wall -Wextra -Werror` (only `-Wno-infinite-recursion` is suppressed for
  user recursion). Unused locals/stack/string tables are `(void)`-referenced.
  Malicious string bytes are emitted as numeric byte arrays (no C injection).
- **R0000 on valid input** — bytecode verifier/VM/runtime defect; verified
  modules must not trap R0000 (except internal OOM/detail paths).
- **E0000 on hostile input** — limits and decoder bounds must reject inputs
  before recursion/allocation overflow; fuzz with `make fuzz`.

## Tests and gates

- `make` builds `build/$(CONFIG)/lang` and `librt.a`; configs: `release`,
  `debug`, `asan` (`-fsanitize=address,undefined -fno-sanitize-recover=all`),
  `tsan` (`-fsanitize=thread`). All C sources compile with warnings-as-errors.
- `make spec-check` validates feature matrix/coverage/budgets/anchors/deferred
  probes against the built compiler.
- `make unit` builds and runs host unit tests (`tests/unit/test_core.c`):
  arena/bounds, bytecode v4 encode/decode/verify, M1/M2 VM ops, layout,
  optimizer fold/elision/trap-preservation, emitter/IR determinism, runtime
  helpers/allocator hooks/concurrency primitives.
- `make test` runs `spec-check`, `tests/run-tests.sh --ref --native` (triple
  VM/ref/native parity on all conformance tests including contracts and
  `// verify:` annotations), FFI interop (`tests/ffi/run-ffi-tests.sh`),
  golden IR/C snapshots (`tests/golden/check-goldens.sh`), deterministic
  property programs (`tests/properties/run-properties.sh`), verify suite
  (`tests/verify/run-verify-tests.sh`), security suite
  (`tests/security/run-security-tests.sh`), debug/gdb suite
  (`tests/debug/run-debug-tests.sh`), examples check
  (`tests/examples/run-examples.sh`), and `scripts/check-forbidden.sh`.
- `make verify`, `make security`, `make debug-test`, `make examples`,
  `make release-dry-run`, and `make gate`/`make ci-local` wrap the M3 gates;
  `scripts/ci-local.sh` and `.github/workflows/ci.yml` run the same matrix.
- `make unit` includes M3 solver/obligation, bytecode v4 line-table, trap
  formatting, and JSON diagnostic tests.
- `make fuzz` builds libFuzzer targets (lexer, parser, typechecker, bytecode
  loader, IR verifier) with `-fsanitize=fuzzer,address,undefined` and runs
  bounded smoke runs on checked-in seed corpora.
- `make tsan-test` builds `CONFIG=tsan` and runs concurrency conformance on
  VM and native backends with TSan.
- `make bench`/`bench-report` runs the C/Rust runtime baseline corpus and
  compile-time budgets (`benchmarks/README.md`).

## Deferred beyond M3

See `spec/00-overview.md` §00.6 and the `deferred.*` rows in
`spec/features.toml`: control-flow sugar (`for`/loop/match-expression/
patterns), declarations (globals/consts/generics/modules/methods/callbacks),
floats/arrays/slices/raw pointers/nested aggregates/RC/drop/unchecked,
string operations/indexing, warnings (`W####`), CLI test/bench/fmt/doc/lsp
subcommands, aggressive optimizers/LTO, incremental/package builds, pointer/
string/callback FFI, generic concurrency payloads/RAII guards/relaxed
orderings/select/async, LSP/editors, and self-hosting. Contracts and
`lang verify` are accepted in M3.

## See also

- [Normative overview and execution model](../../spec/00-overview.md)
- [Runtime/backend specification](../../spec/runtime.md)
- [Concurrency specification](../../spec/concurrency.md)
- [FFI specification](../../spec/ffi.md)
- [ABI reference](abi.md)
- [Optimizer notes](optimizer.md)
- [Diagnostic registry](../../spec/diagnostics.md)
- [Feature matrix](../../spec/features.toml)
- [Language reference](../reference/language.md)
- [CLI reference](../reference/cli.md)
- [Error reference](../reference/errors.md)
- [Coverage map](../reference/coverage.md)
