# Aegir M2 — Errors, Diagnostics, Traps, and Exit Codes

This section is normative. The registry of every diagnostic and trap code is
`spec/diagnostics.md` (numbered `§09`).

## §08.1 Compilation phases and reporting order

For `lang check`, `lang run`, and `lang build`, compilation runs in this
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
   bytecode version 3 (internal errors `E0000`); for native builds, optimize
   (verified before/after passes) and emit C (`spec/runtime.md` §12).
6. For **`lang run` (VM):** execute the bytecode VM. For **`lang build`** /
   **`lang run --release`:** invoke the host C compiler with explicit argv and
   link `librt`; a C compiler/link failure prints `lang: error: ...` and exits
   1. Runtime traps are `R####` (§08.2).

A conforming implementation MUST report **at most one diagnostic per
invocation** and MUST use the phase order above. A lexical error anywhere in
the file takes precedence over syntax errors; a syntax error takes precedence
over semantic errors. `lang check` stops after step 4 and never executes code,
so it never emits `R####` traps and its exit code is only 0, 1, or 2.

## §08.2 Runtime traps

A **trap** aborts program execution immediately. On a trap the VM MUST:

1. flush standard output (all bytes written by print builtins before the trap
   remain on stdout; no extra newline is added);
2. write **exactly one line** to standard error:
   `runtime error[R####]: <message>` followed by LF (`0x0A`);
3. exit with process exit code **101**.

Traps have no source location/span in M1 (the runtime error line has no file or
line prefix). Trap messages are exact:

| Code | Message (exact after `runtime error[CODE]: `) | Trigger |
|---|---|---|
| `R0000` | `internal VM error` | VM detects malformed bytecode/type table/aggregate/reference state or an internal invariant failure (implementation bug); no valid source program triggers this deliberately. Detail MAY be appended as `: <detail>` for implementation bugs. |
| `R0001` | `division by zero` (for `/`); `modulo by zero` (for `%`) | integer `/` or `%` by zero |
| `R0002` | `integer overflow` | signed `i32`/`i64` overflow in `+`, `-`, `*`, unary `-`, or `min / -1`, `min % -1` |
| `R0003` | `call depth limit exceeded` | a user-function call would create active activation 1025 (max 1024) |
| `R0004` | `thread creation failed` | `pthread_create` fails in a `spawn` |
| `R0005` | `external call unavailable in VM` | VM/reference execution reaches an `extern "C"` call (native links it) |

Exact stderr lines:

```text
runtime error[R0001]: division by zero
runtime error[R0001]: modulo by zero
runtime error[R0002]: integer overflow
runtime error[R0003]: call depth limit exceeded
runtime error[R0004]: thread creation failed
runtime error[R0005]: external call unavailable in VM
runtime error[R0000]: internal VM error
```

R0000 is the only trap whose message may carry an optional `: <detail>` suffix;
the other messages MUST match exactly. A trap in any thread (main or spawned)
uses this same process-wide behavior and exit code 101 (§10.4). Traps do not print a diagnostic block
with source line/caret. No value is returned to `main` on a trap; exit code is
always 101.

## §08.3 Compile-time diagnostic rendering

Compile-time diagnostics (`E####`) are written to **standard error** in this
exact three-line form:

```text
<path>:<line>:<col>: error[E####]: <message>
  <source line text>
  <prefix>^
```

Rules:

* `<path>` is exactly the file operand string passed to `lang run`/`lang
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
| `0` | `lang check`: no diagnostics. `lang run`: program returned from `main` with low 8 bits equal to 0. `lang version` / `lang --help`: success. |
| `1` | Compile-time diagnostic (`E01xx`/`E02xx`/`E03xx`/`E04xx`) from `lang check`/`lang run`/`lang build`, internal compiler error `E0000`, or native C compiler/link failure (`lang: error: ...`). Nothing was executed. |
| `2` | CLI usage/environment error: unknown command or option, wrong number of operands, missing/extra argument, file extension not `.agr`, file cannot be opened/read. Printed as `lang: error: <message>` plus a usage line to stderr; no source diagnostic and no code. |
| `101` | Runtime trap (`R####`) from `lang run`. |
| `0..255` | Normal `lang run` completion: `main`'s returned `i32 & 0xFF` (so 1, 2, and 101 are also possible normal results; they are distinguishable by stderr and by the absence of compile diagnostic/trap output). |

Stream rules:

* `lang check` prints **nothing** to stdout on success. On failure the
  diagnostic block (§08.3) goes to stderr; stdout remains empty.
* `lang build` behaves like `lang check` for diagnostics; on success it prints
  nothing (unless `--emit=c|ir` writes the generated C/IR to stdout) and exits
  0 on successful native installation.
* `lang run` compiles first; on compile failure the diagnostic goes to stderr
  (`stdout` empty) and exit is 1. On success only program output goes to stdout
  (from print builtins); a runtime trap prints its `runtime error[R####]` line
  to stderr and exits 101.
* `lang version` and `lang --help` print to stdout and exit 0.
* CLI usage errors print to stderr and exit 2.

## §08.5 Internal compiler errors

If the compiler detects an internal invariant violation (including an
internal failure before code generation), it MUST emit to stderr:

```text
lang: internal error[E0000]: <detail>
```

ending with LF, and exit with code 1. No partially generated output is
allowed. `E0000` is not a source-located diagnostic and does not use the
three-line caret format. Host-language crashes, assertions aborting on user
input, or sanitizer findings are implementation defects and MUST NOT be
reachable from any input within the limits of §01.9.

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
  synchronized handle types, §10), and no undefined numeric result. FFI calls
  use value-only C-compatible layouts (§11).
* Memory exhaustion or host resource limits during compilation/execution are
  outside the language semantics; an implementation MUST reject inputs beyond
  the normative limits with the specified diagnostics (`E0205`, `R0003`) and
  MUST keep its own memory use bounded by those limits. A host allocation
  failure may terminate with an internal error (`E0000` at compile time or
  `R0000` at runtime), never silently miscompile.

## §08.8 Exit code summary for CLI operations

| Invocation result | `lang check` | `lang run` / `lang build` |
|---|---|---|
| success | 0 (stdout empty) | `main & 0xFF` (stdout = program output) |
| lexical/syntax/semantic error | 1 (diagnostic to stderr) | 1 (diagnostic to stderr, no execution) |
| internal compiler error | 1 (`lang: internal error[E0000]: ...`) | 1 (same) |
| runtime trap | n/a (no execution) | 101 (trap line to stderr) |
| CLI usage/IO error | 2 (`lang: error: ...` to stderr) | 2 (same) |

`lang version` and `lang --help` always exit 0 on success; extra/unknown
arguments are usage errors exiting 2. `lang build` options (`-o`, `--emit=c|ir`,
`-O0..-O3`, `--release`, `--no-check-elision`, `--backend=c`, `--link <input>`)
and `lang run --release` are specified in §12.1 and
`docs/reference/cli.md`.
