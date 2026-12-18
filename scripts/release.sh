#!/bin/sh
# Release checklist and reproducible source artifact builder.
# Usage: scripts/release.sh [--dry-run] [--check-tag] [--out-dir <dir>]
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$ROOT"

DRY_RUN=0
CHECK_TAG=0
OUT_DIR="$ROOT/dist"
while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1; shift ;;
        --check-tag) CHECK_TAG=1; shift ;;
        --out-dir)
            if [ $# -lt 2 ]; then echo "release.sh: --out-dir requires a path" >&2; exit 2; fi
            OUT_DIR=$2; shift 2 ;;
        -h|--help)
            echo "usage: scripts/release.sh [--dry-run] [--check-tag] [--out-dir <dir>]"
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
if [ ! -x "$ROOT/build/release/lang" ]; then
    echo "release.sh: building release compiler for version check"
    make CONFIG=release -j"${JOBS:-2}" >/dev/null
fi
VER_OUT=$("$ROOT/build/release/lang" version)
[ "$VER_OUT" = "aegir $VERSION" ] || fail "lang version '$VER_OUT' != 'aegir $VERSION'"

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
for req in VERSION LICENSE README.md CHANGELOG.md Makefile spec/00-overview.md grammar/grammar.ebnf; do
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

if [ "$DRY_RUN" -eq 1 ]; then
    echo "release.sh: dry-run OK"
    echo "release.sh: tarball aegir-$VERSION.tar.gz sha256=$SHA_A"
    echo "release.sh: files=$(wc -l < "$LIST" | tr -d ' ')"
    exit 0
fi

mkdir -p "$OUT_DIR"
cp "$TMP_A/aegir-$VERSION.tar.gz" "$OUT_DIR/aegir-$VERSION.tar.gz"
( cd "$OUT_DIR" && sha256sum "aegir-$VERSION.tar.gz" > "aegir-$VERSION.tar.gz.sha256" )
echo "release.sh: wrote $OUT_DIR/aegir-$VERSION.tar.gz"
echo "release.sh: sha256=$SHA_A"
