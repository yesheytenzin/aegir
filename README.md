# Aegir

Aegir is a C-family systems programming language with explicit types,
deterministic semantics, and no undefined behavior in well-typed code.
**M5 ("maturity", version `0.6.0-m5`)** builds on M4 with compatibility and
migration tooling (`aegir fix`, deprecation warning `W0200`, removed-syntax
diagnostic `E0347`, a versioned compatibility corpus and stability policy),
agent-ergonomics guarantees (uniform versioned JSON, deterministic outputs,
single `make gate`), community/process documentation and a tested onboarding
walkthrough, and a **real self-hosting subset compiler** in `bootstrap/` with
pinned stage0, stage1/stage2/stage3 fixpoint equality, dual stdlib subset
compilation, and reproducible offline bootstrap.

The normative specification is [`spec/`](spec/00-overview.md) and the grammar
is [`grammar/grammar.ebnf`](grammar/grammar.ebnf); this README is explanatory
and defers to the specification.

## Quick start

```sh
make CONFIG=release -j"$(nproc)"     # builds build/release/aegir and librt
build/release/aegir version           # aegir 0.6.0-m5
build/release/aegir version --json    # {"schema_version":1,...}
build/release/aegir run examples/tour/hello.agr
build/release/aegir run --json examples/tour/hello.agr
build/release/aegir fmt --check examples/tour/hello.agr
build/release/aegir lint examples/tour/hello.agr
build/release/aegir fix --check --json examples/tour/hello.agr
build/release/aegir test tests/stdlib
build/release/aegir doc --check
build/release/aegir verify examples/tour/m3_tour.agr --list
build/release/aegir build examples/tour/hello.agr -o /tmp/hello_native
build/release/aegir build --backend=native examples/tour/hello.agr -o /tmp/hello_machine   # direct machine code, no C compiler
build/release/aegir build --target=aarch64-linux --emit=obj examples/tour/hello.agr > /tmp/hello.o   # ARM64 object, any host
build/release/aegir build --emit=ir examples/tour/hello.agr
build/release/aegir check examples/tour/hello.agr --json
make spec-check                      # spec/grammar/features/diagnostics/budget lockstep
make test                            # full VM/ref/native/tools/compat/fix/agent gates
make bootstrap selfhost-test         # stage0 -> stage1 -> stage2 -> fixpoint + parity
make platform-test                   # supported platform matrix + VM/native parity
make release-test                    # reproducible artifacts, SBOM/provenance, signing
make mutation                        # deterministic conformance mutation harness (optional; --full nightly)
make gate                            # single definition-of-done gate (mirrors CI)
```

Health output for the hello program:

```agr
// Aegir quick-start program
i32 main() {
    print_str("hello, world!");
    print_nl(); // expect: hello, world!
    return 0;
}
```

Parse/typecheck with `aegir check` (exit 0, no output) or inspect the JSON
diagnostics schema with `--json`. Runtime traps exit 101; the VM/reference and
debug (`-O0`) or `--trap-frames` native builds include source-located frames.

## A taste of Aegir

```agr
// no_run: standard M4 feature tour; see examples/tour/m4_tour.agr
import collections::vec;

enum Option[T] {
    None,
    Some(T)
}

T get_or[T](Option[T] o, T dflt) {
    match (o) {
        Option::Some(v) => { return v; }
        Option::None => { return dflt; }
    }
}

i32 main() {
    i32[3] nums = [1, 2, 3];
    i64 sum = 0;
    for (i64 i = 0; i < 3; i = i + 1) {
        sum = sum + (nums[i] as i64);
    }
    print_i64(sum);
    print_nl();
    Option[i32] value = Option[i32]::Some(7);
    print_i32(get_or[i32](value, 0));
    print_nl();
    return 0;
}
```

(The prelude provides `Option`/`Result`; the runnable version is
[`examples/tour/m4_tour.agr`](examples/tour/m4_tour.agr).)

Statements end with semicolons, declarations put the type before the name,
newlines are whitespace (no ASI and no `:=`), and every local has an explicit
type and initializer. Structs/enums are move-only; `Thread` is move-only;
`chan`/`mutex`/`atomic`/`buf` are Copy handles; fixed arrays of Copy scalars
are Copy values; references `&T`/`&mut T` are parameter-only views.

## Language surface (M5 = M4 surface + M5 additions)

* **Modules and types:** `import a::b;` across entry/stdlib/dependency roots,
  prelude `Option`/`Result`, `void`, `bool`, `i32`/`i64`/`u32`/`u64`,
  `f32`/`f64`, `str`, generic `chan[T]`/`mutex[T]`/`atomic[T]` handles, `Thread`/`buf`,
  fixed arrays
  `T[N]`, references (parameters, lexical locals, non-escaping returns),
  generic structs/enums/functions, nested aggregates, first-class Copy
  function values `fn(T...) -> R` with lambdas/closures (Copy-value captures),
  and generic traits/impls including `From[E]` for `?` error conversion.
* **Expressions/statements:** `for`, `while`, `if`/`else`, `match`, arrays and
  indexing (including `str` byte indexing `s[i]` and bytewise lexicographic
  `< <= > >=` ordering), string/float print builtins (`print_f32`/`print_f64`), `assert`,
  `eprint_*`, `buf_*`/`slot_*`, contracts
  (`requires`/`ensures`/`invariant`/`decreases`), `for` loop contracts,
  `loop`/`do ... while`/labeled loops, function-scoped `goto`/general statement
  labels, `defer`, `?` on Result/Option/custom result-like enums with static
  `From` error conversion, prelude Option/Result combinators accepting named
  functions and closures, first-class function values/lambdas/closures and
  indirect calls, typed `throw`/`try`/`catch` with cross-thread propagation
  through `join`/`await`/`scope` and structured throw-site backtraces,
  concurrency (generic payloads, ordered atomics/fences,
  `select`, `scope`, `async`/`await` stackful work-stealing tasks and timers,
  thread-local globals/allocators, Send/Share marker impls, unchecked wait/wake
  and raw-pointer lock-free nodes), C `extern "C"` FFI (scalars/flat structs,
  pointers, references, slices, `str`, callback function pointers, and explicit
  allocator/ownership helpers; the pointer/slice/string/callback surface
  requires `unchecked`), plus M5 file/argument builtins (`fs_read_file`,
  `fs_write_file`, `fs_exists`, `arg_count`, `arg_at`). Program arguments after
  `--` are forwarded to `aegir run` (VM and native).
* **Standard library (in Aegir source):** `prelude`, `core`, `io`, `math`,
  `os`, `testing`, `text::string`, `collections::{vec,map,set,lockfree}` — validated doc
  comments, generated references in
  [`docs/reference/stdlib/`](docs/reference/stdlib/index.md), and executable
  doc examples. `os_channel_*` wrappers are deprecated in favor of `chan_*`
  (`W0200`, `aegir fix --rule deprecated-item`) but remain accepted in M5.
* **Direct native backend:** verified bytecode v9 lowers in-process to baseline
  x86-64 (SSE2/SysV) or ARM64 (AAPCS64) ELF64 machine code
  (`--backend=native`, `--target=x86_64-linux|aarch64-linux`), with runtime ABI
  calls, traps/contracts/trap frames, globals/drop, slices/pointers, floats,
  exceptions, concurrency primitives, builtins, extern/export symbols, and
  deterministic `--emit=obj|asm`; links with system `ld`/CRT/libc and no C
  compiler (`CC=/bin/false`/compiler-free `PATH`). See
  [`docs/internals/backend-tiering.md`](docs/internals/backend-tiering.md).
* **Diagnostics:** 100 compile codes (`E0000`–`E0441`), 16 traps
  (`R0000`–`R0015`), 8 lint warnings (`W0101`–`W0106`, `W0199`, `W0200`), all
  registered in [`spec/diagnostics.md`](spec/diagnostics.md) with entries in
  [`docs/reference/errors.md`](docs/reference/errors.md). Bytecode/IR version
  is **9**; runtime ABI is **7**.

## Tooling

| Command | Purpose |
|---|---|
| `aegir run <file> [--release] [--backend=c\|llvm\|native] [--json] [-v] [-- args...]` | compile/execute (VM default, native `--release`; direct machine-code `--release --backend=native`); `--json` emits a deterministic result envelope with captured stdout/stderr |
| `aegir build [<file>] [-o P] [--emit=c\|ir\|header\|proof\|cfg\|llvm\|obj\|asm] [--backend=c\|llvm\|native] [-O0..-O3] ...` | default native C backend build (or direct x86-64/ARM64 machine-code `--backend=native` without a C compiler); package executable cache and single-file object cache |
| `aegir check [<file>] [--json] [-v]` | parse + typecheck only |
| `aegir verify <file> [--list] [--json] [--no-cache] [--solver P]` | contract proof obligations, waivers, proof cache |
| `aegir fmt [files...] [--check] [--stdin] [--json] [--line-width=N] [--config=PATH] [--no-config]` | canonical comment-preserving formatter with versioned `lang.fmt.toml` width config |
| `aegir lint <files...> [--json] [--fix] [--allow W####] [--deny W####]` | typed-AST lint + deprecation rules and structured fixes |
| `aegir fix [files...] [--rule <name>] [--check] [--json] [--write]` | deterministic migration/codemod rules (`deprecated-item`, `redundant-cast`, `unreachable-statement`) |
| `aegir doc [check\|build] [--check] [--json]` | validate/generate `docs/reference/stdlib/` |
| `aegir test [paths...] [-run <re>] [--docs] [--native] [--json]` | conformance/stdlib/example + doc-example runner |
| `aegir lsp [--stdio]` | JSON-RPC 2.0 language server (diagnostics/hover/definition/completion/symbols/formatting/code actions) |
| `aegir bench [--check] [--strict] [--compile] [--json]` | benchmark corpus + compile/startup/footprint budgets (`make bench-strict` enforces production targets) |
| `aegir add/remove/update/tree/fetch/vendor` | path-dependency package management, lockfile, vendor/offline |
| `aegir version [--json]`, `aegir --help` | version and command help |

All commands support deterministic `schema_version: 1` JSON output where
documented; human diagnostics go to stderr, structured output to stdout, exit
codes are `0/1/2` (and `101` for runtime traps). Unknown commands/flags suggest
near matches. Common flags: `--color=auto|always|never`, `--no-color`,
`NO_COLOR`, `--max-errors <N>`. See
[`docs/reference/cli.md`](docs/reference/cli.md) and
[`spec/tooling.md`](spec/tooling.md) §17.

## Compatibility, migrations, and self-hosting

* Stability tiers, semver rules, deprecation cycle, and `aegir fix` contract:
  [`docs/reference/stability.md`](docs/reference/stability.md) and
  [`spec/compatibility.md`](spec/compatibility.md) §20.
* Migration notes: [`docs/guide/migration/`](docs/guide/migration/README.md)
  (including [0.6.0-m5](docs/guide/migration/0.6.0-m5.md) and
  [0.5.0-m4](docs/guide/migration/0.5.0-m4.md)).
* Compatibility corpus: [`tests/compat/`](tests/compat/README.md) (M0–M4
  programs, migration diagnostics/hints, deprecation fix round-trips, manifest
  `compiler` constraint checks) run by `make compat-test`/`make gate`.
* Bootstrap lane: [`bootstrap/`](bootstrap/main.agr) is a genuine self-hosting
  **subset** compiler (lexer/parser/sema/C backend) compiled by the pinned host
  `stage0` into `stage1`, then `stage2`, with `make fixpoint` enforcing
  byte-identical stage1/stage2/stage3 C emission and stage2/stage3 binaries.
  `make selfhost-test` checks parity on subset conformance programs (including
  contracts with `R0006`–`R0009` trap-code parity, enums/`match`, spawn/Thread,
  compound assignment, `drop`/`unchecked`, scalar `*p` parameter-reference
  dereference, and value-only `extern "C"` interop, plus negative rejection
  cases; pointer/slice/string/callback FFI remains outside the bootstrap
  subset) and dual compilation of the supported stdlib subset (`io`, `testing`,
  `os`). See
  [`docs/internals/bootstrap.md`](docs/internals/bootstrap.md) and
  [`docs/internals/selfhosting-guide.md`](docs/internals/selfhosting-guide.md);
  the supported subset, host-retirement status/evidence, and deferred
  full-language items are normative in
  [`spec/bootstrap.md`](spec/bootstrap.md) §19.
* Supported platforms and release hardening: Tier 1 Linux x86-64 and Linux
  ARM64 (see [`docs/internals/platforms.md`](docs/internals/platforms.md)),
  reproducible source tarballs with deterministic CycloneDX SBOM and
  SLSA-style provenance, fail-closed OpenSSL signatures verified by
  `scripts/verify-release.sh`, and CVE/disclosure/rollback policy in
  [`docs/internals/security-process.md`](docs/internals/security-process.md)
  and [`docs/internals/release-process.md`](docs/internals/release-process.md).

## Packages and build cache

Single-file programs need no manifest. A directory with `lang.toml` forms a
package with path, git, and signed protocol-v1 registry dependencies
(strict index metadata, HTTPS/TLS with optional CA pin/bearer auth, bounded
redirects, `.sha256` cache sidecars/offline tree-hash checks, atomic fetch
rollback), deterministic semver resolution, optional features, a `compiler`
constraint, a deterministic `lang.lock`, `--locked`/`--offline`,
`aegir vendor`/`fetch`/`tree`/`audit`, per-package `pub`-only interface
descriptors and IR artifacts, cached monomorphizations, `-j` parallel package
builds, and a content-addressed native build cache (package executables and
single-file objects under `build/<config>/cache`; override `LANG_CACHE`;
bypass `--no-cache`). Modules use explicit `pub` visibility (non-`pub`
declarations are module-private, `E0371`); remote sources require HTTPS (or
local `file://` fixtures), checksum and optional Ed25519 signature
verification, and hardened archive extraction; package build scripts/hooks are
never allowed (all `build`/`scripts`/`hooks` keys/tables are `E0345`). See
[`spec/packages.md`](spec/packages.md) and
[`docs/internals/packages.md`](docs/internals/packages.md).

```toml
# lang.toml
name = "myapp"
version = "0.1.0"
entry = "main.agr"
compiler = ">=0.6.0"
features = ["fast"]

[dependencies]
util = { path = "../util" }

[features]
fast = []
```

## Repository layout

| Path | Contents |
|---|---|
| `src/` | C11 compiler (`lexer`, `parser`, `sema`, `ir`, `codegen`, `vm`, `runtime`, `verify`, `driver`, `tools`, `common`); host stage0 source |
| `bootstrap/` | Self-hosting subset compiler in Aegir (`main`, `common`, `lexer`, `parser`, `sema`, `codegen`) + pinned `stage0/` manifest |
| `stdlib/` | in-language standard library + validated doc comments |
| `spec/` | normative specification (`00`–`08`, `10`–`20`, diagnostics/features/version/budgets) |
| `grammar/` | `grammar.ebnf` + `tree-sitter/` grammar, queries, corpus |
| `docs/` | guide, reference (incl. generated stdlib), internals, RFCs, migrations |
| `tools/` | spec-check, benchmark runner, complexity report, stdlib DAG checker, reference interpreter |
| `tests/` | conformance, compat, bootstrap, agent, onboarding, stdlib, unit, fuzz, properties, mutation, verify, security, debug, tools, LSP, examples, golden, platform, release |
| `examples/` | runnable `tour/`, `apps/`, `patterns/`, `solutions/` corpus ([README](examples/README.md)) |
| `benchmarks/` | Aegir/C/Rust benchmark pairs + committed results ([README](benchmarks/README.md)) |
| `editors/` | minimal vim (ftplugin + syntax), helix, vscode, zed, and emacs configs wiring tree-sitter + `aegir lsp` |
| `scripts/` | CI/release/docs/forbidden-call/stage0-hash/bootstrap-build gates |

## Documentation

* [Getting started](docs/guide/getting-started.md) and [guide index](docs/guide/README.md)
* [Language reference](docs/reference/language.md)
* [CLI reference](docs/reference/cli.md)
* [Error and warning reference](docs/reference/errors.md)
* [Stability and compatibility policy](docs/reference/stability.md)
* [Standard library reference](docs/reference/stdlib/index.md)
* [Feature/coverage maps](docs/reference/coverage.md)
* [Internals](docs/internals/pipeline.md) (pipeline, modules, memory, tools, LSP, packages/cache, security, security process/CVE, TCB, debugging, release, supported platforms, **bootstrap**, **selfhosting guide**, **contributing guide**, **design review**, **agent evaluation**, **complexity**, **production plan**)
* [Production readiness plan](docs/internals/production-plan.md)
* [Migration notes](docs/guide/migration/README.md)
* [Changelog](CHANGELOG.md), [Contributing](CONTRIBUTING.md), [Code of Conduct](CODE_OF_CONDUCT.md), [Security](SECURITY.md)

## Verification and gates

`make gate` is the single definition-of-done command (mirrors CI through
`scripts/ci-local.sh`): debug/release/asan/tsan builds with `-Werror`, unit
tests, `make spec-check`, fmt/lint corpus, docs/tools/LSP tests, full
conformance (VM/reference/native), FFI, goldens, properties, verify, security,
debug/gdb, examples, compatibility corpus, `aegir fix`/deprecation tests, agent
ergonomics harness, onboarding walkthrough on a clean temp copy, complexity
report, platform matrix tests, release artifact/signing tests, benchmark/compile
budgets, release dry-run, and the self-hosting bootstrap lane (`stage0 →
stage1 → stage2 → fixpoint`, `selfhost-test`). Individual targets mirror each
area (`make test`, `make compat-test`, `make agent-test`, `make onboarding-test`,
`make platform-test`, `make release-test`, `make bootstrap selfhost-test`).
`make mutation` is the deterministic conformance/negative mutation harness
(focused subset by default, `make mutation-full` for the full corpus; nightly
CI runs the full harness), intentionally kept out of the default `make gate`
to bound gate time; the Phase 0 unsafe-surface inventory and safety-gate
coverage matrix are in [`docs/internals/unsafe-audit.md`](docs/internals/unsafe-audit.md).

## Deferred beyond M5

Printf-style string format macros, refinement types, custom/non-C calling
conventions, user-defined/generic exception types, forced preemption of
pure-compute task loops, distributed/remote caches, publisher/advisory
registry APIs beyond protocol v1, external package code/build hooks,
and **full-language self-hosting/host-compiler removal** (the M5 bootstrap
subset compiler is real and fixpoint-verified; see `spec/bootstrap.md`)
remain explicitly deferred (slices/raw pointers/
dynamic array literals, static-dispatch traits, generic traits and trait
arguments, associated types, practical higher-kinded constructor parameters,
inherent methods, implementations, bounds, supertraits, generic methods,
method calls, first-class function values/lambdas/closures, `?` on
Result/Option/custom result-like enums, `From` error conversion, typed
exceptions with cross-thread propagation/backtraces, stored references in
fields/payloads/arrays/generic aggregates,
runtime-initialized/non-scalar/reference mutable globals with deterministic
ordering, drop cleanup, restricted single-thread borrows/aliases,
generic/contract-bearing prototypes, explicit `pub` module privacy,
generic concurrency payload handles/orderings/select/scoped threads/async
tasks/unchecked wait-wake, Send/Share marker impls/opt-out, thread-local
state and allocators, stackful work-stealing async tasks/timers,
raw-pointer lock-free nodes, and pointer/slice/string/callback/ownership FFI
under `unchecked` are accepted) in [`spec/features.toml`](spec/features.toml) and
`spec/00-overview.md` §00.6. The direct x86-64/ARM64 Linux machine-code backend
(`--backend=native`, deterministic `--emit=obj|asm`, system `ld` linking with
no C compiler/LLVM, and stage0→stage1 native bootstrap build) is accepted
alongside direct verified-bytecode→LLVM IR lowering (`--emit=llvm` with no
toolchain, `--backend=llvm` compiled/linked with clang/`$LLVM_CC`),
cross-package/module package LTO (`--lto` multi-unit C or LLVM IR builds),
and C PGO flags (`--pgo-generate`, `--pgo-use`); the default C backend,
stage0 source build, and stage2 bootstrap C compile still require a host C
compiler (see
[`docs/internals/backend-tiering.md`](docs/internals/backend-tiering.md) and
[`docs/internals/abi.md`](docs/internals/abi.md)).
