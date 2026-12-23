# Aegir security and threat model (M5)

This document is normative for the M5 toolchain's security posture. It is
paired with [`spec/`](../../spec/00-overview.md), [`SECURITY.md`](../../SECURITY.md),
and [`docs/internals/trusted-core.md`](trusted-core.md).

## Assets

1. **User machine and processes** — the compiler parses untrusted `.agr`
   files, `lang.toml`/`lang.lock`, vendor trees, and LSP buffers; the default
   C/LLVM tiers invoke a host C compiler for native builds, while
   `--backend=native` emits machine code in-process and invokes only the system
   linker (`ld`, explicit argv, no shell) with no C compiler.
2. **Compiler correctness** — silent miscompilation, accepting invalid
   bytecode, formatting/lint fixes that alter semantics, or LSP/editor actions
   that corrupt files are security bugs.
3. **Source privacy** — source, manifests, LSP buffers/logs, proof cache,
   package cache, and reports remain under user control; nothing is sent to
   the network except explicit git/registry fetching through argv-only
   `git`/`curl` over `https://` (or local `file://` fixtures), with bounded
   responses/redirects restricted to HTTPS, hardened tar extraction, cache
   sidecar/locked hash verification, checksum verification, optional Ed25519
   signatures pinned by `registry_key`/`$AEGIR_REGISTRY_KEY`, optional CA
   pinning (`$AEGIR_REGISTRY_CA_FILE`), and optional bearer auth from
   env/bounded non-symlink token file passed via transient 0600 curl config
   (never argv/logs). Module-private declarations (non-`pub`) are rejected
   cross-module (`E0368`).
4. **Release artifacts and supply chain** — source tarballs, checksums,
   version consistency, pinned CI actions, no unpinned third-party actions;
   path dependencies are local and never execute build scripts.
5. **Verifier trust** — `aegir verify` results and proof cache/waivers must not
   report `proved` for violated obligations or accept unjustified waivers.

## Adversaries and trust boundaries

| Boundary | Untrusted input | Defenses |
|---|---|---|
| CLI / filesystem | argv, paths, source bytes, environment (`TMPDIR`, `CC`, runtime dirs), symlinks in build/verify/cache/vendor paths | Explicit option parser, no shell, bounded reads (source 16 MiB; manifest 1 MiB; lock 8 MiB; formatter config 64 KiB; dependency tree caps), `mkdtemp` temp dirs, atomic temp+rename outputs, `O_NOFOLLOW` for cache/verify/report writes, symlink refusal in vendor/extraction and formatter configs, explicit exit codes/diagnostics. |
| Lexer/parser/sema/frontend | Invalid UTF-8, huge/deeply nested sources, cyclic imports, generic instantiation bombs, hostile arrays/aggregates | Whole-file validation, 256-byte identifiers, 65,535-byte strings, 256 nesting, 8 generic params, depth-limited monomorphization (`E0343`), module cycle detection (`E0340`), module path/name validation and per-module size caps, error recovery bounds, ASan/UBSan/fuzz. |
| Bytecode decoder/verifier | Arbitrary bytes fed to `bc_decode`/`bc_verify` | Total bounds-checked decode; size/count limits; overflow-checked allocation; structural/CFG/abstract-stack verifier; ASan/UBSan fuzz targets. |
| Optimizer / C emitter | Verified IR (possibly from hostile source) | Identifier mangling (`ag_fn_N`, `ag_ty_N`, `ag_lN`, `fN`); strings as numeric byte arrays; extern names only from FFI-validated declarations; generated C compiled `-Wall -Wextra -Werror`; injection tests. |
| Runtime / FFI | C libraries linked by user; program input values; allocation/size inputs; exported C entry points; C-supplied pointers/slices/strings/callbacks | C FFI ABI (`E0330`) for extern declarations/exports: scalars/flat structs plus pointers/references/slices/`str`/callbacks and explicit allocator helpers; pointer/slice/string/callback calls, callback invocation, and function-pointer references require audited `unchecked` (`E0368`); throwing exports/callbacks rejected (`E0369`) and wrappers defensively trap `R0015`; runtime bounds/overflow/allocation checks with traps `R0010`–`R0014` and frame reports; host library trusted once linked. |
| Contracts / verifier | Contract expressions, external solver binary, proof cache/waiver files, reports | `E0333` pure-fragment validation; built-in solver default; external solver via `fork`/`execvp` argv `["-smt2","-in"]` with stdin pipe, timeout `--timeout`; strict output parsing; waiver registry restricted; cache schema/version/hash checked, corrupted entries re-solved, symlinks refused; writes under `build/verify`. |
| Packages / cache | `lang.toml`, `lang.lock`, registry index/archive/response, dependency directories, `vendor/`, `LANG_CACHE`, auth token/CA env | Bounded parsers (no recursion/alloc blowup; manifest/index 1 MiB, lock 8 MiB, index <=1024 versions), duplicate/unknown-field diagnostics with suggestions (`E0345`), strict protocol-v1 schema/name/hex/signature/URL validation, name/path validation (no `..`, absolute, empty, separators, URL credentials/control), path canonicalization inside dependency roots, vendor symlink refusal and tree copy limits, SHA-256 content/lock/cache-sidecar/tree-hash verification with hard fail on mismatch (`E0346`), HTTPS-only + TLSv1.2 + CA pin + bounded redirects/sizes, bearer token validation/0600 transient config, no execution of package code/build scripts/hooks (all keys/tables rejected), atomic mkstemp/rename fetch/lock/vendor/cache writes, failed update leaves existing lock/cache intact, corrupt cache rejected/refetched. |
| Tools / LSP | Untrusted source, docs, markdown, LSP frames/URIs/incremental edits, `lang.fmt.toml` | `fmt`/`lint` parse-only bounded buffers; `lang.fmt.toml` strict bounded parser (64 KiB file, 1023-byte lines, no tables/NUL, regular non-symlink file, exit 2 before writes); parse errors write nothing/atomic writes; LSP Content-Length/frame bounds, UTF-16 offset validation, malformed JSON `-32700`, unknown method `-32601`, no crash on incomplete input, stdout protocol-only (logs to `$LANG_LSP_LOG`), in-memory buffers, shared compiler APIs (no shell-out), incremental reparse equality tests. |
| Doc/test/bench | Markdown/doc comments/test directives/arguments | Bounded extraction, no shell interpolation, temp-dir isolation and timeouts for tests, explicit argv for `cc`/`rustc`/Python harness, deterministic expected-output verification, no writes outside temp dirs/requested outputs. |
| CI / release | Contributions, workflow changes, release tags, signing keys | Pinned actions/toolchains, minimal permissions, no `continue-on-error` on gates, clean-tree/tag checks, reproducible tarballs + SHA-256, deterministic CycloneDX SBOM/provenance, fail-closed OpenSSL signatures over `SHA256SUMS`, tarball path/symlink rejection in `verify-release.sh`, forbidden-symbol static check, nightly fuzz/security/property/mutation schedule, CVE/advisory/rollback process in `security-process.md`, platform matrix in `platforms.md`. |

## Resource limits and clean failure

* Source file `<= 16,777,216` bytes (`E0205`), identifiers `<= 255` (`E0105`),
  strings `<= 65,535` (`E0107`), integer literals `<= 2^64-1` (`E0106`),
  nesting `<= 256` (`E0205`), aggregate/generic limits (`E0205`/`E0343`),
  module path depth/segments bounded (`E0205`/`E0341`), module files bounded
  like source; diagnostic line display capped at 512 bytes.
* Array length `1..65,536`; array/string/buffer bounds and allocation sizes
  checked at runtime (`R0010`–`R0013`); call depth `1024` (`R0003`).
* Manifest `<= 1,048,576` bytes, lock `<= 8,388,608` bytes, dependency name/
  version/feature lengths bounded, dependency tree depth/entries/files/size
  capped; oversized/invalid input is rejected (`E0345`/`E0346`) before
  allocation/copy. Formatter config `<= 65,536` bytes with lines `<= 1,023`
  bytes, no tables/NUL, and only regular non-symlink files; violations are
  clear exit-2 configuration errors before any source is modified.
* Proof cache files bounded and hash/schema-checked; external solver timeout
  default 2000 ms (positive integer).
* LSP frames bounded (Content-Length max 8 MiB, header lines bounded); test
  timeout default 20 s (`LANG_TEST_TIMEOUT_MS`); benchmark subprocesses
  timeout by harness.
* The compiler never calls `system`, `popen`, `gets`, `strcpy`, `strcat`, or
  shell-interpolating exec functions; `scripts/check-forbidden.sh` scans
  `src/`. Subprocesses use `fork` + `execvp` with explicit argv (`cc`, optional
  solver, `rustc`, `python3` bench harness, tests).

## Unsafe / FFI / trusted core

The TCB is in [`docs/internals/trusted-core.md`](trusted-core.md).
Production-track Phase 1 adds explicit annotated `unchecked "..." { ... }`
sites (`E0350`): safe code cannot enter unchecked behavior implicitly, every
site is reported by `aegir audit`, and `waiver: <id>` references must match
`spec/unchecked-waivers.toml`. The stdlib has exactly three `unchecked` sites:
the documented `stdlib-vec-free-001` waiver for `vec_free` plus inline
`unchecked` invariant sites in `map_free`/`set_free`; raw
pointer/slice/string/callback FFI is accepted only inside `unchecked` calls/invocations (value-only calls stay safe). `drop`/`?`/`@repr(c)`/exports are verified by conformance, C interop,
and tool tests. The allocator/string/buffer primitives live in `librt` and
are covered by ASan/UBSan/TSan and conformance/security/property tests. Every
`extern "C"` declaration is recorded as a waiver by `aegir verify`. The audit of
memory/concurrency/FFI/input-boundary behavior and the Phase 0 inventory and
coverage record are in [`unsafe-audit.md`](unsafe-audit.md).

## Verification and report

The Phase 0 safety baseline inventory (stdlib `unchecked`, runtime C
allocator/pthread/atomic/file-I/O, C FFI exports/linked libraries, compiler trusted core) and
the full sanitizer/fuzzer/property/mutation coverage matrix with per-gate
commands are recorded in [`unsafe-audit.md`](unsafe-audit.md) §"Phase 0 safety
baseline". Summary of the gates:

* `aegir audit stdlib --json` reports 3 checked `unchecked` sites (2 inline
  invariants + 1 waiver `stdlib-vec-free-001`; 0 invalid); `aegir audit` rejects
  invalid/missing waivers and annotation bytes, and
  `tests/tools/run_tool_tests.sh` covers audit JSON/text/determinism, waiver
  registry validation, and the stdlib `buf_free`-inside-`unchecked` boundary.
* `tests/security/run-security-tests.sh` (`make security`, including
  `scripts/check-forbidden.sh` and the stdlib DAG check) exercises
  huge/deep inputs, invalid bytes, invalid bytecode, emitted-C injection,
  path/module sanitization, proof-cache symlink/tamper integrity,
  duplicate/move/borrow diagnostics, manifest/lock limits, forbidden build
  scripts, dependency path validation, vendor symlink refusal, corrupt cache
  hashes, and stray-file checks under timeouts; nightly runs the security
  suite under ASan/UBSan.
* `make CONFIG=asan unit`, `make CONFIG=asan test`, and `make CONFIG=asan
  security` run the debug/release/ASan matrix (`-fsanitize=address,undefined
  -fno-sanitize-recover=all`); `make tsan-test` runs the concurrency
  conformance subset VM/native under ThreadSanitizer. Separate build trees are
  used for ASan and TSan.
* `make fuzz` runs libFuzzer targets for lexer, parser, typechecker, bytecode
  loader/verifier, and manifest/lock parsers (`fuzz_lexer`, `fuzz_parser`,
  `fuzz_typecheck`, `fuzz_bytecode_load`, `fuzz_verify_ir`,
  `fuzz_pkg_manifest`); smoke runs 150 iterations per target in CI and
  nightly runs 5000 iterations per target with `-max_len=8192`.
* `make property` runs deterministic typed-program differential tests
  (VM vs reference interpreter vs native `-O2`); default is 10 seeds, nightly
  extends to 50 (`PROP_SEEDS=50`/`PROPERTY_COUNT=50`). `make verify` includes
  contract/solver/proof-cache and soundness-mutation tests.
* `make mutation` runs the deterministic conformance/negative mutation harness
  (`tests/mutation/run-mutation-tests.sh`): it perturbs programs (stdout/trap/
  negative-diagnostic fixes) and expectation directives, requires
  `tests/run-tests.sh` to fail for the expected reason, keeps baseline
  controls, and has self-tests for determinism, survivor detection, baseline
  failures, and usage errors (`tests/mutation/test_harness.py`). Default
  focused run has 55 mutants; `make mutation-full` (nightly `mutation-nightly`)
  covers all 414 baseline corpus mutants without slowing the default `make
  gate`.
* Release artifacts: `scripts/release.sh` checks version consistency, optional
  tag, clean tree, reproducible sorted tarballs with fixed mtimes/ownership
  and SHA-256, and generates deterministic CycloneDX 1.5 SBOM and in-toto/
  SLSA-style provenance (`scripts/release-metadata.py`) plus `SHA256SUMS` and
  OpenSSL `SHA256SUMS.sig` (signing required by default for non-dry-run).
  `scripts/verify-release.sh` verifies checksums, signature, SBOM/provenance
  consistency and tarball member safety/extraction; `tests/release/run_release_tests.sh`
  (`make release-test`) covers reproducibility, signing policy, tamper
  rejection, and extraction; dry-run is tested in CI and locally.

## Reporting vulnerabilities

Follow [`SECURITY.md`](../../SECURITY.md). Include compiler version, command
line, input, observed sanitizer/crash output, and whether a release artifact
or CI secret could be affected.

## Release, platform, and disclosure additions (production track)

* Platform support matrix (`docs/internals/platforms.md`): Tier 1 Linux
  x86-64 and Linux ARM64, with CI definitions (`ubuntu-24.04-arm` job) and
  `make platform-test` / `tests/platform/run_platform_tests.sh`; macOS/Windows
  remain unsupported, other Linux architectures untested.
* Security process (`docs/internals/security-process.md`, `SECURITY.md`):
  private intake, P0–P3 severity targets, CVE assignment through advisories,
  coordinated disclosure/embargo, advisory contents, signing-key rotation,
  rollback/yank, and continuous fuzzing/sanitizer status; external audit and
  long-running dedicated fuzzing remain open production-readiness items.
* Bootstrap subset-compiler Phase 4 progress: runtime contracts, enums/`match`,
  `extern "C"` FFI (including unchecked-gated pointer/slice/string/callback/allocator interop), and `spawn`/`Thread`/`join`/`detach` with parity
  tests; host retirement criteria remain unmet per `spec/bootstrap.md` §19.5.

## M5 additions

* File/argument builtins are bounded: `fs_read_file` reads at most 4 MiB,
  rejects embedded NUL bytes in paths and paths longer than the 4096-byte stack
  buffer, and returns `false` on failure; `fs_write_file` uses explicit
  `open`/`write` loops and `false` on failure; `arg_at` bounds-checks indices
  and caps argument length at 65,535 bytes.
* `aegir fix` preflights every input before writing, applies fixes in
  deterministic non-overlapping order, and uses temp+rename atomic writes;
  parse/type errors never leave partial edits; `--check` never mutates.
* The bootstrap subset compiler uses fixed buffers and explicit
  bounds/length checks, rejects unsupported constructs cleanly, never executes
  source or shells out, and its `stage0` pin is verified with SHA-256 before
  building. `bootstrap/` source is treated as trusted repository code, but its
  input (`.agr` source it compiles) follows the same untrusted-input discipline
  as the host compiler (bounded tables, no implicit allocation).
