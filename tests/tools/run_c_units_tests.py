#!/usr/bin/env python3
"""Tests for programs compiled as several C units: same behaviour as one unit,
identical binaries for every -j, and recompilation of changed units only.

AEGIR_C_UNIT_CODE lowers the size at which programs are divided, so ordinary
test programs can be used."""

from __future__ import annotations

import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
LANG = str(pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "build/release/aegir").resolve())
PASS = 0
FAIL = 0

# Programs that together use everything a unit can share with another one:
# globals, thread-local state, closures, callbacks, spawn, async, drop glue,
# exports, strings, recursive and generic types.
PROGRAMS = [
    "tests/conformance/concurrency/*.agr",
    "tests/conformance/ffi/*.agr",
    "tests/conformance/m5/*.agr",
    "examples/apps/*.agr",
    "examples/tour/*.agr",
]


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"PASS cunits/{name}")
    else:
        FAIL += 1
        print(f"FAIL cunits/{name}{': ' + detail if detail else ''}")


def run(args, cwd=None, env=None, timeout=120):
    e = os.environ.copy()
    e.pop("AEGIR_C_UNIT_CODE", None)
    e.update(env or {})
    return subprocess.run([str(a) for a in args], cwd=cwd, env=e, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          stdin=subprocess.DEVNULL, timeout=timeout)


def behaviour(src: pathlib.Path, out: pathlib.Path, opt: str, env: dict):
    r = run([LANG, "build", "--no-cache", opt, "-j", "2", src, "-o", out],
            cwd=ROOT, env=env)
    if r.returncode != 0:
        return ("build", r.returncode, r.stderr)
    r = run([out], cwd=ROOT)
    return ("run", r.returncode, r.stdout, r.stderr)


def same_behaviour(tmp: pathlib.Path) -> None:
    for pattern in PROGRAMS:
        files = sorted(ROOT.glob(pattern))
        bad = []
        for i, src in enumerate(files):
            opt = "-O0" if i % 2 else "-O2"
            rel = src.relative_to(ROOT)
            one = behaviour(rel, tmp / "one", opt, {})
            many = behaviour(rel, tmp / "many", opt, {"AEGIR_C_UNIT_CODE": "1"})
            if one != many:
                bad.append(f"{rel} {opt}: {one} != {many}")
        check(f"behaviour/{pattern}", len(files) > 0 and not bad,
              "; ".join(bad)[:2000])


def make_package(root: pathlib.Path) -> pathlib.Path:
    app = root / "app"
    app.mkdir()
    (app / "lang.toml").write_text(
        'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n')
    calls = []
    for m in range(6):
        body = [f"global hits{m}: i32 = 0;\n"]
        for f in range(12):
            body.append(
                f"pub i32 m{m}_f{f}(i32 x) {{\n"
                f"    hits{m} = hits{m} + 1;\n"
                f"    i32 i = 0;\n    i32 acc = x;\n"
                f"    while (i < 5) {{\n"
                f"        if (acc % 3 == 0) {{ acc = acc / 3 + {f}; }}"
                f" else {{ acc = acc + i * {m + 1}; }}\n"
                f"        i = i + 1;\n    }}\n" +
                "".join(f"    if (acc > {900 + k}) {{ acc = acc - "
                        f"{k + 1}; }} else {{ acc = acc + {k}; }}\n"
                        for k in range(12)) +
                f"    return acc + hits{m};\n}}\n")
            calls.append(f"    sum = (sum + m{m}_f{f}(sum)) % 10007;\n")
        (app / f"mod{m}.agr").write_text("".join(body))
    (app / "main.agr").write_text(
        "".join(f"import mod{m};\n" for m in range(6)) +
        "i32 main() {\n    i32 sum = 1;\n" + "".join(calls) +
        "    print_i32(sum);\n    print_nl();\n    return 0;\n}\n")
    return app


def package_builds(tmp: pathlib.Path) -> None:
    app = make_package(tmp)
    log = tmp / "cc.log"
    cc = tmp / "cc"
    cc.write_text("#!/bin/sh\n"
                  'for a in "$@"; do case $a in unit_*.c) echo "$a" >> '
                  f'"{log}";; esac; done\n'
                  f'exec {os.environ.get("CC", "cc")} "$@"\n')
    cc.chmod(0o755)
    env = {"AEGIR_C_UNIT_CODE": "100", "CC": str(cc),
           "LANG_CACHE": str(tmp / "cache")}

    def units() -> int:
        n = len(log.read_text().splitlines()) if log.exists() else 0
        log.unlink(missing_ok=True)
        return n

    def build(out: str, *flags: str):
        r = run([LANG, "build", *flags, "-o", tmp / out], cwd=app, env=env)
        check(f"package/{out}-builds", r.returncode == 0, r.stderr)
        return (tmp / out).read_bytes()

    one = run([LANG, "build", "--no-cache", "-o", tmp / "one"], cwd=app,
              env={"LANG_CACHE": str(tmp / "cache1")})
    check("package/one-unit", one.returncode == 0, one.stderr)
    expected = run([tmp / "one"]).stdout

    j1 = build("j1", "--no-cache", "-j", "1")
    total = units()
    check("package/divided", total >= 6, f"{total} units")
    j3 = build("j3", "--no-cache", "-j", "3")
    default = build("default", "--no-cache")
    units()
    check("package/same-for-every-j", j1 == j3 == default)
    check("package/output", run([tmp / "j1"]).stdout == expected)

    cold = build("cold", "-j", "2")
    check("package/cold-compiles-all", units() == total)
    check("package/cached-same", cold == j1)

    # A changed function body recompiles the unit that holds it.
    mod = app / "mod3.agr"
    text = mod.read_text()
    mod.write_text(text.replace("acc / 3 + 7", "acc / 3 + 8", 1))
    edited = build("edited", "-j", "2")
    n = units()
    check("package/edit-recompiles-few", 1 <= n <= 2, f"{n} of {total} units")
    fresh = build("fresh", "--no-cache", "-j", "2")
    check("package/edit-same-as-fresh", edited == fresh)
    units()
    mod.write_text(text)
    back = build("back", "-j", "2")
    check("package/undo-reuses-all", units() == 0 and back == j1)

    # A damaged cache entry is compiled again, never linked.
    for obj in (tmp / "cache").glob("*.o"):
        obj.write_bytes(b"damaged")
    for binary in (tmp / "cache").glob("*.bin"):
        binary.unlink()
    healed = build("healed", "-j", "2")
    check("package/damaged-cache-recompiles", units() == total and healed == j1)

    bad = run([LANG, "build", "--no-cache", "-j", "2", "-o", tmp / "bad"],
              cwd=app, env={**env, "CC": "/bin/false"})
    check("package/compiler-failure", bad.returncode == 1 and
          bad.stderr.count("C compiler failed") == 1, bad.stderr)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="aegir-cunits-") as td:
        tmp = pathlib.Path(td)
        package_builds(tmp)
        same_behaviour(tmp)
    print(f"cunits: {PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
