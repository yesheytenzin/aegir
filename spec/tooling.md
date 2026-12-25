# Aegir M5 — Tooling Command Contracts

This section defines the `aegir` subcommands added in M4. All commands use the
common CLI rules in §08.4/§08.8 and `docs/reference/cli.md`: stdout carries
success/structured output, stderr carries human diagnostics, exit codes are
0 success, 1 compile/lint/doc/test/format-check failure, 2 usage/environment
error, and 101 is reserved for runtime traps in executed programs.

## §17.1 `aegir fmt`

`aegir fmt [files...] [--check] [--stdin] [--json] [--line-width=N]
[--config <path>] [--no-config]` formats source files to the canonical style
of `spec/style.md`.

* `--stdin` reads source from standard input; without `--stdin` at least one
  file is required. Multiple file arguments are accepted; all are formatted in
  argument order. `--check` never writes and prints a deterministic unified
  diff (`--- path`, `+++ path`) for each changed file; exit 1 if any file
  differs. Without `--check`, changed files are replaced atomically.
* **Formatter configuration (`lang.fmt.toml`):** a versioned, strict,
  line-oriented TOML subset (64 KiB maximum file size, 1023-byte maximum
  line, NUL rejected, no tables/arrays) with required `schema = 1` and
  optional `line_width` integer in `1..2147483647` (default 100). Only those
  two keys are accepted; unknown keys, duplicate keys, wrong types (string/
  boolean/array/table/float syntax), malformed lines, unsupported schemas,
  and oversized/non-regular/symlinked config files are clear configuration
  errors (exit 2, no files modified). Without `--config`/`--no-config`, the
  formatter searches upward from each input file's directory (or the current
  directory for `--stdin`) for the nearest `lang.fmt.toml`; the first regular
  file found applies. `--config <path>`/`--config=<path>` (or
  `$LANG_FMT_CONFIG`) selects an explicit config, and `--no-config` disables
  config-file loading (`--config` with `--no-config` is exit 2). Precedence
  is defaults (100) < config `line_width` < `$LANG_FMT_LINE_WIDTH` <
  `--line-width=N`. Configuration is validated for every input before any
  file is read or written; config errors print `aegir: error: <message>` to
  stderr (no JSON) and exit 2. The canonical style (indentation, LF, spacing,
  comments) is not configurable; only the line width may vary.
* Parse/lex errors are reported with the normal diagnostic format (or JSON
  diagnostics with `--json`), the file is not modified, and exit is 1.
  Unreadable files are usage/environment errors (exit 2).
* `--json` emits one line on stdout with schema version 1:
  `{"schema_version":1,"files":[{"path":"...","changed":bool,"ok":bool,
  "line_width":N}],"changed":bool,"ok":bool}`. For `--stdin --json`, the
  single file path is `"<stdin>"`; without `--check` and with `--stdin`,
  formatted source goes to stdout instead of JSON (the JSON form reports
  `changed`). Each file's `line_width` is its effective resolved width.
* The same `aegir_format_buffer` library API is used by the LSP
  `textDocument/formatting` handler; no shelling to external formatters. The
  LSP resolves `lang.fmt.toml` from the document path and returns no edits
  (logging the error) when the config is invalid.

## §17.2 `aegir lint`

`aegir lint <files...> [--json] [--fix] [--allow W####] [--deny W####]`
runs typed-AST lint rules on compiled programs (with imports/prelude checked
and imports resolved the same way as `aegir check`). A code that fails to load
or check reports its compile diagnostic and exits 1; unreadable files exit 2.

Rules (warning codes registered in §09.6 of `spec/diagnostics.md`):

| Code | Condition | Fix |
|---|---|---|
| `W0101` | local variable declared and never read/assigned after declaration (names starting `_` exempt) | delete declaration or use it |
| `W0102` | statement(s) after a statement that always transfers control (`return`/`break`/`continue`/`goto`, labeled terminating statement, terminating block/if/match) in the same block | remove unreachable statements (structured fix) |
| `W0103` | expression statement whose value type is `Option` or `Result` (ignored fallible value) | inspect/match and handle explicitly |
| `W0104` | cast `x as T` where operand already has type `T` | remove the cast (structured fix replacing the cast with its operand text) |
| `W0105` | local or match binding shadows a variable declared in an outer scope | rename one (no auto-fix) |
| `W0106` | empty block `{}` as a statement/body (excluding an empty function body) | remove or fill the block |
| `W0199` | malformed/unknown lint suppression: unknown code, bad syntax, or missing reason after `:` | correct the suppression comment |

* Suppression comments are line comments of the form
  `// lint: allow(W0101): reason` on the same line as the finding or on the
  preceding line. The reason (`:` followed by non-empty text) is required;
  unknown codes or malformed suppressions produce `W0199`. Suppressed findings
  are omitted from output (`--allow` additionally filters listed codes).
* Human output: `path:line:col: warning[W####]: <message>` (severity becomes
  `error[W####]` for codes passed to `--deny`), followed by the source line
  and caret line. `--deny W####` marks that code as an error severity (still
  exit 1); `--allow W####` suppresses the listed code entirely. Unknown
  option arguments are usage errors (exit 2).
* `--json` emits `{"schema_version":1,"diagnostics":[{"severity":"warning"|
  "error","code":"W####","message":"...","spans":[{"file":...,"start":N,
  "end":N,"line":N,"col":N}],"fix":{...}?}],"count":N,"ok":bool}` on stdout,
  with findings sorted by (offset, code) and deduplicated.
* `--fix` applies all structured fixes atomically to each file where
  `has_fix` is true (fixes sorted by offset, non-overlapping), reports no
  findings for fixed files and exits 0 when fixes succeed; fixed code must
  still parse/check. Files without fixes are left unchanged.

## §17.3 `aegir doc`

`aegir doc [check|build] [--check] [--build] [--json]` reads all
`stdlib/**/*.agr` sources, validates their doc comments, and generates
`docs/reference/stdlib/*.md` (module ids map `::` to directory separators).

* Every public declaration (function/struct/enum) must have a `//` doc block
  directly above it
  with a non-empty summary and an `@example` containing a fenced `agr` block;
  every parameter needs `@param <name> ...`; non-void functions need
  `@returns ...`; other documented tags are `@panics`, `@cost`, `@module`
  (module doc must start with `@module <id>` and have a summary). Violations
  are reported as `path:line:col: doc error: <message>` on stderr and exit 1.
* `check` (default) verifies generated files are byte-identical to what
  `build` would write; missing/stale files are errors. `build` writes files
  atomically with deterministic LF markdown. Without a mode, `check` runs.
* `--json` prints `{"schema_version":1,"ok":bool,"modules":N,"errors":N,
  "files":["module",...]}` on stdout; human success prints
  `doc: OK (<N> modules)`.
* Doc examples are executable: `aegir test --docs` collects fenced `agr`
  blocks from `docs/**/*.md` and `README.md` (and generated stdlib docs),
  including `// expect:`/`// expect-error:` directives and adjacent
  `Expected output:` fenced text blocks.

## §17.4 `aegir test`

`aegir test [paths...] [-run <regex>] [--docs] [--json] [--native]` runs
self-describing `.agr` tests and doc examples.

* With no paths, discovers `.agr` files recursively under `tests/conformance`,
  `tests/stdlib`, and `examples` (sorted deterministically). With paths
  (files or directories), the `.agr` files under them are collected. A file
  found in a directory is a test when one of its lines starts with a test
  directive or its name ends in `_test.agr`; a file named on the command line
  always is. `-run
  <regex>`/`--run` filters by path/name extended regex (invalid regex is usage
  error 2). `--docs` instead collects fenced `agr` blocks from `docs/` and
  `README.md` as synthetic tests (non-main illustrative fragments become
  `no_run` and report skipped).
* Each test file is compiled in place, so it may import the modules beside it,
  and runs in an isolated temporary directory. Doc examples are written there
  as `test.agr`. Tests use the `// expect`,
  `// expect-exit`, `// expect-error`, `// expect-error-span`,
  `// expect-stderr`, `// expect-lint`, and `// no_run` directives parsed as
  in §00.8. Valid tests run via `aegir run` and compare stdout, stderr, exit
  code; invalid tests run `aegir check` and compare the diagnostic code/span;
  `expect-lint` tests run `aegir lint` and require exit 1 with the named
  `W####` diagnostic. `aegir test --native` also runs the native `--release`
  path for valid tests and compares stdout/stderr/exit code.
  `--native` additionally builds/runs `aegir run --release` and compares
  stdout/stderr/exit.
* Per-test timeout defaults to 20,000 ms and is overridden by
  `$LANG_TEST_TIMEOUT_MS`; timed-out tests fail deterministically. A test
  failure does not stop subsequent tests; exit 1 if any failed, 0 if all
  passed/skipped.
* Human summary is `N passed, M failed, K skipped` on stdout after
  `PASS/FAIL/SKIP <path>` lines. `--json` emits
  `{"schema_version":1,"tests":[{"name":...,"status":"pass"|"fail"|"skip",
  "reason":...}],"passed":N,"failed":M,"skipped":K,"ok":bool}`.

## §17.5 `aegir lsp`

`aegir lsp [--stdio]` implements the Language Server Protocol (JSON-RPC 2.0)
over stdin/stdout with `Content-Length` framing. It uses the compiler's public
in-memory front end (`aegir_compile_load_text`) and never shells out.

* Lifecycle: `initialize` returns capabilities (`textDocumentSync` full
  changes, `hoverProvider`, `definitionProvider`, `declarationProvider`,
  `completionProvider`, `documentSymbolProvider`, `workspaceSymbolProvider`,
  `documentFormattingProvider`, `codeActionProvider`), `shutdown` marks
  shutdown, `exit` ends the process (exit 0 if shutdown was requested, 1
  otherwise). Unknown requests return JSON-RPC `-32601`; malformed JSON returns
  `-32700` parse error; unknown notifications are ignored. Logging goes only
  to `$LANG_LSP_LOG` (never stdout).
* Documents: `textDocument/didOpen` reads content from `textDocument.text`
  (unsaved/in-memory), `didChange` applies full-document `contentChanges`
  (the last change's text), `didClose` drops the buffer and publishes an
  empty diagnostics array, `didSave` re-diagnoses. Diagnostics are published
  on every open/change with `textDocument/publishDiagnostics` matching the
  compiler diagnostic (code, base message + detail, severity 1) at UTF-16
  line/character ranges (0-based), using `path`/`file://` URI normalization.
  A document without `main` is checked as a library, so a missing `main`
  (`E0315`) is reported only by commands that need an entry point.
  Incomplete/malformed source must never crash the server; it publishes the
  compile diagnostic or an empty array.
* Positions in all LSP requests/results are UTF-16 code-unit based (lines
  0-based); the server converts to/from byte offsets with UTF-8 decoding and
  handles surrogate pairs for astral code points. Out-of-range positions
  clamp to the buffer.
* Features: `textDocument/hover` returns the type and doc comment of the
  identifier/declaration at the position (`contents: {kind:"markdown",
  value:...}`), or null; `textDocument/definition`/`declaration` return the
  declaration location across modules; `textDocument/completion` returns
  locals, functions, structs/enums, and keywords; `textDocument/documentSymbol`
  and `workspace/symbol` list declarations in the entry file/all open docs;
  `textDocument/formatting` uses `aegir_format_buffer` (returns one edit whose
  application yields the canonical formatted text, or `[]` when unchanged/
  parse error);
  `textDocument/codeAction` returns quick fixes derived from structured lint
  diagnostics/fixes when available, or `[]`.
* Requests/responses use deterministic compact JSON; cancellation and
  malformed requests are handled without stdout pollution.

## §17.6 `aegir bench`

`aegir bench [--check] [--strict] [--compile] [--iterations N] [--json] [--out <path>]`
runs the repository benchmark runner (`tools/bench/run_bench.py`) with the
invoking `aegir` binary. It builds each `benchmarks/<name>/bench.agr` at `-O2`,
compiles the C and Rust baselines on runtime-opaque inputs, verifies expected
stdout, and times interleaved rounds (medians plus per-run standard
deviations). `--check` enforces
transitional regression ceilings from `spec/budgets.toml` and reports remaining
strict-target gaps; `--strict` enforces the production runtime targets (within
10% of C and 15% of Rust with no absolute floor). `--compile` measures hello,
stdlib, 40-module package (cold/cache-hit/one-file edit), and generic-heavy
compile budgets from `spec/budgets.toml`. Single-file cold budget builds pass
`--no-cache` so native object-cache hits do not mask cold compiler speed; cache
hit behavior is covered by the tool suite and package budgets. `--json` passes JSON-oriented output
through (summary is written to `--out`, default
`benchmarks/results/summary.json`). Exit codes: 0 all pass (or report mode), 1
budget/tolerance/benchmark failure, 2 usage or missing tools. `make bench`
invokes the same script plus `--lang --check --compile`; `make bench-strict`
adds `--strict` and is run by `make gate` and CI.

`aegir version` and `aegir --help` are defined in §12.1/`docs/reference/cli.md`;
`--version` remains a usage error (exit 2). Color handling: `--color=auto|
always|never`, `--no-color`, and `NO_COLOR` are accepted globally; `auto`
emits ANSI only when stderr/stdout is a TTY and `NO_COLOR` is unset; current
diagnostics are already plain text and never fail under any color mode.
`--max-errors <N>` is accepted globally for forward compatibility with the
single-diagnostic pipeline (must be a positive integer; usage error otherwise;
the compiler still emits at most one diagnostic per invocation).

## §17.7 `aegir fix`

`aegir fix [files...] [--rule <name>] [--check] [--json] [--write]` applies
deterministic codemod/migration rules shared with `aegir lint`'s structured
fixes (registered warnings `W0102` unreachable statement, `W0104` redundant
cast, and `W0200` deprecated item). Rules are selected by name
(`unreachable-statement`, `redundant-cast`, `deprecated-item`) through
`--rule <name>` or `--rule=<name>` (repeatable); unknown rules are usage errors
(exit 2). Full preconditions and JSON schema are normative in
`spec/compatibility.md` §20.3. Parse/type errors are reported (human stderr or
standard JSON diagnostics) and all writes are skipped safely; `--check` is a
non-mutating dry run exiting 1 when changes are pending; `--json` emits
`{"schema_version":1,"files":[{"path":...,"changed":bool,"ok":bool,
"fixes":N}],"changed":bool,"ok":bool,"diagnostics":[]}`; fixes apply in
deterministic order and writes are atomic (temp+rename).

## §17.8 Agent ergonomics and deterministic JSON

* Every command accepting `--json` writes one deterministic JSON value to
  stdout (`schema_version: 1`), never timestamps, absolute temporary names,
  locale-dependent text, or random ids; human diagnostics/timings go to
  stderr. Repeated runs, parallel invocations, clean caches, and
  `--no-cache` produce identical bytes. Unknown commands and options exit 2
  with a nearest-match suggestion when available.
* Compile diagnostics use one JSON representation:
  `{"severity":"error","code":"E####","message":"<base>[: <detail>]",
  "spans":[{"file":...,"start":N,"end":N,"line":N,"col":N,"endLine":N,
  "endCol":N}],"notes":[],"help":"see docs/reference/errors.md#<code>"}`
  (byte offsets; 1-based line/column). Lint uses the same fields with
  `severity: "warning"|"error"` for `W####`, plus `fix:{start,end,text}` where
  safe; `--fix`/`aegir fix` apply those fixes atomically. `aegir version
  --json` emits `{"schema_version":1,"version":"<version>",
  "compiler":"aegir <version>"}`.
* `aegir run --json` captures program stdout/stderr into a deterministic
  envelope on stdout: `{"schema_version":1,"diagnostics":[],"exit_code":N,
  "ok":bool,"trapped":bool,"stdout":"...","stderr":"..."}` (compile errors use
  the diagnostics object). `run` without `--json` keeps raw program output.
* One definition-of-done gate command exists: `make gate` (mirrors CI via
  `scripts/ci-local.sh`), documented in README/CONTRIBUTING and CI; all checks
  are offline and deterministic. `--check`/dry-run modes never mutate source;
  cache state never changes semantics (`--no-cache` equivalence); test
  timeouts kill child processes and emit deterministic failure reasons.
* The deterministic agent evaluation harness (`tests/agent/run_agent_tests.py`,
  `make agent-test`) exercises gate/version/JSON diagnostics/fix/non-mutation/
  suggestions/emission determinism/cache equivalence/timeouts and tracks
  mistake categories from `.agents/skills/learn-from-mistakes/lessons.md`.

## §17.9 `aegir audit` (unchecked site report and waiver validation)

`aegir audit [paths...] [--json] [--waivers <path>]` scans `.agr` files under
each path (recursively for directories, sorted deterministically; default
path is the current directory) using the lexer, and reports every
`unchecked "annotation"` boundary site. It does not require a `main` function
and does not modify files.

* **Registry:** with `--waivers <path>` (or default
  `spec/unchecked-waivers.toml` when present in the current directory), the
  file is parsed as a bounded TOML-like registry (schema 1 required): each
  `[[waiver]]` entry has a unique `id`, `path`, and `reason` (all required,
  non-empty), plus optional `owner`. Malformed, incomplete, duplicate-id, or
  missing explicit registry files are exit 2.
* **Classification:** each site's annotation is `annotation` when non-empty
  and not starting with `waiver:`; `waiver` when `waiver: <id>` matches a
  registry entry whose normalized `path` equals the site file path (or whose
  `realpath` resolves to the same file); `missing-waiver` when a waiver
  id/path does not match or the registry is absent; `invalid` when the
  annotation is missing/empty or contains NUL or a non-printable control byte.
  `missing-waiver` and `invalid` sites make the command exit 1;
  all valid sites exit 0.
* **Text output:** one line per site:
  `<path>:<line>:<col>: unchecked [<kind>] "<escaped annotation>"`, followed
  by `unchecked report: sites=N annotated=A waived=W invalid=I ok=bool`.
* **JSON output:** one deterministic line on stdout:
  `{"schema_version":1,"sites":[{"path":"...","line":N,"col":N,"kind":"annotation"|"waiver"|"missing-waiver"|"invalid","annotation":"...","waiver":"<id>"|null,"ok":bool},...],"count":N,"annotated":A,"waived":W,"invalid":I,"ok":bool}`.
  `aegir audit --help` prints its usage line and exits 0; unknown options are
  usage errors (exit 2).

## §17.10 Proof-carrying IR certificate (`--emit=proof`)

`aegir build <file.agr> --emit=proof [-O0..-O3] [--no-check-elision]` runs the
normal frontend, lowering, verified optimizer pipeline, and final `bc_verify`
(including proof re-verification; unproven or forged check elision still fails
with internal `E0000`), then writes one deterministic JSON value plus newline
to stdout instead of C/IR/header output and without invoking `cc`, a toolchain,
or creating a temporary executable. It cannot combine with `-o` or `--json`,
and `--emit proof` is accepted.

**CFG/SSA dump (`--emit=cfg`):** runs the same verified pipeline, then prints
the deterministic textual CFG/SSA view of §12.2 to stdout, verifying each
defined function's CFG/SSA against verified bytecode before printing. It is
byte-identical across runs, invokes no `cc`, creates no temp executable, does
not read or write the build cache, cannot combine with `-o`/`--json`, and
`--emit cfg` is accepted. The view is derived from the final bytecode at the
selected `-On` level (`-O0` shows unoptimized CFG/SSA; `-O2` shows the
optimized CFG/SSA after SSA constant propagation/dead-store elimination).

* **Identity:** `{"schema_version":1,"format":"aegir-proof-certificate",
  "compiler_version":"<version>","ir_version":9,"ir_sha256":"<hex>",
  "module":{"functions":N,"main_index":M},
  "optimization":{"opt_level":N,"check_elision":bool},"verified":true,...}`.
  `ir_sha256` is the lowercase SHA-256 of the canonical encoded optimized
  module (`bc_encode`), making the certificate content-addressed and
  reproducible across runs, caches, and working directories.
* **Summary:** `"summary":{"functions_with_elisions":N,"elided_sites":S,
  "overflow":O,"div":D,"bounds":B}` where `S = O + D + B` counts elided
  instructions in the final module (not optimizer attempt counters).
* **Sites:** `"functions":[{"name":"<fn>","index":<module-index>,
  "elided_sites":[{"pc":<index>,"opcode":"<emitted>",
  "checked_opcode":"<original>","proof":"overflow"|"div"|"bounds",
  "elision":"no_check_flag"|"unchecked_opcode","operand":<u32>,
  "line":<N>|null,"col":<N>|null},...]},...]` in module function order and
  instruction order. Overflow/div sites keep the checked opcode with the
  `BC_OPF_NOCHECK` operand bit (`elision:"no_check_flag"`); bounds sites show
  `array_get`/`array_set_local` rewritten to
  `array_get_nc`/`array_set_local_nc` (`elision:"unchecked_opcode"`).
  `line`/`col` are 1-based source positions when present, otherwise `null`.
  Functions without elided sites are omitted; at `-O0`, with
  `--no-check-elision`, or when no check was proven, `functions` is `[]` and
  the summary counts are zero. Fields are ordered deterministically and no
  timestamps, temporary paths, or random identifiers are emitted.

## §17.11 Native build cache (single-file object cache)

Non-package `aegir build`/`aegir run --release` invocations (an `.agr` input
with no `lang.toml`) use a content-addressed native **object** cache when
`--emit` is unset and `--no-cache` is not given. Package builds continue to
use the executable cache in §15.4 of `spec/packages.md`.

* **Key:** SHA-256 hex of a domain-separated, length-prefixed record covering:
  the canonical encoded optimized module (`bc_encode`, including line/column
  spans), the source path used for `#line`/trap frames, optimization level,
  check-elision and trap-frames flags, backend name (`c`/`llvm`/`native`), LTO
  flag, PGO generate/use paths and `--pgo-use` profile SHA-256, config
  (`debug`/`release`), compiler version, IR version, runtime ABI version,
  target identifier, content identity of the running compiler executable (ELF
  GNU build-id, falling back to its SHA-256), selected compiler (`$CC` or
  `$LLVM_CC`/`clang`) identity and `--version` output for the C/LLVM tiers (or
  the fixed `aegir-native-backend-v1` identity for `--backend=native`, which
  never invokes a host C compiler), compile flags
  (sanitizer configuration, optional `-flto`/PGO flags, and the normalized
  `-ffile-prefix-map=<tmpdir>=aegir-build` mapping), absolute runtime include
  directory, and SHA-256 of the runtime `rt.h`. Output paths, `--link` inputs,
  and run/build mode are excluded because linking and installation always run
  fresh.
* **Location and layout:** `<cwd>/build/<config>/cache/<key>.o` and
  `<key>.meta` (`schema=1`, `key`, `sha256`, `size`); `$LANG_CACHE` overrides
  the cache directory. `--emit=c|ir|header|proof|cfg|llvm|obj|asm` neither
  reads nor writes the cache and creates no build artifacts: `c`/`ir`/
  `header`/`proof`/`cfg` invoke no C compiler/toolchain, `llvm` renders
  deterministic textual LLVM IR in-process with no C compiler/clang/`$CC`,
  and `obj`/`asm` are produced in-process by the native emitter without any
  external tool.
  `--no-cache` bypasses all cache reads and
  writes and leaves the cache directory untouched.
* **Hit/miss semantics:** a hit requires readable regular (non-symlink) files,
  metadata naming the requested key, and matching SHA-256 and byte size for
  the object. Hits skip C emission and `cc` compilation and link the cached
  object with current runtime/link inputs into a temporary sibling of the
  output path, then `rename` it into place (`--backend=native` stages the
  cached object under the stable basename `gen.o` and links with `ld`, never a
  C compiler). Misses, corrupt/truncated/missing/
  symlinked/unreadable entries, and cache I/O failures fall back to a fresh
  compile; corrupt entries are removed when possible. Cache directories are
  created on demand and cache failures never change build success or
  diagnostics.
* **Atomicity and determinism:** cache writes use a unique temporary name in
  the cache directory plus `rename`. Concurrent builds sharing a cache may
  duplicate compilation work but only publish complete entries. Cached and
  fresh (`--no-cache`) builds produce byte-identical executables for identical
  inputs; default/`-o` output paths, overwrite behavior, and executable
  permissions are preserved. Debug info remains valid because temporary
  compile directories are normalized by the prefix map and the source path is
  part of the key, so cached objects never embed stale temporary paths.
