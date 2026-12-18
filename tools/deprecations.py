#!/usr/bin/env python3
"""List documented deprecations from stdlib @deprecated doc markers (deterministic)."""
from __future__ import annotations
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]


def scan():
    items = []
    for p in sorted((ROOT / "stdlib").rglob("*.agr")):
        lines = p.read_text().splitlines()
        pending = None
        for line in lines:
            m = re.search(r"@deprecated\s+(\S+)\s+(\S+)(.*)", line)
            if m and line.lstrip().startswith("///"):
                pending = (m.group(1), m.group(2), m.group(3).strip())
                continue
            if pending is not None:
                dm = re.match(r"^(?:struct|enum)?\s*[A-Za-z_][\w\[\], ]*\s+([a-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\])?\s*[\(\{]", line)
                if dm:
                    items.append({
                        "module": str(p.relative_to(ROOT / "stdlib")),
                        "name": dm.group(1),
                        "since": pending[0],
                        "replacement": pending[1],
                        "reason": pending[2],
                    })
                    pending = None
                elif line.strip() and not line.lstrip().startswith("///"):
                    pending = None
    return items


def main():
    items = scan()
    if "--json" in sys.argv:
        print(json.dumps({"schema_version": 1, "deprecations": items},
                         sort_keys=True, separators=(",", ":")))
    else:
        if not items:
            print("deprecations: none")
        for it in items:
            print(f"{it['module']}: {it['name']} deprecated since {it['since']} -> {it['replacement']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
