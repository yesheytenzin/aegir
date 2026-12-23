#!/bin/sh
# Release checklist and reproducible source artifact builder.
# Usage: scripts/release.sh [--dry-run] [--check-tag] [--out-dir <dir>]
#                           [--sign-key <pem>] [--allow-unsigned]
#
# Non-dry-run artifacts are signed with OpenSSL (SHA-256 signature over
# SHA256SUMS) unless --allow-unsigned is passed for local verification.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$ROOT"

DRY_RUN=0
CHECK_TAG=0
OUT_DIR="$ROOT/dist"
SIGN_KEY=${AEGIR_SIGNING_KEY:-}
ALLOW_UNSIGNED=0
while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1; shift ;;
        --check-tag) CHECK_TAG=1; shift ;;
        --sign-key)
            if [ $# -lt 2 ]; then echo "release.sh: --sign-key requires a path" >&2; exit 2; fi
            SIGN_KEY=$2; shift 2 ;;
        --allow-unsigned) ALLOW_UNSIGNED=1; shift ;;
        --out-dir)
            if [ $# -lt 2 ]; then echo "release.sh: --out-dir requires a path" >&2; exit 2; fi
            OUT_DIR=$2; shift 2 ;;
        -h|--help)
            echo "usage: scripts/release.sh [--dry-run] [--check-tag] [--out-dir <dir>] [--sign-key <pem>] [--allow-unsigned]"
            exit 0 ;;
        *) echo "release.sh: unknown option '$1'" >&2; exit 2 ;;
    esac
done

VERSION=$(tr -d '\r\n' < VERSION)
if [ -z "$VERSION" ]; then
    echo "release.sh: empty VERSION" >&2
    exit 1
fi
echo "release.sh: version $VERSION (dry-run=$DRY_RUN)"

fail() { echo "release.sh: FAIL: $*" >&2; exit 1; }

if [ "$DRY_RUN" -eq 0 ]; then
    if [ -z "$SIGN_KEY" ] && [ "$ALLOW_UNSIGNED" -eq 0 ]; then
        fail "signed release required: pass --sign-key <pem> or set AEGIR_SIGNING_KEY (or --allow-unsigned for local artifacts)"
    fi
    if [ -n "$SIGN_KEY" ]; then
        [ -r "$SIGN_KEY" ] || fail "signing key '$SIGN_KEY' is not readable"
        command -v openssl >/dev/null 2>&1 || fail "openssl is required for signing"
    fi
fi

# 1. Version consistency across single-source and docs/spec/grammar/features.
[ -f CHANGELOG.md ] || fail "missing CHANGELOG.md"
if ! grep -Eq "^## \[?${VERSION}\]?([[:space:]]|-|$)" CHANGELOG.md; then
    fail "CHANGELOG.md has no '## $VERSION' section"
fi
grep -q "$VERSION" spec/version.md || fail "spec/version.md does not mention $VERSION"
grep -q "version = \"$VERSION\"" spec/features.toml || fail "spec/features.toml version mismatch"
grep -q "Version: $VERSION" grammar/grammar.ebnf || fail "grammar header version mismatch"
grep -q "$VERSION" README.md || fail "README.md does not mention $VERSION"
if [ -f "$ROOT/scripts/stage0-hash.sh" ]; then
    "$ROOT/scripts/stage0-hash.sh" verify >/dev/null || fail "stage0 source pin mismatch (run scripts/stage0-hash.sh update deliberately)"
fi
[ -f "$ROOT/bootstrap/stage0/SOURCES.sha256" ] || fail "missing bootstrap/stage0/SOURCES.sha256"
[ -f "$ROOT/bootstrap/stage0/VERSION" ] || fail "missing bootstrap/stage0/VERSION"
if [ ! -x "$ROOT/build/release/aegir" ]; then
    echo "release.sh: building release compiler for version check"
    make CONFIG=release -j"${JOBS:-2}" >/dev/null
fi
VER_OUT=$("$ROOT/build/release/aegir" version)
[ "$VER_OUT" = "aegir $VERSION" ] || fail "aegir version '$VER_OUT' != 'aegir $VERSION'"

# 2. Tag/clean-tree checks (tag optional; dry-run skips clean-tree).
if [ "$CHECK_TAG" -eq 1 ]; then
    TAG=$(git -C "$ROOT" describe --tags --exact-match 2>/dev/null || true)
    [ "$TAG" = "v$VERSION" ] || fail "tag '$TAG' is not v$VERSION"
fi
if [ "$DRY_RUN" -eq 0 ]; then
    if [ -n "$(git -C "$ROOT" status --porcelain 2>/dev/null || true)" ]; then
        fail "working tree is not clean"
    fi
fi

# 3. Reproducible source tarball + SHA-256 checksums.
TMP_A=$(mktemp -d "${TMPDIR:-/tmp}/aegir-release-a.XXXXXX")
TMP_B=$(mktemp -d "${TMPDIR:-/tmp}/aegir-release-b.XXXXXX")
cleanup() { rm -rf "$TMP_A" "$TMP_B"; }
trap cleanup EXIT HUP INT TERM

LIST="$TMP_A/files.txt"
(
    cd "$ROOT"
    find . \
        \( -path './.git' -o -path './build' -o -path './dist' -o -path './.pi' \) -prune -o \
        -type f -print
) | sed 's|^\./||' | LC_ALL=C sort > "$LIST"
[ -s "$LIST" ] || fail "empty source file list"
# Ensure the single-source artifact list is self-contained.
for req in VERSION LICENSE README.md CHANGELOG.md Makefile spec/00-overview.md grammar/grammar.ebnf \
           bootstrap/stage0/SOURCES.sha256 scripts/release-metadata.py scripts/verify-release.sh; do
    grep -qx "$req" "$LIST" || fail "source list missing $req"
done

make_tarball() {
    out=$1
    raw="${out}.tar"
    TARFLAGS="--sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner"
    TARFLAGS="$TARFLAGS --transform=s,^,aegir-${VERSION}/,"
    # shellcheck disable=SC2086
    tar -C "$ROOT" $TARFLAGS --format=gnu -cf "$raw" -T "$LIST"
    gzip -n -9 < "$raw" > "$out"
    rm -f "$raw"
}

make_tarball "$TMP_A/aegir-$VERSION.tar.gz"
make_tarball "$TMP_B/aegir-$VERSION.tar.gz"
SHA_A=$(sha256sum "$TMP_A/aegir-$VERSION.tar.gz" | awk '{print $1}')
SHA_B=$(sha256sum "$TMP_B/aegir-$VERSION.tar.gz" | awk '{print $1}')
[ "$SHA_A" = "$SHA_B" ] || fail "reproducibility check failed: $SHA_A != $SHA_B"

# 4. Deterministic SBOM (CycloneDX 1.5) and SLSA-style provenance.
SOURCE_COMMIT=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)
SOURCE_DATE_EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
DIRTY="false"
if [ -n "$(git -C "$ROOT" status --porcelain 2>/dev/null || true)" ]; then
    DIRTY="true"
fi
CC_VERSION=$( { "${CC:-cc}" --version 2>/dev/null || echo "cc"; } | head -n1 )
STAGE0_PIN=$(awk '{print $1}' "$ROOT/bootstrap/stage0/SOURCES.sha256" 2>/dev/null || echo unknown)

gen_meta() {
    outdir=$1
    python3 "$ROOT/scripts/release-metadata.py" \
        --root "$ROOT" --list "$LIST" --version "$VERSION" \
        --tarball "aegir-$VERSION.tar.gz" --tarball-sha256 "$SHA_A" \
        --source-commit "$SOURCE_COMMIT" --source-date-epoch "$SOURCE_DATE_EPOCH" \
        --dirty "$DIRTY" --cc-version "$CC_VERSION" --stage0-pin "$STAGE0_PIN" \
        --out-sbom "$outdir/aegir-$VERSION.sbom.cdx.json" \
        --out-provenance "$outdir/aegir-$VERSION.provenance.json"
}

gen_meta "$TMP_A"
gen_meta "$TMP_B"
SBOM_A="$TMP_A/aegir-$VERSION.sbom.cdx.json"
PROV_A="$TMP_A/aegir-$VERSION.provenance.json"
SBOM_B="$TMP_B/aegir-$VERSION.sbom.cdx.json"
PROV_B="$TMP_B/aegir-$VERSION.provenance.json"
cmp -s "$SBOM_A" "$SBOM_B" || fail "SBOM reproducibility check failed"
cmp -s "$PROV_A" "$PROV_B" || fail "provenance reproducibility check failed"
SBOM_SHA=$(sha256sum "$SBOM_A" | awk '{print $1}')
PROV_SHA=$(sha256sum "$PROV_A" | awk '{print $1}')

if [ "$DRY_RUN" -eq 1 ]; then
    echo "release.sh: dry-run OK"
    echo "release.sh: tarball aegir-$VERSION.tar.gz sha256=$SHA_A"
    echo "release.sh: sbom aegir-$VERSION.sbom.cdx.json sha256=$SBOM_SHA"
    echo "release.sh: provenance aegir-$VERSION.provenance.json sha256=$PROV_SHA"
    echo "release.sh: files=$(wc -l < "$LIST" | tr -d ' ')"
    exit 0
fi

# 5. Write artifacts, checksum manifest, and optional signature.
mkdir -p "$OUT_DIR"
cp "$TMP_A/aegir-$VERSION.tar.gz" "$OUT_DIR/aegir-$VERSION.tar.gz"
cp "$SBOM_A" "$OUT_DIR/aegir-$VERSION.sbom.cdx.json"
cp "$PROV_A" "$OUT_DIR/aegir-$VERSION.provenance.json"
( cd "$OUT_DIR" && sha256sum "aegir-$VERSION.tar.gz" > "aegir-$VERSION.tar.gz.sha256" )
( cd "$OUT_DIR" && sha256sum "aegir-$VERSION.tar.gz" "aegir-$VERSION.sbom.cdx.json" \
      "aegir-$VERSION.provenance.json" > SHA256SUMS )
if [ -n "$SIGN_KEY" ]; then
    openssl dgst -sha256 -sign "$SIGN_KEY" -out "$OUT_DIR/SHA256SUMS.sig" "$OUT_DIR/SHA256SUMS" \
        || fail "openssl signing failed"
    echo "release.sh: signature $OUT_DIR/SHA256SUMS.sig"
else
    rm -f "$OUT_DIR/SHA256SUMS.sig"
    echo "release.sh: WARNING: artifacts are unsigned (--allow-unsigned)"
fi
echo "release.sh: wrote $OUT_DIR/aegir-$VERSION.tar.gz"
echo "release.sh: sha256=$SHA_A"
echo "release.sh: sbom sha256=$SBOM_SHA"
echo "release.sh: provenance sha256=$PROV_SHA"
