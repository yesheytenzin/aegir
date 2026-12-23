#!/usr/bin/env python3
"""Cross-package/module LTO tests: multi-unit package builds, deterministic
binaries and caches, direct LLVM IR units, and multi-module symbol resolution.
No external network is used."""

from __future__ import annotations

import hashlib
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

LANG = str(pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "build/release/aegir").resolve())
PASS = 0
FAIL = 0
EXPECTED = "11\n73\n73\n"


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"PASS pkglto/{name}")
    else:
        FAIL += 1
        print(f"FAIL pkglto/{name}{': ' + detail if detail else ''}")


def write(path: pathlib.Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def sha(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(args, cwd=None, env=None, timeout=60):
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run(args, cwd=cwd, env=e, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True, timeout=timeout)


def make_fixture(root: pathlib.Path) -> pathlib.Path:
    lib = root / "lib"
    write(lib / "lang.toml", 'name = "lib"\nversion = "0.1.0"\n')
    write(lib / "libsub.agr",
          "pub i32 libsub_scale(i32 x) {\n"
          "    return x * 2 + 1;\n"
          "}\n")
    write(lib / "lib.agr",
          "import libsub;\n\n"
          "global counter: i32 = 3;\n\n"
          "pub i32 lib_add(i32 a, i32 b) {\n"
          "    return libsub_scale(a) + b;\n"
          "}\n\n"
          "pub i32 lib_bump(i32 v) {\n"
          "    counter = counter + 1;\n"
          "    return counter + v;\n"
          "}\n\n"
          "pub void lib_worker(i32 v) {\n"
          "    print_i32(v);\n"
          "    print_nl();\n"
          "}\n")
    app = root / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\nlib = { path = "../lib" }\n')
    write(app / "util.agr",
          "import lib;\n\n"
          "struct Box { i32 v; }\n"
          "drop Box {\n"
          "    print_i32(self.v);\n"
          "    print_nl();\n"
          "}\n\n"
          "i32 util_helper(i32 x) {\n"
          "    return x * 3;\n"
          "}\n\n"
          "pub i32 util_value(i32 x) {\n"
          "    Box b = Box { v: x };\n"
          "    return lib_add(util_helper(x), 2) + lib_bump(0) + b.v * 0;\n"
          "}\n")
    write(app / "main.agr",
          "import lib;\n"
          "import util;\n\n"
          "i32 root_helper(i32 x) {\n"
          "    return x + 10;\n"
          "}\n\n"
          "i32 main() {\n"
          "    i32 v = util_value(root_helper(1));\n"
          "    print_i32(v);\n"
          "    print_nl();\n"
          "    Thread t = spawn lib_worker(v);\n"
          "    join(t);\n"
          "    return 0;\n"
          "}\n")
    return app


def make_drop_fixture(root: pathlib.Path) -> pathlib.Path:
    """Destructor glue for types that live in another package or the prelude."""
    lib = root / "lib"
    write(lib / "lang.toml", 'name = "lib"\nversion = "0.1.0"\n')
    write(lib / "lib.agr",
          "pub struct Res { i32 id; }\n"
          "drop Res {\n    print_i32(self.id);\n    print_nl();\n}\n\n"
          "pub struct Box[T] { T v; }\n"
          "drop[T] Box[T] {\n    print_i32(100);\n    print_nl();\n}\n\n"
          "pub struct Pair { Res a; Res b; }\n\n"
          "pub Pair lib_pair(i32 n) {\n"
          "    return Pair { a: Res { id: n }, b: Res { id: n + 1 } };\n"
          "}\n")
    app = root / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\nlib = { path = "../lib" }\n')
    write(app / "main.agr",
          "import lib;\n\n"
          "i32 main() {\n"
          "    Pair _p = lib_pair(1);\n"
          "    Option[Box[Res]] _o = Option[Box[Res]]::Some(Box[Res] {\n"
          "        v: Res { id: 3 }\n"
          "    });\n"
          "    return 0;\n"
          "}\n")
    return app


def check_drop_glue(td: pathlib.Path, have_clang: bool) -> None:
    app = make_drop_fixture(td / "drop-fixture")
    r = run([LANG, "update"], cwd=app)
    check("drop_glue_update", r.returncode == 0, r.stderr)
    modes = [("default", []), ("lto", ["--lto"])]
    if have_clang:
        modes.append(("llvm_lto", ["--lto", "--backend=llvm"]))
    for name, flags in modes:
        out = td / f"drop-{name}.bin"
        r = run([LANG, "build", "--no-cache", *flags, "-o", str(out)], cwd=app)
        rr = run([str(out)]) if r.returncode == 0 else r
        check(f"drop_glue_{name}", rr.returncode == 0
              and rr.stdout == "100\n3\n2\n1\n", repr(rr.stdout) + rr.stderr)


def main() -> int:
    real_cc = shutil.which("cc") or "/usr/bin/cc"
    real_clang = shutil.which("clang")
    with tempfile.TemporaryDirectory(prefix="aegir-pkg-lto-") as tdname:
        td = pathlib.Path(tdname)
        app = make_fixture(td / "fixture")
        r = run([LANG, "update"], cwd=app)
        check("fixture_update", r.returncode == 0, r.stderr)
        cc_log = td / "cc.log"
        cc_wrap = td / "cc-wrap.sh"
        write(cc_wrap,
              "#!/bin/sh\n"
              f"printf '%s\\n' \"$*\" >> '{cc_log}'\n"
              f"exec '{real_cc}' \"$@\"\n")
        cc_wrap.chmod(0o755)
        clang_log = td / "clang.log"
        clang_wrap = td / "clang-wrap.sh"
        if real_clang:
            write(clang_wrap,
                  "#!/bin/sh\n"
                  f"printf '%s\\n' \"$*\" >> '{clang_log}'\n"
                  f"exec '{real_clang}' \"$@\"\n")
            clang_wrap.chmod(0o755)

        # Default package build remains a single whole-program C unit.
        out_default = td / "default.bin"
        cc_log.unlink(missing_ok=True)
        r = run([LANG, "build", "--no-cache", "-o", str(out_default)], cwd=app,
                env={"CC": str(cc_wrap)})
        check("default_build", r.returncode == 0 and out_default.is_file(), r.stderr)
        if out_default.is_file():
            rr = run([str(out_default)])
            check("default_output", rr.returncode == 0 and rr.stdout == EXPECTED,
                  repr(rr.stdout) + rr.stderr)
        default_log = cc_log.read_text() if cc_log.exists() else ""
        check("default_single_unit", default_log.count(" -c ") == 1
              and "gen.c" in default_log, default_log)

        # Cross-package/module LTO builds multiple compilation units and
        # links them with host LTO.
        out_lto = td / "lto.bin"
        cc_log.unlink(missing_ok=True)
        r = run([LANG, "build", "--no-cache", "--lto", "-o", str(out_lto)],
                cwd=app, env={"CC": str(cc_wrap)})
        check("lto_build", r.returncode == 0 and out_lto.is_file(), r.stderr)
        lto_log = cc_log.read_text() if cc_log.exists() else ""
        check("lto_multi_units", lto_log.count(" -c unit_") >= 4, lto_log)
        check("lto_compile_flags", lto_log.count(" -flto ") >= 5, lto_log)
        check("lto_link_units", "unit_0.o" in lto_log and "unit_1.o" in lto_log
              and "librt.a" in lto_log, lto_log)
        if out_lto.is_file():
            rr = run([str(out_lto)])
            check("lto_output", rr.returncode == 0 and rr.stdout == EXPECTED,
                  repr(rr.stdout) + rr.stderr)

        # Fresh LTO builds are byte-identical.
        out_lto2 = td / "lto2.bin"
        r = run([LANG, "build", "--no-cache", "--lto", "-o", str(out_lto2)],
                cwd=app)
        check("lto_fresh_deterministic", r.returncode == 0
              and out_lto.is_file() and sha(out_lto) == sha(out_lto2), r.stderr)

        # Shared cache keeps default and LTO binaries distinct and deterministic.
        shared = td / "shared-cache"
        out_c1 = td / "cached1.bin"
        out_c2 = td / "cached2.bin"
        out_def_cache = td / "cached_def.bin"
        cc_log.unlink(missing_ok=True)
        rdef = run([LANG, "build", "-o", str(out_def_cache)], cwd=app,
                   env={"CC": str(cc_wrap), "LANG_CACHE": str(shared)})
        cc_log.unlink(missing_ok=True)
        r1 = run([LANG, "build", "--lto", "-o", str(out_c1)], cwd=app,
                 env={"CC": str(cc_wrap), "LANG_CACHE": str(shared)})
        lto_compiles = cc_log.read_text().count(" -c ") if cc_log.exists() else 0
        cc_log.unlink(missing_ok=True)
        r2 = run([LANG, "build", "--lto", "-o", str(out_c2)], cwd=app,
                 env={"CC": str(cc_wrap), "LANG_CACHE": str(shared)})
        second_compiles = cc_log.read_text().count(" -c ") if cc_log.exists() else 0
        bins = sorted(shared.glob("*.bin")) if shared.is_dir() else []
        check("cache_default_and_lto_distinct", rdef.returncode == 0
              and r1.returncode == 0 and r2.returncode == 0 and len(bins) == 2,
              f"rc={rdef.returncode},{r1.returncode},{r2.returncode} bins={bins} {r2.stderr}")
        check("cache_lto_compiled", lto_compiles >= 4, str(lto_compiles))
        check("cache_lto_hit", second_compiles == 0, f"{second_compiles} {r2.stderr}")
        check("cache_lto_hit_identical",
              out_c1.is_file() and out_c2.is_file() and sha(out_c1) == sha(out_c2))

        # Dependency body change invalidates the LTO cache and updates output.
        write(app.parent / "lib" / "lib.agr",
              "import libsub;\n\n"
              "global counter: i32 = 3;\n\n"
              "pub i32 lib_add(i32 a, i32 b) {\n"
              "    return libsub_scale(a) + b + 1;\n"
              "}\n\n"
              "pub i32 lib_bump(i32 v) {\n"
              "    counter = counter + 1;\n"
              "    return counter + v;\n"
              "}\n\n"
              "pub void lib_worker(i32 v) {\n"
              "    print_i32(v);\n"
              "    print_nl();\n"
              "}\n")
        r = run([LANG, "update"], cwd=app)
        out_changed = td / "changed.bin"
        cc_log.unlink(missing_ok=True)
        r = run([LANG, "build", "--lto", "-o", str(out_changed)], cwd=app,
                env={"CC": str(cc_wrap), "LANG_CACHE": str(shared)})
        changed_compiles = cc_log.read_text().count(" -c ") if cc_log.exists() else 0
        check("cache_body_change_rebuilds", r.returncode == 0
              and changed_compiles >= 4, f"rc={r.returncode} compiles={changed_compiles} {r.stderr}")
        if out_changed.is_file():
            rr = run([str(out_changed)])
            check("cache_body_change_output",
                  rr.returncode == 0 and rr.stdout == "11\n74\n74\n",
                  repr(rr.stdout))
        check("cache_three_entries", len(list(shared.glob("*.bin"))) == 3,
              str(list(shared.glob("*.bin"))))

        # Direct LLVM IR LTO units.
        if real_clang:
            out_llvm = td / "llvm-lto.bin"
            out_llvm2 = td / "llvm-lto2.bin"
            clang_log.unlink(missing_ok=True)
            r = run([LANG, "build", "--no-cache", "--lto", "--backend=llvm",
                     "-o", str(out_llvm)], cwd=app,
                    env={"CC": "/bin/false", "LLVM_CC": str(clang_wrap)})
            check("llvm_lto_build", r.returncode == 0 and out_llvm.is_file(), r.stderr)
            clang_txt = clang_log.read_text() if clang_log.exists() else ""
            check("llvm_lto_multi_units", clang_txt.count(" -c unit_") >= 4,
                  clang_txt)
            check("llvm_lto_ir_units", ".ll" in clang_txt and "gen.c" not in clang_txt
                  and "unit_0.c" not in clang_txt, clang_txt)
            check("llvm_lto_flags", "-flto" in clang_txt, clang_txt)
            if out_llvm.is_file():
                rr = run([str(out_llvm)])
                check("llvm_lto_output",
                      rr.returncode == 0 and rr.stdout == "11\n74\n74\n",
                      repr(rr.stdout) + rr.stderr)
            r = run([LANG, "build", "--no-cache", "--lto", "--backend=llvm",
                     "-o", str(out_llvm2)], cwd=app,
                    env={"CC": "/bin/false"})
            check("llvm_lto_fresh_deterministic", r.returncode == 0
                  and out_llvm.is_file() and sha(out_llvm) == sha(out_llvm2),
                  r.stderr)
            # LLVM backend cache key is distinct and deterministic.
            llvm_cache = td / "llvm-cache"
            ll1 = td / "llvm-hit1.bin"
            ll2 = td / "llvm-hit2.bin"
            r = run([LANG, "build", "--lto", "--backend=llvm", "-o", str(ll1)],
                    cwd=app, env={"CC": "/bin/false",
                                  "LANG_CACHE": str(llvm_cache)})
            r2 = run([LANG, "build", "--lto", "--backend=llvm", "-o", str(ll2)],
                     cwd=app, env={"CC": "/bin/false",
                                   "LANG_CACHE": str(llvm_cache)})
            check("llvm_lto_cache_hit", r.returncode == 0 and r2.returncode == 0
                  and ll1.is_file() and ll2.is_file() and sha(ll1) == sha(ll2)
                  and len(list(llvm_cache.glob("*.bin"))) == 1, r2.stderr)
        else:
            print("SKIP pkglto/llvm_lto (clang unavailable)")
        check_drop_glue(td, real_clang is not None)

    print(f"pkglto: {PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
