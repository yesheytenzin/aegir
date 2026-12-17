# `lang` CLI reference (M2)

This page documents the command-line interface of the Aegir `0.3.0-m2` (M2)
compiler. The normative sources are [`spec/08-errors.md`](../../spec/08-errors.md),
[`spec/runtime.md`](../../spec/runtime.md) §12.1, and
[`spec/ffi.md`](../../spec/ffi.md). The compiler binary is `lang`.

## Synopsis

```text
lang run <file.agr> [--release] [-- args...]
lang build <file.agr> [-o <path>] [--emit=c|ir] [-O0|-O1|-O2|-O3]
           [--release] [--no-check-elision] [--backend=c] [--link <input>]...
lang check <file.agr>
lang version
lang --help
```

`lang version` prints exactly `aegir 0.3.0-m2\n` to stdout and exits 0.
`lang --help` prints the help text to stdout and exits 0 (no extra arguments
accepted).

## `lang run`

* Without `--release`, compiles `<file.agr>` in-process (lex → parse → sema →
  lower/encode/decode/verify bytecode v3) and executes it in the dev VM.
* `--release` (accepted before or after the file, before `--`) runs the native
  C backend pipeline into a temporary directory, executes the resulting binary,
  and forwards its exit status; temporary files are removed. The native path
  requires `.agr` and uses the default `-O2` optimization and check elision.
* Tokens after the first `--` are accepted; in VM mode they are ignored
  (programs have no `argv`). Any other token starting with `-` before `--` is
  an unknown option (exit 2); extra non-option tokens after the file are
  `unexpected argument '<tok>'` (exit 2).
* Compile diagnostics go to stderr (exit 1, nothing executed, stdout empty).
  Runtime traps print the exact `runtime error[R####]: ...` line to stderr
  and exit 101. Normal exit code is `main`'s returned `i32 & 0xFF`.

## `lang build`

Runs the same front end and semantic checks as `lang run`, then lowers to
verified bytecode v3, optionally optimizes, emits deterministic C11, invokes
the host C compiler (`cc`, or `$CC`) with an explicit argv and no shell, links
`librt` (+ `-pthread`, plus any `--link` inputs), and atomically installs the
executable.

| Option | Meaning |
|---|---|
| `-o <path>` | Output executable path. Default: `build/debug/<stem>` for `-O0`, otherwise `build/release/<stem>`. |
| `--emit=c` | Print generated C11 to stdout; do not invoke `cc`. Cannot combine with `-o`. |
| `--emit=ir` | Print the deterministic textual IR disassembly to stdout; do not invoke `cc`. Cannot combine with `-o`. `--emit <mode>` is also accepted. |
| `-O0` … `-O3` | Optimization level (default `-O2`). `-O0` disables front-end passes; `-O1`/`-O2` run the verified cheap optimizer and map to `cc -O1/-O2`; `-O3` runs the same verified front-end passes and maps to `cc -O3`. |
| `--release` | Accepted synonym for the release pipeline; raises the level to at least `-O2`. |
| `--no-check-elision` | Disable the proof-backed identity check elision subset of the optimizer (folding/DCE remain active at `-O>0`). |
| `--backend=c` | Select the C backend (the only backend in M2; unknown `--backend=` is a usage error). |
| `--link <input>` | Append a C object/static library path to the host `cc` link (repeatable, up to 16). Used for FFI interop tests. |
| `-h` / `--help` | No: use `lang --help`; unknown options are usage errors. |

On success `lang build` prints nothing and exits 0. Compile diagnostics are the
same three-line renderings as `lang check` (exit 1). A host C compiler/link
failure prints the compiler's diagnostics to stderr, then
`lang: error: C compiler failed`, and exits 1 with no installed output.

## `lang check`

Parses and typechecks `<file.agr>` without lowering, executing, or invoking a
C compiler (including checking `extern` declarations, `spawn` Send rules, and
`main` being defined `i32 main()`). Success: exit 0, stdout/stderr empty.
Failure: exit 1 with one diagnostic; it never emits traps. No options/extra
arguments are accepted.

## Argument and usage errors

CLI usage/environment errors exit **2**, print `lang: error: <message>` and the
usage line to stderr, and leave stdout empty. Conditions include missing
command/file, unknown command/option, missing option argument (e.g. `-o`,
`--emit`, `--link`), unexpected extra operand, non-`.agr` file, unreadable
input, unknown backend/emit mode, and `-o` combined with `--emit`.

## Exit codes

| Code | Meaning |
|---|---|
| `0` | `lang check`/`lang build` success; `lang version`/`--help`; `lang run` with `main & 0xFF == 0` |
| `1` | Compile-time diagnostic `E####`, internal `E0000`, or native `cc`/link failure (`lang: error: C compiler failed`) |
| `2` | CLI usage/environment error (including missing/unreadable/non-`.agr` input) |
| `101` | Runtime trap `R0000`–`R0005` |
| `0..255` | Normal `lang run` completion (`main`'s `i32 & 0xFF`); values 1/2/101 are distinguishable by absence of diagnostic/trap stderr |

## Streams and diagnostics

* Source diagnostics, trap lines, and usage errors go to **stderr**; program
  output and `--emit=ir|c` / `version` / `--help` text go to **stdout**.
* Compile diagnostic format is unchanged from M1:
  `<path>:<line>:<col>: error[E####]: <message>` followed by the source line
  and caret line (byte columns; tabs preserved in the caret prefix). The base
  message is from [`spec/diagnostics.md`](../../spec/diagnostics.md).
* Runtime traps print exactly one line `runtime error[R####]: <message>` and
  exit 101; output written before a trap is flushed first. `R0000` may append
  `: <detail>`.
* `lang check` never executes code; `lang build --emit=c|ir` never invokes cc.
* E0xx/M2 diagnostics include `E0330` (invalid extern declaration), `E0331`
  (invalid spawn/thread operation), and `E0332` (value is not Send); traps
  include `R0004` (thread creation failed) and `R0005` (external call
  unavailable in VM).

## Environment

* `CC` — host C compiler executable for `lang build` (default `cc`).
* `AEGIR_RUNTIME_DIR` — directory containing `rt.h` for native builds (default:
  located relative to the `lang` binary or `src/runtime` in the repository).
* `AEGIR_RT_LIB` — path to `librt.a`; if absent, `lang` looks next to the
  binary and falls back to compiling `rt.c` from the runtime directory.
* `TMPDIR` — directory for temporary generated C/output during builds/runs.

## Deferred CLI features (beyond M2)

`--json`/machine diagnostics, warnings (`W####`) and `--deny`/`--allow`,
`--color`/`--no-color`, `-v`, `--no-cache`, `-jN`, `--root`, `--version`
(use `lang version`), and the `test`, `bench`, `fmt`, `doc`, `verify`, `lint`,
`lsp`, and `spec-check` subcommands remain deferred; test/bench are driven by
`make test`/`make bench` in this repository. Reading `argv` in programs,
multiple input files/directories, modules/packages/manifests, and incremental
build caches are deferred.

## See also

- [Normative specification: overview](../../spec/00-overview.md)
- [Normative specification: errors and exit codes](../../spec/08-errors.md)
- [Runtime/backend specification](../../spec/runtime.md)
- [FFI specification](../../spec/ffi.md)
- [Error reference](errors.md)
- [Language reference](language.md)
- [Coverage map](coverage.md)
