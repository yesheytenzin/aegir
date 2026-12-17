---
name: debug-info-and-tooling
description: Give the new language production-grade debugging and profiling — DWARF/line info mapping emitted code to source spans, stack traces and symbolization, panic/trap reports, gdb/lldb workflow, runtime counters, and compiler stage timing. Use when implementing codegen debug info, stack traces, panic messages, profiling tools, or debugging compiler/runtime bugs.
license: MIT
---

# Debug Info and Debugging Tooling

A language that agents and users debug must point from any runtime failure or slowdown back to the exact `.lang` source line and make compiler/runtime bugs reproducible. Debug info is emitted by the backend, threaded from spans, and tested — not best-effort.

## Source mapping and debug info

- **Spans flow end-to-end:** AST/IR/bytecode instructions carry `Span` (`spec-and-grammar`, `ir-and-bytecode`). Release C emitter emits `#line <line> "<file>"` directives before generated code corresponding to source spans; bytecode carries a line/span table. Debug builds (`debug` config) include full span maps; release includes line tables (default) and can include full DWARF (`-g`) via `cc -g` on emitted C.
- **Symbol names:** deterministic mangled names with a demangler for tooling, plus a sidecar symbol map (`build/<config>/<name>.sym`) mapping address/function to `.lang` path/line (for stack traces without DWARF dependency). Emit function names human-readable in tables even if C symbols are mangled.
- **Stack traces:** runtime `rt_trap`/panic walks the stack (`backtrace()`/libunwind or frame pointers in debug/`-fno-omit-frame-pointer`) and symbolizes using DWARF if present, else the `.sym` table, printing innermost-to-outermost `.lang` frames with file:line (skip runtime frames or mark them `[runtime]`). Cap depth and output size; truncated marker; deterministic. Release default: trap prints code, message, top N `.lang` frames when symbol info available (document when stripped).
- **Trap/panic report format:** `thread '<main>' trapped at file:line:col: R#### message`, frames, optional note "run with --debug for full trace" (if truncated). No raw hex dumps unless requested. Same registered codes as `diagnostics-and-errors`.
- **gdb/lldb workflow documented** (`docs/internals/debugging.md`): `lang build --debug && gdb build/debug/<name>`; breakpoints on `.lang` file:line work via `#line`/DWARF; printing language values (C struct mapping tables/pretty printers optionally shipped in `tools/debug/`); stepping through generated C has expected mappings; document limitations explicitly (optimized values unavailable, inlining frames, FFI frames).
- **Coroutine/thread names:** generated C sets thread names (`pthread_setname_np`) for language threads when cheap/debug; stack traces include thread id/name.

## Compiler and runtime observability

- **`-v` stage timing in compiler:** lex/parse/sema/ir/lower/opt/verify/emit/cc/link durations and unit counts on stderr, machine JSON with `--json`; used by compile-time benchmarks (`optimizer-and-benchmarks`) and cached/uncached reporting. No timing in output artifacts (reproducibility).
- **Runtime counters (debug/tests, opt-in env or API):** allocs/frees/bytes, RC ops (if model uses RC), bounds/overflow checks executed, channel ops, traps. Exposed in `tests` via instrumented allocator/runtime (`runtime-and-ffi`); benchmarks can run with counters off to keep measurement clean. Runtime instrumentation off in release by default; `--profile`/feature flag compiles in minimal counters.
- **Profiling guidance:** `perf record` on release binary with frame pointers available on request (`-fno-omit-frame-pointer` in a `profile` config) or DWARF; flamegraph script in `scripts/`/`benchmarks/`; document how to map `perf` samples to `.lang` lines via symbol map/DWARF; `lang build --profile` config preset (release optimizations + frames + debug line info) with documented bound cost.
- **Crash diagnostics (compiler itself):** ICE handler prints language version, compiler version/git hash, command line, input file, and asks for bug report; no silent segfault for known invariants (use internal `assert`/checked paths per `c-best-practices`). Compiler builds with ASan/UBSan config (`makefile`).
- **Reproducible debugging:** `--emit=c|ir|bytecode` and `-v` make it possible to isolate front end vs backend; every test failure in harness prints the program/seed/command (`test-and-conformance-harness`).

## Tests and gates

- **Span/line mapping tests:** for each emitted construct (expressions, loops, match, traps, function calls), trigger a trap or breakpoint and assert reported `.lang` file:line (and column where available) matches the source span; goldens for stack trace formatting with normalization of addresses/paths.
- **Debug info tests** (where toolchain supports): compile with `-g`, run a script under gdb/lldb that sets a breakpoint at a `.lang` line and prints a frame/line, asserting success; CI job with gdb available, skip explicitly if absent (`--allow-skip` policy).
- **Symbol map tests:** `.sym` table covers all emitted functions; demangler round-trips names; stripped binary stack trace uses map or prints documented fallback.
- **Counter tests:** known program yields expected alloc/check counts in debug; counters add zero presence in release (symbol check/size check).
- **Compiler timing JSON** snapshot schema test; `-v` output stable order.
- Sanitizer builds: ASan/UBSan on debug emit, test stack trace code under ASan (no leaks/OOB while unwinding).

## Checklist

- [ ] New construct/opcode: span propagated through lowering to codegen; line table/DWARF mapping test; trap location verified.
- [ ] Stack traces deterministic, capped, symbolized (DWARF/sym table), runtime frames marked; no leaks/OOB on unwind path.
- [ ] Release binary behavior documented when stripped (what trace output is available); debug/profile configs documented.
- [ ] gdb/lldb workflow docs updated and covered by CI test where available.
- [ ] `-v`/`--json` timing includes new stage; no timings/absolute paths leak into artifacts.
- [ ] Runtime counters opt-in only, tested 0 in release; profiling script works with symbol mapping.
