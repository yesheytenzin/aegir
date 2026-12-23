# Pinned stage0

`stage0` is the host C compiler built from [`src/`](../../src) by the system C
compiler. Its source tree is pinned by `SOURCES.sha256` (computed by
`scripts/stage0-hash.sh`): `make stage0` verifies the pin before building
`build/<config>/stage0/aegir`. Deliberate host-compiler changes update the pin
with `scripts/stage0-hash.sh update`; see
[`docs/internals/bootstrap.md`](../../docs/internals/bootstrap.md).

No network access is used and no prebuilt binary is fetched. The self-hosted
`bootstrap/` source is compiled by stage0 to produce stage1.
