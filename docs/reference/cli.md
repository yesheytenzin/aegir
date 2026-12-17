# `lang` CLI reference (M1)

This page documents the command-line interface of the Aegir `0.2.0-m1` (M1)
compiler. The M1 compiler is invoked as `lang`. It has exactly four
operations: `run`, `check`, `version`, and `--help`. There are no other
subcommands, flags, configuration files, or manifests in M1.

The normative specification fixes the four operations, streams, exit codes,
and diagnostic/trap formats, but does not prescribe the exact `lang --help`
text, the exact usage-error `<message>` wording, or how tokens after `--` are
handled. This page records the M1 CLI contract for those details; tokens after
the first `--` are accepted and ignored because M1 programs have no `argv`.

## Synopsis

```text
lang run <file.agr> [-- args...]
lang check <file.agr>
lang version
lang --help
```

## Commands

### `lang run <file.agr> [-- args...]`

Compiles `<file.agr>` in-process and, if compilation succeeds, executes it in
the bytecode VM in the same process. `lang run` never invokes an external
compiler, shell, or subprocess.

* `<file.agr>` is required, must end with the exact lowercase extension
  `.agr`, and must be readable. It is the only source file compiled; there are
  no imports or extra inputs in M1.
* Everything after the first `--` is accepted and **ignored** in M1. Programs
  have no `argv` or argument-reading builtin in M1; the tokens after `--` are
  reserved for future use and are not inspected (even if they look like
  options or `--help`).
* If compilation produces a diagnostic (`E####`), the diagnostic is written to
  stderr, nothing is executed, stdout is empty, and the exit code is 1.
* On success the program's stdout is the concatenation of its `print_*`
  builtin writes. A runtime trap writes one `runtime error[R####]: ...` line
  to stderr and exits 101. Otherwise the exit code is `main`'s returned `i32`
  masked to its low 8 bits (`r & 0xFF`, 0..255).
* There are no options before `<file.agr>` in M1 (other than the command
  itself); any token starting with `-` in the file position is a usage error.

### `lang check <file.agr>`

Parses and typechecks `<file.agr>` without executing it. It runs the same
lexer, parser, and semantic checker as `lang run`, including the requirement
that `main` exists with signature `i32 main()`.

* Success: exit 0, stdout empty, stderr empty.
* Failure: exit 1, the first diagnostic (`E####`) on stderr, stdout empty.
* `lang check` never executes code, so it never produces `R####` traps.
* No extra arguments or options are accepted (no `--` either).

### `lang version`

Prints exactly one line to stdout and exits 0:

```text
aegir 0.2.0-m1
```

No arguments are accepted.

### `lang --help`

Prints the help text to stdout and exits 0. The exact text is:

```text
lang - Aegir compiler and VM (M1)

usage:
  lang run <file.agr> [-- args...]
  lang check <file.agr>
  lang version
  lang --help

commands:
  run      compile and execute a single .agr file in the bytecode VM
  check    parse and typecheck a single .agr file without executing it
  version  print the compiler version
  --help   print this help text
```

No arguments are accepted after `--help`.

## Argument and usage errors

CLI usage and environment errors exit **2** and print to stderr:

```text
lang: error: <message>
usage: lang run <file.agr> [-- args...] | lang check <file.agr> | lang version | lang --help
```

Conditions (all exit 2, stdout empty):

| Condition | `<message>` (suggested exact text) |
|---|---|
| no command (`lang`) | `missing command` |
| unknown command (`lang foo`) | `unknown command 'foo'` |
| missing file operand (`lang run`, `lang check`) | `missing input file` |
| option where file expected (`lang run -x`, `lang check --json`) | `unknown option '-x'` / `unknown option '--json'` (the token is quoted verbatim) |
| extra argument (`lang run f.agr extra`, `lang check f.agr extra`, `lang version extra`) | `unexpected argument 'extra'` |
| unknown option for a command (`lang run --json f.agr` before file, `lang check --json`) | `unknown option '--json'` |
| input path does not end in `.agr` | `input file must have .agr extension` |
| input cannot be opened or read | `cannot read '<path>': <reason>` |

In M1, the suggested `<message>` strings above are the canonical wording; the
`lang: error:` prefix and the usage line are fixed. Usage errors have no
`E####` code and no source span. `<path>` is the file operand exactly as
passed on the command line.

Argument parsing rules for `lang run`:

1. The first token after `run` must exist and must not start with `-`; it is
   the input file.
2. After the file, either there are no more tokens, or the next token is
   exactly `--`, in which case all remaining tokens are ignored.
3. Any other token after the file is `unexpected argument '<token>'`.

For `lang check`, `lang version`, and `lang --help`, any token starting with
`-` is `unknown option '<token>'`; any other extra token is
`unexpected argument '<token>'`.

## Exit codes

| Exit code | Meaning |
|---|---|
| `0` | `lang check` succeeded (no diagnostics); `lang version`/`lang --help` succeeded; `lang run` returned from `main` with low 8 bits equal to 0 |
| `1` | Compile-time diagnostic (`E0101`–`E0407`) from `lang check` or `lang run`, or internal compiler error `E0000` (`lang: internal error[E0000]: <detail>`). No program code ran. |
| `2` | CLI usage/environment error (table above); also unreadable file or wrong extension |
| `101` | Runtime trap (`R0000`–`R0003`) from `lang run` |
| any other `0..255` | Normal `lang run` completion: `main`'s returned `i32 & 0xFF`. Values 1, 2, and 101 can therefore also be normal program results; they are distinguishable because a normal result produces no diagnostic/trap line on stderr. |

`lang check` can only exit 0, 1, or 2. `lang version` and `lang --help` exit 0
on success and 2 on bad arguments.

## Streams and output

* Source diagnostics, runtime trap lines, and usage errors go to **stderr**.
* Program stdout comes only from the `print_*` builtins (`lang run`) or from
  `lang version` / `lang --help` text.
* On a compile error, `lang run` executes nothing and writes nothing to
  stdout. On a runtime trap, all stdout bytes written before the trap are
  flushed and remain, then the trap line is written to stderr.
* `lang check` prints nothing to stdout on success; on failure only the
  diagnostic goes to stderr.

## Source diagnostic format

```text
<path>:<line>:<col>: error[E####]: <message>
  <source line text>
  <prefix>^
```

* `<path>` is the CLI file operand unchanged.
* `<line>` and `<col>` are 1-based; `<col>` is a **UTF-8 byte column** (tabs
  count as 1, multi-byte UTF-8 characters count as their byte length).
* The second line is two spaces plus the source line verbatim (no trailing
  LF/CR).
* The third line is two spaces plus the first `col-1` bytes of that line
  rendered as spaces, except TAB bytes are preserved as TAB, followed by `^`.
* Compile diagnostics go to stderr and exit 1. Traps do **not** use this
  format; they are exactly `runtime error[R####]: <message>` and exit 101.

Example (`bad.agr`, line 2 is `i32 x = true;`, `true` starts at byte column
9):

```text
$ lang check bad.agr
bad.agr:2:9: error[E0304]: type mismatch in initializer
  i32 x = true;
          ^
$ echo $?
1
```

The base message after `error[E####]: ` is the registered base message from
[`spec/diagnostics.md`](../../spec/diagnostics.md), optionally followed by
`: <detail>`. Every code is documented at `docs/reference/errors.md#<CODE>`.

## Runtime trap format

Traps do not use the three-line diagnostic format and have no source
location. A trap flushes stdout, writes exactly one line to stderr, and exits
`101`:

```text
runtime error[R0000]: internal VM error
runtime error[R0001]: division by zero
runtime error[R0001]: modulo by zero
runtime error[R0002]: integer overflow
runtime error[R0003]: call depth limit exceeded
```

`R0000` may carry an optional `: <detail>` suffix; the other messages are
exact. `lang check` never executes code and therefore never produces a trap.

## Deferred CLI features

The following are **not** in M1 and remain deferred to a later milestone (M1 adds structs/enums, match, casts, moves, and parameter references only; they do not change the CLI):

* `--json` diagnostics (not accepted; passing it exits 2 as an unknown
  option). A minimal JSON schema will be specified normatively when it is
  added.
* Warnings (`W####`), `--quiet`, `--color`, `--version` (use `lang version`),
  `-h` (use `lang --help`).
* Additional commands: `build`, `test`, `run --release`, `verify`, `bench`,
  `fmt`, `doc`, `spec-check`, `lint`, `lsp`.
* Reading program arguments after `--` (accepted syntactically and ignored in
  M1).
* Multiple input files, directories, packages, manifests, caching, and
  incremental builds.

## See also

* [Normative specification: overview](../../spec/00-overview.md)
* [Normative specification: errors and exit codes](../../spec/08-errors.md)
* [Error reference](errors.md)
* [Language reference](language.md)
* [Getting started](../guide/getting-started.md)
