# Aegir security and threat model (M3)

This document is normative for the M3 toolchain's security posture. It is
paired with [`spec/`](../../spec/00-overview.md), [`SECURITY.md`](../../SECURITY.md),
and [`docs/internals/trusted-core.md`](trusted-core.md).

## Assets

1. **User machine and processes** — compiler runs in-process on untrusted
   `.agr` files and may invoke a host C compiler for native builds.
2. **Compiler correctness** — silent miscompilation, accepting invalid
   bytecode, or emitting injectable C is a security bug because it breaks
   memory/concurrency safety guarantees.
3. **Source privacy** — `.agr` contents, build paths, and proof cache/report
   files remain under the user's control; nothing is exfiltrated.
4. **Release artifacts and supply chain** — source tarballs, checksums,
   version consistency, pinned CI actions; no unpinned third-party actions with
   write access; no package/network fetch exists in M3.
5. **Verifier trust** — `lang verify` results and proof cache/waivers must not
   report `proved` for violated obligations or accept unjustified waivers.

## Adversaries and trust boundaries

| Boundary | Untrusted input | Defenses |
|---|---|---|
| CLI / filesystem | argv, paths, source bytes, environment (`TMPDIR`, `CC`, runtime dirs), symlinks in build/verify paths | Explicit option parser; no shell; bounded reads (`16 MiB` source, path length checked); `mkdtemp` temp dirs; atomic output install; `O_NOFOLLOW` for verify cache/report writes; extension/readability checks; explicit exit codes/diagnostics. |
| Lexer/parser/sema | Arbitrary UTF-8/invalid bytes, huge/deeply nested sources, adversarial literals | Whole-file validation, 256-identifier/string/int/aggregate/block/expression limits, 16 MiB file limit (`E0205`/`E01xx`), bounds-checked buffers, first-error diagnostics; ASan/UBSan + fuzzers. |
| Bytecode decoder/verifier | Arbitrary bytes fed to `bc_decode`/`bc_verify` (including fuzz harness and future loaders) | Total bounds-checked decode; size/count limits; overflow-checked allocation; structural/CFG/abstract-stack verifier; ASan/UBSan fuzz targets. |
| Optimizer / C emitter | Verified IR (possibly from hostile source) | Emitter mangles every language identifier (`ag_fn_N`, `ag_ty_N`, `ag_lN`, `fN`); strings emitted as numeric byte arrays; extern names only from FFI-validated declarations; generated C compiles with `-Wall -Wextra -Werror`; security injection tests. |
| Contracts / verifier | Contract expressions, external solver binary, proof cache/waiver files, reports | `E0333` pure-fragment validation; built-in solver default; external solver invoked by `fork`/`execvp` argv `["-smt2","-in"]` with stdin pipe (no shell), timeout from `--timeout`; solver output parsed strictly (`sat`/`unsat`/`unknown`); counterexamples never claim proved; waiver registry re-constrained to value-only `extern "C"`; cache schema/version/hash checked, corrupted entries re-solved, symlinks refused with `O_NOFOLLOW`; writes only under `build/verify`. |
| Runtime / FFI | C libraries linked by user; program input values | Value-only FFI ABI (`E0330`); no pointers/strings/callbacks; host library is trusted once linked. Runtime checks arithmetic/bounds/concurrency contracts, traps `R####` and exits 101, flushes stdout. |
| CI / release | Contributions, workflow changes, release tags | Pinned actions/toolchains, minimal permissions (`contents: read`), no `continue-on-error` on gates, clean-tree/tag checks, reproducible tarballs + SHA-256, forbidden-symbol static check, nightly fuzz/security schedule. |

## Resource limits and clean failure

* Source file size `<= 16,777,216` bytes; beyond → `E0205` at 1:1 with a
  bounded diagnostic (line display capped at 512 bytes).
* Identifiers `<= 255` bytes (`E0105`), strings `<= 65,535` bytes (`E0107`),
  integer literals `<= 2^64-1` (`E0106`), block/expression nesting `<= 256`
  (`E0205`), aggregate fields/variants/params bounded (`E0205`).
* Runtime call depth `1024` → `R0003`; loop iterations are not time-limited
  (user programs may run indefinitely; CI/security runners impose timeouts).
* `lang verify`: built-in solver work budget proportional to obligation size;
  external solver per-obligation `--timeout` milliseconds (default 2000,
  positive integer; invalid values exit 2). Cache files are capped and
  rejected if corrupted/oversized.
* The compiler never calls `system`, `popen`, `gets`, `strcpy`, `strcat`, or
  shell-interpolating exec functions; `scripts/check-forbidden.sh` scans
  `src/` in the gate. Subprocesses use `fork` + `execvp` with explicit argv
  (`cc`, optional solver).

## Unsafe / FFI / trusted core

The trusted computing base is listed in
[`docs/internals/trusted-core.md`](trusted-core.md). M3 has no language-level
`unchecked` blocks, raw pointers, or pointer/string FFI. Every `extern "C"`
declaration is recorded as a waiver by `lang verify` with its signature and
justification category; unsafe/deprecated FFI means are rejected at sema
(`E0330`). The audit of runtime memory/concurrency/FFI behavior is in
[`unsafe-audit.md`](unsafe-audit.md).

## Verification and report

* `tests/security/run-security-tests.sh` exercises huge/deep inputs, invalid
  bytes, invalid bytecode, emitted-C injection, path/module sanitization,
  proof-cache symlink/tamper integrity, duplicate/move/borrow diagnostics, and
  stray-file checks under ASan/UBSan with timeouts (`make security`).
* `make fuzz` runs libFuzzer targets for lexer, parser, typechecker, bytecode
  loader, IR verifier; nightly CI runs longer fuzz/security jobs.
* Release artifacts: `scripts/release.sh` checks version consistency, optional
  tag, clean tree (non-dry-run), builds reproducible sorted tarballs with fixed
  mtimes/ownership and SHA-256; dry-run is tested in CI and locally. See
  [`release-process.md`](release-process.md).

## Reporting vulnerabilities

Do not file public issues for suspected vulnerabilities; follow
[`SECURITY.md`](../../SECURITY.md). Reports should include compiler version,
command line, input, observed sanitizer/crash output, and whether a release
artifact or CI secret could be affected.

## Known limitations (M3)

* `lang verify` proves only the documented pure linear-arithmetic/bool logic
  fragment; anything else is `unknown` (fails static mode). Custom external
  solvers are invoked as a separate process and trusted to implement
  SMT-LIB2 correctly.
* The proof cache is local under `build/verify` and assumes file ownership
  permissions on the working directory; `--no-cache` is provided for untrusted
  environments. Symlink targets are refused but directory permissions are the
  OS user's responsibility.
* No package manager, network fetch, plugin loader, or dynamically loaded user
  code exists in M3. `extern "C"` linked libraries execute native code and are
  outside the memory-safety guarantee once linked.
* Native binaries are ordinary C11 executables; the system C compiler, libc,
  and pthreads are part of the TCB.
