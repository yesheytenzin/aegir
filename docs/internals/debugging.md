# Debugging Aegir programs and the compiler (M5)

Aegir M5 maps runtime failures and native debugger locations back to the exact
`.agr` source span. Normative behavior is in
[`spec/runtime.md` §12.7–§12.8](../../spec/runtime.md) and
[`spec/08-errors.md` §08.2](../../spec/08-errors.md).

## Trap reports and stack traces

Every runtime trap prints:

```text
runtime error[R0001]: division by zero
  at examples/trap.agr:5:12 in div
  at examples/trap.agr:9:10 in main
```

The first line (`runtime error[R####]: <message>`) is exact per the registry in
[`spec/diagnostics.md`](../../spec/diagnostics.md); `R0000` may append
`: <detail>`. Following lines are Aegir frames, innermost→outermost, formatted
`  at <file>:<line>:<col> in <func>`. Output is capped at 32 frames; if deeper,
a final line `  ... <N> more frames` appears. C/runtime frames are filtered out
(`rt_frame_enter`/`rt_trap_report` only record Aegir functions). Threads that
trap print their own Aegir frames; no thread id/name is printed in M5. There is
no C stack leak or allocation in the unwind path: the runtime writes a fixed
thread-local frame array.

* **Bytecode/VM and reference interpreter**: bytecode v9 carries a parallel
  line/column table for every instruction; the VM and
  `tools/reference/refinterp.py` maintain the same frame stack, so triple
  backend parity includes exact trap reports.
* **Native C**: emitted functions are named `ag_fn_<index>`. With trap-frame
  tracking enabled (`-O0` by default or `--trap-frames`), each function calls
  `rt_frame_enter(name, file)` / `rt_frame_leave()` around its body and calls
  `rt_set_loc(line, col)` before source-located potentially trapping
  instructions. Source file names are encoded as C string literals; NUL bytes
  are escaped length-safely by the runtime writer.
* **Release vs debug**: native builds default to fast trap reports (first line
  only) at `-O1` and above; pass `--trap-frames` to keep source-located frames,
  or build at `-O0` where frames are on by default. Debug and frame-enabled
  builds include full DWARF from `cc -g`; optimized builds without frames pass
  `-g1`, which keeps line tables and functions (backtraces, breakpoints) but
  not variables. Stripped binaries lose DWARF but retain the
  exact trap first line, and frame-enabled builds retain frame data in
  `librt` structures and string literals rather than reading symbols.

## Line information and gdb/lldb workflow

`aegir build` always emits `#line <line> "<file>"` before C statements
corresponding to Aegir expressions/statements, and compiles with `cc -g`
(`-g1` for optimized builds without `--trap-frames`).
Primary IR locals are named `ag_l<slot>`, parameters `ag_p<slot>` (or `ag_l`
slots), generated functions `ag_fn_<index>`. C backend temporary variables are
`ag_t<N>`; values that stay live across a jump target are `ag_s<pos>_<type>`.

GDB example (`gdb` is installed in the development environment):

```sh
build/debug/aegir build examples/tour/m3_tour.agr -o build/debug/m3_tour
gdb -q build/debug/m3_tour
(gdb) break examples/tour/m3_tour.agr:7
(gdb) run
(gdb) bt
(gdb) info locals
```

LLDB uses the same `#line` mapping: `breakpoint set --file m3_tour.agr --line 6`.
Limitations:

* In optimized native builds (`-O2`), values may be optimized out and inlining
  can collapse frames; use `-O0` for source-line stepping and local inspection.
* The VM (`aegir run`) is not a native debugger target; use `--emit=ir` (with
  `@line:col` per instruction) or trap reports. There is no separate DWARF
  emitter for bytecode in M5.
* The C backend prefixes function names for safety; break on `.agr` lines or
  `ag_fn_N`. Compiler-produced temporaries are visible but
  not language-level names.
* Stripped binaries (`strip`) cannot be stepped in gdb with `.agr` lines;
  trap reports still contain `file:line:col`.
* `#line` paths are exactly the input path passed to `aegir build` (use a
  relative path for reproducible debug info across checkout directories).

The CI/local gate includes `tests/debug/run-debug-tests.sh`, which maps a
trap to an exact `.agr` line across VM/native/reference, checks stack-trace
formatting, `-v`/`--json` schema, and drives gdb through a `.agr` breakpoint if
`gdb` is available (skipped with an explicit message only when gdb is absent;
it is present in this project's environment).

## Compiler timing and profiling

`-v` prints stage timings to stderr in stable order:

```text
stage timings:
  lex       0.123ms
  parse     0.456ms
  sema      0.789ms
  ir        0.000ms
  lower     0.000ms
  opt       0.000ms
  verify    0.000ms
  emit      0.000ms
  cc        0.000ms
  link      0.000ms
```

Compile stages not run by a command print `0.000ms` (for example `lir` onward
for `aegir check`); `cc`/`link` are separate steps for `aegir build` and include
the child process wall time. `--json -v` emits
`{"schema_version":1,"stages":[{"name":"lex","ms":0.123},...]}` to stderr.
Timings never go into emitted artifacts; recompiling twice with different
timings yields byte-identical IR/C/executables (aside from sanitizer build
differences and temp path prefix mapping).

The build system compiles the compiler with `-Wall -Wextra -Werror`; temporary
profiling can use `perf record build/release/aegir ...` with the compiler
symbols in `build/release/aegir` (debug builds include `-g3`). Generated native
programs are ordinary C11 binaries built with `-g` or `-g1`; `perf`, `valgrind`, and
gdb work on them with the Aegir line table.

## Internal compiler errors

`aegir: internal error[E0000]: <detail>` includes context lines:

```text
  compiler: aegir 0.6.0-m5
  input: <path>
  command: <argv joined by spaces>
```

Exit status is 1. E0000 indicates a compiler defect or allocation failure;
please include the input and command in bug reports (see
[`SECURITY.md`](../../SECURITY.md)). For untrusted inputs, fuzz targets under
`tests/fuzz/` and the security suite under `tests/security/` guard against
crashes/hangs.

## Profiling and counters

Runtime allocation counters (`rt_alloc_count`, `rt_free_count`,
`rt_alloc_bytes`) remain opt-in test hooks; release programs do not print
counters. Use gdb/perf/valgrind on native builds and `aegir --emit=c` to inspect
generated code. For bytecode, `--emit=ir` gives deterministic disassembly with
source locations (`@line:col` comments).
