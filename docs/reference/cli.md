# `lang` CLI reference (M3)

This page documents the command-line interface of the Aegir `0.4.0-m3` (M3)
compiler. The normative sources are [`spec/08-errors.md`](../../spec/08-errors.md),
[`spec/runtime.md`](../../spec/runtime.md) §12, and
[`spec/contracts.md`](../../spec/contracts.md) §13. The compiler binary is
`lang`.

## Synopsis

```text
lang run <file.agr> [--release] [--json] [-v] [-- args...]
lang build <file.agr> [-o <path>] [--emit=c|ir] [-O0|-O1|-O2|-O3]
           [--release] [--no-check-elision] [--backend=c] [--link <input>]...
           [--json] [-v]
lang check <file.agr> [--json] [-v]
lang verify <file.agr> [--list] [--json] [--no-cache] [--timeout <ms>]
            [--solver <path>] [--allow-runtime] [-v]
lang version
lang --help
```

`lang version` prints exactly `aegir 0.4.0-m3\n` to stdout and exits 0 (the
string is built from the single-source `VERSION` file). `lang --help` prints
the help text to stdout and exits 0 (no extra arguments accepted).

## `lang run`

* Without `--release`, compiles `<file.agr>` in-process (lex → parse → sema →
  lower/encode/decode/verify bytecode v4) and executes it in the dev VM.
* `--release` (accepted before or after the file, before `--`) runs the native
  C backend pipeline into a temporary directory, executes the resulting binary,
  and forwards its exit status; temporary files are removed. The native path
  requires `.agr` and uses the default `-O2` optimization and check elision.
* Tokens after the first `--` are accepted; in VM mode they are ignored
  (programs have no `argv`). Any other token starting with `-` before `--`
  other than `--release`, `--json`, and `-v` is an unknown option (exit 2);
  extra non-option tokens after the file are `unexpected argument '<tok>'`
  (exit 2).
* Compile diagnostics go to stderr (human rendering, or the JSON diagnostics
  schema on stdout with `--json`), exit 1, nothing is executed, and stdout is
  empty of program output. Runtime traps print the §08.2 trap report (first
  line plus source-located Aegir frames), flush stdout, exit 101, and are not
  wrapped by JSON in M3. Normal exit code is `main`'s returned `i32 & 0xFF`.
* `-v` writes stage timings to stderr (§12.8); with `--json -v` the timings
  JSON object goes to stderr so program stdout is not corrupted.

## `lang build`

Runs the same front end and semantic checks as `lang run`, then lowers to
verified bytecode v4, optionally optimizes, emits deterministic C11 with
`#line` directives and runtime frame updates, compiles the generated C to an
object with the host C compiler (`cc`, or `$CC`) using explicit argv and no
shell (`-g`, `-c`), links the object with `librt` (+ `-pthread`, plus any
`--link` inputs) in a second explicit-argv invocation, and atomically installs
the executable. Both host compiler steps use `fork`/`execvp` with
`-fdebug-prefix-map=<tmpdir>=aegir-build`.

| Option | Meaning |
|---|---|
| `-o <path>` | Output executable path. Default: `build/debug/<stem>` for `-O0`, otherwise `build/release/<stem>`. |
| `--emit=c` | Print generated C11 (including `#line` directives) to stdout; do not invoke `cc`. Cannot combine with `-o` or `--json`. |
| `--emit=ir` | Print the deterministic textual IR disassembly (version 4, with `@line:col`) to stdout; do not invoke `cc`. Cannot combine with `-o` or `--json`. `--emit <mode>` is also accepted. |
| `-O0` … `-O3` | Optimization level (default `-O2`). `-O0` disables front-end passes; `-O1`/`-O2` run the verified cheap optimizer and map to `cc -O1/-O2`; `-O3` runs the same verified front-end passes and maps to `cc -O3`. |
| `--release` | Accepted synonym for the release pipeline; raises the level to at least `-O2`. |
| `--no-check-elision` | Disable the proof-backed identity check elision subset of the optimizer (folding/DCE remain active at `-O>0`). |
| `--backend=c` | Select the C backend (the only backend in M3; unknown `--backend=` is a usage error). |
| `--link <input>` | Append a C object/static library path to the host link invocation (repeatable, up to 16). Used for FFI interop tests. |
| `--json` | Emit the versioned JSON diagnostics object on stdout on compile failure, or `{"schema_version":1,"diagnostics":[]}` on success. Cannot combine with `--emit`. |
| `-v` | Print stable-order stage timings to stderr (`lex`, `parse`, `sema`, `ir`, `lower`, `opt`, `verify`, `emit`, `cc`, `link`); `--json -v` prints the timings JSON object to stderr. Timings never alter artifacts. |
| `-h` / `--help` | No: use `lang --help`; unknown options are usage errors. |

On success `lang build` prints nothing (unless `--emit` or `--json`) and exits
0. Compile diagnostics are the same renderings as `lang check` (exit 1). A
host C compiler/link failure prints the compiler's diagnostics to stderr, then
`lang: error: C compiler failed`, and exits 1 with no installed output.

## `lang check`

Parses and typechecks `<file.agr>` without lowering, executing, or invoking a
C compiler (including checking `extern` declarations, `spawn` Send rules,
contract clauses/`E0333`, and `main` being defined `i32 main()`). Success:
exit 0, stdout/stderr empty (except with `--json`, which prints the empty
diagnostics object on stdout, or `-v`, which prints timings to stderr).
Failure: exit 1 with one diagnostic; it never emits traps. `--json` prints
the versioned diagnostics object on stdout with stderr empty.
`-v` prints stage timings (`lex`, `parse`, `sema` nonzero, remaining stages
`0.000ms`) to stderr.

## `lang verify`

Runs the compile front end and discharges contract proof obligations per
[`spec/contracts.md`](../../spec/contracts.md) §13.

| Option | Meaning |
|---|---|
| `--list` | Print the deterministic human obligation table (ID, status, kind, location/function, callee, counterexample/note) plus waiver lines and summary. Without `--list`, human summary prints failed/unknown details and the final summary line. |
| `--json` | Print one versioned verification JSON object on stdout (schema_version 1; see §13.9). On compile error, print the JSON diagnostics object instead (exit 1). |
| `--no-cache` | Bypass proof-cache reads and writes (`build/verify/cache` is neither read nor created). |
| `--timeout <ms>` | Per-obligation solver timeout in milliseconds (positive integer; default 2000). Used by external solvers; the built-in solver uses deterministic work budgets and reports `unknown` on blowup. |
| `--solver <path>` | Use an external SMT-LIB2 solver executable (e.g. `z3`) via explicit argv `[path, "-smt2", "-in"]` on stdin, with timeout; parse `unsat`/`sat`/`unknown` and render counterexamples for `sat`. Default/builtin uses no external dependency. `--solver builtin` is equivalent to default. |
| `--allow-runtime` | Runtime-fallback mode: `unknown` obligations are reported `runtime` and do not fail the command; `failed` obligations and unjustified waivers still fail. Default mode is static (unknown fails). |
| `-v` | Print compile+verification stage timings to stderr (the `verify` stage measures obligation extraction/solving); `--json -v` prints timings JSON on stderr while verify JSON remains on stdout. |

* Obligation IDs are `V<module>.<func>.<kind>.<n>` (`kind` is `requires`,
  `ensures`, `invariant`, `decreases`); `<module>` is the sanitized basename
  without `.agr`. Each obligation records a 16-hex content hash; changing a
  contract or analyzed body changes the hash.
* Writes `build/verify/obligations.json` and `build/verify/waivers.json`
  relative to the current working directory (creating directories as needed);
  never writes source files outside `build/`. `extern "C"` declarations are
  recorded as waivers and re-checked for value-only FFI safety; unjustified
  waivers fail verification. Standard library/source files are never modified.
* Exit codes: `0` when `ok` (no failed/unknown obligations, all waivers
  justified; with `--allow-runtime`, unknown is `runtime` and does not fail),
  `1` when any failed/unknown obligation or unjustified waiver remains, `2`
  for usage errors, invalid options/timeouts, unreadable inputs, or inability
  to create/write the verify report directories/files.
* Proof cache files live in `build/verify/cache/<key>.txt`, keyed by
  obligation hash + solver identity + compiler version + axioms version +
  cache schema. Corrupted/tampered/mismatched entries are ignored and
  re-solved; symlinks in cache/report paths are refused (`O_NOFOLLOW`). Use
  `--no-cache` in untrusted environments.

## Argument and usage errors

CLI usage/environment errors exit **2**, print `lang: error: <message>` and the
usage line to stderr, and leave stdout empty. Conditions include missing
command/file, unknown command/option, missing option argument (e.g. `-o`,
`--emit`, `--link`, `--timeout`, `--solver`), unexpected extra operand,
non-`.agr` file, unreadable input, unknown backend/emit mode, `-o` combined
with `--emit`, `--json` combined with `--emit`, and invalid `--timeout`.

## Exit codes

| Code | Meaning |
|---|---|
| `0` | `lang check`/`lang build`/`lang verify` success; `lang version`/`--help`; `lang run` with `main & 0xFF == 0` |
| `1` | Compile-time diagnostic `E####`, internal `E0000`, native `cc`/link failure (`lang: error: C compiler failed`), or `lang verify` failed/unknown/unjustified result |
| `2` | CLI usage/environment error (including missing/unreadable/non-`.agr` input, invalid timeout, verify report directory write failure) |
| `101` | Runtime trap `R0000`–`R0009` |
| `0..255` | Normal `lang run` completion (`main`'s `i32 & 0xFF`); values 1/2/101 are distinguishable by absence of diagnostic/trap stderr |

## Streams and diagnostics

* Source diagnostics, trap reports, and usage errors go to **stderr**;
  program output, `--emit=ir|c`, `version`/`--help` text, successful
  `--json` diagnostics/verify JSON, and `lang check --json` output go to
  **stdout**. `-v` timing text always goes to **stderr**.
* Human compile diagnostic format is unchanged from M1:
  `<path>:<line>:<col>: error[E####]: <message>` followed by the source line
  and caret line (byte columns; tabs preserved in the caret prefix; display is
  capped at 512 bytes of a source line with `...`). The base message is from
  [`spec/diagnostics.md`](../../spec/diagnostics.md).
* `--json` compile diagnostics use schema version 1 on stdout:
  `{"schema_version":1,"diagnostics":[{"severity":"error","code":"E####",
  "message":"...","spans":[{"file":"...","start":0,"end":1,"line":L,"col":C,
  "endLine":EL,"endCol":EC}],"notes":[],"help":"see docs/reference/errors.md#E####"}]}`
  with deterministic field order and at most one diagnostic. `lang run --json`
  emits this object only on compile failure; successful program output stays
  on stdout. CLI usage errors do not emit JSON.
* Runtime traps print the first line
  `runtime error[R####]: <message>` followed by deterministic source-located
  frames `  at <file>:<line>:<col> in <func>` (innermost→outermost, capped at
  32; then `  ... <N> more frames` if deeper), flush stdout, and exit 101.
  R0000 may append `: <detail>`; all other messages are exact. Frame locations
  come from the bytecode v4 line/column tables, `#line`/`rt_set_loc` in native
  C, and equivalent positions in the reference interpreter. C/runtime frames
  are filtered from reports; a thread's trap report contains its Aegir frames.
* `lang check` never executes code; `lang build --emit=c|ir` never invokes cc.
* Compiler internal errors print `lang: internal error[E0000]: <detail>` plus
  context lines `  compiler: ...`, `  input: ...`, `  command: ...` and exit 1.

## Environment

* `CC` — host C compiler executable for `lang build` (default `cc`).
* `AEGIR_RUNTIME_DIR` — directory containing `rt.h` for native builds (default:
  located relative to the `lang` binary or `src/runtime` in the repository).
* `AEGIR_RT_LIB` — path to `librt.a`; if absent, `lang` looks next to the
  binary and falls back to compiling `rt.c` from the runtime directory.
* `TMPDIR` — directory for temporary generated C/object/output during
  builds/runs (created with `mkdtemp`).

## Deferred CLI features (beyond M3)

Warnings (`W####`) and `--deny`/`--allow`, `--color`/`--no-color`, `-jN`,
`--root`, `--version` (use `lang version`), and the `test`, `bench`, `fmt`,
`doc`, `lint`, and `lsp` subcommands remain deferred; test/bench are driven by
`make test`/`make bench` in this repository. Reading `argv` in programs,
multiple input files/directories, modules/packages/manifests, and incremental
build caches remain deferred. The verify proof cache is the only cache in M3.

## See also

- [Normative specification: overview](../../spec/00-overview.md)
- [Normative specification: errors and exit codes](../../spec/08-errors.md)
- [Normative specification: contracts and verification](../../spec/contracts.md)
- [Runtime/backend specification](../../spec/runtime.md)
- [FFI specification](../../spec/ffi.md)
- [Error reference](errors.md)
- [Language reference](language.md)
- [Coverage map](coverage.md)
- [Debugging guide](../internals/debugging.md)
