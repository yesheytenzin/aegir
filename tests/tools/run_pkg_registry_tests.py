#!/usr/bin/env python3
"""Hosted registry protocol tests: strict index metadata, cache integrity,
refresh/rollback, token auth, custom CA TLS verification, redirect scheme
policy, vendor/offline/audit, and deterministic lockfiles.

The TLS fixture is an ephemeral localhost HTTPS server; no external network is
used. Tests fall back to file:// protocol coverage when curl/openssl or
loopback TLS setup is unavailable.
"""

from __future__ import annotations

import hashlib
import http.server
import json
import os
import pathlib
import shutil
import ssl
import subprocess
import sys
import tarfile
import tempfile
import threading
import time

LANG = str(pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "build/release/aegir").resolve())
PASS = 0
FAIL = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"PASS reg/{name}")
    else:
        FAIL += 1
        print(f"FAIL reg/{name}{': ' + detail if detail else ''}")


def run(args, cwd=None, env=None, timeout=60):
    e = os.environ.copy()
    for k in ("AEGIR_REGISTRY_TOKEN", "AEGIR_REGISTRY_TOKEN_FILE",
              "AEGIR_REGISTRY_CA_FILE", "AEGIR_REGISTRY_KEY"):
        e.pop(k, None)
    if env:
        e.update(env)
    return subprocess.run(args, cwd=cwd, env=e, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True, timeout=timeout)


def write(path: pathlib.Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def sha(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def make_registry(root: pathlib.Path, name: str, version: str, value: int,
                  extra_index: str = "", yanked: bool = False) -> pathlib.Path:
    reg = root / "registry"
    (reg / "index").mkdir(parents=True, exist_ok=True)
    (reg / "pkg").mkdir(parents=True, exist_ok=True)
    src = root / f"arc-{name}-{version}"
    write(src / "lang.toml", f'name = "{name}"\nversion = "{version}"\n')
    write(src / "lib.agr", f"pub i32 reg_value() {{ return {value}; }}\n")
    tar = reg / "pkg" / f"{name}-{version}.tar.gz"
    with tarfile.open(tar, "w:gz") as tf:
        tf.add(src, arcname=f"{name}-{version}")
    lines = []
    if extra_index:
        lines.append(extra_index.rstrip("\n"))
        lines.append("")
    lines += [
        "[[version]]",
        f'version = "{version}"',
        f'url = "pkg/{name}-{version}.tar.gz"',
        f'sha256 = "{sha(tar)}"',
    ]
    if yanked:
        lines.append("yanked = true")
    lines.append("")
    write(reg / "index" / f"{name}.toml", "\n".join(lines))
    return reg


def make_app(root: pathlib.Path, reg_url: str, name: str = "app",
             version_req: str = "*") -> pathlib.Path:
    app = root / name
    write(app / "lang.toml",
          f'name = "{name}"\nversion = "0.1.0"\nentry = "main.agr"\n\n'
          f'[dependencies]\nrlib = {{ registry = "{reg_url}", version = "{version_req}" }}\n')
    write(app / "main.agr",
          "import lib;\n\ni32 main() {\n    print_i32(reg_value());\n"
          "    print_nl();\n    return 0;\n}\n")
    return app


def find_index_cache(app: pathlib.Path) -> pathlib.Path | None:
    base = app / "build" / "deps" / "registry"
    if not base.is_dir():
        return None
    for p in sorted(base.rglob("*")):
        if p.is_file() and "/index/" in p.as_posix() and not p.name.endswith(".sha256"):
            return p
    return None


class RegistryServer:
    def __init__(self, root: pathlib.Path, prefix: str, token: str | None):
        self.root = root
        self.prefix = prefix.rstrip("/")
        self.token = token
        self.requests: list[dict] = []
        self.force_redirect: str | None = None
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                pass

            def do_GET(self):
                outer.requests.append({
                    "path": self.path,
                    "auth": self.headers.get("Authorization"),
                })
                if outer.force_redirect is not None and \
                        self.path.startswith(outer.prefix + "/redirect"):
                    self.send_response(302)
                    self.send_header("Location", outer.force_redirect)
                    self.end_headers()
                    return
                if outer.token is not None:
                    if self.headers.get("Authorization") != f"Bearer {outer.token}":
                        self.send_response(401)
                        self.send_header("Content-Length", "0")
                        self.end_headers()
                        return
                if not self.path.startswith(outer.prefix + "/"):
                    self.send_response(404)
                    self.end_headers()
                    return
                rel = self.path[len(outer.prefix) + 1:]
                if ".." in rel.split("/") or rel.startswith("/"):
                    self.send_response(400)
                    self.end_headers()
                    return
                target = outer.root / rel
                if not target.is_file():
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                data = target.read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

        class QuietServer(http.server.ThreadingHTTPServer):
            def handle_error(self, request, client_address):
                pass

        self.httpd = QuietServer(("127.0.0.1", 0), Handler)
        self.port = self.httpd.server_address[1]
        self.thread: threading.Thread | None = None

    def enable_tls(self, cert: pathlib.Path, key: pathlib.Path) -> None:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(str(cert), str(key))
        self.httpd.socket = ctx.wrap_socket(self.httpd.socket, server_side=True)
        self.thread = threading.Thread(target=self.httpd.serve_forever,
                                       daemon=True)
        self.thread.start()

    def close(self) -> None:
        self.httpd.shutdown()
        self.httpd.server_close()
        if self.thread:
            self.thread.join(timeout=5)


def make_tls_cert(td: pathlib.Path):
    cert = td / "cert.pem"
    key = td / "key.pem"
    r = run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
             "-keyout", str(key), "-out", str(cert), "-days", "1",
             "-subj", "/CN=127.0.0.1",
             "-addext", "subjectAltName=IP:127.0.0.1",
             "-addext", "basicConstraints=critical,CA:TRUE"])
    if r.returncode != 0 or not cert.is_file() or not key.is_file():
        return None, None, r.stderr
    return cert, key, ""


def run_file_protocol_tests(td: pathlib.Path) -> None:
    reg = make_registry(td / "file", "rlib", "1.0.0", 21,
                        extra_index='schema = 1\nname = "rlib"')
    regurl = f"file://{reg}"
    app = make_app(td / "file", regurl)
    r = run([LANG, "build"], cwd=app)
    check("file_schema_name_build", r.returncode == 0, r.stderr)
    if r.returncode == 0:
        check("file_schema_name_output",
              run([str(app / "build/release/main")]).stdout == "21\n")

    # Reject unsupported schema/name and malformed hashes/signatures/fields.
    def strict_case(name: str, index_text: str) -> None:
        base = td / f"strict_{name}"
        rroot = base / "reg"
        (rroot / "index").mkdir(parents=True)
        (rroot / "pkg").mkdir(parents=True)
        src = base / "src"
        write(src / "lang.toml", 'name = "rlib"\nversion = "1.0.0"\n')
        write(src / "lib.agr", "pub i32 reg_value() { return 1; }\n")
        tar = rroot / "pkg" / "rlib-1.0.0.tar.gz"
        with tarfile.open(tar, "w:gz") as tf:
            tf.add(src, arcname="rlib-1.0.0")
        digest = sha(tar)
        body = index_text.replace("@SHA@", digest)
        write(rroot / "index" / "rlib.toml", body)
        app2 = make_app(base, f"file://{rroot}")
        r2 = run([LANG, "build"], cwd=app2)
        check(f"index_{name}_rejected",
              r2.returncode == 1 and "E0346" in r2.stderr
              and not (app2 / "lang.lock").exists(), r2.stderr)

    good = ('[[version]]\nversion = "1.0.0"\nurl = "pkg/rlib-1.0.0.tar.gz"\n'
            'sha256 = "@SHA@"\n')
    strict_case("schema2", 'schema = 2\n\n' + good)
    strict_case("name_mismatch", 'name = "other"\n\n' + good)
    strict_case("unknown_top", 'mystery = 1\n\n' + good)
    strict_case("unknown_version",
                '[[version]]\nversion = "1.0.0"\nurl = "pkg/rlib-1.0.0.tar.gz"\n'
                'sha256 = "@SHA@"\nplatform = "linux"\n')
    # Upper-case digest must be rejected by lower-hex validation.
    base = td / "strict_upper"
    rroot = base / "reg"
    (rroot / "index").mkdir(parents=True)
    (rroot / "pkg").mkdir(parents=True)
    src = base / "src"
    write(src / "lang.toml", 'name = "rlib"\nversion = "1.0.0"\n')
    write(src / "lib.agr", "pub i32 reg_value() { return 1; }\n")
    tar = rroot / "pkg" / "rlib-1.0.0.tar.gz"
    with tarfile.open(tar, "w:gz") as tf:
        tf.add(src, arcname="rlib-1.0.0")
    write(rroot / "index" / "rlib.toml",
          '[[version]]\nversion = "1.0.0"\nurl = "pkg/rlib-1.0.0.tar.gz"\n'
          f'sha256 = "{sha(tar).upper()}"\n')
    app_u = make_app(base, f"file://{rroot}")
    r = run([LANG, "build"], cwd=app_u)
    check("index_uppercase_sha_rejected", r.returncode == 1 and "E0346" in r.stderr,
          r.stderr)
    strict_case("bad_signature",
                '[[version]]\nversion = "1.0.0"\nurl = "pkg/rlib-1.0.0.tar.gz"\n'
                'sha256 = "@SHA@"\nsignature = "zz"\n')
    strict_case("duplicate_sha_field",
                '[[version]]\nversion = "1.0.0"\nurl = "pkg/rlib-1.0.0.tar.gz"\n'
                'sha256 = "@SHA@"\nsha256 = "@SHA@"\n')
    strict_case("url_traversal",
                '[[version]]\nversion = "1.0.0"\nurl = "pkg/../secret.tar.gz"\n'
                'sha256 = "@SHA@"\n')

    # Cached index integrity: sidecar mismatch triggers online refresh; offline
    # extracted sources verify the locked tree hash below.
    app_c = make_app(td / "file", regurl, "cacheapp")
    r = run([LANG, "build"], cwd=app_c)
    check("cache_build_initial", r.returncode == 0, r.stderr)
    idx = find_index_cache(app_c)
    check("index_cache_present", idx is not None)
    if idx is not None:
        raw = idx.read_bytes()
        idx.write_bytes(raw + b"\n# tampered\n")
        # Online use detects the sidecar mismatch and refreshes the index.
        r = run([LANG, "build"], cwd=app_c)
        check("index_cache_tamper_online_repaired",
              r.returncode == 0 and find_index_cache(app_c) is not None,
              r.stderr)
        check("index_cache_tamper_content_restored",
              find_index_cache(app_c).read_bytes() == raw)
        # Offline builds from cached extracted sources verify the locked tree
        # hash, so tampering the source cache is a hard error.
        srcs = [p for p in (app_c / "build/deps/registry").rglob("lib.agr")
                if "/src/" in p.as_posix()]
        check("source_cache_present", len(srcs) == 1, str(srcs))
        if srcs:
            srcs[0].write_text("pub i32 reg_value() { return 999; }\n")
            shutil.rmtree(app_c / "build/release", ignore_errors=True)
            r = run([LANG, "build", "--offline"], cwd=app_c)
            check("source_cache_tamper_offline_rejected",
                  r.returncode == 1 and "E0346" in r.stderr
                  and "hash verification" in r.stderr, r.stderr)

    # Failed `aegir update` keeps the existing lock untouched (rollback).
    app_r = make_app(td / "file", regurl, "rollback")
    r = run([LANG, "build"], cwd=app_r)
    check("rollback_initial_build", r.returncode == 0, r.stderr)
    lock_before = (app_r / "lang.lock").read_bytes()
    idxp = reg / "index" / "rlib.toml"
    old_index = idxp.read_text()
    # Bump the semantic version and corrupt the digest so resolution fails
    # after refresh; the lock must remain unchanged.
    lines = old_index.splitlines()
    for i, line in enumerate(lines):
        if line.startswith("version = "):
            lines[i] = 'version = "1.1.0"'
        if line.startswith("sha256 = "):
            lines[i] = 'sha256 = "' + "0" * 64 + '"'
    idxp.write_text("\n".join(lines) + "\n")
    r = run([LANG, "update"], cwd=app_r)
    check("update_checksum_failure",
          r.returncode == 1 and "E0346" in r.stderr, r.stderr)
    check("update_failure_lock_unchanged",
          (app_r / "lang.lock").read_bytes() == lock_before)
    idxp.write_text(old_index)
    r = run([LANG, "update"], cwd=app_r)
    check("update_recovers_after_bad_index", r.returncode == 0, r.stderr)


def run_shared_dependency_tests(td: pathlib.Path) -> None:
    """Many packages requiring one registry package with different ranges."""
    base = td / "shared"
    index = ""
    for version, value in (("1.1.0", 11), ("1.10.0", 110), ("1.30.0", 130)):
        reg = make_registry(base, "rlib", version, value, extra_index=index)
        index = (reg / "index" / "rlib.toml").read_text()

    def build(name: str, ranges: list[str]):
        app = base / name
        deps = []
        body = []
        for i, req in enumerate(ranges):
            write(app / f"p{i}" / "lang.toml",
                  f'name = "p{i}"\nversion = "1.0.0"\n\n[dependencies]\n'
                  f'rlib = {{ registry = "file://{reg}", version = "{req}" }}\n')
            write(app / f"p{i}" / f"m{i}.agr",
                  f"import lib;\n\npub i32 v{i}() {{ return reg_value(); }}\n")
            deps.append(f'p{i} = {{ path = "p{i}" }}\n')
            body.append(f"import m{i};\n")
        write(app / "lang.toml", f'name = "{name}"\nversion = "0.1.0"\n'
              'entry = "main.agr"\n\n[dependencies]\n' + "".join(deps))
        write(app / "main.agr", "".join(body) + "\ni32 main() {\n"
              f"    print_i32(v{len(ranges) - 1}()); print_nl();\n"
              "    return 0;\n}\n")
        r = run([LANG, "build"], cwd=app)
        out = ""
        if r.returncode == 0:
            out = run([str(app / "build/release/main")]).stdout
        return r, out

    r, out = build("many", [f">=1.0.0, <{i}.0.0" for i in range(20, 34)])
    check("shared_dep_many_ranges", out == "130\n", r.stderr)
    r, out = build("narrowing", ["<1.20.0", "<1.30.0", "<1.2.0"])
    check("shared_dep_narrowing_ranges", out == "11\n", r.stderr)
    r, out = build("conflict", [">=1.30.0", "<1.2.0"])
    check("shared_dep_conflict", r.returncode == 1 and "E0346" in r.stderr,
          r.stderr)
    r, out = build("long", [f"<{i}.0.0-{'x' * 40}" for i in range(20, 30)])
    check("shared_dep_ranges_too_long",
          r.returncode == 1 and "too long" in r.stderr, r.stderr)


def run_tls_auth_tests(td: pathlib.Path) -> None:
    if shutil.which("curl") is None or shutil.which("openssl") is None:
        check("tls_fixture_available", True)
        return
    cert, key, err = make_tls_cert(td)
    if cert is None:
        check("tls_fixture_cert", False, err[:200])
        return
    check("tls_fixture_cert", True)
    token = "s3cr3t-registry-token"
    reg = make_registry(td / "tls", "rlib", "1.0.0", 33,
                        extra_index='schema = 1\nname = "rlib"')
    try:
        srv = RegistryServer(reg, "/repo", token)
        srv.enable_tls(cert, key)
    except Exception as exc:
        check("tls_fixture_server", False, str(exc))
        return
    check("tls_fixture_server", True)
    url = f"https://127.0.0.1:{srv.port}/repo"
    try:
        # Untrusted self-signed cert must fail without the configured CA.
        app_no_ca = make_app(td / "tls", url, "app_noca")
        r = run([LANG, "build"], cwd=app_no_ca,
                env={"AEGIR_REGISTRY_TOKEN": token})
        check("tls_untrusted_rejected",
              r.returncode == 1 and "E0346" in r.stderr
              and not (app_no_ca / "lang.lock").exists(), r.stderr)
        check("tls_no_token_leak",
              token not in r.stderr and token not in r.stdout)

        # Missing/wrong auth with trusted CA fails hard and leaves no lock or
        # temporary archive fragments.
        app_bad_auth = make_app(td / "tls", url, "app_badauth")
        r = run([LANG, "build"], cwd=app_bad_auth,
                env={"AEGIR_REGISTRY_CA_FILE": str(cert)})
        check("auth_missing_rejected",
              r.returncode == 1 and "E0346" in r.stderr
              and not (app_bad_auth / "lang.lock").exists(), r.stderr)
        leftovers = [p for p in (app_bad_auth / "build").rglob("*")
                     if p.is_file() and ".tmp." in p.name] \
            if (app_bad_auth / "build").is_dir() else []
        check("auth_failure_no_temp_leftovers", not leftovers, str(leftovers))

        # Correct CA + bearer token from environment succeeds end-to-end.
        app = make_app(td / "tls", url, "app")
        env = {"AEGIR_REGISTRY_CA_FILE": str(cert),
               "AEGIR_REGISTRY_TOKEN": token}
        r = run([LANG, "build", "-j2"], cwd=app, env=env)
        check("tls_auth_build", r.returncode == 0, r.stderr)
        if r.returncode == 0:
            check("tls_auth_output", run([str(app / "build/release/main")]).stdout == "33\n")
            lock1 = (app / "lang.lock").read_text()
            check("tls_auth_lock_shape",
                  'source = "registry"' in lock1 and 'checksum = "' in lock1
                  and 'version = "1.0.0"' in lock1, lock1)
            check("auth_header_sent",
                  any(q["auth"] == f"Bearer {token}" for q in srv.requests),
                  str(srv.requests[:3]))
            # vendor/offline/audit integration
            r = run([LANG, "vendor", "--json"], cwd=app, env=env)
            check("tls_vendor",
                  r.returncode == 0 and
                  json.loads(r.stdout).get("vendored") == 1,
                  r.stdout + r.stderr)
            r = run([LANG, "audit", "--offline", "--json"], cwd=app)
            check("tls_audit_offline",
                  r.returncode == 0 and json.loads(r.stdout)["ok"] is True,
                  r.stdout + r.stderr)
            shutil.rmtree(app / "build")
            r = run([LANG, "build", "--offline", "--no-cache", "-o", str(app / "off")],
                    cwd=app)
            check("tls_offline_vendor_build",
                  r.returncode == 0 and run([str(app / "off")]).stdout == "33\n",
                  r.stderr)

        # Bearer token file (with trailing newline) works too.
        tokfile = td / "token.txt"
        tokfile.write_text(token + "\n")
        app_tf = make_app(td / "tls", url, "app_tokenfile")
        r = run([LANG, "build"], cwd=app_tf,
                env={"AEGIR_REGISTRY_CA_FILE": str(cert),
                     "AEGIR_REGISTRY_TOKEN_FILE": str(tokfile)})
        check("auth_token_file_build", r.returncode == 0, r.stderr)
        # Symlinked token file is rejected.
        link = td / "token-link.txt"
        link.symlink_to(tokfile)
        app_tl = make_app(td / "tls", url, "app_tokenlink")
        r = run([LANG, "build"], cwd=app_tl,
                env={"AEGIR_REGISTRY_CA_FILE": str(cert),
                     "AEGIR_REGISTRY_TOKEN_FILE": str(link)})
        check("auth_token_file_symlink_rejected",
              r.returncode == 1 and "E0346" in r.stderr, r.stderr)
        # Malformed token (newline injection) is rejected without fetching.
        app_ti = make_app(td / "tls", url, "app_tokeninject")
        r = run([LANG, "build"], cwd=app_ti,
                env={"AEGIR_REGISTRY_CA_FILE": str(cert),
                     "AEGIR_REGISTRY_TOKEN": token + "\nX-Evil: 1"})
        check("auth_token_injection_rejected",
              r.returncode == 1 and "E0346" in r.stderr
              and "invalid characters" in r.stderr, r.stderr)

        # Redirect to an insecure scheme is refused by curl policy.
        srv.force_redirect = f"http://127.0.0.1:{srv.port}/repo/index/rlib.toml"
        # Use redirect path by pointing registry base at /repo/redirect.
        app_red = make_app(td / "tls", f"https://127.0.0.1:{srv.port}/repo/redirect",
                           "app_redirect")
        r = run([LANG, "build"], cwd=app_red,
                env={"AEGIR_REGISTRY_CA_FILE": str(cert),
                     "AEGIR_REGISTRY_TOKEN": token})
        check("tls_insecure_redirect_rejected",
              r.returncode == 1 and "E0346" in r.stderr
              and not (app_red / "lang.lock").exists(), r.stderr)
        srv.force_redirect = None

        # Deterministic lockfile across clean app/cache states.
        app2 = make_app(td / "tls", url, "app2")
        r2 = run([LANG, "build"], cwd=app2, env=env)
        check("tls_second_build", r2.returncode == 0, r2.stderr)
        if r.returncode == 0 and r2.returncode == 0:
            check("tls_lock_deterministic",
                  (app / "lang.lock").read_bytes() == (app2 / "lang.lock").read_bytes())
    finally:
        srv.close()


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="aegir-reg-") as tdname:
        td = pathlib.Path(tdname)
        run_file_protocol_tests(td)
        run_shared_dependency_tests(td)
        run_tls_auth_tests(td)
    print(f"{PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
