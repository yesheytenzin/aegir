# Compatibility corpus

This directory pins representative programs from every released milestone
(`0.1.0-m0` through `0.5.0-m4`). The gate (`tests/compat/run_compat_tests.sh`,
run by `make compat-test` and `make gate`) verifies that each program either:

* still compiles and runs with the exact expected stdout, or
* fails with the documented migration diagnostic (for example `E0347` for the
  M3 identifiers `for`/`import` reserved by `0.5.0-m4`) and a migration hint, or
* compiles with a deprecation warning (`W0200`) whose structured fix is
  applied by `aegir fix`, after which it runs with the same expected output.

The script also checks the manifest `compiler` constraint against the current
version, and runs every `aegir fix` migration against a temporary copy. See
[`docs/guide/migration/README.md`](../../docs/guide/migration/README.md) and
[`docs/reference/stability.md`](../../docs/reference/stability.md).
