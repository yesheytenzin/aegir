#!/usr/bin/env python3
"""LSP JSON-RPC transcript, UTF-16, diagnostics parity, and robustness tests."""
from __future__ import annotations

import json
import os
import pathlib
import select
import subprocess
import sys
import tempfile

LANG = str(pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "build/release/aegir").resolve())
PASS = 0
FAIL = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"PASS lsp/{name}")
    else:
        FAIL += 1
        print(f"FAIL lsp/{name}{': ' + detail if detail else ''}")


class Client:
    def __init__(self, lang: str, logpath: str):
        env = os.environ.copy()
        env["LANG_LSP_LOG"] = logpath
        self.proc = subprocess.Popen(
            [lang, "lsp", "--stdio"], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        self.buf = bytearray()
        self.next_id = 1
        self.notifications: list[dict] = []

    def send_raw(self, data: bytes) -> None:
        assert self.proc.stdin is not None
        self.proc.stdin.write(data)
        self.proc.stdin.flush()

    def send(self, obj: dict) -> None:
        body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_raw(b"Content-Length: %d\r\n\r\n" % len(body) + body)

    def _fill(self, timeout: float = 10.0) -> bool:
        assert self.proc.stdout is not None
        r, _, _ = select.select([self.proc.stdout], [], [], timeout)
        if not r:
            return False
        chunk = os.read(self.proc.stdout.fileno(), 65536)
        if not chunk:
            return False
        self.buf.extend(chunk)
        return True

    def read_message(self, timeout: float = 10.0) -> dict | None:
        while True:
            idx = self.buf.find(b"\r\n\r\n")
            if idx >= 0:
                header = bytes(self.buf[:idx]).decode("ascii", "replace")
                length = None
                for line in header.split("\r\n"):
                    if line.lower().startswith("content-length:"):
                        length = int(line.split(":", 1)[1].strip())
                if length is None:
                    raise RuntimeError(f"bad LSP header: {header!r}")
                total = idx + 4 + length
                while len(self.buf) < total:
                    if not self._fill(timeout):
                        return None
                body = bytes(self.buf[idx + 4:total])
                del self.buf[:total]
                return json.loads(body.decode("utf-8"))
            if not self._fill(timeout):
                return None

    def request(self, method: str, params=None, rid=None):
        if rid is None:
            rid = self.next_id
            self.next_id += 1
        msg = {"jsonrpc": "2.0", "id": rid, "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)
        while True:
            m = self.read_message()
            if m is None:
                raise RuntimeError(f"no response for {method}")
            if "id" in m and m["id"] == rid:
                return m
            self.notifications.append(m)

    def notify(self, method: str, params=None):
        msg = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)

    def wait_notification(self, method: str, pred=None):
        for i, m in enumerate(self.notifications):
            if m.get("method") == method and (pred is None or pred(m)):
                return self.notifications.pop(i)
        while True:
            m = self.read_message()
            if m is None:
                return None
            if m.get("method") == method and (pred is None or pred(m)):
                return m
            self.notifications.append(m)


def utf16_col(text: str, byte_col_0: int) -> int:
    pre = text.encode("utf-8")[:byte_col_0].decode("utf-8", "replace")
    return len(pre.encode("utf-16-le")) // 2


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="aegir-lsp-") as tdname:
        td = pathlib.Path(tdname)
        log_path = td / "lsp.log"
        c = Client(LANG, str(log_path))

        # 1. initialize/shutdown lifecycle and capabilities.
        resp = c.request("initialize", {"rootUri": f"file://{td}", "capabilities": {}})
        caps = resp.get("result", {}).get("capabilities", {})
        check("initialize-capabilities", all(k in caps for k in [
            "textDocumentSync", "hoverProvider", "definitionProvider",
            "declarationProvider", "completionProvider",
            "documentSymbolProvider", "workspaceSymbolProvider",
            "documentFormattingProvider", "codeActionProvider",
        ]), repr(resp))
        c.notify("initialized", {})

        # 2. didOpen valid document -> empty publishDiagnostics.
        valid_uri = f"file://{td}/valid.agr"
        valid_text = (
            "i32 add(i32 x, i32 y) {\n"
            "    return x + y;\n"
            "}\n"
            "i32 main() {\n"
            "    i32 r = add(2, 3);\n"
            "    str s = \"😀😀\";\n"
            "    i32 u = add(r, 1);\n"
            "    print_i32(u);\n"
            "    print_nl();\n"
            "    return 0;\n"
            "}\n"
        )
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": valid_uri, "languageId": "aegir", "version": 1,
            "text": valid_text,
        }})
        note = c.wait_notification("textDocument/publishDiagnostics")
        check("didopen-clean-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))

        # 2b. A library file needs no main; other errors are still reported,
        # and `//` lines above a declaration are its hover documentation.
        lib_uri = f"file://{td}/library.agr"
        lib_text = (
            "// Doubles a number.\n"
            "pub i32 twice(i32 x) { return x + x; }\n"
            "pub i32 four(i32 x) { return twice(twice(x)); }\n"
        )
        for name, text, codes in (
            ("library-without-main", lib_text, []),
            ("library-type-error", "pub i32 f() { return true; }\n", None),
            ("library-bad-main", "void main() {}\n", ["E0315"]),
        ):
            c.notify("textDocument/didOpen", {"textDocument": {
                "uri": lib_uri, "languageId": "aegir", "version": 1,
                "text": text,
            }})
            note = c.wait_notification("textDocument/publishDiagnostics",
                                       lambda m: m["params"]["uri"] == lib_uri)
            got = [d["code"] for d in note["params"]["diagnostics"]] if note else None
            check(name, bool(got) and got != ["E0315"] if codes is None
                  else got == codes, repr(note))
            if name == "library-without-main":
                r = c.request("textDocument/hover", {
                    "textDocument": {"uri": lib_uri},
                    "position": {"line": 2, "character": lib_text.splitlines()[2].index("twice") + 1},
                })
                hv = (r.get("result") or {}).get("contents", {}).get("value", "")
                check("hover-line-comment-doc", "Doubles a number." in hv, repr(r))
        c.notify("textDocument/didClose", {"textDocument": {"uri": lib_uri}})
        c.wait_notification("textDocument/publishDiagnostics",
                            lambda m: m["params"]["uri"] == lib_uri)

        # 3. hover on call (signature/doc) and local; definition of call.
        line5 = valid_text.splitlines()[4]
        add_col = line5.index("add")  # ASCII prefix before call
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": valid_uri},
            "position": {"line": 4, "character": add_col + 1},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-call-signature", "add" in hv and "i32" in hv, repr(r))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": valid_uri},
            "position": {"line": 4, "character": line5.index("r =")},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-local", "local `r`" in hv and "i32" in hv, repr(r))

        # UTF-16 position: call `add` on line 6 after a line with emoji does
        # not test same-line surrogate; test same-line by referencing r in a
        # statement after the emoji string on line 5.
        line6 = valid_text.splitlines()[6]
        u_col = line6.index("u")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": valid_uri},
            "position": {"line": 6, "character": u_col},
        })
        check("hover-after-unicode-line", (r.get("result") or {}).get("contents", {}).get("value", "").find("u") >= 0, repr(r))
        line4 = valid_text.splitlines()[3]
        # definition on `add` call.
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": valid_uri},
            "position": {"line": 4, "character": add_col},
        })
        res = r.get("result")
        check("definition-call", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == 0
              and res.get("range", {}).get("start", {}).get("character") == 4,
              repr(r))
        r = c.request("textDocument/declaration", {
            "textDocument": {"uri": valid_uri},
            "position": {"line": 4, "character": add_col},
        })
        check("declaration-call", isinstance(r.get("result"), dict)
              and r["result"]["range"]["start"]["line"] == 0, repr(r))

        # 4. completion, documentSymbol, workspace/symbol.
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": valid_uri},
            "position": {"line": 7, "character": 4},
        })
        items = (r.get("result") or {}).get("items", [])
        labels = {it.get("label") for it in items}
        check("completion-items", len(items) > 0 and
              ("main" in labels or "print_i32" in labels or "if" in labels),
              f"labels={sorted(labels)[:20]}")
        r = c.request("textDocument/documentSymbol", {
            "textDocument": {"uri": valid_uri}})
        syms = r.get("result")
        names = [s.get("name") for s in syms] if isinstance(syms, list) else []
        check("document-symbols", {"add", "main"}.issubset(set(names)), repr(names))
        r = c.request("workspace/symbol", {"query": "ad"})
        ws = r.get("result")
        wnames = [s.get("name") for s in ws] if isinstance(ws, list) else []
        check("workspace-symbols", "add" in wnames, repr(wnames))

        # 4b. float types/literals hover and completion.
        float_uri = f"file://{td}/float.agr"
        float_text = (
            "i32 main() {\n"
            "    f32 v = 1.5e2;\n"
            "    print_f32(v);\n"
            "    return 0;\n"
            "}\n"
        )
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": float_uri, "languageId": "aegir", "version": 1,
            "text": float_text,
        }})
        fnote = c.wait_notification(
            "textDocument/publishDiagnostics",
            lambda m: m["params"]["uri"] == float_uri)
        check("float-didopen-clean", fnote is not None
              and fnote["params"]["diagnostics"] == [], repr(fnote))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": float_uri},
            "position": {"line": 1, "character": 8},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-float-local", "local `v`" in hv and "f32" in hv, repr(r))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": float_uri},
            "position": {"line": 1, "character": 13},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-float-literal", "f32" in hv, repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": float_uri},
            "position": {"line": 2, "character": 4},
        })
        fitems = (r.get("result") or {}).get("items", [])
        flabels = {it.get("label") for it in fitems}
        check("completion-float-types", {"f32", "f64"}.issubset(flabels),
              f"labels={sorted(flabels)[:20]}")

        # 5. formatting: unformatted -> edit; formatted -> []; parse error -> [].
        unfmt = "i32 main(){i32 x=1;return x;}\n"
        fmt_uri = f"file://{td}/fmt.agr"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": fmt_uri, "languageId": "aegir", "version": 1, "text": unfmt}})
        c.wait_notification("textDocument/publishDiagnostics")
        r = c.request("textDocument/formatting", {
            "textDocument": {"uri": fmt_uri},
            "options": {"tabSize": 4, "insertSpaces": True}})
        edits = r.get("result")
        formatted = unfmt
        if isinstance(edits, list) and len(edits) == 1:
            ed = edits[0]
            if (ed["range"]["start"]["line"] == 0
                    and ed["range"]["end"]["line"] == 0):
                formatted = (unfmt[:ed["range"]["start"]["character"]]
                             + ed["newText"]
                             + unfmt[ed["range"]["end"]["character"]:])
        fmt_proc = subprocess.run([LANG, "fmt", "--stdin"], input=unfmt,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  text=True)
        check("formatting-edit", isinstance(edits, list) and len(edits) >= 1
              and formatted == fmt_proc.stdout and "i32 main() {" in formatted,
              f"edits={edits!r} formatted={formatted!r}")
        c.notify("textDocument/didChange", {
            "textDocument": {"uri": fmt_uri, "version": 2},
            "contentChanges": [{"text": formatted}],
        })
        c.wait_notification("textDocument/publishDiagnostics")
        r = c.request("textDocument/formatting", {
            "textDocument": {"uri": fmt_uri},
            "options": {"tabSize": 4, "insertSpaces": True}})
        check("formatting-idempotent-empty", r.get("result") == [], repr(r))
        badfmt = "i32 main() { i32 x = ; }\n"
        bf_uri = f"file://{td}/badfmt.agr"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": bf_uri, "languageId": "aegir", "version": 1, "text": badfmt}})
        c.wait_notification("textDocument/publishDiagnostics")
        r = c.request("textDocument/formatting", {
            "textDocument": {"uri": bf_uri},
            "options": {"tabSize": 4, "insertSpaces": True}})
        check("formatting-parse-error-empty", r.get("result") == [], repr(r))

        # 5b. formatting honors the nearest lang.fmt.toml and ignores invalid
        #     configs (returns no edits instead of crashing).
        cfgdir = td / "fmtcfg"
        cfgdir.mkdir()
        cfg_file = cfgdir / "lang.fmt.toml"
        cfg_file.write_text("schema = 1\nline_width = 40\n", encoding="utf-8")
        wide_src = (
            "i32 main(){i32 very_long_name=111111+222222+333333+444444"
            "+555555+666666;return very_long_name;}\n")
        wide_uri = f"file://{cfgdir}/wide.agr"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": wide_uri, "languageId": "aegir", "version": 1,
            "text": wide_src}})
        c.wait_notification("textDocument/publishDiagnostics",
                            lambda m: m["params"]["uri"] == wide_uri)
        r = c.request("textDocument/formatting", {
            "textDocument": {"uri": wide_uri},
            "options": {"tabSize": 4, "insertSpaces": True}})
        edits = r.get("result")
        formatted_cfg = wide_src
        if isinstance(edits, list) and len(edits) == 1:
            ed = edits[0]
            if (ed["range"]["start"]["line"] == 0
                    and ed["range"]["end"]["line"] == 0):
                formatted_cfg = (
                    wide_src[:ed["range"]["start"]["character"]]
                    + ed["newText"]
                    + wide_src[ed["range"]["end"]["character"]:])
        cfg_proc = subprocess.run(
            [LANG, "fmt", "--config", str(cfg_file), "--stdin"],
            input=wide_src, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True)
        check("formatting-config-width",
              isinstance(edits, list) and len(edits) == 1
              and formatted_cfg == cfg_proc.stdout
              and max(len(l) for l in formatted_cfg.splitlines()) <= 44,
              f"edits={edits!r} formatted={formatted_cfg!r}")
        badcfgdir = td / "fmtbadcfg"
        badcfgdir.mkdir()
        (badcfgdir / "lang.fmt.toml").write_text(
            "schema = 2\n", encoding="utf-8")
        badcfg_uri = f"file://{badcfgdir}/badcfg.agr"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": badcfg_uri, "languageId": "aegir", "version": 1,
            "text": unfmt}})
        c.wait_notification("textDocument/publishDiagnostics",
                            lambda m: m["params"]["uri"] == badcfg_uri)
        r = c.request("textDocument/formatting", {
            "textDocument": {"uri": badcfg_uri},
            "options": {"tabSize": 4, "insertSpaces": True}})
        check("formatting-invalid-config-empty", r.get("result") == [], repr(r))

        # 5c. Recursive aggregates: clean diagnostics, hover, completion.
        rec_uri = f"file://{td}/recursive.agr"
        rec_text = (
            "struct Node {\n"
            "    i32 v;\n"
            "    Option[Node] next;\n"
            "}\n"
            "i32 main() {\n"
            "    Node n = Node { v: 3, next: Option[Node]::None };\n"
            "    print_i32(n.v);\n"
            "    print_nl();\n"
            "    return 0;\n"
            "}\n"
        )
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": rec_uri, "languageId": "aegir", "version": 1,
            "text": rec_text,
        }})
        rec_note = c.wait_notification(
            "textDocument/publishDiagnostics",
            lambda m: m["params"]["uri"] == rec_uri)
        check("recursive-didopen-clean", rec_note is not None
              and rec_note["params"]["diagnostics"] == [], repr(rec_note))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": rec_uri},
            "position": {"line": 5, "character": 9},
        })
        rv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-recursive-local", "local `n`" in rv and "Node" in rv,
              repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": rec_uri},
            "position": {"line": 6, "character": 4},
        })
        rlabels = {it.get("label")
                   for it in (r.get("result") or {}).get("items", [])}
        check("completion-recursive-types",
              {"Node", "Option"}.issubset(rlabels),
              f"labels={sorted(rlabels)[:20]}")

        # 6. diagnostics parity with aegir check --json on invalid source and
        #    UTF-16 positions with an astral character earlier on the line.
        bad_text = 'i32 main() { str s = "😀"; i32 x = true; return 0; }\n'
        bad_path = td / "bad.agr"
        bad_path.write_text(bad_text, encoding="utf-8")
        bad_uri = f"file://{bad_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": bad_uri, "languageId": "aegir", "version": 1,
            "text": bad_text,
        }})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == bad_uri)
        diags = note["params"]["diagnostics"] if note else []
        cp = subprocess.run([LANG, "check", str(bad_path), "--json"],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True)
        try:
            cd = json.loads(cp.stdout)["diagnostics"][0]
        except Exception:
            cd = None
        check("diagnostics-parity-code",
              len(diags) == 1 and cd is not None and diags[0]["code"] == cd["code"]
              and diags[0]["message"] == cd["message"], f"{diags} vs {cd}")
        # E0304 span points at `true`; check UTF-16 character offset.
        true_byte = len('i32 main() { str s = "😀"; i32 x = '.encode("utf-8"))
        want_u16 = utf16_col(bad_text, true_byte)
        check("diagnostics-utf16-range",
              len(diags) == 1 and diags[0]["range"]["start"]["line"] == 0
              and diags[0]["range"]["start"]["character"] == want_u16,
              f"got={diags[0]['range'] if diags else None} want_char={want_u16}")

        # 7. incremental didChange range fix -> empty diagnostics.
        # replace `true` with `1` in line 0
        start = len('i32 main() { str s = "😀"; i32 x = '.encode("utf-8"))
        end = start + len("true")
        line_text = bad_text.splitlines()[0]
        c.notify("textDocument/didChange", {
            "textDocument": {"uri": bad_uri, "version": 2},
            "contentChanges": [{
                "range": {"start": {"line": 0, "character": want_u16},
                          "end": {"line": 0, "character": want_u16 + 4}},
                "text": "1",
            }],
        })
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == bad_uri)
        check("incremental-change-clean",
              note is not None and note["params"]["diagnostics"] == [], repr(note))

        # 8. codeAction exposes structured lint fix (redundant cast).
        lint_text = "i32 main() {\n    i32 x = 3;\n    i32 y = x as i32;\n    return y;\n}\n"
        lint_uri = f"file://{td}/lint.agr"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": lint_uri, "languageId": "aegir", "version": 1,
            "text": lint_text}})
        c.wait_notification("textDocument/publishDiagnostics",
                            lambda m: m["params"]["uri"] == lint_uri)
        r = c.request("textDocument/codeAction", {
            "textDocument": {"uri": lint_uri},
            "range": {"start": {"line": 2, "character": 0},
                      "end": {"line": 2, "character": 10}},
            "context": {"diagnostics": []},
        })
        acts = r.get("result")
        check("code-action-lint-fix", isinstance(acts, list) and len(acts) >= 1
              and "W0104" in acts[0].get("title", ""), repr(r))

        # 9. didClose clears diagnostics; didSave re-analyzes.
        c.notify("textDocument/didClose", {"textDocument": {"uri": lint_uri}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == lint_uri)
        check("didclose-clears", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        c.notify("textDocument/didSave", {"textDocument": {"uri": valid_uri}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == valid_uri)
        check("didsave-reanalyzes", note is not None
              and note["params"]["diagnostics"] == [], repr(note))

        # 10. malformed/invalid requests do not crash or pollute stdout.
        c.send_raw(b"Content-Length: 6\r\n\r\n{bad!!")
        m = c.read_message()
        check("malformed-json-parse-error", m is not None
              and m.get("error", {}).get("code") == -32700, repr(m))
        r = c.request("unknown/method", {})
        check("unknown-method-error", r.get("error", {}).get("code") == -32601, repr(r))
        r = c.request("textDocument/hover", {})
        check("bad-params-error", r.get("error", {}).get("code") == -32602, repr(r))
        c.notify("$/cancelRequest", {"id": 12345})

        # 10b. New safety-surface syntax: unchecked, `?`, drop, @repr(c),
        # exported extern \"C\" definitions. Hover/definition must walk inside
        # unchecked blocks and `?` operands, and completions must include locals
        # declared inside unchecked blocks.
        new_text = """struct Res {
    i32 id;
}
drop Res {
    print_i32(self.id);
    print_nl();
}
@repr(c) struct Pair {
    i32 a;
    i64 b;
}
extern "C" i32 export_add(i32 a, i32 b) {
    return a + b;
}
Result[i32, str] half(i32 x) {
    return Result[i32, str]::Ok(x / 2);
}
Result[i32, str] f(i32 x) {
    unchecked "proof: lsp walk" {
        i32 y = half(x)?;
        Res r = Res {
            id: y
        };
        Pair p = Pair {
            a: 1,
            b: 2
        };
        return Result[i32, str]::Ok(export_add(p.a, r.id));
    }
}
i32 main() {
    return 0;
}
"""
        new_path = td / "new_syntax.agr"
        new_path.write_text(new_text, encoding="utf-8")
        new_uri = f"file://{new_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": new_uri, "languageId": "aegir", "version": 1,
            "text": new_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == new_uri)
        check("new-syntax-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        lines = new_text.splitlines()
        # Hover through `?` operand: `x` on the half(x)? line.
        try_line = next(i for i, l in enumerate(lines) if "half(x)?" in l)
        x_col = lines[try_line].index("x)", lines[try_line].index("half"))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": new_uri},
            "position": {"line": try_line, "character": x_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-try-operand", "local `x`" in hv and "i32" in hv, repr(r))
        # Hover local declared inside unchecked block (`r` in `r.id`).
        ret_line = next(i for i, l in enumerate(lines) if "r.id" in l)
        r_col = lines[ret_line].index("r.id")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": new_uri},
            "position": {"line": ret_line, "character": r_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-unchecked-local", "local `r`" in hv and "Res" in hv, repr(r))
        # Definition of `y` from `r.id` declaration and use inside unchecked.
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": new_uri},
            "position": {"line": ret_line, "character": r_col},
        })
        res = r.get("result")
        check("definition-unchecked-local", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line", -1) < ret_line,
              repr(r))
        # Definition of `half` through `?` operand.
        h_col = lines[try_line].index("half")
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": new_uri},
            "position": {"line": try_line, "character": h_col},
        })
        res = r.get("result")
        check("definition-try-call", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line", -1) < try_line,
              repr(r))
        # Definition of `export_add` from the call inside unchecked.
        e_col = lines[ret_line].index("export_add")
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": new_uri},
            "position": {"line": ret_line, "character": e_col},
        })
        res = r.get("result")
        check("definition-export-call", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line", -1) < ret_line,
              repr(r))
        # Hover on exported definition call shows its signature.
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": new_uri},
            "position": {"line": ret_line, "character": e_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-export-call", "export_add" in hv and "i32" in hv, repr(r))
        # Completion inside unchecked block includes `r` and `y`.
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": new_uri},
            "position": {"line": ret_line, "character": 8},
        })
        labels = {it.get("label") for it in (r.get("result") or {}).get("items", [])}
        check("completion-unchecked-locals", {"r", "y", "p"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": new_uri}})

        # 10c. Module constants: hover/definition/completion/documentSymbol.
        const_text = (
            "const MAX: i32 = 10;\n"
            "const LABEL: str = \"ok\";\n"
            "i32 main() {\n"
            "    i32 v = MAX + 1;\n"
            "    print_str(LABEL);\n"
            "    print_nl();\n"
            "    return v;\n"
            "}\n"
        )
        const_path = td / "consts.agr"
        const_path.write_text(const_text, encoding="utf-8")
        const_uri = f"file://{const_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": const_uri, "languageId": "aegir", "version": 1,
            "text": const_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == const_uri)
        check("const-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        clines = const_text.splitlines()
        use_line = next(i for i, l in enumerate(clines) if "MAX + 1" in l)
        use_col = clines[use_line].index("MAX")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": const_uri},
            "position": {"line": use_line, "character": use_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-const-reference", "const `MAX`" in hv and "i32" in hv
              and "10" in hv, repr(r))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": const_uri},
            "position": {"line": 0, "character": 7},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-const-declaration", "const `MAX`" in hv and "i32" in hv,
              repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": const_uri},
            "position": {"line": use_line, "character": use_col},
        })
        res = r.get("result")
        check("definition-const", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == 0
              and res.get("range", {}).get("start", {}).get("character") == 6,
              repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": const_uri},
            "position": {"line": use_line, "character": use_col + 1},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-const-names", {"MAX", "LABEL", "const"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        r = c.request("textDocument/documentSymbol", {
            "textDocument": {"uri": const_uri}})
        syms = r.get("result")
        cnames = {s.get("name") for s in syms} if isinstance(syms, list) else set()
        check("document-symbols-const", {"MAX", "LABEL", "main"}.issubset(cnames),
              repr(cnames))
        c.notify("textDocument/didClose", {"textDocument": {"uri": const_uri}})

        # 10d. String indexing and ordering: clean diagnostics and hover.
        str_text = (
            "i32 main() {\n"
            "    str s = \"abc\";\n"
            "    i32 b = s[0];\n"
            "    bool ok = s < \"abd\";\n"
            "    print_i32(b); print_nl();\n"
            "    print_bool(ok); print_nl();\n"
            "    return 0;\n"
            "}\n"
        )
        str_path = td / "strings.agr"
        str_path.write_text(str_text, encoding="utf-8")
        str_uri = f"file://{str_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": str_uri, "languageId": "aegir", "version": 1,
            "text": str_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == str_uri)
        check("string-ops-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        slines = str_text.splitlines()
        idx_line = next(i for i, l in enumerate(slines) if "s[0]" in l)
        idx_col = slines[idx_line].index("[")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": str_uri},
            "position": {"line": idx_line, "character": idx_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-string-index", "i32" in hv, repr(r))
        cmp_line = next(i for i, l in enumerate(slines) if "s <" in l)
        cmp_col = slines[cmp_line].index("<")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": str_uri},
            "position": {"line": cmp_line, "character": cmp_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-string-order", "bool" in hv, repr(r))
        c.notify("textDocument/didClose", {"textDocument": {"uri": str_uri}})
        # 10d. Block-scope constants: hover/definition/completion.
        bconst_text = (
            "const MAX: i32 = 10;\n"
            "i32 main() {\n"
            "    const STEP: i32 = 5;\n"
            "    i32 v = MAX + STEP;\n"
            "    return v;\n"
            "}\n"
        )
        bconst_path = td / "blockconsts.agr"
        bconst_path.write_text(bconst_text, encoding="utf-8")
        bconst_uri = f"file://{bconst_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": bconst_uri, "languageId": "aegir", "version": 1,
            "text": bconst_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == bconst_uri)
        check("block-const-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        blines = bconst_text.splitlines()
        decl_line = next(i for i, l in enumerate(blines)
                         if "const STEP" in l)
        use_line = next(i for i, l in enumerate(blines)
                        if "MAX + STEP" in l)
        step_col = blines[use_line].index("STEP")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": bconst_uri},
            "position": {"line": use_line, "character": step_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-block-const-reference",
              "const `STEP`" in hv and "i32" in hv and "5" in hv, repr(r))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": bconst_uri},
            "position": {"line": decl_line,
                         "character": blines[decl_line].index("STEP")},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-block-const-declaration",
              "const `STEP`" in hv and "i32" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": bconst_uri},
            "position": {"line": use_line, "character": step_col},
        })
        res = r.get("result")
        check("definition-block-const", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == decl_line
              and res.get("range", {}).get("start", {}).get("character")
              == blines[decl_line].index("STEP"), repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": bconst_uri},
            "position": {"line": use_line, "character": step_col + 1},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-block-const-names",
              {"MAX", "STEP", "const"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": bconst_uri}})
        # 10d. Loop forms: loop/do/labels diagnostics, hover, definition, completion.
        loop_text = (
            "i32 main() {\n"
            "    i32 n = 0;\n"
            "    outer: loop {\n"
            "        n = n + 1;\n"
            "        if (n == 2) { continue outer; }\n"
            "        if (n == 3) { break outer; }\n"
            "    }\n"
            "    do {\n"
            "        i32 k = n;\n"
            "        n = k;\n"
            "    } while (n < 4);\n"
            "    return n;\n"
            "}\n"
        )
        loop_path = td / "loop_forms.agr"
        loop_path.write_text(loop_text, encoding="utf-8")
        loop_uri = f"file://{loop_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": loop_uri, "languageId": "aegir", "version": 1,
            "text": loop_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == loop_uri)
        check("loop-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        llines = loop_text.splitlines()
        cond_line = next(i for i, l in enumerate(llines) if "n == 2" in l)
        n_col = llines[cond_line].index("n ==")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": loop_uri},
            "position": {"line": cond_line, "character": n_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-loop-local", "local `n`" in hv and "i32" in hv, repr(r))
        k_line = next(i for i, l in enumerate(llines) if "n = k" in l)
        k_col = llines[k_line].index("k;")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": loop_uri},
            "position": {"line": k_line, "character": k_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-do-local", "local `k`" in hv and "i32" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": loop_uri},
            "position": {"line": k_line, "character": k_col},
        })
        res = r.get("result")
        check("definition-do-local", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line", -1) < k_line,
              repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": loop_uri},
            "position": {"line": cond_line, "character": n_col},
        })
        res = r.get("result")
        check("definition-loop-local", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line", -1) < cond_line,
              repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": loop_uri},
            "position": {"line": k_line, "character": 8},
        })
        labels = {it.get("label") for it in (r.get("result") or {}).get("items", [])}
        check("completion-loop-locals-keywords",
              {"n", "k", "loop", "do"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": loop_uri}})
        # 10d2. goto and general labels: diagnostics, hover, definition, keywords.
        goto_text = (
            "i32 main() {\n"
            "    i32 n = 0;\n"
            "    goto done;\n"
            "    n = 1;\n"
            "done:\n"
            "    n = n + 2;\n"
            "    return n;\n"
            "}\n"
        )
        goto_path = td / "goto_labels.agr"
        goto_path.write_text(goto_text, encoding="utf-8")
        goto_uri = f"file://{goto_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": goto_uri, "languageId": "aegir", "version": 1,
            "text": goto_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == goto_uri)
        check("goto-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        glines = goto_text.splitlines()
        goto_line = next(i for i, l in enumerate(glines) if "goto done" in l)
        goto_col = glines[goto_line].index("done")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": goto_uri},
            "position": {"line": goto_line, "character": goto_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-goto-label", "label `done`" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": goto_uri},
            "position": {"line": goto_line, "character": goto_col},
        })
        res = r.get("result")
        check("definition-goto-label", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line", -1)
                  == goto_line + 2,
              repr(r))
        done_line = goto_line + 2
        done_col = glines[done_line].index("done")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": goto_uri},
            "position": {"line": done_line, "character": done_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-label-def", "label `done`" in hv, repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": goto_uri},
            "position": {"line": goto_line, "character": 8},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-goto-keyword", "goto" in labels,
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": goto_uri}})
        # 10e. Defer and for loop contracts: diagnostics, hover, definition, keywords.
        defer_text = (
            "i32 f(i32 n) requires n >= 0;\n"
            "{\n"
            "    i32 s = 0;\n"
            "    for (i32 i = 0; i < n; i += 1) invariant i <= n; decreases n - i; {\n"
            "        defer { s = s + i; }\n"
            "        defer print_i32(s);\n"
            "    }\n"
            "    return s;\n"
            "}\n"
            "i32 main() { print_i32(f(4)); print_nl(); return 0; }\n"
        )
        defer_path = td / "defer_for.agr"
        defer_path.write_text(defer_text, encoding="utf-8")
        defer_uri = f"file://{defer_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": defer_uri, "languageId": "aegir", "version": 1,
            "text": defer_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == defer_uri)
        check("defer-for-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        dlines = defer_text.splitlines()
        clause_line = next(i for i, l in enumerate(dlines) if "decreases n - i" in l)
        n_col = dlines[clause_line].index("n - i")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": defer_uri},
            "position": {"line": clause_line, "character": n_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-for-clause-param", "local `n`" in hv and "i32" in hv, repr(r))
        defer_line = next(i for i, l in enumerate(dlines) if "defer { s = s + i" in l)
        s_col = dlines[defer_line].index("s = s")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": defer_uri},
            "position": {"line": defer_line, "character": s_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-defer-local", "local `s`" in hv and "i32" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": defer_uri},
            "position": {"line": clause_line, "character": n_col},
        })
        res = r.get("result")
        check("definition-for-clause-param", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line", -1) == 0,
              repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": defer_uri},
            "position": {"line": clause_line, "character": 8},
        })
        labels = {it.get("label") for it in (r.get("result") or {}).get("items", [])}
        check("completion-defer-keyword",
              {"defer", "for", "invariant", "decreases"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": defer_uri}})
        # 10d. Match extensions: hover/definition inside match expression arms/guards.
        match_text = (
            "enum E { A, B(i32) }\n"
            "i32 main() {\n"
            "    E e = E::B(21);\n"
            "    i32 x = match (e) {\n"
            "        E::A => 0,\n"
            "        E::B(v) if v > 0 => v * 2,\n"
            "        _ => 0\n"
            "    };\n"
            "    return x;\n"
            "}\n"
        )
        match_path = td / "match_ext.agr"
        match_path.write_text(match_text, encoding="utf-8")
        match_uri = f"file://{match_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": match_uri, "languageId": "aegir", "version": 1,
            "text": match_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == match_uri)
        check("match-ext-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        mlines = match_text.splitlines()
        scrut_line = next(i for i, l in enumerate(mlines) if "match (e)" in l)
        e_col = mlines[scrut_line].index("(e)") + 1
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": match_uri},
            "position": {"line": scrut_line, "character": e_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-match-scrutinee", "local `e`" in hv and "E" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": match_uri},
            "position": {"line": scrut_line, "character": e_col},
        })
        res = r.get("result")
        check("definition-match-scrutinee", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == 2,
              repr(r))
        guard_line = next(i for i, l in enumerate(mlines) if "if v > 0" in l)
        v_col = mlines[guard_line].index("if v") + 3
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": match_uri},
            "position": {"line": guard_line, "character": v_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-match-guard-binding", "local `v`" in hv and "i32" in hv,
              repr(r))
        val_col = mlines[guard_line].index("=> v") + 3
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": match_uri},
            "position": {"line": guard_line, "character": val_col},
        })
        res = r.get("result")
        bind_col = mlines[guard_line].index("(v)") + 1
        check("definition-match-arm-binding", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == guard_line
              and res.get("range", {}).get("start", {}).get("character") == bind_col,
              repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": match_uri},
            "position": {"line": guard_line, "character": val_col},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-match-arm-binding", "v" in labels,
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": match_uri}})

        # 10e. Interpolated string literals: diagnostics, hover/definition/completion.
        interp_text = (
            "i32 main() {\n"
            "    i32 n = 9;\n"
            "    str s = $\"value {n + 1:04d} and {n * 2}\";\n"
            "    print_str(s);\n"
            "    print_nl();\n"
            "    return 0;\n"
            "}\n"
        )
        interp_path = td / "interp.agr"
        interp_path.write_text(interp_text, encoding="utf-8")
        interp_uri = f"file://{interp_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": interp_uri, "languageId": "aegir", "version": 1,
            "text": interp_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == interp_uri)
        check("interp-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        ilines = interp_text.splitlines()
        interp_line = next(i for i, l in enumerate(ilines) if "$\"value" in l)
        n_col = ilines[interp_line].index("{n + 1") + 1
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": interp_uri},
            "position": {"line": interp_line, "character": n_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-interp-placeholder-local",
              "local `n`" in hv and "i32" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": interp_uri},
            "position": {"line": interp_line, "character": n_col},
        })
        res = r.get("result")
        check("definition-interp-placeholder-local", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == 1
              and res.get("range", {}).get("start", {}).get("character")
              == ilines[1].index("n"), repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": interp_uri},
            "position": {"line": interp_line, "character": n_col + 1},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-interp-placeholder-local", "n" in labels,
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": interp_uri}})
        badfmt_text = (
            "i32 main() {\n"
            "    bool b = true;\n"
            "    str s = $\"v={b:d}\";\n"
            "    return 0;\n"
            "}\n"
        )
        badfmt_path = td / "badfmt.agr"
        badfmt_path.write_text(badfmt_text, encoding="utf-8")
        badfmt_uri = f"file://{badfmt_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": badfmt_uri, "languageId": "aegir", "version": 1,
            "text": badfmt_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == badfmt_uri)
        bdiags = note["params"]["diagnostics"] if note else []
        check("interp-format-diagnostic", len(bdiags) == 1
              and bdiags[0].get("code") == "E0360", repr(bdiags))
        c.notify("textDocument/didClose", {"textDocument": {"uri": badfmt_uri}})
        # 10e. Module globals and non-extern prototypes: hover/definition/
        # completion/documentSymbol.
        glob_text = (
            "global counter: i32 = 10;\n"
            "i32 bump(i32 x);\n"
            "i32 bump(i32 x) {\n"
            "    counter += x;\n"
            "    return counter;\n"
            "}\n"
            "i32 main() {\n"
            "    return bump(2);\n"
            "}\n"
        )
        glob_path = td / "globals.agr"
        glob_path.write_text(glob_text, encoding="utf-8")
        glob_uri = f"file://{glob_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": glob_uri, "languageId": "aegir", "version": 1,
            "text": glob_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == glob_uri)
        check("globals-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        glines = glob_text.splitlines()
        decl_col = glines[0].index("counter")
        use_line = next(i for i, l in enumerate(glines) if "counter +=" in l)
        use_col = glines[use_line].index("counter")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": glob_uri},
            "position": {"line": use_line, "character": use_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-global-reference", "global `counter`" in hv
              and "i32" in hv and "10" in hv, repr(r))
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": glob_uri},
            "position": {"line": 0, "character": decl_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-global-declaration", "global `counter`" in hv
              and "i32" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": glob_uri},
            "position": {"line": use_line, "character": use_col},
        })
        res = r.get("result")
        check("definition-global", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == 0
              and res.get("range", {}).get("start", {}).get("character")
              == decl_col, repr(r))
        proto_col = glines[1].index("bump")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": glob_uri},
            "position": {"line": 1, "character": proto_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-prototype-declaration", "prototype" in hv
              and "bump" in hv and "i32" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": glob_uri},
            "position": {"line": 1, "character": proto_col},
        })
        res = r.get("result")
        check("definition-prototype", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == 1
              and res.get("range", {}).get("start", {}).get("character")
              == proto_col, repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": glob_uri},
            "position": {"line": use_line, "character": use_col + 1},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-global-names",
              {"counter", "global", "bump"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        r = c.request("textDocument/documentSymbol", {
            "textDocument": {"uri": glob_uri}})
        syms = r.get("result")
        names = {s.get("name") for s in syms} if isinstance(syms, list) else set()
        check("document-symbols-globals",
              {"counter", "bump", "main"}.issubset(names), repr(names))
        c.notify("textDocument/didClose", {"textDocument": {"uri": glob_uri}})
        # 10f. Extended globals (runtime/ref) and generic/contract prototypes.
        ext_text = (
            "global label: str = concat_label();\n"
            "struct Box { i32 v; }\n"
            "global box: Box = Box { v: 1 };\n"
            "global box_ref: &mut Box = &mut box;\n"
            "T keep[T](T x) requires true;;\n"
            "U keep[U](U y) requires true; { return y; }\n"
            "str concat_label() { return \"ok\"; }\n"
            "i32 main() {\n"
            "    print_i32(keep[i32](box_ref.v)); print_nl();\n"
            "    return 0;\n"
            "}\n"
        )
        ext_path = td / "extglobals.agr"
        ext_path.write_text(ext_text, encoding="utf-8")
        ext_uri = f"file://{ext_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": ext_uri, "languageId": "aegir", "version": 1,
            "text": ext_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == ext_uri)
        check("extglobals-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        elines = ext_text.splitlines()
        label_col = elines[0].index("label")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": ext_uri},
            "position": {"line": 0, "character": label_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-extglobal-runtime", "global `label`" in hv
              and "str" in hv and "concat_label()" in hv, repr(r))
        proto_line = next(i for i, l in enumerate(elines) if l.startswith("T keep"))
        proto_col = elines[proto_line].index("keep")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": ext_uri},
            "position": {"line": proto_line, "character": proto_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-generic-prototype", "prototype" in hv
              and "keep[T]" in hv, repr(r))
        c.notify("textDocument/didClose", {"textDocument": {"uri": ext_uri}})

        # 10f. Traits/impls/bounds/method calls: hover/definition/completion/
        # document symbols.
        trait_text = (
            "trait Show {\n"
            "    str show(Self v);\n"
            "}\n"
            "impl Show for i32 {\n"
            "    str show(i32 v) { return \"i\"; }\n"
            "}\n"
            "i32 main() {\n"
            "    i32 x = 1;\n"
            "    print_str(x.show());\n"
            "    print_nl();\n"
            "    return 0;\n"
            "}\n"
        )
        trait_path = td / "traits.agr"
        trait_path.write_text(trait_text, encoding="utf-8")
        trait_uri = f"file://{trait_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": trait_uri, "languageId": "aegir", "version": 1,
            "text": trait_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == trait_uri)
        check("traits-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        tlines = trait_text.splitlines()
        call_line = next(i for i, l in enumerate(tlines) if "x.show()" in l)
        call_col = tlines[call_line].index("show")
        decl_line = next(i for i, l in enumerate(tlines)
                         if "str show(i32 v)" in l)
        decl_col = tlines[decl_line].index("show")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": trait_uri},
            "position": {"line": call_line, "character": call_col + 1},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-trait-method", "trait method `show`" in hv
              and "str" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": trait_uri},
            "position": {"line": call_line, "character": call_col + 1},
        })
        res = r.get("result")
        check("definition-trait-method", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line")
              == decl_line
              and res.get("range", {}).get("start", {}).get("character")
              == decl_col, repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": trait_uri},
            "position": {"line": call_line, "character": call_col + 1},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-trait-items",
              {"Show", "trait", "impl"}.issubset(labels),
              f"labels={sorted(labels)[:40]}")
        r = c.request("textDocument/documentSymbol", {
            "textDocument": {"uri": trait_uri}})
        syms = r.get("result")
        names = {s.get("name") for s in syms} if isinstance(syms, list) else set()
        check("document-symbols-traits",
              {"Show", "main"}.issubset(names), repr(names))
        c.notify("textDocument/didClose", {"textDocument": {"uri": trait_uri}})

        # 10f. Associated types / generic traits / inherent methods: no
        # diagnostics, inherent-method hover/definition, symbols/completion.
        adv_text = (
            "trait Iter {\n"
            "    type Item;\n"
            "    Self::Item next(Self s);\n"
            "}\n"
            "struct Counter { i32 n; }\n"
            "impl Iter for Counter {\n"
            "    type Item = i32;\n"
            "    Self::Item next(Counter c) { return c.n; }\n"
            "}\n"
            "impl Counter {\n"
            "    i32 double(Self c) { return c.n * 2; }\n"
            "}\n"
            "i32 main() {\n"
            "    Counter c = Counter { n: 2 };\n"
            "    i32 x = c.next() + 1;\n"
            "    Counter d = Counter { n: x };\n"
            "    return d.double();\n"
            "}\n"
        )
        adv_path = td / "advanced_traits.agr"
        adv_path.write_text(adv_text, encoding="utf-8")
        adv_uri = f"file://{adv_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": adv_uri, "languageId": "aegir", "version": 1,
            "text": adv_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == adv_uri)
        check("advanced-traits-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        alines = adv_text.splitlines()
        call_line = next(i for i, l in enumerate(alines)
                         if "d.double()" in l)
        call_col = alines[call_line].index("double")
        decl_line = next(i for i, l in enumerate(alines)
                         if "i32 double" in l)
        decl_col = alines[decl_line].index("double")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": adv_uri},
            "position": {"line": call_line, "character": call_col + 1},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-inherent-method", "inherent method `double`" in hv
              and "i32" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": adv_uri},
            "position": {"line": call_line, "character": call_col + 1},
        })
        res = r.get("result")
        check("definition-inherent-method", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line")
              == decl_line
              and res.get("range", {}).get("start", {}).get("character")
              == decl_col, repr(r))
        r = c.request("textDocument/documentSymbol", {
            "textDocument": {"uri": adv_uri}})
        syms = r.get("result")
        names = {s.get("name") for s in syms} if isinstance(syms, list) else set()
        check("document-symbols-advanced-traits",
              {"Iter", "Counter", "main"}.issubset(names), repr(names))
        c.notify("textDocument/didClose", {"textDocument": {"uri": adv_uri}})

        # 10f. Slices/raw pointers: diagnostics, hover types, definition,
        # completion.
        sp_text = (
            "i32 sum(&[i32] s) {\n"
            "    return s[0];\n"
            "}\n"
            "i32 main() {\n"
            "    i32[2] a = [1, 2];\n"
            "    &[i32] view = &a;\n"
            "    i32 total = sum(view);\n"
            "    i32[2] b = [3, 4];\n"
            "    unchecked \"invariant: p points into b\" {\n"
            "        *mut i32 p = &mut b as *mut i32;\n"
            "        *p = 5;\n"
            "    }\n"
            "    return total;\n"
            "}\n"
        )
        sp_path = td / "slices_pointers.agr"
        sp_path.write_text(sp_text, encoding="utf-8")
        sp_uri = f"file://{sp_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": sp_uri, "languageId": "aegir", "version": 1,
            "text": sp_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == sp_uri)
        check("slices-pointers-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        splines = sp_text.splitlines()
        use_line = next(i for i, l in enumerate(splines) if "sum(view)" in l)
        use_col = splines[use_line].index("view")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": sp_uri},
            "position": {"line": use_line, "character": use_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-slice-local", "local `view`" in hv
              and "&[i32]" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": sp_uri},
            "position": {"line": use_line, "character": use_col},
        })
        res = r.get("result")
        decl_line = next(i for i, l in enumerate(splines) if "view = &a" in l)
        check("definition-slice-local", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line")
              == decl_line, repr(r))
        ptr_line = next(i for i, l in enumerate(splines) if "*p = 5" in l)
        pcol = splines[ptr_line].index("p =")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": sp_uri},
            "position": {"line": ptr_line, "character": pcol},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-pointer-local", "local `p`" in hv
              and "*mut i32" in hv, repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": sp_uri},
            "position": {"line": use_line, "character": use_col + 1},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-slice-locals",
              {"view", "a", "sum", "unchecked"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": sp_uri}})

        # 10f. Stored references in struct fields/enum payloads/arrays/generics.
        ref_text = (
            "struct RefBox { &i32[2] arr; &mut i32 r; }\n"
            "enum RefEnum { A(&i32), B }\n"
            "struct Box[T] { T v; }\n"
            "i32 main() {\n"
            "    i32 x = 1;\n"
            "    i32 y = 2;\n"
            "    RefBox rb = RefBox { arr: [&x, &x], r: &mut y };\n"
            "    Box[&i32] b = Box[&i32] { v: &x };\n"
            "    RefEnum e = RefEnum::A(&x);\n"
            "    return 0;\n"
            "}\n"
        )
        ref_path = td / "refstorage.agr"
        ref_path.write_text(ref_text, encoding="utf-8")
        ref_uri = f"file://{ref_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": ref_uri, "languageId": "aegir", "version": 1,
            "text": ref_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == ref_uri)
        check("refstorage-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        rlines = ref_text.splitlines()
        rb_col = rlines[6].index("rb")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": ref_uri},
            "position": {"line": 6, "character": rb_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-refstorage-aggregate-local", "local `rb`" in hv
              and "RefBox" in hv, repr(r))
        b_col = rlines[7].index("b =")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": ref_uri},
            "position": {"line": 7, "character": b_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-refstorage-generic-local", "local `b`" in hv
              and "Box[&i32]" in hv, repr(r))
        r = c.request("textDocument/formatting", {
            "textDocument": {"uri": ref_uri}})
        edits = r.get("result")
        check("refstorage-formatting",
              isinstance(edits, list) and len(edits) >= 1 and
              "&i32[2] arr;" in edits[0].get("newText", ""), repr(r))
        c.notify("textDocument/didClose", {"textDocument": {"uri": ref_uri}})

        # 10f. Error values: fn params, combinators, throw/try/catch hover,
        # definition, completion, and clean diagnostics.
        err_text = (
            "i32 inc(i32 x) { return x + 1; }\n"
            "Option[i32] use_fn[T](Option[T] o, fn(T) -> i32 f) {\n"
            "    return Option[i32]::None;\n"
            "}\n"
            "i32 main() {\n"
            "    Option[i32] o = Option[i32]::Some(4);\n"
            "    Option[i32] k = use_fn[i32](Option[i32]::Some(4), inc);\n"
            "    Option[i32] m = option_map[i32, i32](o, inc);\n"
            "    try {\n"
            "        throw Error::Code(7);\n"
            "    } catch (err) {\n"
            "        match (err) {\n"
            "            Error::Message(_msg) => { return 0; }\n"
            "            Error::Code(c) => { print_i64(c); print_nl(); return c as i32; }\n"
            "        }\n"
            "    }\n"
            "    return 0;\n"
            "}\n"
        )
        err_path = td / "error_values.agr"
        err_path.write_text(err_text, encoding="utf-8")
        err_uri = f"file://{err_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": err_uri, "languageId": "aegir", "version": 1,
            "text": err_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == err_uri)
        check("error-values-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        elines = err_text.splitlines()
        fn_line = next(i for i, l in enumerate(elines) if "fn(T) -> i32 f" in l)
        call_line = next(i for i, l in enumerate(elines) if "use_fn[i32]" in l)
        fn_col = elines[call_line].index("use_fn")
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": err_uri},
            "position": {"line": call_line, "character": fn_col + 1},
        })
        res = r.get("result")
        check("definition-fn-generic-call", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == fn_line,
              repr(r))
        map_line = next(i for i, l in enumerate(elines) if "option_map[i32, i32]" in l)
        map_col = elines[map_line].index("option_map")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": err_uri},
            "position": {"line": map_line, "character": map_col + 1},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-fn-type-param", "option_map" in hv
              and "fn(T) -> U f" in hv, repr(r))
        catch_line = next(i for i, l in enumerate(elines) if "catch (err)" in l)
        err_col = elines[catch_line].index("err")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": err_uri},
            "position": {"line": catch_line, "character": err_col + 1},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-catch-binding", "catch `err`" in hv and "Error" in hv, repr(r))
        use_line = next(i for i, l in enumerate(elines) if "match (err)" in l)
        use_col = elines[use_line].index("err")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": err_uri},
            "position": {"line": use_line, "character": use_col + 1},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-catch-local-use", "local `err`" in hv and "Error" in hv, repr(r))
        r = c.request("textDocument/definition", {
            "textDocument": {"uri": err_uri},
            "position": {"line": use_line, "character": use_col + 1},
        })
        res = r.get("result")
        check("definition-catch-binding", isinstance(res, dict)
              and res.get("range", {}).get("start", {}).get("line") == catch_line,
              repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": err_uri},
            "position": {"line": use_line, "character": use_col + 1},
        })
        labels = {it.get("label") for it in (r.get("result") or {}).get("items", [])}
        check("completion-error-values-locals-keywords",
              {"err", "o", "inc", "fn", "throw", "try", "catch"}.issubset(labels),
              f"labels={sorted(labels)[:40]}")
        c.notify("textDocument/didClose", {"textDocument": {"uri": err_uri}})
        # 10g. Module privacy/exports (pub): syntax, hover, completion,
        # document symbols, and no diagnostics.
        pub_text = (
            "pub const MAX: i32 = 3;\n"
            "pub global seen: i32 = 2;\n"
            "pub i32 helper(i32 x) {\n"
            "    return x + MAX;\n"
            "}\n"
            "pub struct Box {\n"
            "    i32 v;\n"
            "}\n"
            "i32 main() {\n"
            "    Box b = Box { v: helper(seen) };\n"
            "    print_i32(b.v);\n"
            "    print_nl();\n"
            "    return 0;\n"
            "}\n"
        )
        pub_path = td / "privacy.agr"
        pub_path.write_text(pub_text, encoding="utf-8")
        pub_uri = f"file://{pub_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": pub_uri, "languageId": "aegir", "version": 1,
            "text": pub_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == pub_uri)
        check("privacy-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        plines = pub_text.splitlines()
        call_line = next(i for i, l in enumerate(plines) if "helper(seen)" in l)
        call_col = plines[call_line].index("helper")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": pub_uri},
            "position": {"line": call_line, "character": call_col + 1},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-pub-signature", "pub i32 helper" in hv, repr(r))
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": pub_uri},
            "position": {"line": call_line, "character": call_col + 1},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-pub-keyword",
              {"pub", "helper", "MAX", "Box"}.issubset(labels),
              f"labels={sorted(labels)[:40]}")
        r = c.request("textDocument/documentSymbol", {
            "textDocument": {"uri": pub_uri}})
        syms = r.get("result")
        names = {s.get("name") for s in syms} if isinstance(syms, list) else set()
        check("document-symbols-pub",
              {"MAX", "seen", "helper", "Box", "main"}.issubset(names),
              repr(names))
        c.notify("textDocument/didClose", {"textDocument": {"uri": pub_uri}})

        # 10f. Concurrency extension: generic handles, select/scope/async,
        # orderings, hover/definition/completion and E0362 diagnostics.
        conc_text = (
            "struct Msg {\n"
            "    i64 a;\n"
            "}\n"
            "void worker(chan[Msg] c, i64 v) {\n"
            "    chan_send(c, Msg { a: v });\n"
            "}\n"
            "i32 main() {\n"
            "    chan[Msg] c = chan_create[Msg](1);\n"
            "    i64 x = 0;\n"
            "    scope {\n"
            "        Thread _t = spawn worker(c, 7);\n"
            "    }\n"
            "    Thread t = async worker(c, x);\n"
            "    Msg m = Msg { a: 0 };\n"
            "    select {\n"
            "        chan_recv(c, &mut m) => { x = m.a; }\n"
            "        default => { x = 0; }\n"
            "    }\n"
            "    await(t);\n"
            "    atomic[i64] a = atomic_create[i64](0);\n"
            "    atomic_store_ord(a, 5, \"release\");\n"
            "    unchecked \"lsp invariant\" {\n"
            "        bool _v = atomic_wait(a, 0, 0);\n"
            "    }\n"
            "    return 0;\n"
            "}\n"
        )
        conc_path = td / "conc.agr"
        conc_path.write_text(conc_text, encoding="utf-8")
        conc_uri = f"file://{conc_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": conc_uri, "languageId": "aegir", "version": 1,
            "text": conc_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == conc_uri)
        check("concurrency-diagnostics", note is not None
              and note["params"]["diagnostics"] == [], repr(note))
        clines = conc_text.splitlines()
        cdecl_line = next(i for i, l in enumerate(clines) if "chan[Msg] c =" in l)
        cdecl_col = clines[cdecl_line].index("c =")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": conc_uri},
            "position": {"line": cdecl_line, "character": cdecl_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-concurrency-generic-handle",
              "local `c`" in hv and "chan[Msg]" in hv, repr(r))
        xdecl_line = next(i for i, l in enumerate(clines) if "i64 x = 0;" in l)
        r = c.request("textDocument/completion", {
            "textDocument": {"uri": conc_uri},
            "position": {"line": xdecl_line, "character": 8},
        })
        labels = {it.get("label")
                  for it in (r.get("result") or {}).get("items", [])}
        check("completion-concurrency-keywords",
              {"c", "x", "select", "scope", "async"}.issubset(labels),
              f"labels={sorted(labels)[:30]}")
        mdecl_line = next(i for i, l in enumerate(clines) if "Msg m =" in l)
        mdecl_col = clines[mdecl_line].index("m =")
        r = c.request("textDocument/hover", {
            "textDocument": {"uri": conc_uri},
            "position": {"line": mdecl_line, "character": mdecl_col},
        })
        hv = (r.get("result") or {}).get("contents", {}).get("value", "")
        check("hover-concurrency-payload-local",
              "local `m`" in hv and "Msg" in hv, repr(r))
        r = c.request("textDocument/documentSymbol", {
            "textDocument": {"uri": conc_uri}})
        syms = r.get("result")
        names = {s.get("name") for s in syms} if isinstance(syms, list) else set()
        check("document-symbols-concurrency",
              {"Msg", "worker", "main"}.issubset(names), repr(names))
        c.notify("textDocument/didClose", {"textDocument": {"uri": conc_uri}})
        badord_text = (
            "i32 main() {\n"
            "    atomic a = atomic_create(1);\n"
            "    i64 v = atomic_load_ord(a, \"release\");\n"
            "    return 0;\n"
            "}\n"
        )
        badord_path = td / "badord.agr"
        badord_path.write_text(badord_text, encoding="utf-8")
        badord_uri = f"file://{badord_path}"
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": badord_uri, "languageId": "aegir", "version": 1,
            "text": badord_text}})
        note = c.wait_notification("textDocument/publishDiagnostics",
                                   lambda m: m["params"]["uri"] == badord_uri)
        bdiags = note["params"]["diagnostics"] if note else []
        check("concurrency-ordering-diagnostic",
              len(bdiags) == 1 and bdiags[0].get("code") == "E0373",
              repr(bdiags))
        c.notify("textDocument/didClose", {"textDocument": {"uri": badord_uri}})

        # 11. shutdown/exit clean exit code, log written, no leftover stdout.
        r = c.request("shutdown")
        check("shutdown-result", r.get("result") is None and "error" not in r, repr(r))
        c.notify("exit")
        try:
            rc = c.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            c.proc.kill()
            rc = -9
        check("exit-code-0", rc == 0, f"rc={rc}")
        leftover = c.proc.stdout.read() if c.proc.stdout else b""
        check("no-stdout-pollution", leftover == b"", repr(leftover[:80]))
        check("lsp-log-written", log_path.is_file() and log_path.stat().st_size > 0)

    print(f"{PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
