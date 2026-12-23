#!/usr/bin/env python3
"""Phase 3 package artifacts, parallel/incremental builds, monomorphization
cache, remote source fixtures (git/file registry), signatures, archive
hardening, and audit tests. No external network is used."""

from __future__ import annotations

import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time

LANG = str(pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "build/release/aegir").resolve())
PASS = 0
FAIL = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"PASS p3/{name}")
    else:
        FAIL += 1
        print(f"FAIL p3/{name}{': ' + detail if detail else ''}")


def run(args, cwd=None, env=None, timeout=60):
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run(args, cwd=cwd, env=e, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True, timeout=timeout)


def write(path: pathlib.Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def sha(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def tree_hashes(root: pathlib.Path) -> dict:
    out = {}
    if not root.is_dir():
        return out
    for p in sorted(root.rglob("*")):
        if p.is_file():
            out[str(p.relative_to(root))] = hashlib.sha256(p.read_bytes()).hexdigest()
    return out


def make_path_pkg(root: pathlib.Path, name: str, version: str = "0.1.0",
                  deps: str = "", files=None) -> pathlib.Path:
    d = root / name
    write(d / "lang.toml", f'name = "{name}"\nversion = "{version}"\n{deps}')
    for rel, text in (files or {}).items():
        write(d / rel, text)
    return d


def make_registry(root: pathlib.Path, entries) -> pathlib.Path:
    reg = root / "registry"
    (reg / "index").mkdir(parents=True, exist_ok=True)
    (reg / "pkg").mkdir(parents=True, exist_ok=True)
    by_name = {}
    for name, ver, files, deps, opts in entries:
        src = root / f"arc-{name}-{ver}"
        if src.exists():
            shutil.rmtree(src)
        write(src / "lang.toml", f'name = "{name}"\nversion = "{ver}"\n{deps}')
        for rel, text in files.items():
            write(src / rel, text)
        tar = reg / "pkg" / f"{name}-{ver}.tar.gz"
        with tarfile.open(tar, "w:gz") as tf:
            tf.add(src, arcname=f"{name}-{ver}")
        digest = sha(tar)
        meta = {"version": ver, "url": f"pkg/{name}-{ver}.tar.gz",
                "sha256": digest}
        meta.update(opts or {})
        by_name.setdefault(name, []).append(meta)
    for name, versions in by_name.items():
        lines = []
        for m in versions:
            lines.append("[[version]]")
            lines.append(f'version = "{m["version"]}"')
            lines.append(f'url = "{m["url"]}"')
            lines.append(f'sha256 = "{m["sha256"]}"')
            if m.get("yanked"):
                lines.append("yanked = true")
            if m.get("signature"):
                lines.append(f'signature = "{m["signature"]}"')
            lines.append("")
        write(reg / "index" / f"{name}.toml", "\n".join(lines))
    return reg


def artifact_files(pkg: pathlib.Path) -> dict:
    return tree_hashes(pkg / "build" / "release" / "artifacts")


def test_artifacts(td: pathlib.Path) -> None:
    dep = make_path_pkg(td / "art", "lib",
                        files={"lib.agr": "pub const LIB_VALUE: i32 = 41;\npub i32 lib_value() {\n    return LIB_VALUE;\n}\n"})
    app = td / "art" / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n'
          'features = ["fast"]\n\n[dependencies]\nlib = { path = "../lib" }\n\n'
          '[features]\nfast = []\n')
    write(app / "main.agr",
          'import lib;\n\ni32 main() {\n    print_i32(lib_value());\n'
          '    print_nl();\n    return 0;\n}\n')
    r = run([LANG, "build", "-j1"], cwd=app)
    check("artifact_build", r.returncode == 0, r.stderr)
    arts = artifact_files(app)
    irs = [k for k in arts if k.endswith(".ir")]
    ifaces = [k for k in arts if k.endswith(".iface")]
    metas = [k for k in arts if k.endswith(".meta")]
    check("artifact_per_package_ir", len(irs) == 2, str(irs))
    check("artifact_interfaces", len(ifaces) >= 2, str(ifaces))
    check("artifact_metas", len(metas) == 2, str(metas))
    meta_txt = "\n".join((app / "build/release/artifacts" / m).read_text()
                         for m in metas)
    for field in ("key=", "package=", "iface=", "layout=", "source=",
                  "deps=", "compiler=", "target=", "ir=", "abi=",
                  "backend=", "flags=", "ir_sha256="):
        check(f"artifact_meta_{field[:-1]}", field in meta_txt, meta_txt[:200])
    iface_txt = "\n".join(
        (app / "build/release/artifacts" / f).read_text() for f in ifaces)
    check("artifact_interface_exports",
          "aegir-interface 1" in iface_txt and "export fn" in iface_txt
          and "export const LIB_VALUE" in iface_txt
          and "export struct" not in iface_txt, iface_txt[:200])
    # layout/abi hashes present
    check("artifact_interface_hashes",
          "\nabi " in iface_txt and "\nlayout " in iface_txt, iface_txt[:200])

    # deterministic artifacts across clean builds
    shutil.rmtree(app / "build")
    r = run([LANG, "build", "-j4"], cwd=app)
    check("artifact_clean_rebuild", r.returncode == 0, r.stderr)
    arts2 = artifact_files(app)
    check("artifact_deterministic", arts == arts2,
          f"{sorted(arts.items())[:2]} vs {sorted(arts2.items())[:2]}")

    # cache hit preserves artifacts
    before = {k: (app / "build/release/artifacts" / k).stat().st_mtime_ns
              for k in arts2}
    r = run([LANG, "build"], cwd=app)
    after = {k: (app / "build/release/artifacts" / k).stat().st_mtime_ns
             for k in artifact_files(app)}
    check("artifact_cache_hit_stable", r.returncode == 0 and before == after,
          r.stderr)

    app_root_ir = [k for k in arts if k.startswith("packages/app/") and k.endswith(".ir")][0]
    app_root_meta = app_root_ir[:-3] + ".meta"
    lib_ir = [k for k in arts if k.startswith("packages/lib/") and k.endswith(".ir")][0]
    app_mtime = (app / "build/release/artifacts" / app_root_ir).stat().st_mtime_ns

    # body-only dependency change: dependent artifact key stays the same,
    # dependency gets a new content-addressed artifact.
    time.sleep(0.02)
    write(dep / "lib.agr", "pub const LIB_VALUE: i32 = 41;\npub i32 lib_value() {\n    return 42;\n}\n")
    r = run([LANG, "update"], cwd=app)
    r = run([LANG, "build", "-j2"], cwd=app)
    check("artifact_body_change_build", r.returncode == 0, r.stderr)
    arts3 = artifact_files(app)
    check("artifact_body_dep_new_key",
          len([k for k in arts3 if k.startswith("packages/lib/") and k.endswith(".ir")]) == 2,
          str(sorted(arts3)))
    check("artifact_body_dependent_unchanged",
          app_root_ir in arts3 and
          (app / "build/release/artifacts" / app_root_ir).stat().st_mtime_ns == app_mtime,
          f"app_mtime={app_mtime}")
    out = run([str(app / "build/release/main")])
    check("artifact_body_output", out.stdout == "42\n", out.stdout)

    # corrupt root IR -> next build detects and repairs it
    irp = app / "build/release/artifacts" / app_root_ir
    irp.write_text("corrupted\n")
    r = run([LANG, "build"], cwd=app)
    check("artifact_corrupt_rebuild", r.returncode == 0, r.stderr)
    meta_lines = (app / "build/release/artifacts" / app_root_meta).read_text().splitlines()
    expected = [l.split("=", 1)[1] for l in meta_lines if l.startswith("ir_sha256=")][0]
    check("artifact_corrupt_repaired", sha(irp) == expected)

    # interface change changes dependent artifact key
    write(dep / "lib.agr", "pub const LIB_VALUE: i64 = 41;\npub i64 lib_value() {\n    return LIB_VALUE;\n}\n")
    write(app / "main.agr",
          'import lib;\n\ni32 main() {\n    print_i64(lib_value());\n'
          '    print_nl();\n    return 0;\n}\n')
    r = run([LANG, "update"], cwd=app)
    r = run([LANG, "build"], cwd=app)
    check("artifact_iface_change_build", r.returncode == 0, r.stderr)
    arts4 = artifact_files(app)
    new_app_irs = [k for k in arts4 if k.startswith("packages/app/") and k.endswith(".ir")]
    check("artifact_iface_dependent_new_key",
          len(new_app_irs) == 2, str(new_app_irs))

    # constant value change invalidates the dependent interface/artifact
    write(dep / "lib.agr",
          "pub const LIB_VALUE: i64 = 40;\npub i64 lib_value() {\n    return LIB_VALUE;\n}\n")
    r = run([LANG, "update"], cwd=app)
    r = run([LANG, "build"], cwd=app)
    check("artifact_const_change_build", r.returncode == 0, r.stderr)
    arts_const = artifact_files(app)
    const_app_irs = [k for k in arts_const if k.startswith("packages/app/") and k.endswith(".ir")]
    check("artifact_const_dependent_new_key", len(const_app_irs) == 3,
          str(const_app_irs))
    out = run([str(app / "build/release/main")])
    check("artifact_const_output", out.stdout == "40\n", out.stdout)

    # runtime globals and generic/contract prototypes appear in interface exports
    extpkg = td / "artext"
    write(extpkg / "lang.toml", 'name = "artext"\nversion = "0.1.0"\nentry = "main.agr"\n')
    write(extpkg / "main.agr",
          'struct Box { i32 v; }\n'
          'pub global label: str = "hi";\n'
          'global box: Box = Box { v: 3 };\n'
          'pub global ref: &mut Box = &mut box;\n'
          'pub T keep[T](T x) requires true;;\n'
          'pub U keep[U](U y) requires true; { return y; }\n'
          'i32 main() { ref.v = keep[i32](ref.v) + 1; print_i32(ref.v); print_nl(); print_str(label); print_nl(); return 0; }\n')
    r = run([LANG, "build"], cwd=extpkg)
    check("artifact_extglobals_build", r.returncode == 0, r.stderr)
    ext_arts = artifact_files(extpkg)
    ext_ifaces = [k for k in ext_arts if k.endswith(".iface")]
    ext_iface_txt = "\n".join(
        (extpkg / "build/release/artifacts" / f).read_text() for f in ext_ifaces)
    check("artifact_extglobals_interface",
          "export global label" in ext_iface_txt
          and "export global ref" in ext_iface_txt
          and "export prototype keep[T](T) -> T requires true" in ext_iface_txt,
          ext_iface_txt[:500])
    if r.returncode == 0:
        out = run([str(extpkg / "build/release/main")])
        check("artifact_extglobals_output", out.stdout == "4\nhi\n", out.stdout)

    # flags/features invalidation
    r = run([LANG, "build", "--no-check-elision"], cwd=app)
    check("artifact_flag_build", r.returncode == 0, r.stderr)
    metas = [k for k in artifact_files(app) if k.startswith("packages/app/") and k.endswith(".meta")]
    flag_vals = set()
    for m in metas:
        for line in (app / "build/release/artifacts" / m).read_text().splitlines():
            if line.startswith("flags="):
                flag_vals.add(line)
    check("artifact_flag_invalidates", any("check_elision=0" in v for v in flag_vals), str(flag_vals))
    r = run([LANG, "build", "--features", "fast"], cwd=app)
    check("artifact_feature_build", r.returncode == 0, r.stderr)
    metas = [k for k in artifact_files(app) if k.startswith("packages/app/") and k.endswith(".meta")]
    feat_vals = set()
    for m in metas:
        for line in (app / "build/release/artifacts" / m).read_text().splitlines():
            if line.startswith("features="):
                feat_vals.add(line)
    check("artifact_feature_invalidates", "features=fast" in feat_vals, str(feat_vals))

    # monomorphization cache: keyed by template source + instantiation
    mono = td / "mono"
    write(mono / "lang.toml", 'name = "mono"\nversion = "0.1.0"\nentry = "main.agr"\n')
    write(mono / "main.agr",
          'struct Box[T] { T value; }\n'
          'T bump[T](Box[T] b) { return b.value + 1; }\n'
          'i32 main() {\n'
          '    Box[i64] a = Box[i64] { value: 5 };\n'
          '    Box[u64] b = Box[u64] { value: 7 as u64 };\n'
          '    print_i64(bump[i64](a)); print_nl();\n'
          '    print_u64(bump[u64](b)); print_nl();\n'
          '    return 0;\n}\n')
    r = run([LANG, "build"], cwd=mono)
    check("mono_build", r.returncode == 0, r.stderr)
    mono_dir = mono / "build/release/artifacts/mono"
    mono_files = sorted(p.name for p in mono_dir.glob("*.mono")) if mono_dir.is_dir() else []
    check("mono_cache_entries", len(mono_files) == 2, str(mono_files))
    if len(mono_files) == 2:
        old = {n: sha(mono_dir / n) for n in mono_files}
        # unrelated main edit keeps template instantiation keys/content
        write(mono / "main.agr",
              'struct Box[T] { T value; }\n'
              'T bump[T](Box[T] b) { return b.value + 1; }\n'
              'i32 main() {\n'
              '    Box[i64] a = Box[i64] { value: 5 };\n'
              '    Box[u64] b = Box[u64] { value: 7 as u64 };\n'
              '    print_i64(bump[i64](a)); print_nl();\n'
              '    print_u64(bump[u64](b)); print_nl();\n'
              '    return 0;\n}\n// comment\n')
        r = run([LANG, "build"], cwd=mono)
        now = sorted(p.name for p in mono_dir.glob("*.mono"))
        check("mono_unrelated_edit_reuses",
              r.returncode == 0 and now == mono_files and
              all(sha(mono_dir / n) == old[n] for n in now), str(now))
        # template body edit invalidates keys/content
        write(mono / "main.agr",
              'struct Box[T] { T value; }\n'
              'T bump[T](Box[T] b) { return b.value + 2; }\n'
              'i32 main() {\n'
              '    Box[i64] a = Box[i64] { value: 5 };\n'
              '    Box[u64] b = Box[u64] { value: 7 as u64 };\n'
              '    print_i64(bump[i64](a)); print_nl();\n'
              '    print_u64(bump[u64](b)); print_nl();\n'
              '    return 0;\n}\n')
        r = run([LANG, "build"], cwd=mono)
        new_files = sorted(p.name for p in mono_dir.glob("*.mono"))
        check("mono_template_edit_invalidates",
              r.returncode == 0 and new_files != mono_files and
              any(sha(mono_dir / n) != old.get(n) for n in new_files),
              str(new_files))
        # Corrupting a monomorphization cache entry must be detected and
        # recompiled, never trusted based on length alone.
        if new_files:
            newly = [n for n in new_files if n not in old]
            victim = mono_dir / (newly[0] if newly else new_files[0])
            raw = victim.read_bytes()
            corrupt = bytearray(raw)
            corrupt[-1] ^= 0x55
            victim.write_bytes(bytes(corrupt))
            env = os.environ.copy()
            env["LANG_CACHE"] = str(td / "mono_corrupt_cache")
            r = run([LANG, "build"], cwd=mono, env=env)
            check("mono_corrupt_recovered",
                  r.returncode == 0 and run([str(mono / "build/release/main")]).stdout
                  == "7\n9\n", r.stderr)
            fixed = victim.read_bytes()
            check("mono_corrupt_repaired", fixed == raw,
                  f"len={len(fixed)} vs {len(raw)}")


def test_trait_interfaces_mono(td: pathlib.Path) -> None:
    root = td / "traitpkg"
    lib = make_path_pkg(root, "tlib", files={
        "tlib.agr":
            "pub trait Show {\n"
            "    str show(Self v);\n"
            "}\n"
            "pub struct Box[T: Show] { T value; }\n"
            "pub impl Show for i32 { str show(i32 v) { return \"i\"; } }\n"
            "pub impl[T: Show] Show for Box[T] {\n"
            "    str show(Box[T] b) { return b.value.show(); }\n"
            "}\n"
            "pub str box_show(Box[i32] b) { return b.show(); }\n"
    })
    app = root / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\ntlib = { path = "../tlib" }\n')
    write(app / "main.agr",
          "import tlib;\n"
          "i32 main() {\n"
          "    Box[i32] b = Box[i32] { value: 1 };\n"
          "    print_str(box_show(b)); print_nl();\n"
          "    return 0;\n"
          "}\n")
    r = run([LANG, "build"], cwd=app)
    check("trait_pkg_build", r.returncode == 0, r.stderr)
    if r.returncode != 0:
        return
    check("trait_pkg_output",
          run([str(app / "build/release/main")]).stdout == "i\n")
    arts = artifact_files(app)

    def tlib_ifaces(art_map):
        out = set()
        for k in art_map:
            if k.startswith("interfaces/") and k.endswith(".iface"):
                txt = (app / "build/release/artifacts" / k).read_text()
                if "package tlib\n" in txt:
                    out.add(txt)
        return out

    itexts = tlib_ifaces(arts)
    check("trait_pkg_interface_file", len(itexts) == 1, str(len(itexts)))
    itext = next(iter(itexts), "")
    check("trait_pkg_interface_trait",
          "export trait Show" in itext and "show(Self" in itext,
          itext[:500])
    check("trait_pkg_interface_impl",
          "export impl" in itext and "Show for Box[T]" in itext
          and "T:Show" in itext, itext[:500])
    mono_dir = app / "build/release/artifacts/mono"
    mono_before = sorted(p.name for p in mono_dir.glob("*.mono")) \
        if mono_dir.is_dir() else []
    check("trait_pkg_mono_instances", len(mono_before) >= 1,
          str(mono_before))
    app_ir_key = sorted(k for k in arts
                        if k.startswith("packages/app/") and
                        k.endswith(".ir"))
    app_meta = sorted(k for k in arts
                      if k.startswith("packages/app/") and
                      k.endswith(".meta"))
    before_meta = {k: (app / "build/release/artifacts" / k).read_text()
                   for k in app_meta}
    # Body-only edit to the trait impl keeps interfaces and dependent
    # artifacts stable.
    write(lib / "tlib.agr",
          "pub trait Show {\n"
          "    str show(Self v);\n"
          "}\n"
          "pub struct Box[T: Show] { T value; }\n"
          "pub impl Show for i32 { str show(i32 v) { return \"i\"; } }\n"
          "pub impl[T: Show] Show for Box[T] {\n"
          "    str show(Box[T] b) { return b.value.show(); }\n"
          "}\n"
          "pub str box_show(Box[i32] b) { return b.show(); }\n"
          "// body-only comment edit\n")
    r = run([LANG, "update"], cwd=app)
    r = run([LANG, "build"], cwd=app)
    check("trait_pkg_body_edit_build", r.returncode == 0, r.stderr)
    arts2 = artifact_files(app)
    check("trait_pkg_interface_stable_body_edit",
          tlib_ifaces(arts2) == {itext}, str(tlib_ifaces(arts2))[:300])
    app_meta2 = sorted(k for k in arts2
                       if k.startswith("packages/app/") and
                       k.endswith(".meta"))
    check("trait_pkg_dependent_interface_stable",
          app_meta2 == app_meta and
          all(before_meta.get(k) ==
              (app / "build/release/artifacts" / k).read_text()
              for k in app_meta2), str(app_meta2))
    # Adding a required trait method changes the interface and invalidates
    # the dependent artifact key/content.
    write(lib / "tlib.agr",
          "pub trait Show {\n"
          "    str show(Self v);\n"
          "    i32 code(Self v);\n"
          "}\n"
          "pub struct Box[T: Show] { T value; }\n"
          "pub impl Show for i32 {\n"
          "    str show(i32 v) { return \"i\"; }\n"
          "    i32 code(i32 v) { return v; }\n"
          "}\n"
          "pub impl[T: Show] Show for Box[T] {\n"
          "    str show(Box[T] b) { return b.value.show(); }\n"
          "    i32 code(Box[T] b) { return b.value.code(); }\n"
          "}\n"
          "pub str box_show(Box[i32] b) { return b.show(); }\n")
    r = run([LANG, "update"], cwd=app)
    r = run([LANG, "build"], cwd=app)
    check("trait_pkg_interface_change_build", r.returncode == 0, r.stderr)
    arts3 = artifact_files(app)
    itexts3 = tlib_ifaces(arts3)
    itext3 = next((t for t in itexts3 if "code(Self" in t), "")
    check("trait_pkg_interface_changed",
          bool(itext3) and itext3 != itext, str(itexts3)[:400])
    app_ir_key3 = sorted(k for k in arts3
                         if k.startswith("packages/app/") and
                         k.endswith(".ir"))
    check("trait_pkg_dependent_invalidated",
          app_ir_key3 != app_ir_key, f"{app_ir_key} vs {app_ir_key3}")
    check("trait_pkg_output_after_change",
          run([str(app / "build/release/main")]).stdout == "i\n")
    # Deterministic clean rebuild with -j4.
    shutil.rmtree(app / "build")
    r = run([LANG, "build", "-j4"], cwd=app)
    arts4 = artifact_files(app)
    r2 = run([LANG, "build", "-j1"], cwd=app)
    arts5 = artifact_files(app)
    check("trait_pkg_rebuild_j4",
          r.returncode == 0 and r2.returncode == 0 and arts4 == arts5,
          r.stderr + r2.stderr)

def test_reference_storage_pkg(td: pathlib.Path) -> None:
    root = td / "refstorage"
    lib = make_path_pkg(root, "lib", files={"lib.agr": (
        "pub struct Ref { &i32 r; i32 tag; }\n"
        "pub struct Box[T] { T v; }\n"
        "pub Ref wrap(&i32 p) {\n"
        "    return Ref { r: p, tag: 4 };\n"
        "}\n"
        "pub i32 read_ref(Ref x) {\n"
        "    return *x.r + x.tag;\n"
        "}\n"
        "pub i32 read_box(&mut Box[&i32] b) {\n"
        "    return *b.v;\n"
        "}\n")})
    app = root / "app"
    write(app / "lang.toml",
          'name = "refapp"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\nlib = { path = "../lib" }\n')
    write(app / "main.agr",
          "import lib;\n"
          "i32 main() {\n"
          "    i32 x = 5;\n"
          "    Ref r = wrap(&x);\n"
          "    print_i32(read_ref(r)); print_nl();\n"
          "    Box[&i32] b = Box[&i32] { v: &x };\n"
          "    print_i32(read_box(&mut b)); print_nl();\n"
          "    return 0;\n"
          "}\n")
    r = run([LANG, "build", "-j1"], cwd=app)
    check("refstorage_pkg_build", r.returncode == 0, r.stderr)
    ifaces = sorted((app / "build/release/artifacts/interfaces").glob("*.iface"))
    texts = [p.read_text(encoding="utf-8") for p in ifaces]
    check("refstorage_pkg_interface",
          any("export struct Ref { &i32 r; i32 tag }" in x for x in texts)
          and any("export fn read_box(&mut Box[&i32]) -> i32" in x
                  for x in texts)
          and any("export struct Ref layout size=16 align=8" in x
                  for x in texts), "\n".join(texts)[:500])
    if r.returncode == 0:
        out = run([str(app / "build/release/main")])
        check("refstorage_pkg_output", out.stdout == "9\n5\n",
              out.stdout + out.stderr)


def test_privacy_interfaces(td: pathlib.Path) -> None:
    root = td / "priv"
    lib = make_path_pkg(root, "plib", files={
        "plib.agr":
            "pub const VISIBLE_C: i32 = 1;\n"
            "const SECRET_C: i32 = 4;\n"
            "pub struct VisibleBox { i32 v; }\n"
            "struct SecretBox { i32 v; }\n"
            "i32 hidden() { return SECRET_C; }\n"
            "pub i32 visible() { return hidden() + VISIBLE_C; }\n"
    })
    app = root / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\nplib = { path = "../plib" }\n')
    write(app / "main.agr",
          "import plib;\n\ni32 main() {\n"
          "    VisibleBox b = VisibleBox { v: visible() };\n"
          "    print_i32(b.v); print_nl();\n    return 0;\n}\n")
    r = run([LANG, "build"], cwd=app)
    check("privacy_pkg_build", r.returncode == 0, r.stderr)
    if r.returncode != 0:
        return
    check("privacy_pkg_output",
          run([str(app / "build/release/main")]).stdout == "5\n")
    iface_files = {}
    for k in artifact_files(app):
        if k.startswith("interfaces/") and k.endswith(".iface"):
            txt = (app / "build/release/artifacts" / k).read_text()
            if "package plib\n" in txt:
                iface_files[k] = txt
    itext = next(iter(iface_files.values()), "")
    check("privacy_interface_pub_exports",
          "export fn visible" in itext and "export fn hidden" not in itext
          and "export struct VisibleBox" in itext
          and "SecretBox" not in itext
          and "export const VISIBLE_C" in itext
          and "SECRET_C" not in itext, itext[:500])

    def lock_fields(name: str) -> dict:
        fields = {}
        txt = (app / "lang.lock").read_text()
        cur = None
        for line in txt.splitlines():
            if line == "[[package]]":
                cur = {}
            elif cur is not None:
                if " = " in line:
                    k, v = line.split(" = ", 1)
                    cur[k] = v.strip('"')
                if cur.get("name") is not None and "name" in cur and "interface" in cur:
                    if cur["name"] == name:
                        fields = cur
                    cur = None
        return fields

    lf = lock_fields("plib")
    check("privacy_lock_iface_recorded", bool(lf.get("interface")), str(lf))
    base_iface = lf.get("interface", "")
    app_irs0 = sorted(k for k in artifact_files(app)
                      if k.startswith("packages/app/") and k.endswith(".ir"))

    # Private-only implementation edit changes lock/source hash but not the
    # package interface hash or dependent artifact key.
    write(lib / "plib.agr",
          "pub const VISIBLE_C: i32 = 1;\n"
          "const SECRET_C: i32 = 4;\n"
          "pub struct VisibleBox { i32 v; }\n"
          "struct SecretBox { i32 v; }\n"
          "i32 hidden() { return SECRET_C + 1; }\n"
          "pub i32 visible() { return hidden() + VISIBLE_C; }\n")
    r = run([LANG, "update"], cwd=app)
    check("privacy_private_edit_update", r.returncode == 0, r.stderr)
    lf2 = lock_fields("plib")
    check("privacy_private_edit_interface_stable",
          lf2.get("interface") == base_iface and
          lf2.get("hash") != lf.get("hash"), f"{lf2} vs {lf}")
    r = run([LANG, "build"], cwd=app)
    check("privacy_private_edit_build", r.returncode == 0, r.stderr)
    app_irs1 = sorted(k for k in artifact_files(app)
                      if k.startswith("packages/app/") and k.endswith(".ir"))
    check("privacy_private_edit_dependent_stable",
          app_irs1 == app_irs0, f"{app_irs0} vs {app_irs1}")
    check("privacy_private_edit_output",
          run([str(app / "build/release/main")]).stdout == "6\n")

    # Adding a public export changes the interface hash and invalidates the
    # dependent package artifact key.
    write(lib / "plib.agr",
          "pub const VISIBLE_C: i32 = 1;\n"
          "const SECRET_C: i32 = 4;\n"
          "pub struct VisibleBox { i32 v; }\n"
          "struct SecretBox { i32 v; }\n"
          "i32 hidden() { return SECRET_C + 1; }\n"
          "pub i32 visible() { return hidden() + VISIBLE_C; }\n"
          "pub i32 extra() { return 9; }\n")
    r = run([LANG, "update"], cwd=app)
    check("privacy_export_add_update", r.returncode == 0, r.stderr)
    lf3 = lock_fields("plib")
    check("privacy_export_add_interface_changed",
          bool(lf3.get("interface")) and lf3.get("interface") != base_iface,
          str(lf3))
    r = run([LANG, "build"], cwd=app)
    check("privacy_export_add_build", r.returncode == 0, r.stderr)
    app_irs2 = sorted(k for k in artifact_files(app)
                      if k.startswith("packages/app/") and k.endswith(".ir"))
    check("privacy_export_add_dependent_invalidated",
          app_irs2 != app_irs0 and len(app_irs2) == 2,
          f"{app_irs0} vs {app_irs2}")

    # Removing pub from a used function makes it module-private: update
    # succeeds (the interface changes) and the dependent build reports E0371.
    write(lib / "plib.agr",
          "pub const VISIBLE_C: i32 = 1;\n"
          "const SECRET_C: i32 = 4;\n"
          "pub struct VisibleBox { i32 v; }\n"
          "struct SecretBox { i32 v; }\n"
          "i32 hidden() { return SECRET_C + 1; }\n"
          "i32 visible() { return hidden() + VISIBLE_C; }\n")
    r = run([LANG, "update"], cwd=app)
    check("privacy_unpublish_update", r.returncode == 0, r.stderr)
    r = run([LANG, "build"], cwd=app)
    check("privacy_unpublish_build_rejected",
          r.returncode == 1 and "E0371" in r.stderr and "visible" in r.stderr,
          r.stderr)
def test_generic_handle_interfaces(td: pathlib.Path) -> None:
    root = td / "pkgconc"
    lib_src = (
        "pub struct Msg { i64 a; }\n"
        "pub i64 msg_sum(chan[Msg] c, mutex[i64] m, atomic[i64] n) {\n"
        "    chan_send(c, Msg { a: 5 });\n"
        "    i64 cur = 0;\n"
        "    mutex_get(m, &mut cur);\n"
        "    return cur + atomic_load(n);\n"
        "}\n"
    )
    make_path_pkg(root, "lib", files={"lib.agr": lib_src})
    app = root / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\nlib = { path = "../lib" }\n')
    write(app / "main.agr",
          'import lib;\n'
          'i32 main() {\n'
          '    chan[Msg] c = chan_create[Msg](1);\n'
          '    mutex[i64] m = mutex_create[i64](5);\n'
          '    atomic[i64] n = atomic_create[i64](4);\n'
          '    print_i64(msg_sum(c, m, n));\n'
          '    print_nl();\n'
          '    return 0;\n'
          '}\n')
    r = run([LANG, "update"], cwd=app)
    r = run([LANG, "build", "-j1"], cwd=app)
    check("generic_handle_pkg_build", r.returncode == 0, r.stderr)
    iface_txt = "\n".join(p.read_text() for p in sorted(
        (app / "build/release/artifacts/interfaces").glob("*.iface")))
    check("generic_handle_interface_types",
          "export fn msg_sum(chan[Msg], mutex[i64], atomic[i64]) -> i64"
          in iface_txt and "\nir 9\n" in iface_txt, iface_txt[:300])
    if r.returncode == 0:
        out = run([str(app / "build/release/main")])
        check("generic_handle_pkg_output", out.stdout == "9\n", out.stdout)
    app_irs_before = len([k for k in artifact_files(app)
                          if k.startswith("packages/app/") and k.endswith(".ir")])
    write(root / "lib" / "lib.agr", lib_src.replace("i64 a;", "i32 a;"))
    r = run([LANG, "update"], cwd=app)
    r = run([LANG, "build", "-j1"], cwd=app)
    check("generic_handle_payload_change_build", r.returncode == 0, r.stderr)
    iface_txt2 = "\n".join(p.read_text() for p in sorted(
        (app / "build/release/artifacts/interfaces").glob("*.iface")))
    app_irs_after = len([k for k in artifact_files(app)
                         if k.startswith("packages/app/") and k.endswith(".ir")])
    check("generic_handle_payload_changes_interface_key",
          "export struct Msg { i32 a }" in iface_txt2
          and app_irs_after == app_irs_before + 1,
          f"before={app_irs_before} after={app_irs_after}")
    if r.returncode == 0:
        out = run([str(app / "build/release/main")])
        check("generic_handle_payload_output", out.stdout == "9\n", out.stdout)


def test_parallel_determinism(td: pathlib.Path) -> None:
    root = td / "par"
    c = make_path_pkg(root, "c", files={"c.agr": "pub i32 c_val() { return 3; }\n"})
    a = make_path_pkg(root, "a", "0.1.0",
                      '\n[dependencies]\nc = { path = "../c" }\n',
                      {"a.agr": "import c;\npub i32 a_val() { return c_val() + 1; }\n"})
    b = make_path_pkg(root, "b", "0.1.0",
                      '\n[dependencies]\nc = { path = "../c" }\n',
                      {"b.agr": "import c;\npub i32 b_val() { return c_val() + 2; }\n"})
    app = root / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\na = { path = "../a" }\nb = { path = "../b" }\n')
    write(app / "main.agr",
          'import a;\nimport b;\n\ni32 main() {\n'
          '    print_i32(a_val()); print_i32(b_val()); print_nl();\n'
          '    return 0;\n}\n')
    r = run([LANG, "build", "-j1"], cwd=app)
    check("parallel_j1_build", r.returncode == 0, r.stderr)
    h1 = artifact_files(app)
    out1 = run([str(app / "build/release/main")]).stdout
    check("parallel_output", out1 == "45\n", out1)
    pkgs = [k for k in h1 if k.startswith("packages/") and k.endswith(".meta")]
    # app + a + b + c = 4 metas
    check("parallel_all_packages", len(pkgs) == 4, str(pkgs))
    shutil.rmtree(app / "build")
    r = run([LANG, "build", "-j4"], cwd=app)
    check("parallel_j4_build", r.returncode == 0, r.stderr)
    h4 = artifact_files(app)
    check("parallel_deterministic", h1 == h4,
          f"j1={len(h1)} j4={len(h4)}")
    # concurrent builds sharing cache
    cache = td / "ccache"
    shutil.rmtree(app / "build")
    for f in app.glob("lang.lock"):
        f.unlink()
    procs = []
    env = os.environ.copy()
    env["LANG_CACHE"] = str(cache)
    for i in range(4):
        procs.append(subprocess.Popen(
            [LANG, "build", "-j2", "-o", str(td / f"out{i}")],
            cwd=app, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True))
    oks = []
    for p in procs:
        o, e = p.communicate(timeout=60)
        oks.append((p.returncode, e))
    check("concurrent_builds_ok", all(rc == 0 for rc, _ in oks), str(oks)[:300])
    if all(rc == 0 for rc, _ in oks):
        outs = [run([str(td / f"out{i}")]).stdout for i in range(4)]
        check("concurrent_outputs", all(o == "45\n" for o in outs), str(outs))
        bins = sorted(cache.glob("*.bin"))
        check("concurrent_cache_entries", len(bins) == 1 and
              all(sha(bins[0]) == sha(td / f"out{i}") for i in range(4)),
              str(bins))


def test_git(td: pathlib.Path) -> None:
    repo = td / "git" / "repo"
    repo.mkdir(parents=True)
    for args in (["git", "init", "-q"], ["git", "config", "user.email", "t@e"],
                 ["git", "config", "user.name", "t"]):
        r = run(args, cwd=repo)
        if r.returncode != 0:
            check("git_tool_available", False, r.stderr)
            return
    write(repo / "lang.toml", 'name = "glib"\nversion = "1.2.3"\n')
    write(repo / "lib.agr", "pub i32 git_val() { return 55; }\n")
    run(["git", "add", "."], cwd=repo)
    r = run(["git", "commit", "-qm", "init"], cwd=repo)
    if r.returncode != 0:
        check("git_commit", False, r.stderr)
        return
    run(["git", "tag", "v1.0.0"], cwd=repo)
    commit = run(["git", "rev-parse", "HEAD"], cwd=repo).stdout.strip()
    url = f"file://{repo}"
    app = td / "git" / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          f'[dependencies]\nglib = {{ git = "{url}", rev = "v1.0.0" }}\n')
    write(app / "main.agr",
          'import lib;\n\ni32 main() {\n    print_i32(git_val());\n'
          '    print_nl();\n    return 0;\n}\n')
    r = run([LANG, "build", "-j2"], cwd=app)
    check("git_build", r.returncode == 0, r.stderr)
    if r.returncode == 0:
        lock = (app / "lang.lock").read_text()
        check("git_lock_shape",
              'source = "git"' in lock and f'rev = "{commit}"' in lock
              and 'hash = "' in lock and 'interface = "' in lock, lock)
        out = run([str(app / "build/release/main")]).stdout
        check("git_output", out == "55\n", out)
        r = run([LANG, "audit", "--json"], cwd=app)
        check("git_audit", r.returncode == 0 and json.loads(r.stdout)["ok"] is True,
              r.stdout + r.stderr)
        r = run([LANG, "vendor", "--json"], cwd=app)
        check("git_vendor", r.returncode == 0, r.stderr)
        # remove cache and original repo to force offline vendor path
        shutil.rmtree(app / "build")
        shutil.rmtree(repo)
        r = run([LANG, "build", "--offline", "--no-cache", "-o", str(app / "off")],
                cwd=app)
        check("git_offline_vendor_build", r.returncode == 0, r.stderr)
        if r.returncode == 0:
            check("git_offline_output", run([str(app / "off")]).stdout == "55\n")
        write(app / "vendor/glib/lib.agr", "i32 git_val() { return 99; }\n")
        r = run([LANG, "build", "--offline", "--no-cache", "-o", str(app / "off2")],
                cwd=app)
        check("git_vendor_tamper_build",
              r.returncode == 1 and "E0346" in r.stderr and "hash" in r.stderr,
              r.stderr)
        r = run([LANG, "audit", "--offline"], cwd=app)
        check("git_vendor_tamper_audit", r.returncode == 1 and "E0346" in r.stderr,
              r.stderr)
    # insecure scheme rejected
    bad = td / "git" / "bad"
    write(bad / "lang.toml",
          'name = "bad"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          '[dependencies]\nx = { git = "http://example.invalid/x" }\n')
    write(bad / "main.agr", "i32 main() { return 0; }\n")
    r = run([LANG, "tree"], cwd=bad)
    check("git_insecure_rejected", r.returncode == 1 and "E0346" in r.stderr,
          r.stderr)


def test_registry(td: pathlib.Path) -> None:
    root = td / "reg"
    keys = [("1.0.0", "10", {}), ("1.9.0", "19", {}),
            ("1.10.0", "110", {"yanked": True}), ("2.0.0", "20", {})]
    entries = []
    for ver, val, opts in keys:
        entries.append(("rlib", ver, {"lib.agr": f"pub i32 reg_val() {{ return {val}; }}\n"},
                        "", opts))
    reg = make_registry(root, entries)
    regurl = f"file://{reg}"
    app = root / "app"
    write(app / "lang.toml",
          'name = "app"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          f'[dependencies]\nrlib = {{ registry = "{regurl}", version = ">=1.0.0, <2.0.0" }}\n')
    write(app / "main.agr",
          'import lib;\n\ni32 main() {\n    print_i32(reg_val()); print_nl();\n'
          '    return 0;\n}\n')
    r = run([LANG, "build", "-j2"], cwd=app)
    check("registry_build", r.returncode == 0, r.stderr)
    if r.returncode == 0:
        lock = (app / "lang.lock").read_text()
        check("registry_semver_pick",
              'version = "1.9.0"' in lock and 'source = "registry"' in lock
              and 'checksum = "' in lock, lock)
        check("registry_output", run([str(app / "build/release/main")]).stdout == "19\n")
        r = run([LANG, "vendor", "--json"], cwd=app)
        check("registry_vendor", r.returncode == 0, r.stderr)
        r = run([LANG, "audit", "--offline", "--json"], cwd=app)
        check("registry_audit", r.returncode == 0 and json.loads(r.stdout)["vendor"] is True,
              r.stdout + r.stderr)
        # offline build from vendor with sources and registry removed
        shutil.rmtree(app / "build")
        shutil.rmtree(reg)
        r = run([LANG, "build", "--offline", "--no-cache", "-o", str(app / "off")],
                cwd=app)
        check("registry_offline_vendor_build", r.returncode == 0, r.stderr)
        if r.returncode == 0:
            check("registry_offline_output", run([str(app / "off")]).stdout == "19\n")
        write(app / "vendor/rlib/lib.agr", "i32 reg_val() { return 0; }\n")
        r = run([LANG, "audit", "--offline"], cwd=app)
        check("registry_vendor_tamper_audit", r.returncode == 1 and "E0346" in r.stderr,
              r.stderr)

    # checksum mismatch
    reg2root = td / "reg2"
    reg2 = make_registry(reg2root, [("badsum", "0.1.0", {"lib.agr": "i32 r() { return 1; }\n"}, "", {})])
    idx = reg2 / "index" / "badsum.toml"
    idx.write_text(idx.read_text().replace('sha256 = "', 'sha256 = "0'))
    app2 = reg2root / "app"
    write(app2 / "lang.toml",
          'name = "a"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          f'[dependencies]\nbadsum = {{ registry = "file://{reg2}", version = "*" }}\n')
    write(app2 / "main.agr", "import lib;\ni32 main() { return 0; }\n")
    r = run([LANG, "build"], cwd=app2)
    check("registry_checksum_mismatch",
          r.returncode == 1 and "E0346" in r.stderr and "checksum" in r.stderr,
          r.stderr)

    # archive path traversal and symlink rejection
    def archive_with(member_name: str, member_kind: str = "file") -> pathlib.Path:
        base = td / f"evil-{member_kind}-{abs(hash(member_name))}"
        base.mkdir(parents=True, exist_ok=True)
        tar = base / "evil.tar.gz"
        with tarfile.open(tar, "w:gz") as tf:
            if member_kind == "file":
                payload = b"pwned\n"
                ti = tarfile.TarInfo(member_name)
                ti.size = len(payload)
                import io
                tf.addfile(ti, io.BytesIO(payload))
            else:
                ti = tarfile.TarInfo(member_name)
                ti.type = tarfile.SYMTYPE
                ti.linkname = "/etc/passwd"
                tf.addfile(ti)
        return tar

    for label, mname, kind in [
        ("traversal", "../escaped.txt", "file"),
        ("absolute", "/tmp/escaped_aegir.txt", "file"),
        ("symlink", "evil/link", "symlink"),
    ]:
        arc = archive_with(mname, kind)
        rdir = td / f"evilreg-{label}"
        (rdir / "index").mkdir(parents=True, exist_ok=True)
        (rdir / "pkg").mkdir(parents=True, exist_ok=True)
        shutil.copy(arc, rdir / "pkg" / "evil.tar.gz")
        write(rdir / "index" / "evil.toml",
              '[[version]]\nversion = "0.1.0"\nurl = "pkg/evil.tar.gz"\n'
              f'sha256 = "{sha(rdir / "pkg/evil.tar.gz")}"\n')
        eapp = rdir / "app"
        write(eapp / "lang.toml",
              'name = "e"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
              f'[dependencies]\nevil = {{ registry = "file://{rdir}", version = "*" }}\n')
        write(eapp / "main.agr", "i32 main() { return 0; }\n")
        r = run([LANG, "build"], cwd=eapp)
        escaped = (eapp.parent / "escaped.txt").exists() or pathlib.Path("/tmp/escaped_aegir.txt").exists()
        check(f"registry_archive_{label}_rejected",
              r.returncode == 1 and "E0346" in r.stderr and not escaped,
              r.stderr + (" escaped!" if escaped else ""))
        if pathlib.Path("/tmp/escaped_aegir.txt").exists():
            pathlib.Path("/tmp/escaped_aegir.txt").unlink()

    # signature verification (Ed25519 through openssl)
    if shutil.which("openssl") is None:
        check("registry_signature_supported", True)
    else:
        sec = td / "sig"
        sec.mkdir(parents=True, exist_ok=True)
        key = sec / "priv.pem"
        pub = sec / "pub.pem"
        r0 = run(["openssl", "genpkey", "-algorithm", "ED25519", "-out", str(key)])
        r1 = run(["openssl", "pkey", "-in", str(key), "-pubout", "-out", str(pub)])
        check("registry_signature_keygen",
              r0.returncode == 0 and r1.returncode == 0, r0.stderr + r1.stderr)
        # build a single-version signed registry
        src = sec / "src"
        write(src / "lang.toml", 'name = "signed"\nversion = "0.5.0"\n')
        write(src / "lib.agr", "pub i32 signed_val() { return 7; }\n")
        regs = sec / "registry"
        (regs / "index").mkdir(parents=True, exist_ok=True)
        (regs / "pkg").mkdir(parents=True, exist_ok=True)
        tar = regs / "pkg" / "signed-0.5.0.tar.gz"
        with tarfile.open(tar, "w:gz") as tf:
            tf.add(src, arcname="signed-0.5.0")
        digest = sha(tar)
        sigfile = sec / "sig.bin"
        r2 = run(["openssl", "pkeyutl", "-sign", "-inkey", str(key), "-rawin",
                  "-in", str(tar), "-out", str(sigfile)])
        sighex = sigfile.read_bytes().hex() if sigfile.is_file() else ""
        write(regs / "index" / "signed.toml",
              '[[version]]\nversion = "0.5.0"\nurl = "pkg/signed-0.5.0.tar.gz"\n'
              f'sha256 = "{digest}"\nsignature = "{sighex}"\n')
        sapp = sec / "app"
        write(sapp / "lang.toml",
              'name = "sa"\nversion = "0.1.0"\nentry = "main.agr"\n'
              'registry_key = "pub.pem"\n\n'
              f'[dependencies]\nsigned = {{ registry = "file://{regs}", version = "*" }}\n')
        shutil.copy(pub, sapp / "pub.pem")
        write(sapp / "main.agr",
              "import lib;\ni32 main() { print_i32(signed_val()); print_nl(); return 0; }\n")
        r = run([LANG, "build"], cwd=sapp)
        check("registry_signature_valid",
              r.returncode == 0 and r2.returncode == 0, r.stderr + r2.stderr)
        if r.returncode == 0:
            check("registry_signature_output",
                  run([str(sapp / "build/release/main")]).stdout == "7\n")
        # corrupt signature and fresh app/cache
        badsig = sec / "badsig"
        bad_prefix = "00" if sighex[:2] != "00" else "01"
        write(badsig / "index" / "signed.toml",
              '[[version]]\nversion = "0.5.0"\nurl = "pkg/signed-0.5.0.tar.gz"\n'
              f'sha256 = "{digest}"\nsignature = "{bad_prefix}{sighex[2:]}"\n')
        shutil.copytree(regs / "pkg", badsig / "pkg")
        bapp = sec / "bapp"
        write(bapp / "lang.toml",
              'name = "sb"\nversion = "0.1.0"\nentry = "main.agr"\n'
              'registry_key = "pub.pem"\n\n'
              f'[dependencies]\nsigned = {{ registry = "file://{badsig}", version = "*" }}\n')
        shutil.copy(pub, bapp / "pub.pem")
        write(bapp / "main.agr", "i32 main() { return 0; }\n")
        r = run([LANG, "build"], cwd=bapp)
        check("registry_signature_invalid",
              r.returncode == 1 and "E0346" in r.stderr and "signature" in r.stderr,
              r.stderr)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="aegir-p3-") as tdname:
        td = pathlib.Path(tdname)
        test_artifacts(td)
        test_privacy_interfaces(td)
        test_trait_interfaces_mono(td)
        test_reference_storage_pkg(td)
        test_generic_handle_interfaces(td)
        test_parallel_determinism(td)
        test_git(td)
        test_registry(td)
    print(f"{PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
