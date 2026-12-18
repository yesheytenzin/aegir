#!/bin/sh
# Verify release artifacts: checksums, SBOM, provenance, optional signature,
# safe tarball contents, and optional extraction / offline bootstrap.
# Usage: scripts/verify-release.sh <dist-dir-or-tarball> [options]
# Options:
#   --pubkey <pem>     verify SHA256SUMS.sig with an OpenSSL public key
#   --allow-unsigned   accept a missing/unsigned checksum manifest
#   --extract <dir>    safely extract the tarball into <dir>
#   --bootstrap        with --extract, run `make bootstrap selfhost-test` in it
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)

PUBKEY=""
ALLOW_UNSIGNED=0
EXTRACT=""
BOOTSTRAP=0
TARGET=""
while [ $# -gt 0 ]; do
    case "$1" in
        --pubkey)
            if [ $# -lt 2 ]; then echo "verify-release.sh: --pubkey requires a path" >&2; exit 2; fi
            PUBKEY=$2; shift 2 ;;
        --allow-unsigned) ALLOW_UNSIGNED=1; shift ;;
        --extract)
            if [ $# -lt 2 ]; then echo "verify-release.sh: --extract requires a dir" >&2; exit 2; fi
            EXTRACT=$2; shift 2 ;;
        --bootstrap) BOOTSTRAP=1; shift ;;
        -h|--help)
            echo "usage: scripts/verify-release.sh <dist-dir-or-tarball> [--pubkey <pem>] [--allow-unsigned] [--extract <dir>] [--bootstrap]"
            exit 0 ;;
        -*) echo "verify-release.sh: unknown option '$1'" >&2; exit 2 ;;
        *)
            if [ -n "$TARGET" ]; then echo "verify-release.sh: unexpected argument '$1'" >&2; exit 2; fi
            TARGET=$1; shift ;;
    esac
done
[ -n "$TARGET" ] || { echo "verify-release.sh: missing <dist-dir-or-tarball>" >&2; exit 2; }
if [ "$BOOTSTRAP" -eq 1 ] && [ -z "$EXTRACT" ]; then
    echo "verify-release.sh: --bootstrap requires --extract <dir>" >&2
    exit 2
fi
if [ -d "$TARGET" ]; then
    DIST_DIR=$(CDPATH= cd -- "$TARGET" && pwd)
    TARBALL_GLOB=$(ls "$DIST_DIR"/aegir-*.tar.gz 2>/dev/null | LC_ALL=C sort | head -n1 || true)
    [ -n "$TARBALL_GLOB" ] || { echo "verify-release.sh: no aegir-*.tar.gz in $DIST_DIR" >&2; exit 1; }
    TARBALL=$TARBALL_GLOB
else
    [ -f "$TARGET" ] || { echo "verify-release.sh: no such file or directory: $TARGET" >&2; exit 1; }
    TARBALL=$(CDPATH= cd -- "$(dirname -- "$TARGET")" && pwd)/$(basename "$TARGET")
    DIST_DIR=$(dirname "$TARBALL")
fi
BASE=$(basename "$TARBALL")
case "$BASE" in
    aegir-*.tar.gz) ;;
    *) echo "verify-release.sh: tarball name must be aegir-<version>.tar.gz" >&2; exit 1 ;;
esac
VERSION=${BASE#aegir-}
VERSION=${VERSION%.tar.gz}
echo "verify-release.sh: version $VERSION dir=$DIST_DIR"

fail() { echo "verify-release.sh: FAIL: $*" >&2; exit 1; }

SBOM="$DIST_DIR/aegir-$VERSION.sbom.cdx.json"
PROV="$DIST_DIR/aegir-$VERSION.provenance.json"
SHA_FILE="$DIST_DIR/aegir-$VERSION.tar.gz.sha256"
SUMS="$DIST_DIR/SHA256SUMS"
SIG="$DIST_DIR/SHA256SUMS.sig"
for f in "$TARBALL" "$SHA_FILE" "$SUMS" "$SBOM" "$PROV"; do
    [ -f "$f" ] || fail "missing required artifact $f"
done

# 1. Checksums.
( cd "$DIST_DIR" && sha256sum -c "$(basename "$SHA_FILE")" >/dev/null ) || fail "tar.gz sha256 mismatch"
( cd "$DIST_DIR" && sha256sum -c "$(basename "$SUMS")" >/dev/null ) || fail "SHA256SUMS verification failed"

# 2. Signature policy and verification.
if [ -n "$PUBKEY" ]; then
    [ -r "$PUBKEY" ] || fail "public key '$PUBKEY' is not readable"
    [ -f "$SIG" ] || fail "missing signature $SIG"
    command -v openssl >/dev/null 2>&1 || fail "openssl is required to verify signatures"
    openssl dgst -sha256 -verify "$PUBKEY" -signature "$SIG" "$SUMS" >/dev/null \
        || fail "signature verification failed"
    echo "verify-release.sh: signature OK"
else
    if [ "$ALLOW_UNSIGNED" -eq 0 ]; then
        fail "signed verification requires --pubkey <pem> (or pass --allow-unsigned for local artifacts)"
    fi
    echo "verify-release.sh: WARNING: signature verification skipped (--allow-unsigned)"
fi

# 3. Validate SBOM, provenance, tarball member safety, and file hashes.
python3 - "$TARBALL" "$DIST_DIR" "$VERSION" "$SBOM" "$PROV" <<'PY'
import hashlib
import json
import pathlib
import sys
import tarfile

tarball, dist_dir, version, sbom_path, prov_path = sys.argv[1:6]
failures = []


def check(cond, msg):
    if not cond:
        failures.append(msg)


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


tar_sha = sha256_file(tarball)
sbom = json.loads(pathlib.Path(sbom_path).read_text())
prov = json.loads(pathlib.Path(prov_path).read_text())

check(sbom.get("bomFormat") == "CycloneDX", "SBOM bomFormat is not CycloneDX")
check(sbom.get("specVersion") == "1.5", "SBOM specVersion is not 1.5")
meta = sbom.get("metadata", {})
comp = meta.get("component", {})
check(comp.get("name") == "aegir", "SBOM component name is not aegir")
check(comp.get("version") == version, "SBOM component version mismatch")
hashes = comp.get("hashes", [])
check(any(h.get("alg") == "SHA-256" and h.get("content") == tar_sha for h in hashes),
      "SBOM tarball hash does not match")
props = {p.get("name"): p.get("value") for p in comp.get("properties", [])}
check(props.get("aegir:tarball") == f"aegir-{version}.tar.gz", "SBOM tarball property mismatch")

components = sbom.get("components", [])
check(isinstance(components, list) and len(components) > 0, "SBOM has no file components")
sbom_files = {}
tree = hashlib.sha256()
for c in sorted(components, key=lambda x: x.get("name", "")):
    name = c.get("name", "")
    fhs = [h for h in c.get("hashes", []) if h.get("alg") == "SHA-256"]
    if c.get("type") != "file" or not fhs or not name:
        failures.append("SBOM component malformed")
        continue
    digest = fhs[0].get("content", "")
    sbom_files[name] = digest
    tree.update(f"{digest}  {name}\n".encode("utf-8"))
check(props.get("aegir:source-tree-sha256") == tree.hexdigest(),
      "SBOM source tree hash mismatch")

check(prov.get("_type") == "https://in-toto.io/Statement/v1", "provenance _type invalid")
check(prov.get("predicateType") == "https://slsa.dev/provenance/v1", "provenance predicateType invalid")
subjects = prov.get("subject", [])
check(any(s.get("name") == f"aegir-{version}.tar.gz" and
          s.get("digest", {}).get("sha256") == tar_sha for s in subjects),
      "provenance subject/hash mismatch")
bdef = prov.get("predicate", {}).get("buildDefinition", {})
ext = bdef.get("externalParameters", {})
check(ext.get("version") == version, "provenance version mismatch")
check(bool(ext.get("sourceCommit")), "provenance missing sourceCommit")
check(ext.get("cleanTree") is True, "provenance reports a dirty tree")
internal = bdef.get("internalParameters", {})
check(internal.get("fileCount") == len(sbom_files), "provenance fileCount mismatch")
check(internal.get("sourceTreeSha256") == tree.hexdigest(),
      "provenance sourceTreeSha256 mismatch")

prefix = f"aegir-{version}/"
seen = {}
unsafe = []
with tarfile.open(tarball, "r:gz") as tf:
    for member in tf.getmembers():
        name = member.name
        check(not name.startswith("/"), f"absolute path in tarball: {name}")
        parts = pathlib.PurePosixPath(name).parts
        check(".." not in parts and "" not in parts, f"path escape in tarball: {name}")
        check(member.isfile() or member.isdir(), f"non-regular tar member rejected: {name}")
        if not name.startswith(prefix):
            unsafe.append(f"member outside aegir-{version}/ prefix: {name}")
            continue
        rel = name[len(prefix):]
        if member.isdir():
            continue
        if rel in seen:
            unsafe.append(f"duplicate tar member: {rel}")
        f = tf.extractfile(member)
        h = hashlib.sha256()
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
        seen[rel] = h.hexdigest()
for u in unsafe:
    failures.append(u)
if sbom_files != seen:
    only_sbom = sorted(set(sbom_files) - set(seen))[:5]
    only_tar = sorted(set(seen) - set(sbom_files))[:5]
    failures.append(f"tarball/SBOM file inventory mismatch: sbom-only={only_sbom} tar-only={only_tar}")
for rel, digest in sbom_files.items():
    if seen.get(rel) != digest:
        failures.append(f"tarball file hash mismatch: {rel}")

if failures:
    for msg in failures:
        print(f"verify-release.sh: FAIL: {msg}", file=sys.stderr)
    sys.exit(1)
print(f"verify-release.sh: SBOM/provenance/tarball OK ({len(seen)} files)")
PY

# 4. Optional extraction and offline bootstrap.
if [ -n "$EXTRACT" ]; then
    if [ -e "$EXTRACT" ] && [ -n "$(ls -A "$EXTRACT" 2>/dev/null || true)" ]; then
        echo "verify-release.sh: --extract directory must be empty: $EXTRACT" >&2
        exit 1
    fi
    mkdir -p "$EXTRACT"
    tar -xzf "$TARBALL" -C "$EXTRACT"
    SRC="$EXTRACT/aegir-$VERSION"
    [ -d "$SRC" ] || fail "extracted tree missing aegir-$VERSION"
    [ "$(tr -d '\r\n' < "$SRC/VERSION")" = "$VERSION" ] || fail "extracted VERSION mismatch"
    ( cd "$SRC" && scripts/stage0-hash.sh verify >/dev/null ) || fail "extracted stage0 pin mismatch"
    echo "verify-release.sh: extracted to $SRC (version and stage0 pin verified)"
    if [ "$BOOTSTRAP" -eq 1 ]; then
        echo "verify-release.sh: running offline bootstrap from extracted tarball"
        ( cd "$SRC" && make CONFIG=release bootstrap selfhost-test ) || fail "extracted bootstrap lane failed"
        echo "verify-release.sh: offline bootstrap OK"
    fi
fi

echo "verify-release.sh: OK"
