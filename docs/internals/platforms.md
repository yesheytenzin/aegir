# Supported platforms and build prerequisites

This page defines the supported platform matrix for Aegir `0.6.0-m5` and the
CI/runtime assumptions behind it. It complements
[`release-process.md`](release-process.md),
[`security-process.md`](security-process.md), and
[`abi.md`](abi.md).

## Support tiers

| Tier | Operating system | Architecture | Status |
|---|---|---|---|
| 1 | Linux (glibc, Ubuntu 24.04 reference image) | x86-64 (`x86_64`) | Supported and exercised by `scripts/ci-local.sh` and the `ubuntu-24.04` CI jobs. |
| 1 | Linux (glibc, Ubuntu 24.04 reference image) | ARM64 (`aarch64`) | Supported target; CI defines an `ubuntu-24.04-arm` job. A local ARM64 runner was not available when this matrix was published, so ARM64 is release-gated on that CI job passing. |
| Experimental | macOS | x86-64 / ARM64 | Not supported. The C11 runtime and tooling are POSIX-oriented but there is no tested CI job; build failures or runtime differences are not release blockers yet. |
| Unsupported | Windows | x86-64 / ARM64 | Not supported. The runtime uses pthreads and POSIX file-descriptor semantics (`O_NOFOLLOW`, `fork`/`execvp`), and no Windows port or CI job exists. |
| Experimental | Other Linux architectures (RISC-V, PPC64, s390x) | Any | Untested. 64-bit LP64 and little-endian assumptions in the native ABI have not been validated. |

## Platform contract

Tier 1 platforms provide:

* A 64-bit little-endian LP64 process model (`int32_t`/`int64_t` fixed-width
  types, 8-byte pointers and `str` length fields, as specified in
  [`abi.md`](abi.md)).
* POSIX threads, `pthread_mutex_t`/`pthread_cond_t`, `fork`/`execvp`,
  `mkdtemp`, atomic rename, `O_NOFOLLOW`, and 64-bit `off_t`/`size_t`.
* A C11 compiler with `-std=c11 -Wall -Wextra -Werror` support and a linker
  that accepts `-pthread` and `-Wl,-z,relro,-z,now` (the release flags in the
  `Makefile`). The default build invokes `${CC:-cc}`; set `CC` to select a
  specific host compiler. The compiler runtime/stage0 source build also uses
  this host C compiler.
* On Linux x86-64, the direct machine-code backend (`lang build
  --backend=native`, `--emit=obj|asm`) requires system `ld`, CRT objects
  (`crt1.o`/`Scrt1.o`, `crti.o`, `crtn.o`), the dynamic linker, and libc (plus
  `libpthread` when present); it invokes no C compiler/assembler. `make
  native-backend-test` exercises CC-free builds. ARM64 hosts receive an
  explicit unsupported-host diagnostic for `--backend=native` and continue to
  use the default C backend (`--backend=c`).
* `make`, POSIX `sh`, `tar` (GNU or compatible `--sort`/`--mtime`/`--transform`
  options for reproducible release tarballs), `gzip -n`, `sha256sum`, `find`,
  `sed`, `awk`, and `git` for release/pin verification.
* Python 3.11 or newer for `tools/spec-check/check_spec.py`, `lang` tool tests,
  benchmark harnesses, fuzz/property/mutation helpers, and release metadata.

Optional tools used by specific gates:

| Tool | Used for | Fallback when absent |
|---|---|---|
| `openssl` | Signing `SHA256SUMS` during release and verifying signatures | Release signing/verification fails closed unless `--allow-unsigned` is used for local artifacts. |
| `clang` | libFuzzer smoke/nightly targets (`make fuzz`) | Fuzz targets are skipped only on developer machines; CI installs clang. |
| `gdb` | Debug-info/gdb tests (`make debug-test`) | CI installs gdb; local absence fails only that target. |
| `rustc` | C/Rust benchmark baselines (`make bench`) | Bench checks report a missing baseline as a failure unless the harness is explicitly run with a subset. |
| `gcc`/`cc`, `ar` | Building the host compiler/runtime and default C-backend programs | Required for stage0/default C builds; `--backend=native` user builds and the stage0→stage1 lane work without a C compiler on x86-64 Linux. |
| `ld` + CRT/libc dev files | Linking direct `--backend=native` programs (x86-64 Linux) | Required for native-backend builds; missing toolchain reports an exit-1 diagnostic. |

## CI matrix definitions

* `.github/workflows/ci.yml`:
  * `build-test` and `spec-gates` run on `ubuntu-24.04` (Linux x86-64) for
    the debug/release/ASan build matrix, unit/conformance/security/tool gates,
    release dry-run, release artifact tests, and platform tests.
  * `linux-arm64` runs on `ubuntu-24.04-arm` and executes the release build,
    unit tests, full test gate, spec-check, bootstrap stage0→stage1→stage2→
    fixpoint lane, self-hosted parity tests, and release dry-run.
  * `tsan`, `bootstrap`, `fuzz`, and `bench` run on `ubuntu-24.04`.
* `.github/workflows/nightly.yml` runs extended fuzzing, ASan/UBSan security
  and full test gates, property tests, full conformance mutation harness
  (`make mutation-full`), release reproducibility checks, bootstrap
  reproducibility, and benchmark reports on `ubuntu-24.04`.
* `scripts/ci-local.sh` mirrors the Linux x86-64 CI sequence including
  `make platform-test` and `make release-test`.

## Local platform verification

```sh
make platform-test     # checks host OS/arch, toolchain, VM/native parity, CI/docs matrix
make release-test      # reproducible tarball, SBOM, provenance, signing, tamper checks
scripts/release.sh --dry-run
```

`tests/platform/run_platform_tests.sh` fails with a clear message on a host
outside the Tier 1 matrix instead of silently claiming support. The platform
matrix, CI workflow labels, and documented Tier 1 rows are checked by that
test so the documentation, CI configuration, and tested surface stay in
lockstep.
