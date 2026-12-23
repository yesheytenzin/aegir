#!/bin/sh
# Release engineering tests: reproducible tarball/SBOM/provenance, checksums,
# signature policy and verification, tamper detection, extraction, and
# extraction-time stage0 pin validation.
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/aegir-release-tests.XXXXXX")
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
PASS=0
FAIL=0
pass() { PASS=$((PASS + 1)); echo "PASS release/$1"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL release/$1${2:+: $2}"; }

if ! command -v openssl >/dev/null 2>&1; then
    echo "release-test: openssl is required" >&2
    exit 2
fi
if [ ! -x "$ROOT/build/release/aegir" ]; then
    echo "release-test: missing build/release/aegir (run make CONFIG=release)" >&2
    exit 2
fi

# Create an isolated clean git checkout of the current sources so release.sh
# can enforce its clean-tree/tag policy without touching the caller's tree.
REPO="$TMP/repo"
mkdir -p "$REPO"
(
    cd "$ROOT"
    find . \
        \( -path './.git' -o -path './build' -o -path './dist' -o -path './.pi' \) -prune -o \
        -type f -print
) | sed 's|^\./||' | LC_ALL=C sort > "$TMP/files.txt"
tar -C "$ROOT" --format=gnu -cf - -T "$TMP/files.txt" | tar -C "$REPO" -xf -
mkdir -p "$REPO/build/release"
cp "$ROOT/build/release/aegir" "$REPO/build/release/aegir"
(
    cd "$REPO"
    git init -q
    git add -A
    git -c user.email=release-test@example.invalid -c user.name=release-test \
        commit -q -m "release test snapshot"
)

# 1. Dry-run reproducibility of tarball, SBOM, and provenance.
if ( cd "$REPO" && scripts/release.sh --dry-run > "$TMP/dry1.txt" && \
     scripts/release.sh --dry-run > "$TMP/dry2.txt" ) && cmp -s "$TMP/dry1.txt" "$TMP/dry2.txt" && \
   grep -q "sha256=" "$TMP/dry1.txt"; then
    pass dry-run-reproducible
else
    fail dry-run-reproducible
fi

# 2. Unsigned non-dry-run is refused by default.
set +e
( cd "$REPO" && scripts/release.sh --out-dir "$TMP/dist_unsigned_refused" ) \
    > "$TMP/nosign.out" 2> "$TMP/nosign.err"
rc=$?
set -e
if [ "$rc" -ne 0 ] && grep -q "signed release required" "$TMP/nosign.err" && \
   [ ! -e "$TMP/dist_unsigned_refused" ]; then
    pass unsigned-refused
else
    fail unsigned-refused "rc=$rc"
fi

# 3. Generate a signing key and a full signed release.
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$TMP/key.pem" >/dev/null 2>&1
openssl pkey -in "$TMP/key.pem" -pubout -out "$TMP/pub.pem" >/dev/null 2>&1
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$TMP/wrong.pem" >/dev/null 2>&1
openssl pkey -in "$TMP/wrong.pem" -pubout -out "$TMP/wrong.pub.pem" >/dev/null 2>&1
if ( cd "$REPO" && scripts/release.sh --sign-key "$TMP/key.pem" --out-dir "$TMP/dist" ) > "$TMP/sign.out" 2> "$TMP/sign.err"; then
    pass signed-release
else
    fail signed-release "$(head -3 "$TMP/sign.err" | tr '\n' ' ')"
fi
VERSION=$(tr -d '\r\n' < "$REPO/VERSION")
for f in "aegir-$VERSION.tar.gz" "aegir-$VERSION.tar.gz.sha256" \
         "aegir-$VERSION.sbom.cdx.json" "aegir-$VERSION.provenance.json" \
         "SHA256SUMS" "SHA256SUMS.sig"; do
    if [ -s "$TMP/dist/$f" ]; then
        pass "artifact-$f"
    else
        fail "artifact-$f" "missing or empty"
    fi
done

# 4. Verification with the matching key and extraction.
if "$ROOT/scripts/verify-release.sh" "$TMP/dist" --pubkey "$TMP/pub.pem" \
     --extract "$TMP/extract" > "$TMP/verify.out" 2> "$TMP/verify.err" && \
   grep -q "verify-release.sh: OK" "$TMP/verify.out" && \
   [ -f "$TMP/extract/aegir-$VERSION/Makefile" ]; then
    pass verify-signed-extract
else
    fail verify-signed-extract "$(head -3 "$TMP/verify.err" | tr '\n' ' ')"
fi

# 5. Signature policy errors.
set +e
"$ROOT/scripts/verify-release.sh" "$TMP/dist" > /dev/null 2> "$TMP/v_nokey.err"
rc_nokey=$?
"$ROOT/scripts/verify-release.sh" "$TMP/dist" --pubkey "$TMP/wrong.pub.pem" > /dev/null 2> "$TMP/v_wrong.err"
rc_wrong=$?
set -e
if [ "$rc_nokey" -ne 0 ] && grep -q "requires --pubkey" "$TMP/v_nokey.err"; then
    pass verify-requires-pubkey
else
    fail verify-requires-pubkey "rc=$rc_nokey"
fi
if [ "$rc_wrong" -ne 0 ] && grep -q "signature verification failed" "$TMP/v_wrong.err"; then
    pass verify-wrong-key-rejected
else
    fail verify-wrong-key-rejected "rc=$rc_wrong"
fi

# 6. Unsigned artifacts are only accepted with --allow-unsigned.
if ( cd "$REPO" && scripts/release.sh --allow-unsigned --out-dir "$TMP/dist_unsigned" ) >/dev/null 2>&1 && \
   "$ROOT/scripts/verify-release.sh" "$TMP/dist_unsigned" --allow-unsigned >/dev/null 2>&1; then
    pass unsigned-allow-flag
else
    fail unsigned-allow-flag
fi
set +e
"$ROOT/scripts/verify-release.sh" "$TMP/dist_unsigned" >/dev/null 2>&1
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    pass unsigned-default-rejected
else
    fail unsigned-default-rejected
fi

# 7. Tamper detection: checksum, SBOM, and provenance.
cp -r "$TMP/dist" "$TMP/dist_tamper_tar"
printf '\0' >> "$TMP/dist_tamper_tar/aegir-$VERSION.tar.gz"
set +e
"$ROOT/scripts/verify-release.sh" "$TMP/dist_tamper_tar" --pubkey "$TMP/pub.pem" >/dev/null 2>&1
rc=$?
set -e
if [ "$rc" -ne 0 ]; then
    pass tamper-tarball-rejected
else
    fail tamper-tarball-rejected
fi

cp -r "$TMP/dist" "$TMP/dist_tamper_sbom"
python3 - "$TMP/dist_tamper_sbom/aegir-$VERSION.sbom.cdx.json" <<'PY'
import json, pathlib, sys
p = pathlib.Path(sys.argv[1])
obj = json.loads(p.read_text())
obj["metadata"]["component"]["version"] = "0.0.0-tampered"
p.write_text(json.dumps(obj, indent=2, sort_keys=True) + "\n")
PY
( cd "$TMP/dist_tamper_sbom" && sha256sum "aegir-$VERSION.tar.gz" "aegir-$VERSION.sbom.cdx.json" \
      "aegir-$VERSION.provenance.json" > SHA256SUMS )
set +e
"$ROOT/scripts/verify-release.sh" "$TMP/dist_tamper_sbom" --allow-unsigned >/dev/null 2> "$TMP/tamper_sbom.err"
rc=$?
set -e
if [ "$rc" -ne 0 ] && grep -q "SBOM" "$TMP/tamper_sbom.err"; then
    pass tamper-sbom-rejected
else
    fail tamper-sbom-rejected "rc=$rc"
fi

cp -r "$TMP/dist" "$TMP/dist_tamper_path"
python3 - "$TMP/dist/aegir-$VERSION.tar.gz" "$TMP/dist_tamper_path/aegir-$VERSION.tar.gz" <<'PY'
import io, tarfile, sys
src_path, dst_path = sys.argv[1], sys.argv[2]
with tarfile.open(src_path, "r:gz") as src, tarfile.open(dst_path, "w:gz") as dst:
    for member in src.getmembers():
        data = src.extractfile(member).read() if member.isfile() else None
        dst.addfile(member, io.BytesIO(data) if data is not None else None)
    payload = b"escape\n"
    info = tarfile.TarInfo("../escape.txt")
    info.size = len(payload)
    dst.addfile(info, io.BytesIO(payload))
PY
( cd "$TMP/dist_tamper_path" && sha256sum "aegir-$VERSION.tar.gz" > "aegir-$VERSION.tar.gz.sha256" && \
      sha256sum "aegir-$VERSION.tar.gz" "aegir-$VERSION.sbom.cdx.json" \
      "aegir-$VERSION.provenance.json" > SHA256SUMS )
set +e
"$ROOT/scripts/verify-release.sh" "$TMP/dist_tamper_path" --allow-unsigned >/dev/null 2> "$TMP/tamper_path.err"
rc=$?
set -e
if [ "$rc" -ne 0 ] && grep -q "path escape" "$TMP/tamper_path.err"; then
    pass tamper-path-escape-rejected
else
    fail tamper-path-escape-rejected "rc=$rc"
fi

cp -r "$TMP/dist" "$TMP/dist_tamper_prov"
python3 - "$TMP/dist_tamper_prov/aegir-$VERSION.provenance.json" <<'PY'
import json, pathlib, sys
p = pathlib.Path(sys.argv[1])
obj = json.loads(p.read_text())
obj["predicate"]["buildDefinition"]["externalParameters"]["cleanTree"] = False
p.write_text(json.dumps(obj, indent=2, sort_keys=True) + "\n")
PY
( cd "$TMP/dist_tamper_prov" && sha256sum "aegir-$VERSION.tar.gz" "aegir-$VERSION.sbom.cdx.json" \
      "aegir-$VERSION.provenance.json" > SHA256SUMS )
set +e
"$ROOT/scripts/verify-release.sh" "$TMP/dist_tamper_prov" --allow-unsigned >/dev/null 2> "$TMP/tamper_prov.err"
rc=$?
set -e
if [ "$rc" -ne 0 ] && grep -q "provenance" "$TMP/tamper_prov.err"; then
    pass tamper-provenance-rejected
else
    fail tamper-provenance-rejected "rc=$rc"
fi

echo "release-test: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
