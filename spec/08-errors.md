# Aegir M5 — Errors, Diagnostics, Traps, and Exit Codes

This section is normative. The registry of every diagnostic and trap code is
`spec/diagnostics.md` (numbered `§09`).

## §08.1 Compilation phases and reporting order

For `aegir check`, `aegir run`, and `aegir build`, compilation runs in this
order:

1. **Driver:** check CLI arguments and file extension, read the file (CLI usage
   errors exit 2, §08.4); check file-size limit (`E0205` at 1:1).
2. **Lex:** lex the entire file. On the first lexical error (`E01xx`), emit it
   and stop with exit 1.
3. **Parse:** parse the token stream. On the first syntax error (`E02xx`), emit
   it and stop with exit 1.
4. **Sema:** type declaration pass, signature pass, main check, body pass
   (`E03xx`/`E04xx`, §03.7). On the first semantic error, emit it and stop with
   exit 1.
5. **Lower/encode/verify** to the typed module with its type table and
   bytecode version 9 (internal errors `E0000`); for native builds, optimize
   (verified before/after passes) and emit C or direct x86-64/ARM64 machine code
   (`spec/runtime.md` §12).
6. For **`aegir run` (VM):** execute the bytecode VM. For **`aegir build`** /
   **`aegir run --release`:** invoke the selected backend with explicit argv:
   the default C/LLVM tiers invoke a host C compiler and link `librt`;
   `--backend=native` emits ELF64 machine code in-process and links with the
   system `ld` (never a C compiler); a compiler/linker/toolchain failure
   prints `aegir: error: ...` and exits 1. Runtime traps are `R####` (§08.2).
7. **`aegir verify`** stops after sema, extracts and discharges contract proof
   obligations (`spec/contracts.md` §13), writes `build/verify/` reports, and
   exits 0/1 (or 2 on usage/report-write errors).

A conforming implementation MUST report **at most one diagnostic per
invocation** and MUST use the phase order above. A lexical error anywhere in
the file takes precedence over syntax errors; a syntax error takes precedence
over semantic errors. `aegir check` stops after step 4 and never executes code,
so it never emits `R####` traps and its exit code is only 0, 1, or 2.

## §08.2 Runtime traps

A **trap** aborts program execution immediately. On a trap the VM, native
runtime, and reference interpreter MUST:

1. flush standard output (all bytes written by print builtins before the trap
   remain on stdout; no extra newline is added);
2. write to standard error a trap report consisting of the first line
   `runtime error[R####]: <message>` followed by LF (`0x0A`) and zero or more
   deterministic stack frame lines (innermost to outermost):
   `  at <file>:<line>:<col> in <func>` followed by LF, capped at 32 frame
   lines; when more than 32 Aegir activations are active, a final line
   `  ... <N> more frames` where `N = total_frames - 32` follows. `<file>` is
   the source path string passed to the compiler/interpreter (or `<unknown>`
   when unavailable), and `<func>` is the enclosing Aegir function name. Only
   Aegir frames appear; C/runtime frames are filtered. Frame locations are the
   active instruction/expression location carrying the source line and byte
   column;
3. exit with process exit code **101**.

The first line's message text is exact:

| Code | Message (exact after `runtime error[CODE]: `) | Trigger |
|---|---|---|
| `R0000` | `internal VM error` | VM/runtime detects malformed bytecode/type table/aggregate/reference state or an internal invariant failure (implementation bug); no valid source program triggers this deliberately. Detail MAY be appended as `: <detail>` for implementation bugs. |
| `R0001` | `division by zero` (for `/`); `modulo by zero` (for `%`) | integer `/` or `%` by zero |
| `R0002` | `integer overflow` | signed `i32`/`i64` overflow in `+`, `-`, `*`, unary `-`, or `min / -1`, `min % -1` |
| `R0003` | `call depth limit exceeded` | a user-function call would create active activation 1025 (max 1024) |
| `R0004` | `thread creation failed` | `pthread_create` fails in a `spawn` |
| `R0005` | `external call unavailable in VM` | VM/reference execution reaches an `extern "C"` call (native links it) |
| `R0006` | `precondition failed` | a `requires` clause evaluated false on function entry |
| `R0007` | `postcondition failed` | an `ensures` clause evaluated false before return |
| `R0008` | `loop invariant failed` | a `while`/`for` `invariant` clause evaluated false at entry or after an iteration |
| `R0009` | `decreases violation` | a `while`/`for` `decreases` measure was negative or did not strictly decrease |
| `R0010` | `array index out of bounds` | array/slice/slot index or slice range out of bounds, or negative `buf_reserve` capacity |
| `R0011` | `string index out of bounds` | string index/byte/slice offset or count out of bounds |
| `R0012` | `assertion failed` | `assert` or a stdlib test expectation evaluated false |
| `R0013` | `allocation failed` | allocation/size/formatting failure (strings, interpolation, buffers, slices, collections) |
| `R0014` | `null pointer dereference` | raw pointer load/store or pointer arithmetic on a null pointer |
| `R0015` | `uncaught exception` | a `throw Error` value reaches `main` or a thread entry without a matching `try`/`catch` after cross-thread join/await/scope propagation, or an uncaught exception occurs in a detached thread; the report is followed by the preserved throw-site backtrace frames (§05.18) |

Exact first lines:

```text
runtime error[R0001]: division by zero
runtime error[R0001]: modulo by zero
runtime error[R0002]: integer overflow
runtime error[R0003]: call depth limit exceeded
runtime error[R0004]: thread creation failed
runtime error[R0005]: external call unavailable in VM
runtime error[R0006]: precondition failed
runtime error[R0007]: postcondition failed
runtime error[R0008]: loop invariant failed
runtime error[R0009]: decreases violation
runtime error[R0010]: array index out of bounds
runtime error[R0011]: string index out of bounds
runtime error[R0012]: assertion failed
runtime error[R0013]: allocation failed
runtime error[R0014]: null pointer dereference
runtime error[R0015]: uncaught exception
runtime error[R0000]: internal VM error
```

All traps, including `R0014` and `R0015`, are process-aborting and uncatchable.
Typed exceptions are ordinary `throw Error`/`try`/`catch` values handled in
§05.18 and §03.22. A child thread/task stores its thrown `Error` and throw-site
frame snapshot on its handle; `join`/`await` and scope exit re-raise it in the
parent (first child exception in spawn order for scopes), where `try`/`catch`
can handle it. An uncaught exception runs scoped cleanup before `R0015` is
reported and exits 101; the report retains the structured frame snapshot
captured at the original `throw` (across join/await/scope propagation) and
prints those frames after the `runtime error[R0015]: uncaught exception` first
line, subject to the same 32-frame cap and `... N more frames` marker. A
detached thread's uncaught exception traps from that child thread with its
throw-site frames.

R0000 is the only trap whose message may carry an optional `: <detail>` suffix;
the other messages MUST match exactly. A trap in any thread (main, spawned, or
detached) uses this same process-wide behavior and exit code 101 (§10.4),
reporting the trapping thread's or preserved throw-site Aegir frames when
frame tracking is active. Traps do not print a diagnostic block with source
line/caret; source location is carried by the frame lines. No value is returned
to `main` on a trap; exit code is always 101. VM bytecode carries a
per-instruction source line/column table (version 9); the VM and reference
interpreter always track equivalent frames and exception snapshots. Native C
emits `#line` directives and ordinary trap frame/location calls at `-O0` or
with `--trap-frames`; additionally, modules containing `throw` track
exception backtraces independently of those flags so `R0015` frame lines are
identical in VM, reference, and optimized native execution. Optimized native
builds without `--trap-frames` still omit frame lines for non-exception traps
and print only the exact first line.

## §08.3 Compile-time diagnostic rendering

Compile-time diagnostics (`E####`) are written to **standard error** in this
exact three-line form:

```text
<path>:<line>:<col>: error[E####]: <message>
  <source line text>
  <prefix>^
```

Rules:

* `<path>` is exactly the file operand string passed to `aegir run`/`aegir
  check`, unchanged (not canonicalized, not prefixed).
* `<line>` and `<col>` are the 1-based line and **byte column** defined in
  §01.2 of the position specified by the registry/spec for that code.
* `<message>` is the registered base message from `spec/diagnostics.md`,
  optionally followed by `: <detail>` where `<detail>` is non-empty human text
  (e.g. `expected token: expected ';'`). The base message MUST be present
  verbatim at the start of `<message>`.
* The second line is two ASCII spaces followed by the source line containing
  `<line>`, verbatim except that the trailing LF/CR is not printed and no
  leading/trailing bytes are trimmed. For EOF diagnostics, the source line is
  the last line if EOF is on it at `line_length+1`, or the empty line if EOF
  is on the line after a trailing LF.
* The third line is two ASCII spaces followed by a prefix and a single `^`
  (`0x5E`). The prefix represents the first `col-1` bytes of the displayed
  line: for each byte before the reported column, emit a TAB byte (`0x09`) if
  that byte was TAB, otherwise emit one space (`0x20`). Byte columns count
  UTF-8 bytes, so a multi-byte character before the span contributes one space
  per byte. Then emit `^`. The caret marks the first byte of the span.
* Every line ends with LF. A diagnostic has exactly three lines (or four if the
  displayed source line itself is empty: the second line is still the two-space
  prefix plus an empty line).
* If multiple diagnostics were ever emitted they would appear in source order,
  but M1 emits at most one per invocation.

Example (`bad.agr`):

```text
bad.agr:2:9: error[E0304]: type mismatch in initializer
  i32 x = true;
          ^
```

## §08.4 Exit codes and standard streams

| Exit code | Meaning |
|---|---|
| `0` | `aegir check`: no diagnostics. `aegir run`: program returned from `main` with low 8 bits equal to 0. `aegir version` / `aegir --help`: success. |
| `1` | Compile-time diagnostic (`E01xx`/`E02xx`/`E03xx`/`E04xx`) from `aegir check`/`aegir run`/`aegir build`/`aegir verify`, internal compiler error `E0000`, native C compiler/link failure (`aegir: error: ...`), or an `aegir verify` failed/unknown/unjustified-waiver result. Nothing was executed. |
| `2` | CLI usage/environment error: unknown command or option, wrong number of operands, missing/extra argument, file extension not `.agr`, file cannot be opened/read, invalid `--timeout`, or inability to create/read verify report directories. Printed as `aegir: error: <message>` plus a usage line to stderr; no source diagnostic and no code. |
| `101` | Runtime trap (`R####`) from `aegir run`. |
| `0..255` | Normal `aegir run` completion: `main`'s returned `i32 & 0xFF` (so 1, 2, and 101 are also possible normal results; they are distinguishable by stderr and by the absence of compile diagnostic/trap output). |

Stream rules:

* `aegir check` prints **nothing** to stdout on success. On failure the
  diagnostic block (§08.3) goes to stderr; stdout remains empty.
* `aegir build` behaves like `aegir check` for diagnostics; on success it prints
  nothing (unless `--emit=c|ir|header|proof|cfg` writes the generated C/IR/header/
  certificate/CFG-SSA dump to stdout) and exits 0 on successful native installation.
* `aegir run` compiles first; on compile failure the diagnostic goes to stderr
  (`stdout` empty) and exit is 1. On success only program output goes to stdout
  (from print builtins); a runtime trap prints its `runtime error[R####]` line
  to stderr and exits 101.
* `aegir version` and `aegir --help` print to stdout and exit 0.
* CLI usage errors print to stderr and exit 2.
* With `--json`, compile diagnostics are emitted as the versioned JSON object
  of §08.9 on **stdout** instead of the three-line human rendering, and
  stderr remains empty for the diagnostic. `aegir check --json` emits the JSON
  object on success with an empty `diagnostics` array; `aegir build --json`
  does so on success unless combined with `--emit` (disallowed); `aegir run
  --json` emits it on compile failure, while successful program output remains
  on stdout; `aegir verify --json` emits the verification JSON schema on
  success and the diagnostics schema on compile failure. `-v` timing output
  and native-build optimizer statistics always go to stderr and never alter
  emitted artifacts (see §12.8).

## §08.5 Internal compiler errors

If the compiler detects an internal invariant violation (including an
internal failure before code generation), it MUST emit to stderr a first line

```text
aegir: internal error[E0000]: <detail>
```

followed by LF and MAY include stable diagnostic context lines identifying the
compiler version, input file, and command line (`  compiler: aegir <version>`,
`  input: <path>`, `  command: <argv joined by spaces>`), then exit with code
1. No partially generated output is allowed. `E0000` is not a source-located
diagnostic and does not use the three-line caret format. Context lines never
include environment variables or other secret data. Host-language crashes,
assertions aborting on user input, or sanitizer findings are implementation
defects and MUST NOT be reachable from any input within the limits of §01.9.

## §08.6 Runtime VM internal errors

If the VM receives malformed bytecode or detects an internal invariant
failure, it MUST trap with `R0000` as specified in §08.2 (stderr line, exit
101). A verified bytecode stream from a conforming compiler MUST NOT trigger
`R0000` on any well-typed program.

## §08.7 Specification of no undefined behavior

For a well-typed M1 program that stays within the documented limits:

* Every operation either has a defined result (§04) or traps with a registered
  `R####` code.
* There is no uninitialized read, no use-after-scope, no out-of-bounds access,
  no null dereference, no use-after-move, no dangling/aliasing mutable
  reference, no data race in safe code (Send/Share + move semantics +
  synchronized handle types, §10), and no undefined numeric result. Value-only
  FFI calls use C-compatible layouts; pointer/slice/string/callback FFI calls
  and callback invocations require the audited `unchecked` boundary (§07.11,
  §11) where provenance/lifetime/ownership obligations are the caller's.
* Memory exhaustion or host resource limits during compilation/execution are
  outside the language semantics; an implementation MUST reject inputs beyond
  the normative limits with the specified diagnostics (`E0205`, `R0003`) and
  MUST keep its own memory use bounded by those limits. A host allocation
  failure may terminate with an internal error (`E0000` at compile time or
  `R0000` at runtime), never silently miscompile.

## §08.8 Exit code summary for CLI operations

| Invocation result | `aegir check` | `aegir run` / `aegir build` |
|---|---|---|
| success | 0 (stdout empty) | `main & 0xFF` (stdout = program output) |
| lexical/syntax/semantic error | 1 (diagnostic to stderr) | 1 (diagnostic to stderr, no execution) |
| internal compiler error | 1 (`aegir: internal error[E0000]: ...`) | 1 (same) |
| runtime trap | n/a (no execution) | 101 (trap line to stderr) |
| CLI usage/IO error | 2 (`aegir: error: ...` to stderr) | 2 (same) |

`aegir version` and `aegir --help` always exit 0 on success; extra/unknown
arguments are usage errors exiting 2. `aegir build` options (`-o`,
`--emit=c|ir|header|proof|cfg|llvm|obj|asm`, `-O0..-O3`, `--release`,
`--no-check-elision`, `--backend=c|llvm|native`, `--link <input>`) and
`aegir run --release` are specified in §12.1 and `docs/reference/cli.md`.

## §08.9 JSON diagnostics

`--json` on `aegir check`, `aegir build`, `aegir run`, `aegir verify`,
`aegir lint`, `aegir fmt`, `aegir doc`, `aegir test`, `aegir bench`, and package
commands (schemas in `spec/tooling.md`/`spec/packages.md`) emits one deterministic JSON object on **stdout**:

```json
{
  "schema_version": 1,
  "diagnostics": [
    {
      "severity": "error",
      "code": "E0304",
      "message": "type mismatch in initializer",
      "spans": [
        {"file": "bad.agr", "start": 19, "end": 20, "line": 2, "col": 9,
         "endLine": 2, "endCol": 10}
      ],
      "notes": [],
      "help": "see docs/reference/errors.md#E0304"
    }
  ]
}
```

* `schema_version` is `1`; fields appear in the stable order shown.
* `message` is the same base message plus optional `: <detail>` used by the
  human renderer; there is a single diagnostic representation with human and
  JSON renderers.
* `spans` contains the primary span with `start`/`end` byte offsets and
  1-based `line`/`col`/`endLine`/`endCol` byte positions; the current
  implementation uses a 1-byte token span at the reported position.
* `notes` is an array of strings (empty in M4); `help` points to the error
  reference anchor; an optional `fix` object may be added by future versions.
* At most one diagnostic is present (the fixed single-error pipeline), and the
  object is emitted exactly once per invocation. CLI usage errors still use
  human stderr text (exit 2) and do not emit a JSON diagnostics object.
