#!/usr/bin/env python3
"""Generate deterministic release SBOM (CycloneDX 1.5) and provenance JSON.

Inputs are the release file list, version, tarball SHA-256, and source metadata.
Outputs contain no wall-clock timestamps: times are derived from the source
commit time (SOURCE_DATE_EPOCH) so repeated runs are byte-identical for a clean
checkout at the same commit.
"""

import argparse
import datetime
import hashlib
import json
import pathlib
import sys


def file_sha256(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True)
    ap.add_argument("--list", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--tarball", required=True)
    ap.add_argument("--tarball-sha256", required=True)
    ap.add_argument("--source-commit", default="unknown")
    ap.add_argument("--source-date-epoch", type=int, default=0)
    ap.add_argument("--dirty", choices=("true", "false"), default="false")
    ap.add_argument("--cc-version", default="unknown")
    ap.add_argument("--stage0-pin", default="unknown")
    ap.add_argument("--out-sbom", required=True)
    ap.add_argument("--out-provenance", required=True)
    args = ap.parse_args()

    root = pathlib.Path(args.root).resolve()
    names = [line.strip() for line in pathlib.Path(args.list).read_text().splitlines() if line.strip()]
    names = sorted(set(names))
    if not names:
        print("release-metadata: empty file list", file=sys.stderr)
        return 1

    file_entries = []
    tree_hash = hashlib.sha256()
    for rel in names:
        p = root / rel
        if not p.is_file():
            print(f"release-metadata: missing file {rel}", file=sys.stderr)
            return 1
        digest = file_sha256(p)
        size = p.stat().st_size
        file_entries.append({
            "path": rel,
            "sha256": digest,
            "size": size,
        })
        tree_hash.update(f"{digest}  {rel}\n".encode("utf-8"))
    source_tree_sha = tree_hash.hexdigest()

    epoch = args.source_date_epoch
    if epoch < 0:
        epoch = 0
    timestamp = datetime.datetime.fromtimestamp(epoch, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    components = []
    for ent in file_entries:
        components.append({
            "type": "file",
            "bom-ref": f"file:{ent['path']}",
            "name": ent["path"],
            "hashes": [{"alg": "SHA-256", "content": ent["sha256"]}],
            "properties": [
                {"name": "aegir:file-size", "value": str(ent["size"])},
            ],
        })

    sbom = {
        "bomFormat": "CycloneDX",
        "specVersion": "1.5",
        "version": 1,
        "metadata": {
            "timestamp": timestamp,
            "tools": {
                "components": [
                    {"type": "application", "name": "aegir-release-metadata", "version": args.version},
                ]
            },
            "component": {
                "type": "application",
                "bom-ref": f"aegir-{args.version}",
                "name": "aegir",
                "version": args.version,
                "licenses": [{"license": {"id": "MIT"}}],
                "hashes": [{"alg": "SHA-256", "content": args.tarball_sha256}],
                "properties": [
                    {"name": "aegir:tarball", "value": args.tarball},
                    {"name": "aegir:source-commit", "value": args.source_commit},
                    {"name": "aegir:source-tree-sha256", "value": source_tree_sha},
                    {"name": "aegir:bootstrap-stage0-pin", "value": args.stage0_pin},
                ],
            },
        },
        "components": components,
    }

    provenance = {
        "_type": "https://in-toto.io/Statement/v1",
        "subject": [
            {
                "name": args.tarball,
                "digest": {"sha256": args.tarball_sha256},
            }
        ],
        "predicateType": "https://slsa.dev/provenance/v1",
        "predicate": {
            "buildDefinition": {
                "buildType": "https://aegir-lang.dev/buildTypes/source-release/v1",
                "externalParameters": {
                    "version": args.version,
                    "sourceCommit": args.source_commit,
                    "sourceDateEpoch": epoch,
                    "cleanTree": args.dirty == "false",
                    "bootstrapStage0Pin": args.stage0_pin,
                    "ccVersion": args.cc_version,
                },
                "internalParameters": {
                    "sourceTreeSha256": source_tree_sha,
                    "fileCount": len(file_entries),
                    "tarFlags": "--sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --format=gnu",
                    "gzip": "-n -9",
                    "releaseScript": "scripts/release.sh",
                },
                "resolvedDependencies": [
                    {
                        "uri": f"git+https://github.com/aegir-lang/aegir@{args.source_commit}",
                        "digest": {"sha256": source_tree_sha},
                    }
                ],
            },
            "runDetails": {
                "builder": {
                    "id": "https://aegir-lang.dev/builders/local-release-sh/v1",
                    "version": {"aegir-release-script": "1"},
                },
                "metadata": {
                    "invocationId": hashlib.sha256(
                        f"{args.version}:{args.source_commit}:{args.tarball_sha256}".encode("utf-8")
                    ).hexdigest(),
                    "startedOn": timestamp,
                    "finishedOn": timestamp,
                },
            },
        },
    }

    for out, obj in ((args.out_sbom, sbom), (args.out_provenance, provenance)):
        pathlib.Path(out).write_text(
            json.dumps(obj, indent=2, sort_keys=True, ensure_ascii=True) + "\n",
            encoding="utf-8",
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
