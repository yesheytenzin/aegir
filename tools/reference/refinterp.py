#!/usr/bin/env python3
"""Reference interpreter for Aegir M5 (spec version 0.6.0-m5).

This is a clean, single-file, stdlib-only semantic oracle implementing the
normative specification in spec/00-overview.md .. spec/08-errors.md and
spec/diagnostics.md.  It is not a compiler: it lexes, parses, type-checks,
and directly evaluates the AST.

CLI (mirrors docs/reference/cli.md):
    refinterp.py run <file.agr> [-- args...]
    refinterp.py check <file.agr>
    refinterp.py version
    refinterp.py --help
"""

from __future__ import annotations

import copy
import math
import os
import pathlib
import struct
import sys
import threading
from collections import deque
from fractions import Fraction

sys.setrecursionlimit(60000)

VERSION = "aegir 0.6.0-m5"
MAX_FILE_SIZE = 16_777_216
MAX_IDENT = 255
MAX_INT = 18_446_744_073_709_551_615
MAX_STRING = 65_535
MAX_BLOCK_DEPTH = 256
MAX_STMT_DEPTH = 256
MAX_EXPR_DEPTH = 256
MAX_PARAMS = 255
MAX_CALL_DEPTH = 1024

USAGE_LINE = (
    "usage: lang run <file.agr> [-- args...] | lang check <file.agr> | "
    "lang version | lang --help"
)

HELP_TEXT = """lang - Aegir reference interpreter (M2; run/check/version/--help)

usage:
  lang run <file.agr> [-- args...]
  lang check <file.agr>
  lang version
  lang --help

commands:
  run      compile and execute a single .agr file in the bytecode VM
  check    parse and typecheck a single .agr file without executing it
  version  print the compiler version
  --help   print this help text
"""

DIAG_BASE = {
    "E0000": "internal compiler error",
    "E0101": "invalid character",
    "E0102": "unterminated string literal",
    "E0103": "unterminated block comment",
    "E0104": "invalid escape sequence",
    "E0105": "identifier exceeds 255 bytes",
    "E0106": "integer literal out of range",
    "E0107": "string literal exceeds 65535 bytes",
    "E0201": "unexpected token",
    "E0202": "expected token",
    "E0203": "expected expression",
    "E0204": "declaration not allowed here",
    "E0205": "limit exceeded",
    "E0301": "unknown identifier",
    "E0302": "duplicate declaration",
    "E0303": "unknown type",
    "E0304": "type mismatch in initializer",
    "E0305": "wrong number of arguments",
    "E0306": "wrong argument type",
    "E0307": "condition must have type bool",
    "E0308": "invalid return",
    "E0309": "break or continue outside loop",
    "E0310": "assignment to undeclared variable",
    "E0311": "assignment type mismatch",
    "E0312": "missing return",
    "E0313": "duplicate parameter",
    "E0314": "invalid operand type for operator",
    "E0315": "invalid main function",
    "E0316": "function name cannot be used as a variable",
    "E0317": "integer literal out of range for type",
    "E0318": "unknown function",
    "E0319": "void is only valid as a function return type",
    "E0320": "unknown field",
    "E0321": "missing field in struct literal",
    "E0322": "not a struct",
    "E0323": "invalid enum variant",
    "E0324": "invalid cast",
    "E0325": "non-exhaustive match",
    "E0326": "invalid match",
    "E0327": "reference type is only allowed as a parameter, local, or return type",
    "E0328": "invalid field or payload type",
    "E0329": "invalid dereference",
    "E0401": "use of moved value",
    "E0402": "borrow conflict",
    "E0403": "assignment to borrowed value",
    "E0404": "mutation through immutable reference",
    "E0405": "invalid borrow target",
    "E0406": "cannot assign to reference",
    "E0407": "cannot move out of borrowed content",
    "E0408": "reference may outlive its target",
    "E0330": "invalid extern declaration",
    "E0331": "invalid spawn or thread operation",
    "E0332": "value is not Send",
    "E0333": "invalid contract",
    "E0340": "cyclic import",
    "E0341": "module not found",
    "E0342": "generic argument mismatch",
    "E0343": "invalid array or aggregate type",
    "E0344": "invalid index or size",
    "E0345": "invalid package manifest",
    "E0346": "package resolution error",
    "E0347": "removed or changed syntax",
    "E0348": "invalid error propagation",
    "E0349": "invalid drop declaration",
    "E0350": "invalid unchecked boundary",
    "E0351": "invalid attribute or layout",
    "E0352": "invalid constant declaration or use",
    "E0353": "floating-point literal out of range for type",
    "E0354": "invalid label",
    "E0355": "contracts are only supported on while and for loops",
    "E0356": "match arm type mismatch",
    "E0357": "invalid defer statement",
    "E0358": "invalid global declaration or use",
    "E0359": "invalid function prototype",
    "E0360": "invalid format specifier",
    "E0361": "invalid goto statement",
}

BUILTIN_SIGS = {
    "print_i32": (["i32"], "void"),
    "print_i64": (["i64"], "void"),
    "print_u32": (["u32"], "void"),
    "print_u64": (["u64"], "void"),
    "print_f32": (["f32"], "void"),
    "print_f64": (["f64"], "void"),
    "print_str": (["str"], "void"),
    "print_bool": (["bool"], "void"),
    "print_nl": ([], "void"),
    "chan_create": (["i32"], "chan"),
    "chan_send": (["chan", "i64"], "bool"),
    "chan_recv": (["chan", ("&mut", "i64")], "bool"),
    "chan_close": (["chan"], "void"),
    "mutex_create": ([], "mutex"),
    "mutex_lock": (["mutex"], "void"),
    "mutex_unlock": (["mutex"], "void"),
    "atomic_create": (["i64"], "atomic"),
    "atomic_load": (["atomic"], "i64"),
    "atomic_store": (["atomic", "i64"], "void"),
    "atomic_add": (["atomic", "i64"], "i64"),
    "atomic_cas": (["atomic", "i64", "i64"], "i64"),
    "join": (["Thread"], "void"),
    "detach": (["Thread"], "void"),
    "str_len": (["str"], "i64"),
    "str_byte": (["str", "i64"], "i32"),
    "str_slice": (["str", "i64", "i64"], "str"),
    "str_concat": (["str", "str"], "str"),
    "str_eq": (["str", "str"], "bool"),
    "assert": (["bool"], "void"),
    "buf_new": ([], "buf"),
    "buf_reserve": (["buf", "i64"], "void"),
    "buf_free": (["buf"], "void"),
    "eprint_str": (["str"], "void"),
    "eprint_nl": ([], "void"),
    "fs_read_file": (["str", ("&mut", "str")], "bool"),
    "fs_write_file": (["str", "str"], "bool"),
    "fs_exists": (["str"], "bool"),
    "arg_count": ([], "i32"),
    "arg_at": (["i32"], "str"),
}

BUILTIN_NAMES = set(BUILTIN_SIGS) | {
    "slot_load", "slot_store", "slot_get_opt", "slot_try_push",
}

INT_TYPES = ("i32", "i64", "u32", "u64")
SIGNED_TYPES = ("i32", "i64")
UNSIGNED_TYPES = ("u32", "u64")
FLOAT_TYPES = ("f32", "f64")
TYPE_NAMES = {"void", "bool", "i32", "i64", "u32", "u64", "f32", "f64",
              "str", "chan", "mutex", "atomic"}

TYPE_RANGES = {
    "i32": (-(1 << 31), (1 << 31) - 1),
    "i64": (-(1 << 63), (1 << 63) - 1),
    "u32": (0, (1 << 32) - 1),
    "u64": (0, (1 << 64) - 1),
}

KEYWORDS = {
    "void": "TYPE",
    "bool": "TYPE",
    "i32": "TYPE",
    "i64": "TYPE",
    "u32": "TYPE",
    "u64": "TYPE",
    "f32": "TYPE",
    "f64": "TYPE",
    "str": "TYPE",
    "true": "BOOL",
    "false": "BOOL",
    "if": "KW",
    "else": "KW",
    "while": "KW",
    "loop": "KW",
    "do": "KW",
    "defer": "KW",
    "goto": "KW",
    "return": "KW",
    "break": "KW",
    "continue": "KW",
    "struct": "KW",
    "enum": "KW",
    "match": "KW",
    "mut": "KW",
    "as": "KW",
    "extern": "KW",
    "spawn": "KW",
    "chan": "TYPE",
    "mutex": "TYPE",
    "atomic": "TYPE",
    "requires": "KW",
    "ensures": "KW",
    "invariant": "KW",
    "decreases": "KW",
    "import": "KW",
    "for": "KW",
    "drop": "KW",
    "unchecked": "KW",
    "const": "KW",
    "global": "KW",
}

BOM = b"\xef\xbb\xbf"


class CompileError(Exception):
    def __init__(self, code, message, line, col):
        super().__init__(message)
        self.code = code
        self.message = message
        self.line = line
        self.col = col


class Trap(Exception):
    def __init__(self, code, message, frames=None, total_frames=0):
        super().__init__(message)
        self.code = code
        self.message = message
        self.frames = frames or []
        self.total_frames = total_frames


def fail(code, line, col, detail=None):
    msg = DIAG_BASE[code]
    if detail:
        msg = msg + ": " + detail
    raise CompileError(code, msg, line, col)


class Token:
    __slots__ = ("kind", "text", "value", "line", "col", "offset")

    def __init__(self, kind, text, value, line, col, offset):
        self.kind = kind
        self.text = text
        self.value = value
        self.line = line
        self.col = col
        self.offset = offset

    def is_punct(self, text):
        return self.kind == "PUNCT" and self.text == text

    def is_kw(self, text):
        return self.kind == "KW" and self.text == text

    def __repr__(self):
        return f"Token({self.kind}, {self.text!r}, {self.line}:{self.col})"


# ---------------------------------------------------------------------------
# Lexer
# ---------------------------------------------------------------------------


def utf8_seq_len(data, i):
    """Return length of valid UTF-8 scalar at data[i] (>=0x80), or None."""
    n = len(data)
    b0 = data[i]
    if 0xC2 <= b0 <= 0xDF:
        if i + 1 >= n or not (0x80 <= data[i + 1] <= 0xBF):
            return None
        return 2
    if 0xE0 <= b0 <= 0xEF:
        if i + 2 >= n:
            return None
        b1, b2 = data[i + 1], data[i + 2]
        if not (0x80 <= b2 <= 0xBF):
            return None
        if b0 == 0xE0:
            if not (0xA0 <= b1 <= 0xBF):
                return None
        elif b0 == 0xED:
            if not (0x80 <= b1 <= 0x9F):
                return None
        else:
            if not (0x80 <= b1 <= 0xBF):
                return None
        return 3
    if 0xF0 <= b0 <= 0xF4:
        if i + 3 >= n:
            return None
        b1, b2, b3 = data[i + 1], data[i + 2], data[i + 3]
        if not (0x80 <= b2 <= 0xBF) or not (0x80 <= b3 <= 0xBF):
            return None
        if b0 == 0xF0:
            if not (0x90 <= b1 <= 0xBF):
                return None
        elif b0 == 0xF4:
            if not (0x80 <= b1 <= 0x8F):
                return None
        else:
            if not (0x80 <= b1 <= 0xBF):
                return None
        return 4
    return None


def is_letter(b):
    return (65 <= b <= 90) or (97 <= b <= 122) or b == 95


def is_digit(b):
    return 48 <= b <= 57


class Lexer:
    def __init__(self, data):
        self.orig = data
        self.has_bom = data.startswith(BOM)
        self.data = data[3:] if self.has_bom else data
        self.n = len(self.data)
        self.i = 0
        self.line = 1
        self.col = 1

    def error(self, code, line=None, col=None, detail=None):
        fail(code, self.line if line is None else line,
             self.col if col is None else col, detail)

    def advance_byte(self):
        b = self.data[self.i]
        self.i += 1
        if b == 0x0A:
            self.line += 1
            self.col = 1
        else:
            self.col += 1

    def validate_and_advance_utf8(self):
        b = self.data[self.i]
        n = utf8_seq_len(self.data, self.i)
        if n is None:
            self.error("E0101")
        self.i += n
        self.col += n

    def lex(self):
        tokens = []
        data = self.data
        n = self.n
        while self.i < n:
            b = data[self.i]
            line, col, off = self.line, self.col, self.i
            if b == 0:
                self.error("E0101")
            if b in (0x20, 0x09, 0x0D):
                self.advance_byte()
                continue
            if b == 0x0A:
                self.advance_byte()
                continue
            if b == 0x2F:  # '/'
                if self.i + 1 < n and data[self.i + 1] == 0x2F:
                    self.i += 2
                    self.col += 2
                    self.scan_line_comment()
                    continue
                if self.i + 1 < n and data[self.i + 1] == 0x2A:
                    self.scan_block_comment(line, col)
                    continue
                if self.i + 1 < n and data[self.i + 1] == 0x3D:
                    self.i += 2
                    self.col += 2
                    tokens.append(Token("PUNCT", "/=", None, line, col, off))
                    continue
                self.i += 1
                self.col += 1
                tokens.append(Token("PUNCT", "/", None, line, col, off))
                continue
            if b == 0x22:  # '"'
                tokens.append(self.scan_string())
                continue
            if b == 0x24 and self.i + 1 < n and data[self.i + 1] == 0x22:
                self.scan_interp_string(0, tokens)
                continue
            if is_digit(b):
                tokens.append(self.scan_number())
                continue
            if is_letter(b):
                tokens.append(self.scan_ident())
                continue
            # punctuation / operators
            three = data[self.i:self.i + 3]
            if three in (b"<<=", b">>="):
                self.i += 3
                self.col += 3
                tokens.append(Token("PUNCT", three.decode(), None, line, col, off))
                continue
            two = data[self.i:self.i + 2]
            if two in (b"==", b"!=", b"<=", b">=", b"&&", b"||", b"::", b"=>",
                       b"+=", b"-=", b"*=", b"/=", b"%=", b"<<", b">>",
                       b"&=", b"|=", b"^="):
                self.i += 2
                self.col += 2
                tokens.append(Token("PUNCT", two.decode(), None, line, col, off))
                continue
            if b in b"(){};,+*-%=!<>%.:&[]?@|^~":
                self.i += 1
                self.col += 1
                tokens.append(Token("PUNCT", chr(b), None, line, col, off))
                continue
            # note '%' included above; unknown byte
            self.error("E0101")
        tokens.append(Token("EOF", "", None, self.line, self.col, self.i))
        return tokens

    def scan_line_comment(self):
        data = self.data
        n = self.n
        while self.i < n and data[self.i] != 0x0A:
            b = data[self.i]
            if b == 0:
                self.error("E0101")
            if b < 0x80:
                self.i += 1
                self.col += 1
            else:
                self.validate_and_advance_utf8()

    def scan_block_comment(self, open_line, open_col):
        data = self.data
        n = self.n
        self.i += 2
        self.col += 2
        while self.i < n:
            b = data[self.i]
            if b == 0:
                self.error("E0101")
            if b == 0x0A:
                self.advance_byte()
                continue
            if b == 0x2A and self.i + 1 < n and data[self.i + 1] == 0x2F:
                self.i += 2
                self.col += 2
                return
            if b < 0x80:
                self.i += 1
                self.col += 1
            else:
                self.validate_and_advance_utf8()
        self.error("E0103", open_line, open_col)

    def scan_ident(self):
        data = self.data
        n = self.n
        start = self.i
        line, col = self.line, self.col
        while self.i < n and (is_letter(data[self.i]) or is_digit(data[self.i])):
            self.i += 1
            self.col += 1
        length = self.i - start
        if length > MAX_IDENT:
            self.error("E0105", line, col)
        text = data[start:self.i].decode("ascii")
        kw = KEYWORDS.get(text)
        if kw is None:
            return Token("IDENT", text, None, line, col, start)
        if kw == "BOOL":
            return Token("BOOL", text, text == "true", line, col, start)
        if kw == "TYPE":
            return Token("TYPE", text, None, line, col, start)
        return Token("KW", text, None, line, col, start)

    def scan_number(self):
        data = self.data
        n = self.n
        start = self.i
        line, col = self.line, self.col

        def scan_group(p):
            while p < n:
                b = data[p]
                if is_digit(b):
                    p += 1
                elif b == 0x5F and p + 1 < n and is_digit(data[p + 1]):
                    p += 1
                else:
                    break
            return p

        p = scan_group(start)
        int_end = p
        is_float = False
        if p + 1 < n and data[p] == 0x2E and is_digit(data[p + 1]):
            is_float = True
            p = scan_group(p + 1)
        if p < n and data[p] in (0x65, 0x45):
            q = p + 1
            if q < n and data[q] in (0x2B, 0x2D):
                q += 1
            if q < n and is_digit(data[q]):
                is_float = True
                p = scan_group(q)
        if is_float:
            text = bytes(ch for ch in data[start:p]
                         if ch != 0x5F).decode("ascii")
            self.col += p - self.i
            self.i = p
            return Token("FLOAT", text, text, line, col, start)
        val = 0
        overflow = False
        for b in data[start:int_end]:
            if b == 0x5F:
                continue
            d = b - 48
            if not overflow:
                if val > (MAX_INT - d) // 10:
                    overflow = True
                else:
                    val = val * 10 + d
        if overflow:
            self.error("E0106", line, col)
        self.col += int_end - self.i
        self.i = int_end
        text = data[start:int_end].decode("ascii")
        return Token("INT", text, val, line, col, start)

    def scan_string(self):
        data = self.data
        n = self.n
        open_line, open_col = self.line, self.col
        start = self.i
        self.i += 1
        self.col += 1
        decoded = bytearray()
        escapes = {ord("n"): 0x0A, ord("t"): 0x09, ord("\\"): 0x5C,
                   ord('"'): 0x22, ord("0"): 0x00}
        while True:
            if self.i >= n:
                self.error("E0102", open_line, open_col)
            b = data[self.i]
            if b == 0x22:  # closing quote
                self.i += 1
                self.col += 1
                return Token("STR", "", bytes(decoded), open_line, open_col, start)
            if b == 0x0A or b == 0x0D:
                self.error("E0102", open_line, open_col)
            if b == 0x5C:  # backslash
                bs_line, bs_col = self.line, self.col
                if self.i + 1 >= n:
                    self.error("E0102", open_line, open_col)
                nb = data[self.i + 1]
                if nb == 0:
                    # Raw NUL is forbidden anywhere, including after a backslash.
                    self.error("E0101", bs_line, bs_col + 1)
                if nb == 0x0A or nb == 0x0D:
                    self.error("E0102", open_line, open_col)
                if nb in escapes:
                    decoded.append(escapes[nb])
                    if len(decoded) > MAX_STRING:
                        self.error("E0107", open_line, open_col)
                    self.i += 2
                    self.col += 2
                    continue
                self.error("E0104", bs_line, bs_col)
            if b == 0 or b < 0x20 or b == 0x7F:
                self.error("E0101")
            if b < 0x80:
                decoded.append(b)
                if len(decoded) > MAX_STRING:
                    self.error("E0107", open_line, open_col)
                self.i += 1
                self.col += 1
                continue
            nseq = utf8_seq_len(data, self.i)
            if nseq is None:
                self.error("E0101")
            decoded.extend(data[self.i:self.i + nseq])
            if len(decoded) > MAX_STRING:
                self.error("E0107", open_line, open_col)
            self.i += nseq
            self.col += nseq


    def scan_interp_string(self, depth, out):
        data = self.data
        n = self.n
        dollar_line, dollar_col = self.line, self.col
        quote_line, quote_col = self.line, self.col + 1
        dollar_off = self.i
        if depth > MAX_EXPR_DEPTH:
            self.error("E0205", dollar_line, dollar_col,
                       detail="expression nesting depth exceeded")
        self.i += 2
        self.col += 2
        escapes = {ord("n"): 0x0A, ord("t"): 0x09, ord("\\"): 0x5C,
                   ord('"'): 0x22, ord("0"): 0x00}
        chunk = bytearray()
        total = 0
        tok_line, tok_col, tok_off = dollar_line, dollar_col, dollar_off
        while True:
            if self.i >= n:
                self.error("E0102", quote_line, quote_col)
            b = data[self.i]
            if b == 0x22:
                out.append(Token("ISTRING", "", (bytes(chunk), True),
                                 tok_line, tok_col, tok_off))
                self.i += 1
                self.col += 1
                return
            if b == 0x0A or b == 0x0D:
                self.error("E0102", quote_line, quote_col)
            if b == 0x5C:
                bs_line, bs_col = self.line, self.col
                self.i += 1
                self.col += 1
                if self.i >= n:
                    self.error("E0102", quote_line, quote_col)
                nb = data[self.i]
                if nb == 0:
                    self.error("E0101", bs_line, bs_col + 1)
                if nb == 0x0A or nb == 0x0D:
                    self.error("E0102", quote_line, quote_col)
                if nb in escapes:
                    if total + len(chunk) + 1 > MAX_STRING:
                        self.error("E0107", quote_line, quote_col)
                    chunk.append(escapes[nb])
                    self.i += 1
                    self.col += 1
                    continue
                self.error("E0104", bs_line, bs_col)
            if b == 0x7B:
                if self.i + 1 < n and data[self.i + 1] == 0x7B:
                    if total + len(chunk) + 1 > MAX_STRING:
                        self.error("E0107", quote_line, quote_col)
                    chunk.append(0x7B)
                    self.i += 2
                    self.col += 2
                    continue
                out.append(Token("ISTRING", "", (bytes(chunk), False),
                                 tok_line, tok_col, tok_off))
                total += len(chunk)
                out.append(Token("PUNCT", "{", None, self.line, self.col,
                                 self.i))
                self.i += 1
                self.col += 1
                self.scan_interp_expr(out, depth, quote_line, quote_col)
                tok_line, tok_col, tok_off = self.line, self.col, self.i
                chunk = bytearray()
                continue
            if b == 0x7D:
                if self.i + 1 < n and data[self.i + 1] == 0x7D:
                    if total + len(chunk) + 1 > MAX_STRING:
                        self.error("E0107", quote_line, quote_col)
                    chunk.append(0x7D)
                    self.i += 2
                    self.col += 2
                    continue
                self.error("E0101", detail="single '}' in interpolated string; use '}}'")
            if b == 0 or b < 0x20 or b == 0x7F:
                self.error("E0101")
            if b < 0x80:
                if total + len(chunk) + 1 > MAX_STRING:
                    self.error("E0107", quote_line, quote_col)
                chunk.append(b)
                self.i += 1
                self.col += 1
                continue
            nseq = utf8_seq_len(data, self.i)
            if nseq is None:
                self.error("E0101")
            if total + len(chunk) + nseq > MAX_STRING:
                self.error("E0107", quote_line, quote_col)
            chunk.extend(data[self.i:self.i + nseq])
            self.i += nseq
            self.col += nseq

    def scan_interp_expr(self, out, depth, quote_line, quote_col):
        data = self.data
        n = self.n
        brace_depth = 0
        while self.i < n:
            b = data[self.i]
            line, col, off = self.line, self.col, self.i
            if b == 0:
                self.error("E0101")
            if b in (0x20, 0x09, 0x0A, 0x0D):
                self.advance_byte()
                continue
            if b == 0x2F:
                if self.i + 1 < n and data[self.i + 1] == 0x2F:
                    self.i += 2
                    self.col += 2
                    self.scan_line_comment()
                    continue
                if self.i + 1 < n and data[self.i + 1] == 0x2A:
                    self.scan_block_comment(line, col)
                    continue
                if self.i + 1 < n and data[self.i + 1] == 0x3D:
                    self.i += 2
                    self.col += 2
                    out.append(Token("PUNCT", "/=", None, line, col, off))
                    continue
                self.i += 1
                self.col += 1
                out.append(Token("PUNCT", "/", None, line, col, off))
                continue
            if b == 0x3A and brace_depth == 0 and not (
                    self.i + 1 < n and data[self.i + 1] == 0x3A):
                colon_line, colon_col, colon_off = line, col, off
                self.i += 1
                self.col += 1
                spec = bytearray()
                while True:
                    if self.i >= n:
                        self.error("E0102", quote_line, quote_col)
                    sb = data[self.i]
                    if sb == 0x7D:
                        break
                    if (sb < 0x21 or sb > 0x7E or sb in (0x22, 0x5C, 0x7B)):
                        self.error("E0101")
                    spec.append(sb)
                    self.advance_byte()
                out.append(Token("FMT", spec.decode("ascii"), bytes(spec),
                                 colon_line, colon_col, colon_off))
                continue
            if b == 0x7D:
                out.append(Token("PUNCT", "}", None, line, col, off))
                self.i += 1
                self.col += 1
                if brace_depth == 0:
                    return
                brace_depth -= 1
                continue
            if b == 0x7B:
                brace_depth += 1
                out.append(Token("PUNCT", "{", None, line, col, off))
                self.i += 1
                self.col += 1
                continue
            if b == 0x24 and self.i + 1 < n and data[self.i + 1] == 0x22:
                self.scan_interp_string(depth + 1, out)
                continue
            if b == 0x22:
                out.append(self.scan_string())
                continue
            if is_digit(b):
                out.append(self.scan_number())
                continue
            if is_letter(b):
                out.append(self.scan_ident())
                continue
            three = data[self.i:self.i + 3]
            if three in (b"<<=", b">>="):
                self.i += 3
                self.col += 3
                out.append(Token("PUNCT", three.decode(), None, line, col,
                                 off))
                continue
            two = data[self.i:self.i + 2]
            if two in (b"==", b"!=", b"<=", b">=", b"&&", b"||", b"::",
                       b"=>", b"+=", b"-=", b"*=", b"/=", b"%=", b"<<",
                       b">>", b"&=", b"|=", b"^="):
                self.i += 2
                self.col += 2
                out.append(Token("PUNCT", two.decode(), None, line, col,
                                 off))
                continue
            if b in b"(){};,+*-%=!<>%.:&[]?@|^~":
                self.i += 1
                self.col += 1
                out.append(Token("PUNCT", chr(b), None, line, col, off))
                continue
            self.error("E0101")
        self.error("E0102", quote_line, quote_col)

# ---------------------------------------------------------------------------
# AST
# ---------------------------------------------------------------------------


class TypeRef:
    __slots__ = ("is_ref", "ref_mut", "is_builtin", "name", "token",
                 "start_tok", "resolved", "type_args", "array_len")

    def __init__(self, is_ref, ref_mut, is_builtin, name, token, start_tok,
                 type_args=None, array_len=0):
        self.is_ref = is_ref
        self.ref_mut = ref_mut
        self.is_builtin = is_builtin
        self.name = name
        self.token = token          # base type token
        self.start_tok = start_tok  # '&' token for refs, else base token
        self.resolved = None
        self.type_args = type_args if type_args is not None else []
        self.array_len = array_len


def is_ref_type(t):
    return isinstance(t, tuple) and t[0] in ("&", "&mut")


def is_array_type(t):
    return isinstance(t, tuple) and t[0] == "array"


def is_move_type(t):
    if t == "Thread":
        return True
    return isinstance(t, tuple) and t[0] in ("struct", "enum")


def is_struct_type(t):
    return isinstance(t, tuple) and t[0] == "struct"


def is_enum_type(t):
    return isinstance(t, tuple) and t[0] == "enum"


def ref_base(t):
    return t[1]


def is_float_type(t):
    return t in FLOAT_TYPES


def is_numeric_type(t):
    return is_int_type(t) or is_float_type(t)


def is_scalar_type(t):
    return t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str")


def is_copy_value_type(t):
    if t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str",
             "chan", "mutex", "atomic", "buf"):
        return True
    return is_array_type(t)


def is_send_type(t, structs=None, enums=None, seen=None):
    if t is None or is_ref_type(t) or t in ("Thread", "void", "buf"):
        return False
    if is_array_type(t):
        return is_send_type(t[1], structs, enums, seen)
    if is_struct_type(t) or is_enum_type(t):
        if structs is None or enums is None:
            return False
        if seen is None:
            seen = set()
        if t in seen:
            return True
        seen.add(t)
        try:
            if is_struct_type(t):
                sd = structs.get(t[1])
                if sd is None:
                    return False
                return all(is_send_type(fd.type_ref.resolved, structs,
                                        enums, seen)
                           for fd in sd.fields)
            ed = enums.get(t[1])
            if ed is None:
                return False
            return all(is_send_type(ptr.resolved, structs, enums, seen)
                       for vd in ed.variants for ptr in vd.payload)
        finally:
            seen.discard(t)
    return is_copy_value_type(t)


def is_ffi_safe_type(t, structs, seen=None):
    if t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64"):
        return True
    if is_struct_type(t):
        sd = structs.get(t[1])
        if sd is None:
            return False
        if seen is None:
            seen = set()
        if t in seen:
            return False
        seen.add(t)
        try:
            return all(is_ffi_safe_type(fd.type_ref.resolved, structs, seen)
                       for fd in sd.fields)
        finally:
            seen.discard(t)
    return False


class Param:
    __slots__ = ("type_ref", "name_tok", "resolved_type", "sym")

    def __init__(self, type_ref, name_tok):
        self.type_ref = type_ref
        self.name_tok = name_tok
        self.resolved_type = None
        self.sym = None


class FieldDecl:
    __slots__ = ("type_ref", "name_tok")

    def __init__(self, type_ref, name_tok):
        self.type_ref = type_ref
        self.name_tok = name_tok


class VariantDecl:
    __slots__ = ("name_tok", "payload")

    def __init__(self, name_tok, payload):
        self.name_tok = name_tok
        self.payload = payload


class StructDecl:
    __slots__ = ("name_tok", "fields", "typ", "type_params", "drop_fn",
                 "repr_c")

    def __init__(self, name_tok, fields, type_params=None):
        self.name_tok = name_tok
        self.fields = fields
        self.typ = ("struct", name_tok.text)
        self.type_params = type_params if type_params is not None else []
        self.drop_fn = None
        self.repr_c = False


class EnumDecl:
    __slots__ = ("name_tok", "variants", "typ", "type_params")

    def __init__(self, name_tok, variants, type_params=None):
        self.name_tok = name_tok
        self.variants = variants
        self.typ = ("enum", name_tok.text)
        self.type_params = type_params if type_params is not None else []


class FunctionDecl:
    __slots__ = ("ret_type", "name_tok", "params", "body", "resolved_ret",
                 "is_extern", "abi", "abi_tok", "clauses", "result_sym",
                 "old_syms", "type_params", "bindings", "is_drop",
                 "drop_type_tok", "is_export", "is_prototype")

    def __init__(self, ret_type, name_tok, params, body, is_extern=False,
                 abi=None, abi_tok=None, clauses=None, type_params=None,
                 is_drop=False, drop_type_tok=None, is_export=False,
                 is_prototype=False):
        self.ret_type = ret_type
        self.name_tok = name_tok
        self.params = params
        self.body = body
        self.resolved_ret = None
        self.is_extern = is_extern
        self.abi = abi
        self.abi_tok = abi_tok
        self.clauses = clauses if clauses is not None else []
        self.result_sym = None
        self.old_syms = {}
        self.type_params = type_params if type_params is not None else []
        self.bindings = None
        self.is_drop = is_drop
        self.drop_type_tok = drop_type_tok
        self.is_export = is_export
        self.is_prototype = is_prototype


class ConstDecl:
    __slots__ = ("name_tok", "type_ref", "init", "kw_tok", "typ", "value",
                 "state")

    def __init__(self, name_tok, type_ref, init, kw_tok):
        self.name_tok = name_tok
        self.type_ref = type_ref
        self.init = init
        self.kw_tok = kw_tok
        self.typ = None
        self.value = None
        self.state = 0


class GlobalDecl:
    __slots__ = ("name_tok", "type_ref", "init", "kw_tok", "typ", "value")

    def __init__(self, name_tok, type_ref, init, kw_tok):
        self.name_tok = name_tok
        self.type_ref = type_ref
        self.init = init
        self.kw_tok = kw_tok
        self.typ = None
        self.value = None


class Program:
    __slots__ = ("funcs", "structs", "enums", "consts", "globals", "protos",
                 "items", "imports")

    def __init__(self, funcs, structs, enums, items, imports=None,
                 consts=None, globals=None, protos=None):
        self.funcs = funcs
        self.structs = structs
        self.enums = enums
        self.consts = consts if consts is not None else []
        self.globals = globals if globals is not None else []
        self.protos = protos if protos is not None else []
        self.items = items
        self.imports = imports if imports is not None else []


class Block:
    __slots__ = ("items", "open_tok", "close_tok")

    def __init__(self, items, open_tok, close_tok):
        self.items = items
        self.open_tok = open_tok
        self.close_tok = close_tok


class UncheckedStmt:
    __slots__ = ("kw_tok", "proof", "proof_tok", "body")

    def __init__(self, kw_tok, proof, proof_tok, body):
        self.kw_tok = kw_tok
        self.proof = proof
        self.proof_tok = proof_tok
        self.body = body


class LocalDecl:
    __slots__ = ("type_ref", "name_tok", "init", "sym")

    def __init__(self, type_ref, name_tok, init):
        self.type_ref = type_ref
        self.name_tok = name_tok
        self.init = init
        self.sym = None


class AssignStmt:
    __slots__ = ("target", "rhs", "op", "op_tok")

    def __init__(self, target, rhs, op=None, op_tok=None):
        self.target = target
        self.rhs = rhs
        self.op = op
        self.op_tok = op_tok


class ExprStmt:
    __slots__ = ("expr",)

    def __init__(self, expr):
        self.expr = expr


class EmptyStmt:
    __slots__ = ("tok",)

    def __init__(self, tok):
        self.tok = tok


class DeferStmt:
    __slots__ = ("kw_tok", "body")

    def __init__(self, kw_tok, body):
        self.kw_tok = kw_tok
        self.body = body


class IfStmt:
    __slots__ = ("cond", "then_stmt", "else_stmt")

    def __init__(self, cond, then_stmt, else_stmt):
        self.cond = cond
        self.then_stmt = then_stmt
        self.else_stmt = else_stmt


class ContractClause:
    __slots__ = ("kind", "expr", "tok")

    def __init__(self, kind, expr, tok):
        self.kind = kind
        self.expr = expr
        self.tok = tok


class WhileStmt:
    __slots__ = ("cond", "body", "clauses", "label_tok", "backward_target")

    def __init__(self, cond, body, clauses=None, label_tok=None):
        self.cond = cond
        self.body = body
        self.clauses = clauses if clauses is not None else []
        self.label_tok = label_tok
        self.backward_target = False


class ForStmt:
    __slots__ = ("init", "cond", "step", "body", "clauses", "label_tok",
                 "backward_target")

    def __init__(self, init, cond, step, body, clauses=None, label_tok=None):
        self.init = init
        self.cond = cond
        self.step = step
        self.body = body
        self.clauses = clauses if clauses is not None else []
        self.label_tok = label_tok
        self.backward_target = False


class LoopStmt:
    __slots__ = ("body", "label_tok", "backward_target")

    def __init__(self, body, label_tok=None):
        self.body = body
        self.label_tok = label_tok
        self.backward_target = False


class DoWhileStmt:
    __slots__ = ("body", "cond", "label_tok", "backward_target")

    def __init__(self, body, cond, label_tok=None):
        self.body = body
        self.cond = cond
        self.label_tok = label_tok
        self.backward_target = False


class ReturnStmt:
    __slots__ = ("tok", "expr")

    def __init__(self, tok, expr):
        self.tok = tok
        self.expr = expr


class BreakStmt:
    __slots__ = ("tok", "label_tok")

    def __init__(self, tok, label_tok=None):
        self.tok = tok
        self.label_tok = label_tok


class ContinueStmt:
    __slots__ = ("tok", "label_tok")

    def __init__(self, tok, label_tok=None):
        self.tok = tok
        self.label_tok = label_tok


class LabeledStmt:
    __slots__ = ("label_tok", "body", "backward_target")

    def __init__(self, label_tok, body):
        self.label_tok = label_tok
        self.body = body
        self.backward_target = False


class GotoStmt:
    __slots__ = ("tok", "label_tok")

    def __init__(self, tok, label_tok):
        self.tok = tok
        self.label_tok = label_tok


class MatchPattern:
    __slots__ = ("kind", "tok", "enum_tok", "variant_tok", "bind_toks",
                 "bool_value", "int_neg", "int_value", "variant_index",
                 "bind_syms")

    def __init__(self, kind, tok, enum_tok=None, variant_tok=None,
                 bind_toks=None, bool_value=False, int_neg=False,
                 int_value=0):
        self.kind = kind
        self.tok = tok
        self.enum_tok = enum_tok
        self.variant_tok = variant_tok
        self.bind_toks = bind_toks if bind_toks is not None else []
        self.bool_value = bool_value
        self.int_neg = int_neg
        self.int_value = int_value
        self.variant_index = None
        self.bind_syms = []


class MatchArm:
    __slots__ = ("pattern", "guard", "body", "value")

    def __init__(self, pattern, guard, body, value):
        self.pattern = pattern
        self.guard = guard
        self.body = body
        self.value = value


class MatchStmt:
    __slots__ = ("kw_tok", "scrutinee", "arms", "close_tok")

    def __init__(self, kw_tok, scrutinee, arms, close_tok):
        self.kw_tok = kw_tok
        self.scrutinee = scrutinee
        self.arms = arms
        self.close_tok = close_tok


class FieldInit:
    __slots__ = ("name_tok", "value", "field_index")

    def __init__(self, name_tok, value):
        self.name_tok = name_tok
        self.value = value
        self.field_index = None


class Expr:
    __slots__ = ("pos", "typ", "folded_float")

    def __init__(self, pos):
        self.pos = pos
        self.typ = None
        self.folded_float = None


class IntLit(Expr):
    __slots__ = ("value", "tok")

    def __init__(self, value, tok):
        super().__init__((tok.line, tok.col))
        self.value = value
        self.tok = tok


class FloatLit(Expr):
    __slots__ = ("text", "tok")

    def __init__(self, text, tok):
        super().__init__((tok.line, tok.col))
        self.text = text
        self.tok = tok


class BoolLit(Expr):
    __slots__ = ("value", "tok")

    def __init__(self, value, tok):
        super().__init__((tok.line, tok.col))
        self.value = value
        self.tok = tok


class StrLit(Expr):
    __slots__ = ("value", "tok")

    def __init__(self, value, tok):
        super().__init__((tok.line, tok.col))
        self.value = value
        self.tok = tok


class Var(Expr):
    __slots__ = ("name", "tok", "sym", "moved_out", "is_const",
                 "const_value", "is_global")

    def __init__(self, name, tok):
        super().__init__((tok.line, tok.col))
        self.name = name
        self.tok = tok
        self.sym = None
        self.moved_out = False
        self.is_const = False
        self.const_value = None
        self.is_global = False


class Call(Expr):
    __slots__ = ("name", "tok", "args", "is_old", "old_sym", "type_args",
                 "resolved_name", "intrinsic_type")

    def __init__(self, name, tok, args, type_args=None):
        super().__init__((tok.line, tok.col))
        self.name = name
        self.tok = tok
        self.args = args
        self.is_old = False
        self.old_sym = None
        self.type_args = type_args if type_args is not None else []
        self.resolved_name = None
        self.intrinsic_type = None


class Unary(Expr):
    __slots__ = ("op", "tok", "operand", "folded_int", "sym")

    def __init__(self, op, tok, operand):
        super().__init__((tok.line, tok.col))
        self.op = op
        self.tok = tok
        self.operand = operand
        self.folded_int = None
        self.sym = None


class Binary(Expr):
    __slots__ = ("op", "tok", "left", "right")

    def __init__(self, op, tok, left, right):
        super().__init__(left.pos)
        self.op = op
        self.tok = tok
        self.left = left
        self.right = right


class Group(Expr):
    __slots__ = ("tok", "inner")

    def __init__(self, tok, inner):
        super().__init__((tok.line, tok.col))
        self.tok = tok
        self.inner = inner


class Field(Expr):
    __slots__ = ("base", "field_tok", "dot_tok", "field_index", "sym",
                 "moved_sym")

    def __init__(self, base, field_tok, dot_tok):
        super().__init__(base.pos)
        self.base = base
        self.field_tok = field_tok
        self.dot_tok = dot_tok
        self.field_index = None
        self.sym = None
        self.moved_sym = None


class Borrow(Expr):
    __slots__ = ("is_mut", "amp_tok", "operand")

    def __init__(self, is_mut, amp_tok, operand):
        super().__init__((amp_tok.line, amp_tok.col))
        self.is_mut = is_mut
        self.amp_tok = amp_tok
        self.operand = operand


class Cast(Expr):
    __slots__ = ("operand", "as_tok", "type_ref")

    def __init__(self, operand, as_tok, type_ref):
        super().__init__(operand.pos)
        self.operand = operand
        self.as_tok = as_tok
        self.type_ref = type_ref


class TryExpr(Expr):
    __slots__ = ("q_tok", "operand", "result_type", "ret_type",
                 "ok_variant", "err_variant", "typ")

    def __init__(self, q_tok, operand):
        super().__init__(operand.pos)
        self.q_tok = q_tok
        self.operand = operand
        self.result_type = None
        self.ret_type = None
        self.ok_variant = 0
        self.err_variant = 1
        self.typ = None


class StructLit(Expr):
    __slots__ = ("name_tok", "fields", "struct_type", "type_args")

    def __init__(self, name_tok, fields, type_args=None):
        super().__init__((name_tok.line, name_tok.col))
        self.name_tok = name_tok
        self.fields = fields
        self.struct_type = None
        self.type_args = type_args if type_args is not None else []


class VariantCtor(Expr):
    __slots__ = ("name_tok", "cc_tok", "variant_tok", "args",
                 "variant_index", "type_args")

    def __init__(self, name_tok, cc_tok, variant_tok, args, type_args=None):
        super().__init__((name_tok.line, name_tok.col))
        self.name_tok = name_tok
        self.cc_tok = cc_tok
        self.variant_tok = variant_tok
        self.args = args
        self.variant_index = None
        self.type_args = type_args if type_args is not None else []


class Index(Expr):
    __slots__ = ("base", "idx", "bracket_tok", "sym", "array_type",
                 "str_index")

    def __init__(self, base, idx, bracket_tok):
        super().__init__(base.pos)
        self.base = base
        self.idx = idx
        self.bracket_tok = bracket_tok
        self.sym = None
        self.array_type = None
        self.str_index = False


class ArrayLit(Expr):
    __slots__ = ("items", "tok", "array_type")

    def __init__(self, tok, items):
        super().__init__((tok.line, tok.col))
        self.items = items
        self.tok = tok
        self.array_type = None


class Spawn(Expr):
    __slots__ = ("name_tok", "args")

    def __init__(self, kw_tok, name_tok, args):
        super().__init__((kw_tok.line, kw_tok.col))
        self.name_tok = name_tok
        self.args = args
class MatchExpr(Expr):
    __slots__ = ("kw_tok", "scrutinee", "arms", "close_tok")

    def __init__(self, kw_tok, scrutinee, arms, close_tok):
        super().__init__((kw_tok.line, kw_tok.col))
        self.kw_tok = kw_tok
        self.scrutinee = scrutinee
        self.arms = arms
        self.close_tok = close_tok


class FormatSpec:
    __slots__ = ("tok", "raw", "present", "align", "sign", "zero",
                 "width", "has_precision", "precision", "typ",
                 "align_off", "sign_off", "zero_off", "width_off",
                 "dot_off", "precision_off", "type_off")

    def __init__(self, tok, raw):
        self.tok = tok
        self.raw = raw
        self.present = True
        self.align = None
        self.sign = None
        self.zero = False
        self.width = 0
        self.has_precision = False
        self.precision = 0
        self.typ = None
        self.align_off = None
        self.sign_off = None
        self.zero_off = None
        self.width_off = None
        self.dot_off = None
        self.precision_off = None
        self.type_off = None


class Interp(Expr):
    __slots__ = ("parts", "tok")

    def __init__(self, parts, tok):
        super().__init__((tok.line, tok.col))
        self.parts = parts
        self.tok = tok


# ---------------------------------------------------------------------------
# Parser
# ---------------------------------------------------------------------------


class Parser:
    def __init__(self, tokens):
        self.tokens = tokens
        self.idx = 0

    @property
    def cur(self):
        return self.tokens[self.idx]

    def peek(self, k=1):
        j = self.idx + k
        if j >= len(self.tokens):
            return self.tokens[-1]
        return self.tokens[j]

    def advance(self):
        tok = self.tokens[self.idx]
        if self.idx < len(self.tokens) - 1:
            self.idx += 1
        return tok

    def error(self, code, tok=None, detail=None):
        tok = self.cur if tok is None else tok
        fail(code, tok.line, tok.col, detail)

    def expect_punct(self, text):
        if not self.cur.is_punct(text):
            self.error("E0202", detail=f"expected '{text}'")
        return self.advance()

    def expect_kw(self, text):
        if not self.cur.is_kw(text):
            self.error("E0202", detail=f"expected '{text}'")
        return self.advance()

    def expect_ident(self):
        if self.cur.kind != "IDENT":
            if self.cur.is_kw("const") or self.cur.is_kw("global"):
                self.error(
                    "E0347",
                    detail=f"'{self.cur.text}' is a reserved keyword; rename the identifier",
                )
            if (self.cur.is_kw("loop") or self.cur.is_kw("do") or
                    self.cur.is_kw("defer") or self.cur.is_kw("goto")):
                self.error(
                    "E0347",
                    detail=f"'{self.cur.text}' is a reserved keyword; rename the identifier",
                )
            if self.cur.is_kw("for") or self.cur.is_kw("import"):
                self.error(
                    "E0347", detail=(
                        f"'{self.cur.text}' is a reserved keyword since 0.5.0-m4; "
                        "rename the identifier (see docs/guide/migration/0.5.0-m4.md)"
                    )
                )
            self.error("E0202", detail="expected identifier")
        return self.advance()

    def parse_type_args(self):
        self.expect_punct("[")
        args = []
        if self.cur.is_punct("]"):
            self.error("E0202", self.cur, detail="expected type argument")
        while True:
            args.append(self.parse_type())
            if self.cur.is_punct(","):
                self.advance()
                continue
            if self.cur.is_punct("]"):
                break
            self.error("E0202", detail="expected ',' or ']'")
        self.expect_punct("]")
        return args

    def parse_generic_params(self):
        params = []
        if not self.cur.is_punct("["):
            return params
        self.advance()
        if self.cur.is_punct("]"):
            self.error("E0202", self.cur, detail="expected type parameter")
        while True:
            tok = self.cur
            if tok.kind != "IDENT":
                self.error("E0202", tok, detail="expected type parameter name")
            self.advance()
            params.append(tok.text)
            if self.cur.is_punct(","):
                self.advance()
                continue
            if self.cur.is_punct("]"):
                break
            self.error("E0202", detail="expected ',' or ']'")
        self.expect_punct("]")
        return params

    def parse_type(self):
        start = self.cur
        is_ref = False
        ref_mut = False
        if start.is_punct("&"):
            is_ref = True
            self.advance()
            if self.cur.is_kw("mut"):
                ref_mut = True
                self.advance()
        tok = self.cur
        if tok.kind == "TYPE":
            self.advance()
            tr = TypeRef(is_ref, ref_mut, True, tok.text, tok, start)
        elif tok.kind == "IDENT":
            self.advance()
            tr = TypeRef(is_ref, ref_mut, False, tok.text, tok, start)
        else:
            self.error("E0202", tok, detail="expected type")
        if self.cur.is_punct("["):
            if tok.kind == "IDENT" and self.peek(1).kind != "INT":
                tr.type_args = self.parse_type_args()
            else:
                self.expect_punct("[")
                num = self.cur
                if num.kind != "INT":
                    self.error("E0202", num, detail="expected array length")
                self.advance()
                self.expect_punct("]")
                if num.value == 0 or num.value > 65536:
                    self.error("E0343", num, detail="array length must be 1..65536")
                tr.array_len = num.value
        return tr

    def can_start_expr(self, tok):
        if tok.kind in ("INT", "FLOAT", "STR", "BOOL", "IDENT"):
            return True
        if tok.is_kw("spawn"):
            return True
        if tok.kind == "PUNCT" and tok.text in ("(", "[", "-", "!", "~", "*", "&"):
            return True
        return False

    def is_type_start(self, tok):
        return tok.kind in ("TYPE", "IDENT") or tok.is_punct("&")

    def parse_program(self):
        funcs = []
        structs = []
        enums = []
        consts = []
        globals_ = []
        protos = []
        items = []
        imports = []
        while self.cur.kind != "EOF":
            if self.cur.is_kw("import"):
                kw = self.advance()
                parts = []
                if self.cur.kind != "IDENT":
                    self.error("E0202", self.cur, detail="expected module name")
                while True:
                    parts.append(self.expect_ident().text)
                    if self.cur.is_punct("::"):
                        self.advance()
                        if self.cur.kind != "IDENT":
                            self.error("E0202", self.cur,
                                       detail="expected module name")
                        continue
                    break
                self.expect_punct(";")
                imports.append((parts, kw))
            elif self.cur.is_kw("struct"):
                sd = self.parse_struct()
                structs.append(sd)
                items.append(("struct", sd))
            elif self.cur.is_punct("@"):
                at = self.advance()
                an = self.cur
                if an.kind != "IDENT" or an.text != "repr":
                    self.error("E0351", an, detail="unknown attribute")
                self.advance()
                self.expect_punct("(")
                ct = self.cur
                if ct.kind != "IDENT" or ct.text != "c":
                    self.error("E0351", ct, detail="expected @repr(c)")
                self.advance()
                self.expect_punct(")")
                if not self.cur.is_kw("struct"):
                    self.error("E0351", at,
                               detail="attribute only applies to struct declarations")
                sd = self.parse_struct()
                if sd.type_params:
                    self.error("E0351", at,
                               detail="@repr(c) structs cannot be generic")
                sd.repr_c = True
                structs.append(sd)
                items.append(("struct", sd))
            elif self.cur.is_kw("enum"):
                ed = self.parse_enum()
                enums.append(ed)
                items.append(("enum", ed))
            elif self.cur.is_kw("extern"):
                fn = self.parse_extern_decl()
                funcs.append(fn)
                items.append(("function", fn))
            elif self.cur.is_kw("drop"):
                fn = self.parse_drop_decl()
                funcs.append(fn)
                items.append(("function", fn))
            elif self.cur.is_kw("const"):
                cd = self.parse_const_decl()
                consts.append(cd)
                items.append(("const", cd))
            elif self.cur.is_kw("global"):
                gd = self.parse_global_decl()
                globals_.append(gd)
                items.append(("global", gd))
            elif self.is_type_start(self.cur):
                fn = self.parse_function_decl()
                if fn.is_prototype:
                    protos.append(fn)
                    items.append(("prototype", fn))
                else:
                    funcs.append(fn)
                    items.append(("function", fn))
            else:
                self.error("E0201")
        return Program(funcs, structs, enums, items, imports, consts,
                       globals_, protos)

    def parse_const_decl(self):
        kw = self.advance()  # const
        name_tok = self.cur
        if name_tok.kind != "IDENT":
            self.error("E0202", name_tok, detail="expected constant name")
        self.advance()
        self.expect_punct(":")
        type_ref = self.parse_type()
        self.expect_punct("=")
        init = self.parse_expression(0)
        self.expect_punct(";")
        return ConstDecl(name_tok, type_ref, init, kw)

    def parse_global_decl(self):
        kw = self.advance()  # global
        name_tok = self.cur
        if name_tok.kind != "IDENT":
            self.error("E0202", name_tok,
                       detail="expected global variable name")
        self.advance()
        self.expect_punct(":")
        type_ref = self.parse_type()
        self.expect_punct("=")
        init = self.parse_expression(0)
        self.expect_punct(";")
        return GlobalDecl(name_tok, type_ref, init, kw)

    def parse_function_decl(self):
        ret_type = self.parse_type()
        name_tok = self.expect_ident()
        type_params = self.parse_generic_params()
        if self.cur.is_punct("=") or self.cur.is_punct(";"):
            self.error("E0204", name_tok)
        if not self.cur.is_punct("("):
            self.error("E0202", detail="expected '('")
        self.advance()
        params = self.parse_params()
        clauses = []
        while self.cur.is_kw("requires") or self.cur.is_kw("ensures"):
            tok = self.advance()
            expr = self.parse_expression(0)
            self.expect_punct(";")
            clauses.append(ContractClause(tok.text, expr, tok))
        if self.cur.is_punct(";"):
            self.advance()
            return FunctionDecl(ret_type, name_tok, params, None,
                                clauses=clauses, type_params=type_params,
                                is_prototype=True)
        if not self.cur.is_punct("{"):
            self.error("E0202", detail="expected '{' or ';'")
        body = self.parse_block(1, 1)
        return FunctionDecl(ret_type, name_tok, params, body,
                            clauses=clauses, type_params=type_params)

    def parse_extern_decl(self):
        self.advance()  # extern
        abi = self.cur
        if abi.kind != "STR":
            self.error("E0202", abi, detail="expected C ABI string literal")
        self.advance()
        ret_type = self.parse_type()
        name_tok = self.expect_ident()
        if not self.cur.is_punct("("):
            self.error("E0202", detail="expected '('")
        self.advance()
        params = self.parse_params()
        if self.cur.is_punct("{"):
            body = self.parse_block(1, 1)
            return FunctionDecl(ret_type, name_tok, params, body,
                                is_extern=False, abi=abi.value, abi_tok=abi,
                                is_export=True)
        self.expect_punct(";")
        return FunctionDecl(ret_type, name_tok, params, None,
                            is_extern=True, abi=abi.value, abi_tok=abi)

    def parse_drop_decl(self):
        kw = self.advance()  # drop
        type_tok = self.cur
        if type_tok.kind != "IDENT":
            self.error("E0202", type_tok, detail="expected type name after drop")
        self.advance()
        if not self.cur.is_punct("{"):
            self.error("E0202", detail="expected '{'")
        body = self.parse_block(1, 1)
        synth_name = Token("IDENT", "drop$" + type_tok.text, None,
                           type_tok.line, type_tok.col, type_tok.offset)
        void_tok = Token("TYPE", "void", None, kw.line, kw.col, kw.offset)
        ret = TypeRef(False, False, True, "void", void_tok, void_tok)
        self_ty = TypeRef(False, False, False, type_tok.text, type_tok,
                          type_tok)
        self_tok = Token("IDENT", "self", None, type_tok.line, type_tok.col,
                         type_tok.offset)
        params = [Param(self_ty, self_tok)]
        return FunctionDecl(ret, synth_name, params, body, is_drop=True,
                            drop_type_tok=type_tok)

    def parse_params(self):
        params = []
        if self.cur.is_punct(")"):
            self.advance()
            return params
        while True:
            if not self.is_type_start(self.cur):
                self.error("E0202", detail="expected type")
            if len(params) >= MAX_PARAMS:
                self.error("E0205", self.cur, detail="too many parameters")
            type_ref = self.parse_type()
            name_tok = self.expect_ident()
            params.append(Param(type_ref, name_tok))
            if self.cur.is_punct(","):
                self.advance()
                continue
            if self.cur.is_punct(")"):
                self.advance()
                return params
            self.error("E0202", detail="expected ',' or ')'")

    def parse_struct(self):
        self.advance()  # struct
        name_tok = self.cur
        if name_tok.kind != "IDENT":
            self.error("E0202", name_tok, detail="expected type name")
        self.advance()
        type_params = self.parse_generic_params()
        if not self.cur.is_punct("{"):
            self.error("E0202", detail="expected '{'")
        self.advance()
        fields = []
        while not self.cur.is_punct("}"):
            if self.cur.kind == "EOF":
                self.error("E0202", detail="expected '}'")
            if len(fields) == 16:
                self.error("E0205", self.cur, detail="too many struct fields")
            tr = self.parse_type()
            ftok = self.cur
            if ftok.kind != "IDENT":
                self.error("E0202", ftok, detail="expected field name")
            self.advance()
            self.expect_punct(";")
            fields.append(FieldDecl(tr, ftok))
        if not fields:
            self.error("E0202", detail="expected field declaration")
        self.advance()  # }
        return StructDecl(name_tok, fields, type_params)

    def parse_enum(self):
        self.advance()  # enum
        name_tok = self.cur
        if name_tok.kind != "IDENT":
            self.error("E0202", name_tok, detail="expected type name")
        self.advance()
        type_params = self.parse_generic_params()
        if not self.cur.is_punct("{"):
            self.error("E0202", detail="expected '{'")
        self.advance()
        variants = []
        while not self.cur.is_punct("}"):
            if self.cur.kind == "EOF":
                self.error("E0202", detail="expected '}'")
            vtok = self.cur
            if vtok.kind != "IDENT":
                self.error("E0201", vtok, detail="expected variant name")
            if len(variants) == 64:
                self.error("E0205", vtok, detail="too many enum variants")
            self.advance()
            payload = []
            if self.cur.is_punct("("):
                self.advance()
                if self.cur.is_punct(")"):
                    self.error("E0202", self.cur, detail="expected payload type")
                while True:
                    if len(payload) == 16:
                        self.error("E0205", self.cur,
                                   detail="too many payload types")
                    payload.append(self.parse_type())
                    if self.cur.is_punct(","):
                        self.advance()
                        continue
                    if self.cur.is_punct(")"):
                        break
                    self.error("E0202", detail="expected ',' or ')'")
                self.advance()  # )
            variants.append(VariantDecl(vtok, payload))
            if self.cur.is_punct(","):
                self.advance()
                if self.cur.is_punct("}"):
                    self.error("E0202", detail="expected variant name")
                continue
            if self.cur.is_punct("}"):
                break
            self.error("E0202", detail="expected ',' or '}'")
        if not variants:
            self.error("E0202", detail="expected variant declaration")
        self.advance()  # }
        return EnumDecl(name_tok, variants, type_params)

    def parse_block(self, block_depth, stmt_depth):
        open_tok = self.cur
        if block_depth > MAX_BLOCK_DEPTH:
            self.error("E0205", open_tok, detail="block nesting depth exceeded")
        if not open_tok.is_punct("{"):
            self.error("E0202", detail="expected '{'")
        self.advance()
        items = []
        while True:
            if self.cur.kind == "EOF":
                self.error("E0202", detail="expected '}'")
            if self.cur.is_punct("}"):
                close_tok = self.advance()
                return Block(items, open_tok, close_tok)
            items.append(self.parse_block_item(stmt_depth, block_depth))

    def looks_like_ref_local_decl(self):
        i = self.idx
        toks = self.tokens
        n = len(toks)
        if i >= n:
            return False
        if toks[i].is_punct("&"):
            i += 1
            if i < n and toks[i].is_kw("mut"):
                i += 1
        if i >= n or (toks[i].kind != "TYPE" and toks[i].kind != "IDENT"):
            return False
        i += 1
        while i < n and toks[i].is_punct("["):
            depth = 0
            while i < n:
                if toks[i].is_punct("["):
                    depth += 1
                elif toks[i].is_punct("]"):
                    depth -= 1
                    i += 1
                    if depth == 0:
                        break
                    continue
                elif toks[i].kind == "EOF":
                    return False
                i += 1
        if i + 1 >= n:
            return False
        if toks[i].kind != "IDENT" and not (
                toks[i].is_kw("for") or toks[i].is_kw("import") or
                toks[i].is_kw("loop") or toks[i].is_kw("do") or
                toks[i].is_kw("defer") or toks[i].is_kw("goto")):
            return False
        return toks[i + 1].is_punct("=") or toks[i + 1].is_punct("(")

    def parse_defer(self, stmt_depth, block_depth):
        kw = self.advance()
        body = self.parse_statement(stmt_depth + 1, block_depth)
        return DeferStmt(kw, body)

    def parse_block_item(self, stmt_depth, block_depth):
        if stmt_depth > MAX_STMT_DEPTH:
            self.error("E0205", detail="statement nesting depth exceeded")
        if self.cur.is_punct("{"):
            return self.parse_statement(stmt_depth, block_depth)
        if self.cur.is_kw("const"):
            return self.parse_const_decl()
        if self.cur.is_kw("defer"):
            return self.parse_defer(stmt_depth, block_depth)
        if self.looks_like_ref_local_decl():
            return self.parse_local_decl()
        return self.parse_statement(stmt_depth, block_depth)

    def parse_local_decl(self):
        type_ref = self.parse_type()
        name_tok = self.expect_ident()
        if self.cur.is_punct("("):
            self.error("E0204", name_tok)
        if not self.cur.is_punct("="):
            self.error("E0202", detail="expected '='")
        self.advance()
        init = self.parse_expression(0)
        self.expect_punct(";")
        return LocalDecl(type_ref, name_tok, init)

    def parse_unchecked(self, stmt_depth, block_depth):
        kw = self.advance()  # unchecked
        proof_tok = self.cur
        if proof_tok.kind != "STR":
            self.error("E0202", proof_tok,
                       detail="expected invariant/proof string literal after unchecked")
        self.advance()
        body = self.parse_block(block_depth + 1, stmt_depth + 1)
        return UncheckedStmt(kw, proof_tok.value, proof_tok, body)

    def parse_statement(self, stmt_depth, block_depth):
        if stmt_depth > MAX_STMT_DEPTH:
            self.error("E0205", detail="statement nesting depth exceeded")
        tok = self.cur
        if (self.looks_like_ref_local_decl() or tok.is_kw("struct") or
                tok.is_kw("enum") or tok.is_kw("extern") or
                tok.is_kw("const") or tok.is_kw("global")):
            self.error("E0204", tok)
        if tok.is_kw("defer"):
            self.error("E0357", tok,
                       detail="defer statement is only allowed directly in a block")
        if tok.kind == "IDENT" and self.peek(1).is_punct(":"):
            label_tok = self.advance()
            self.advance()
            nxt = self.cur
            if nxt.is_kw("while"):
                return self.parse_while(stmt_depth, block_depth, label_tok)
            if nxt.is_kw("for"):
                return self.parse_for(stmt_depth, block_depth, label_tok)
            if nxt.is_kw("loop"):
                return self.parse_loop(stmt_depth, block_depth, label_tok)
            if nxt.is_kw("do"):
                return self.parse_do(stmt_depth, block_depth, label_tok)
            body = self.parse_statement(stmt_depth + 1, block_depth)
            return LabeledStmt(label_tok, body)
        if tok.is_punct("{"):
            return self.parse_block(block_depth + 1, stmt_depth + 1)
        if tok.kind == "KW":
            if tok.text == "if":
                return self.parse_if(stmt_depth, block_depth)
            if tok.text == "while":
                return self.parse_while(stmt_depth, block_depth)
            if tok.text == "for":
                return self.parse_for(stmt_depth, block_depth)
            if tok.text == "loop":
                return self.parse_loop(stmt_depth, block_depth)
            if tok.text == "do":
                return self.parse_do(stmt_depth, block_depth)
            if tok.text == "return":
                return self.parse_return()
            if tok.text == "break":
                self.advance()
                lbl = None
                if self.cur.kind == "IDENT":
                    lbl = self.advance()
                self.expect_punct(";")
                return BreakStmt(tok, lbl)
            if tok.text == "continue":
                self.advance()
                lbl = None
                if self.cur.kind == "IDENT":
                    lbl = self.advance()
                self.expect_punct(";")
                return ContinueStmt(tok, lbl)
            if tok.text == "goto":
                self.advance()
                lbl = self.expect_ident()
                self.expect_punct(";")
                return GotoStmt(tok, lbl)
            if tok.text == "match":
                return self.parse_match(stmt_depth, block_depth)
            if tok.text == "unchecked":
                return self.parse_unchecked(stmt_depth, block_depth)
            if tok.text == "spawn":
                return self.parse_expr_or_assign()
            self.error("E0201")
        if tok.is_punct(";"):
            self.advance()
            return EmptyStmt(tok)
        if self.can_start_expr(tok):
            return self.parse_expr_or_assign()
        self.error("E0201")

    def is_syntax_lvalue(self, e):
        if isinstance(e, Var):
            return True
        if isinstance(e, Field):
            return self.is_syntax_lvalue(e.base)
        if isinstance(e, Index):
            return self.is_syntax_lvalue(e.base)
        if isinstance(e, Unary) and e.op == "*":
            return isinstance(e.operand, Var)
        return False

    def is_compound_op(self, tok):
        return (tok.kind == "PUNCT" and
                tok.text in ("+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
                             "<<=", ">>="))

    def compound_binop(self, tok):
        if not self.is_compound_op(tok):
            return None
        return tok.text[:-1]

    def parse_expr_or_assign(self):
        start = self.cur
        e = self.parse_expression(0)
        if self.cur.is_punct("=") or self.is_compound_op(self.cur):
            op_tok = self.cur
            op = self.compound_binop(op_tok)
            if not self.is_syntax_lvalue(e):
                self.error("E0202", op_tok, detail="expected ';'")
            self.advance()
            rhs = self.parse_expression(0)
            self.expect_punct(";")
            return AssignStmt(e, rhs, op, op_tok)
        self.expect_punct(";")
        return ExprStmt(e)

    def parse_if(self, stmt_depth, block_depth):
        self.advance()  # if
        self.expect_punct("(")
        cond = self.parse_expression(0)
        self.expect_punct(")")
        then_stmt = self.parse_statement(stmt_depth + 1, block_depth)
        else_stmt = None
        if self.cur.is_kw("else"):
            self.advance()
            else_stmt = self.parse_statement(stmt_depth + 1, block_depth)
        return IfStmt(cond, then_stmt, else_stmt)

    def parse_while(self, stmt_depth, block_depth, label_tok=None):
        self.advance()  # while
        self.expect_punct("(")
        cond = self.parse_expression(0)
        self.expect_punct(")")
        clauses = []
        while self.cur.is_kw("invariant") or self.cur.is_kw("decreases"):
            tok = self.advance()
            expr = self.parse_expression(0)
            self.expect_punct(";")
            clauses.append(ContractClause(tok.text, expr, tok))
        body = self.parse_statement(stmt_depth + 1, block_depth)
        return WhileStmt(cond, body, clauses, label_tok)

    def parse_simple_step(self):
        start = self.cur
        e = self.parse_expression(0)
        if self.cur.is_punct("=") or self.is_compound_op(self.cur):
            op_tok = self.cur
            op = self.compound_binop(op_tok)
            self.advance()
            rhs = self.parse_expression(0)
            if not self.is_syntax_lvalue(e):
                self.error("E0202", start,
                           detail="expected assignment target in for step")
            return AssignStmt(e, rhs, op, op_tok)
        return ExprStmt(e)

    def parse_for(self, stmt_depth, block_depth, label_tok=None):
        self.advance()  # for
        self.expect_punct("(")
        init = None
        if self.cur.is_punct(";"):
            self.advance()
        else:
            if not self.looks_like_ref_local_decl():
                self.error("E0202", self.cur,
                           detail="expected local declaration in for initializer")
            init = self.parse_local_decl()
        cond = self.parse_expression(0)
        self.expect_punct(";")
        step = None
        if not self.cur.is_punct(")"):
            step = self.parse_simple_step()
        self.expect_punct(")")
        clauses = []
        while self.cur.is_kw("invariant") or self.cur.is_kw("decreases"):
            tok = self.advance()
            expr = self.parse_expression(0)
            self.expect_punct(";")
            clauses.append(ContractClause(tok.text, expr, tok))
        body = self.parse_statement(stmt_depth + 1, block_depth)
        return ForStmt(init, cond, step, body, clauses, label_tok)

    def parse_loop(self, stmt_depth, block_depth, label_tok=None):
        self.advance()  # loop
        if self.cur.is_kw("invariant") or self.cur.is_kw("decreases"):
            self.error(
                "E0355", self.cur,
                detail="contracts are not supported on loop statements; use a while or for loop")
        body = self.parse_statement(stmt_depth + 1, block_depth)
        return LoopStmt(body, label_tok)

    def parse_do(self, stmt_depth, block_depth, label_tok=None):
        self.advance()  # do
        if self.cur.is_kw("invariant") or self.cur.is_kw("decreases"):
            self.error(
                "E0355", self.cur,
                detail="contracts are not supported on do-while statements; use a while or for loop")
        body = self.parse_block(block_depth + 1, stmt_depth + 1)
        self.expect_kw("while")
        self.expect_punct("(")
        cond = self.parse_expression(0)
        self.expect_punct(")")
        if self.cur.is_kw("invariant") or self.cur.is_kw("decreases"):
            self.error(
                "E0355", self.cur,
                detail="contracts are not supported on do-while statements; use a while or for loop")
        self.expect_punct(";")
        return DoWhileStmt(body, cond, label_tok)

    def parse_return(self):
        tok = self.advance()  # return
        if self.cur.is_punct(";"):
            self.advance()
            return ReturnStmt(tok, None)
        expr = self.parse_expression(0)
        self.expect_punct(";")
        return ReturnStmt(tok, expr)

    def parse_pattern(self):
        tok = self.cur
        if tok.kind == "IDENT":
            if tok.text == "_":
                self.advance()
                return MatchPattern("wildcard", tok)
            enum_tok = self.advance()
            self.expect_punct("::")
            if self.cur.kind != "IDENT":
                self.error("E0202", detail="expected variant name")
            variant_tok = self.advance()
            binds = []
            if self.cur.is_punct("("):
                self.advance()
                if self.cur.is_punct(")"):
                    self.error("E0202", self.cur, detail="expected binding name")
                while True:
                    if self.cur.kind != "IDENT":
                        self.error("E0202", detail="expected binding name")
                    binds.append(self.advance())
                    if self.cur.is_punct(","):
                        self.advance()
                        continue
                    if self.cur.is_punct(")"):
                        break
                    self.error("E0202", detail="expected ',' or ')'")
                self.advance()  # )
            return MatchPattern("enum", enum_tok, enum_tok=enum_tok,
                                variant_tok=variant_tok, bind_toks=binds)
        if tok.kind == "BOOL":
            self.advance()
            return MatchPattern("bool", tok, bool_value=tok.value)
        if tok.kind == "INT":
            self.advance()
            return MatchPattern("int", tok, int_neg=False,
                                int_value=tok.value)
        if tok.is_punct("-"):
            minus = self.advance()
            if self.cur.kind != "INT":
                self.error("E0202", detail="expected integer literal pattern")
            num = self.advance()
            return MatchPattern("int", minus, int_neg=True,
                                int_value=num.value)
        self.error("E0201", tok, detail="expected match arm")

    def parse_match_guard(self, depth):
        if not self.cur.is_kw("if"):
            return None
        self.advance()
        return self.parse_expression(depth)

    def parse_match(self, stmt_depth, block_depth):
        kw = self.advance()  # match
        self.expect_punct("(")
        scrut = self.parse_expression(0)
        self.expect_punct(")")
        self.expect_punct("{")
        arms = []
        while True:
            tok = self.cur
            if tok.is_punct("}"):
                close = self.advance()
                break
            if tok.kind == "EOF":
                self.error("E0202", detail="expected '}'")
            pattern = self.parse_pattern()
            guard = self.parse_match_guard(0)
            self.expect_punct("=>")
            body = self.parse_statement(stmt_depth + 1, block_depth)
            arms.append(MatchArm(pattern, guard, body, None))
        return MatchStmt(kw, scrut, arms, close)

    def parse_match_expr(self, depth):
        kw = self.advance()  # match
        if depth + 1 > MAX_EXPR_DEPTH:
            self.error("E0205", kw, detail="expression nesting depth exceeded")
        self.expect_punct("(")
        scrut = self.parse_expression(depth + 1)
        self.expect_punct(")")
        self.expect_punct("{")
        arms = []
        if not self.cur.is_punct("}"):
            while True:
                pattern = self.parse_pattern()
                guard = self.parse_match_guard(depth + 1)
                self.expect_punct("=>")
                value = self.parse_expression(depth + 1)
                arms.append(MatchArm(pattern, guard, None, value))
                if self.cur.is_punct(","):
                    self.advance()
                    if self.cur.is_punct("}"):
                        self.error("E0202", self.cur,
                                   detail="expected match arm")
                    continue
                if self.cur.is_punct("}"):
                    break
                self.error("E0202", detail="expected ',' or '}'")
        close = self.expect_punct("}")
        return MatchExpr(kw, scrut, arms, close)

    def parse_expression(self, depth):
        return self.parse_or(depth)

    def parse_or(self, depth):
        left = self.parse_and(depth)
        while self.cur.is_punct("||"):
            op_tok = self.advance()
            right = self.parse_and(depth)
            left = Binary("||", op_tok, left, right)
        return left

    def parse_and(self, depth):
        left = self.parse_equality(depth)
        while self.cur.is_punct("&&"):
            op_tok = self.advance()
            right = self.parse_equality(depth)
            left = Binary("&&", op_tok, left, right)
        return left

    def parse_equality(self, depth):
        left = self.parse_relational(depth)
        while self.cur.kind == "PUNCT" and self.cur.text in ("==", "!="):
            op_tok = self.advance()
            right = self.parse_relational(depth)
            left = Binary(op_tok.text, op_tok, left, right)
        return left

    def parse_relational(self, depth):
        left = self.parse_bit_or(depth)
        while self.cur.kind == "PUNCT" and self.cur.text in ("<", "<=", ">", ">="):
            op_tok = self.advance()
            right = self.parse_bit_or(depth)
            left = Binary(op_tok.text, op_tok, left, right)
        return left

    def parse_bit_or(self, depth):
        left = self.parse_bit_xor(depth)
        while self.cur.is_punct("|"):
            op_tok = self.advance()
            right = self.parse_bit_xor(depth)
            left = Binary("|", op_tok, left, right)
        return left

    def parse_bit_xor(self, depth):
        left = self.parse_bit_and(depth)
        while self.cur.is_punct("^"):
            op_tok = self.advance()
            right = self.parse_bit_and(depth)
            left = Binary("^", op_tok, left, right)
        return left

    def parse_bit_and(self, depth):
        left = self.parse_shift(depth)
        while self.cur.is_punct("&"):
            op_tok = self.advance()
            right = self.parse_shift(depth)
            left = Binary("&", op_tok, left, right)
        return left

    def parse_shift(self, depth):
        left = self.parse_additive(depth)
        while self.cur.kind == "PUNCT" and self.cur.text in ("<<", ">>"):
            op_tok = self.advance()
            right = self.parse_additive(depth)
            left = Binary(op_tok.text, op_tok, left, right)
        return left

    def parse_additive(self, depth):
        left = self.parse_multiplicative(depth)
        while self.cur.kind == "PUNCT" and self.cur.text in ("+", "-"):
            op_tok = self.advance()
            right = self.parse_multiplicative(depth)
            left = Binary(op_tok.text, op_tok, left, right)
        return left

    def parse_multiplicative(self, depth):
        left = self.parse_cast(depth)
        while self.cur.kind == "PUNCT" and self.cur.text in ("*", "/", "%"):
            op_tok = self.advance()
            right = self.parse_cast(depth)
            left = Binary(op_tok.text, op_tok, left, right)
        return left

    def parse_cast(self, depth):
        e = self.parse_unary(depth)
        while self.cur.is_kw("as"):
            as_tok = self.advance()
            tr = self.parse_type()
            e = Cast(e, as_tok, tr)
        return e

    def parse_unary(self, depth):
        tok = self.cur
        if tok.kind == "PUNCT" and tok.text in ("-", "!", "~", "*", "&"):
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok, detail="expression nesting depth exceeded")
            self.advance()
            is_mut = False
            if tok.is_punct("&") and self.cur.is_kw("mut"):
                is_mut = True
                self.advance()
            operand = self.parse_unary(depth + 1)
            if tok.is_punct("&"):
                return Borrow(is_mut, tok, operand)
            return Unary(tok.text, tok, operand)
        return self.parse_postfix(depth)

    def parse_postfix(self, depth):
        e = self.parse_primary(depth)
        while (self.cur.is_punct(".") or self.cur.is_punct("[") or
               self.cur.is_punct("?")):
            if self.cur.is_punct("?"):
                q = self.advance()
                e = TryExpr(q, e)
            elif self.cur.is_punct("."):
                dot = self.advance()
                if self.cur.kind != "IDENT":
                    self.error("E0202", detail="expected field name")
                ft = self.advance()
                e = Field(e, ft, dot)
            else:
                lb = self.advance()
                idx = self.parse_expression(depth + 1)
                self.expect_punct("]")
                e = Index(e, idx, lb)
        return e

    def parse_arg_list(self, inner_depth):
        self.advance()  # (
        args = []
        if self.cur.is_punct(")"):
            self.advance()
            return args
        while True:
            args.append(self.parse_expression(inner_depth))
            if self.cur.is_punct(","):
                self.advance()
                continue
            if self.cur.is_punct(")"):
                self.advance()
                return args
            self.error("E0202", detail="expected ',' or ')'")

    def looks_like_generic_suffix(self):
        i = self.idx
        toks = self.tokens
        n = len(toks)
        if i >= n or not toks[i].is_punct("["):
            return False
        depth = 0
        while i < n:
            t = toks[i]
            if t.is_punct("["):
                depth += 1
            elif t.is_punct("]"):
                depth -= 1
                if depth == 0:
                    if i + 1 >= n:
                        return False
                    nxt = toks[i + 1]
                    return (nxt.is_punct("(") or nxt.is_punct("{") or
                            nxt.is_punct("::"))
            elif t.kind == "EOF" or t.is_punct(";"):
                return False
            i += 1
        return False

    def parse_format_spec(self, tok):
        raw = tok.value
        n = len(raw)
        fs = FormatSpec(tok, raw)

        def err(i, detail=None):
            fail("E0360", tok.line, tok.col + 1 + i, detail)

        if n == 0:
            err(0, "expected format specifier after ':'")
        i = 0
        if i < n and raw[i] in b"<>^":
            fs.align = chr(raw[i])
            fs.align_off = i
            i += 1
        if i < n and raw[i] in b"+-":
            fs.sign = chr(raw[i])
            fs.sign_off = i
            i += 1
        if i < n and raw[i] == 0x30:
            fs.zero = True
            fs.zero_off = i
            i += 1
        if i < n and 49 <= raw[i] <= 57:
            fs.width_off = i
            val = 0
            while i < n and 48 <= raw[i] <= 57:
                val = val * 10 + (raw[i] - 48)
                if val > 65535:
                    err(fs.width_off, "format width out of range (1..65535)")
                i += 1
            fs.width = val
        elif i < n and raw[i] == 0x30:
            err(i, "format width must start with 1..9")
        if fs.zero and fs.width == 0:
            err(fs.zero_off, "zero padding requires a width")
        if i < n and raw[i] == 0x2E:
            fs.dot_off = i
            i += 1
            if i >= n or not (48 <= raw[i] <= 57):
                err(i if i < n else n, "expected precision digits")
            fs.has_precision = True
            fs.precision_off = i
            val = 0
            while i < n and 48 <= raw[i] <= 57:
                val = val * 10 + (raw[i] - 48)
                if val > 64:
                    err(fs.precision_off,
                        "format precision out of range (0..64)")
                i += 1
            fs.precision = val
        if i < n:
            c = chr(raw[i])
            if c not in "sdxXobfeEgG":
                err(i, "unknown format type")
            fs.typ = c
            fs.type_off = i
            i += 1
        if i < n:
            err(i, "invalid format specifier")
        if fs.zero and fs.align is not None:
            err(fs.zero_off, "zero padding cannot be combined with alignment")
        return fs

    def parse_primary(self, depth):
        tok = self.cur
        if tok.is_punct("["):
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok, detail="expression nesting depth exceeded")
            self.advance()
            items = []
            if not self.cur.is_punct("]"):
                while True:
                    items.append(self.parse_expression(depth + 1))
                    if self.cur.is_punct(","):
                        self.advance()
                        continue
                    if self.cur.is_punct("]"):
                        break
                    self.error("E0202", detail="expected ',' or ']'")
            self.expect_punct("]")
            return ArrayLit(tok, items)
        if tok.is_kw("match"):
            return self.parse_match_expr(depth)
        if tok.is_kw("spawn"):
            self.advance()
            name = self.cur
            if name.kind != "IDENT":
                self.error("E0202", name, detail="expected function name after spawn")
            self.advance()
            if not self.cur.is_punct("("):
                self.error("E0202", detail="expected '('")
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok, detail="expression nesting depth exceeded")
            args = self.parse_arg_list(depth + 1)
            return Spawn(tok, name, args)
        if tok.kind == "INT":
            self.advance()
            return IntLit(tok.value, tok)
        if tok.kind == "FLOAT":
            self.advance()
            return FloatLit(tok.text, tok)
        if tok.kind == "BOOL":
            self.advance()
            return BoolLit(tok.value, tok)
        if tok.kind == "ISTRING":
            first = tok
            chunk = self.advance()
            parts = []
            while True:
                cdata, final = chunk.value
                if cdata:
                    parts.append(("lit", cdata, None))
                if final:
                    break
                if not self.cur.is_punct("{"):
                    self.error("E0202", detail="expected '{' in interpolated string")
                self.advance()
                if depth + 1 > MAX_EXPR_DEPTH:
                    self.error("E0205", chunk,
                               detail="expression nesting depth exceeded")
                inner = self.parse_expression(depth + 1)
                fmt = None
                if self.cur.kind == "FMT":
                    fmt = self.parse_format_spec(self.advance())
                if not self.cur.is_punct("}"):
                    self.error("E0202", detail="expected '}'")
                self.advance()
                parts.append(("expr", inner, fmt))
                if self.cur.kind != "ISTRING":
                    self.error("E0202",
                               detail="expected interpolated string segment")
                chunk = self.advance()
            return Interp(parts, first)
        if tok.kind == "STR":
            self.advance()
            return StrLit(tok.value, tok)
        if tok.kind == "IDENT":
            self.advance()
            targs = []
            if self.looks_like_generic_suffix():
                targs = self.parse_type_args()
            nxt = self.cur
            if nxt.is_punct("("):
                if depth + 1 > MAX_EXPR_DEPTH:
                    self.error("E0205", tok,
                               detail="expression nesting depth exceeded")
                args = self.parse_arg_list(depth + 1)
                return Call(tok.text, tok, args, targs)
            if nxt.is_punct("::"):
                cc = self.advance()
                if self.cur.kind != "IDENT":
                    self.error("E0202", detail="expected variant name")
                vtok = self.advance()
                args = []
                if self.cur.is_punct("("):
                    if depth + 1 > MAX_EXPR_DEPTH:
                        self.error("E0205", self.cur,
                                   detail="expression nesting depth exceeded")
                    args = self.parse_arg_list(depth + 1)
                return VariantCtor(tok, cc, vtok, args, targs)
            if nxt.is_punct("{"):
                if depth + 1 > MAX_EXPR_DEPTH:
                    self.error("E0205", self.cur,
                               detail="expression nesting depth exceeded")
                self.advance()  # {
                fields = []
                if not self.cur.is_punct("}"):
                    while True:
                        if self.cur.kind != "IDENT":
                            self.error("E0202", detail="expected field name")
                        ft = self.advance()
                        self.expect_punct(":")
                        val = self.parse_expression(depth + 1)
                        fields.append(FieldInit(ft, val))
                        if self.cur.is_punct(","):
                            self.advance()
                            continue
                        if self.cur.is_punct("}"):
                            break
                        self.error("E0202", detail="expected ',' or '}'")
                if not self.cur.is_punct("}"):
                    self.error("E0202", detail="expected '}'")
                self.advance()
                return StructLit(tok, fields, targs)
            if targs:
                self.error("E0202", self.cur,
                           detail="expected '(', '::', or '{' after generic arguments")
            return Var(tok.text, tok)
        if tok.is_punct("("):
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok, detail="expression nesting depth exceeded")
            self.advance()
            inner = self.parse_expression(depth + 1)
            self.expect_punct(")")
            return Group(tok, inner)
        self.error("E0203")


# ---------------------------------------------------------------------------
# Semantic analysis / type checker
# ---------------------------------------------------------------------------


class Symbol:
    __slots__ = ("id", "name", "typ")
    next_id = 0

    def __init__(self, name, typ):
        self.id = Symbol.next_id
        Symbol.next_id += 1
        self.name = name
        self.typ = typ


def is_int_type(t):
    return t in INT_TYPES


def range_ok(n, t):
    lo, hi = TYPE_RANGES[t]
    return lo <= n <= hi


def ident_eq_tok(tok, name):
    return tok is not None and tok.text == name


class Sema:
    def __init__(self):
        self.funcs = {}
        self.structs = {}
        self.enums = {}
        self.types = {}
        self.scopes = []
        self.const_scopes = []
        self.lex_scopes = []
        self.current_fn = None
        self.loop_depth = 0
        self.loop_labels = []
        self.live = {}
        self.borrow_s = {}
        self.borrow_m = {}
        self.marks = []
        self.contract_mode = False
        self.contract_ensures = False
        self.contract_fn = None
        self.type_templates = {}
        self.type_instances = {}
        self.type_origins = {}
        self.func_templates = {}
        self.func_instances = {}
        self.tbind = []
        self.pending_fns = []
        self.next_inst = 0
        self.inst_depth = 0
        self.inst_aggregates = []
        self.consts = {}
        self.globals = {}
        self.global_names = set()
        self.proto_names = set()
        self.const_mode = False
        self.const_depth = 0
        self.const_error = "E0352"

    def fail(self, code, line, col, detail=None):
        fail(code, line, col, detail)

    def fail_tok(self, code, tok, detail=None):
        fail(code, tok.line, tok.col, detail)

    def fail_pos(self, code, pos, detail=None):
        fail(code, pos[0], pos[1], detail)

    def validate_format_spec(self, fs, typ):
        if fs is None:
            return

        def err(idx, detail=None):
            self.fail("E0360", fs.tok.line, fs.tok.col + 1 + idx, detail)

        if typ in ("str", "bool"):
            if fs.sign is not None:
                err(fs.sign_off, "sign format requires a numeric value")
            if fs.zero:
                err(fs.zero_off, "zero padding requires a numeric value")
            if fs.has_precision:
                err(fs.dot_off, "precision requires a float value")
            if fs.typ is not None and fs.typ != "s":
                err(fs.type_off, "format type requires a numeric value")
        elif is_int_type(typ):
            if fs.has_precision:
                err(fs.dot_off, "precision requires a float value")
            if fs.typ is not None and fs.typ not in "dxXob":
                err(fs.type_off, "format type requires an integer value")
        elif is_float_type(typ):
            if fs.typ is not None and fs.typ not in "feEgG":
                err(fs.type_off, "format type requires a float value")

    def type_needs_drop(self, t):
        if not is_struct_type(t):
            return False
        sd = self.structs.get(t[1])
        return sd is not None and getattr(sd, "drop_fn", None) is not None

    def type_contains_drop(self, t, seen=None):
        if is_array_type(t):
            return self.type_contains_drop(t[1], seen)
        if is_struct_type(t):
            if seen is None:
                seen = set()
            if t in seen:
                return False
            seen.add(t)
            sd = self.structs.get(t[1])
            if sd is None:
                seen.discard(t)
                return False
            if getattr(sd, "drop_fn", None) is not None:
                seen.discard(t)
                return True
            try:
                return any(self.type_contains_drop(fd.type_ref.resolved, seen)
                           for fd in sd.fields)
            finally:
                seen.discard(t)
        if is_enum_type(t):
            if seen is None:
                seen = set()
            if t in seen:
                return False
            seen.add(t)
            ed = self.enums.get(t[1])
            if ed is None:
                seen.discard(t)
                return False
            try:
                return any(self.type_contains_drop(ptr.resolved, seen)
                           for vd in ed.variants for ptr in vd.payload)
            finally:
                seen.discard(t)
        return False

    def type_reaches(self, t, target, seen=None):
        if t == target:
            return True
        if t is None:
            return False
        if seen is None:
            seen = set()
        if t in seen:
            return False
        seen.add(t)
        if is_struct_type(t):
            sd = self.structs.get(t[1])
            if sd is not None:
                for fd in sd.fields:
                    if fd.type_ref.resolved is not None and self.type_reaches(
                            fd.type_ref.resolved, target, seen):
                        return True
        elif is_enum_type(t):
            ed = self.enums.get(t[1])
            if ed is not None:
                for vd in ed.variants:
                    for ptr in vd.payload:
                        if ptr.resolved is not None and self.type_reaches(
                                ptr.resolved, target, seen):
                            return True
        elif is_array_type(t):
            if self.type_reaches(t[1], target, seen):
                return True
        return False

    def check_type_aggregate_tree(self, t, tok, seen=None):
        if t is None:
            return
        if t == "Thread":
            self.fail_tok("E0343", tok,
                          detail="Thread cannot be stored in an aggregate")
        if is_array_type(t):
            self.check_type_aggregate_tree(t[1], tok, seen)
            return
        if not (is_struct_type(t) or is_enum_type(t)):
            return
        if seen is None:
            seen = set()
        if t in seen:
            return
        seen.add(t)
        try:
            if is_struct_type(t):
                sd = self.structs.get(t[1])
                if sd is not None:
                    for fd in sd.fields:
                        self.check_type_aggregate_tree(
                            fd.type_ref.resolved, fd.type_ref.token, seen)
            else:
                ed = self.enums.get(t[1])
                if ed is not None:
                    for vd in ed.variants:
                        for ptr in vd.payload:
                            self.check_type_aggregate_tree(
                                ptr.resolved, ptr.token, seen)
        finally:
            seen.discard(t)

    def type_is_inhabited(self, target):
        inhab = set()

        def base_ok(t):
            if t is None:
                return False
            if is_array_type(t):
                return base_ok(t[1])
            if is_ref_type(t):
                return True
            return t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64",
                         "str", "chan", "mutex", "atomic", "buf")

        keys = set()
        for sd in self.structs.values():
            keys.add(sd.typ)
        for ed in self.enums.values():
            keys.add(ed.typ)
        changed = True
        while changed:
            changed = False
            for t in list(keys):
                if t in inhab:
                    continue
                kind, name = t[0], t[1]
                if kind == "struct":
                    sd = self.structs.get(name)
                    if sd is None:
                        continue
                    ok = True
                    for fd in sd.fields:
                        ft = fd.type_ref.resolved
                        if ft is None or not (ft in inhab or base_ok(ft)):
                            ok = False
                            break
                    if ok:
                        inhab.add(t)
                        changed = True
                else:
                    ed = self.enums.get(name)
                    if ed is None:
                        continue
                    for vd in ed.variants:
                        ok = True
                        for ptr in vd.payload:
                            pt = ptr.resolved
                            if pt is None or not (pt in inhab or base_ok(pt)):
                                ok = False
                                break
                        if ok:
                            inhab.add(t)
                            changed = True
                            break
        return target in inhab

    def check_one_aggregate_cycle(self, decl):
        if self.type_is_inhabited(decl.typ):
            return
        if is_struct_type(decl.typ):
            for fd in decl.fields:
                if self.type_reaches(fd.type_ref.resolved, decl.typ):
                    self.fail_tok("E0328", fd.type_ref.token,
                                  detail="recursive aggregate type has infinite size")
        else:
            for vd in decl.variants:
                for ptr in vd.payload:
                    if self.type_reaches(ptr.resolved, decl.typ):
                        self.fail_tok("E0328", ptr.token,
                                      detail="recursive aggregate type has infinite size")

    def check_aggregate_cycles(self):
        for kind, decl in self.program.items:
            if kind in ("struct", "enum") and not decl.type_params:
                self.check_one_aggregate_cycle(decl)

    def check_instantiated_aggregate_cycles(self):
        for _kind, decl in self.inst_aggregates:
            self.check_one_aggregate_cycle(decl)

    def in_function_namespace(self, name):
        return (name in BUILTIN_SIGS or name in BUILTIN_NAMES or
                name in self.funcs or name in self.proto_names)

    def const_before(self, decl):
        order = self.item_order.get(id(decl))
        if order is None:
            return False
        for cd in self.program.consts:
            if (cd.name_tok.text == decl.name_tok.text and
                    self.item_order.get(id(cd), order + 1) < order):
                return True
        return False

    def const_fail_tok(self, tok, detail):
        self.fail_tok(self.const_error, tok, detail=detail)

    def top_conflict(self, decl, kind, is_generic=False):
        name = decl.name_tok.text
        if name in BUILTIN_NAMES:
            return True
        order = self.item_order.get(id(decl), 10**9)
        n_def = 0
        n_proto = 0
        n_generic = 0
        n_other = 0
        for ikind, item in self.program.items:
            if item is decl:
                continue
            if self.item_order.get(id(item), 10**9) >= order:
                continue
            if ikind == "function":
                if item.is_drop:
                    continue
                if item.name_tok.text != name:
                    continue
                if item.is_extern or item.is_export:
                    n_other += 1
                elif getattr(item, "is_prototype", False):
                    n_proto += 1
                elif item.type_params:
                    n_generic += 1
                else:
                    n_def += 1
            elif ikind == "prototype":
                if item.name_tok.text == name:
                    n_proto += 1
            elif ikind == "const":
                if item.name_tok.text == name:
                    n_other += 1
            elif ikind == "global":
                if item.name_tok.text == name:
                    n_other += 1
        if n_other > 0:
            return True
        if kind == "prototype":
            return n_proto > 0 or n_generic > 0 or n_def > 1
        if kind == "function":
            if is_generic:
                return n_proto > 0 or n_def > 0 or n_generic > 0
            return n_def > 0 or n_generic > 0 or n_proto > 1
        return n_def > 0 or n_generic > 0 or n_proto > 0

    def eval_const_decl(self, cd):
        if cd.state == 2:
            return
        if cd.state == 1:
            self.fail_tok("E0352", cd.name_tok,
                          detail="cyclic constant declaration")
        if self.const_depth >= 256:
            self.fail_tok("E0352", cd.name_tok,
                          detail="constant dependency depth exceeded")
        cd.state = 1
        old_mode = self.const_mode
        self.const_mode = True
        self.const_depth += 1
        try:
            self.check(cd.init, cd.typ, "E0304")
            val = self.eval_const_expr(cd.init)
        finally:
            self.const_depth -= 1
            self.const_mode = old_mode
        cd.value = val
        cd.state = 2

    def const_pass(self, program):
        for i, cd in enumerate(program.consts):
            t = self.resolve_type_ref(cd.type_ref, False, False, False)
            if t not in ("bool", "i32", "i64", "u32", "u64", "str"):
                self.fail_tok("E0352", cd.type_ref.start_tok,
                              detail="constant type must be bool, integer, or str")
            cd.typ = t
            cd.state = 0
            if self.top_conflict(cd, "other"):
                self.fail_tok("E0302", cd.name_tok)
            self.consts[cd.name_tok.text] = cd
        for cd in program.consts:
            self.eval_const_decl(cd)

    def lookup_value(self, name):
        for scope in reversed(self.scopes):
            if name in scope:
                return scope[name]
        return None

    # -- types -------------------------------------------------------------

    def instantiate_type(self, tname, args, tok):
        key = (tname, tuple(args))
        if key in self.type_instances:
            return self.type_instances[key]
        tmpl = self.type_templates[tname]
        inst = copy.deepcopy(tmpl)
        inst_name = f"{tname}$g{self.next_inst}"
        self.next_inst += 1
        kind = tmpl.typ[0]
        inst.typ = (kind, inst_name)
        self.type_instances[key] = inst.typ
        self.types[inst_name] = inst.typ
        self.type_origins[inst.typ] = (tname, tuple(args))
        if kind == "struct":
            self.structs[inst_name] = inst
        else:
            self.enums[inst_name] = inst
        self.inst_aggregates.append((kind, inst))
        self.inst_depth += 1
        try:
            self.tbind.append(dict(zip(tmpl.type_params, args)))
            try:
                if kind == "struct":
                    seen = set()
                    for fd in inst.fields:
                        self.resolve_type_ref(fd.type_ref, False, False, False)
                        self.check_type_aggregate_tree(
                            fd.type_ref.resolved, fd.type_ref.token)
                        if fd.name_tok.text in seen:
                            self.fail_tok("E0302", fd.name_tok)
                        seen.add(fd.name_tok.text)
                        if self.type_contains_drop(fd.type_ref.resolved):
                            self.fail_tok("E0349", fd.type_ref.token,
                                          detail="drop types cannot be stored in aggregates")
                else:
                    seen = set()
                    for vd in inst.variants:
                        if vd.name_tok.text in seen:
                            self.fail_tok("E0302", vd.name_tok)
                        seen.add(vd.name_tok.text)
                        for ptr in vd.payload:
                            self.resolve_type_ref(ptr, False, False, False)
                            self.check_type_aggregate_tree(ptr.resolved, ptr.token)
                            if self.type_contains_drop(ptr.resolved):
                                self.fail_tok("E0349", ptr.token,
                                              detail="drop types cannot be stored in aggregates")
            finally:
                self.tbind.pop()
        finally:
            self.inst_depth -= 1
        if self.inst_depth == 0:
            self.check_instantiated_aggregate_cycles()
        return inst.typ

    def resolve_type_ref(self, tr, allow_ref, allow_void, scalar_only):
        if tr.is_ref and not allow_ref:
            self.fail_tok("E0327", tr.start_tok)
        bound = self.tbind[-1] if self.tbind else {}
        if tr.is_builtin:
            base = tr.name
            if base == "void" and not allow_void:
                self.fail_tok("E0319", tr.token)
        elif tr.name in bound and not tr.type_args:
            base = bound[tr.name]
        elif tr.name == "Thread":
            if tr.type_args:
                self.fail_tok("E0342", tr.token)
            base = "Thread"
        elif tr.name == "buf":
            if tr.type_args:
                self.fail_tok("E0342", tr.token)
            base = "buf"
        elif tr.type_args:
            if tr.name not in self.type_templates:
                self.fail_tok("E0342", tr.token)
            tmpl = self.type_templates[tr.name]
            if len(tr.type_args) != len(tmpl.type_params):
                self.fail_tok("E0342", tr.token)
            arg_types = []
            for a in tr.type_args:
                arg_types.append(self.resolve_type_ref(a, False, False, False))
            base = self.instantiate_type(tr.name, arg_types, tr.token)
        elif tr.name in self.type_templates:
            self.fail_tok("E0342", tr.token)
        elif tr.name in self.types:
            base = self.types[tr.name]
        else:
            self.fail_tok("E0303", tr.token)
        if tr.array_len:
            if base not in ("bool", "i32", "i64", "u32", "u64", "f32",
                            "f64", "str"):
                self.fail_tok("E0343", tr.token)
            base = ("array", base, tr.array_len)
        if tr.is_ref:
            if isinstance(base, tuple) and base[0] == "array":
                self.fail_tok("E0343", tr.start_tok)
            if base == "void":
                self.fail_tok("E0319", tr.token)
            tr.resolved = ("&mut", base) if tr.ref_mut else ("&", base)
        else:
            tr.resolved = base
        if scalar_only:
            if tr.resolved == "void":
                self.fail_tok("E0319", tr.token)
            if tr.resolved not in ("bool", "i32", "i64", "u32", "u64",
                                   "f32", "f64", "str"):
                self.fail_tok("E0328", tr.token)
        return tr.resolved

    def instantiate_function(self, name, type_args):
        key = (name, tuple(type_args))
        if key in self.func_instances:
            return self.func_instances[key]
        tmpl = self.func_templates[name]
        inst = copy.deepcopy(tmpl)
        inst_name = f"{name}$g{self.next_inst}"
        self.next_inst += 1
        inst.name_tok = copy.copy(inst.name_tok)
        inst.name_tok.text = inst_name
        inst.type_params = []
        inst.bindings = dict(zip(tmpl.type_params, type_args))
        self.func_instances[key] = inst
        self.funcs[inst_name] = inst
        self.tbind.append(inst.bindings)
        try:
            self.resolve_type_ref(inst.ret_type, True, True, False)
            seen = set()
            for p in inst.params:
                self.resolve_type_ref(p.type_ref, True, False, False)
                ptyp = p.type_ref.resolved
                if p.name_tok.text in seen:
                    self.fail_tok("E0313", p.name_tok)
                seen.add(p.name_tok.text)
                p.resolved_type = ptyp
                p.sym = Symbol(p.name_tok.text, ptyp)
            inst.resolved_ret = inst.ret_type.resolved
        finally:
            self.tbind.pop()
        self.pending_fns.append(inst)
        return inst

    def resolve_expr_type_name(self, tok, type_args, expect_enum, err_tok):
        tparams = self.tbind[-1] if self.tbind else {}
        if tok.text in tparams and not type_args:
            tid = tparams[tok.text]
        elif type_args:
            if tok.text not in self.type_templates:
                self.fail_tok("E0342", err_tok)
            tmpl = self.type_templates[tok.text]
            if len(type_args) != len(tmpl.type_params):
                self.fail_tok("E0342", err_tok)
            arg_types = []
            for a in type_args:
                arg_types.append(self.resolve_type_ref(a, False, False, False))
            tid = self.instantiate_type(tok.text, arg_types, err_tok)
        elif tok.text in self.type_templates:
            self.fail_tok("E0342", err_tok)
        elif tok.text in self.types:
            tid = self.types[tok.text]
        else:
            self.fail_tok("E0303", tok)
        if expect_enum is True and not is_enum_type(tid):
            self.fail_tok("E0323", tok)
        if expect_enum is False and not is_struct_type(tid):
            self.fail_tok("E0322", tok)
        return tid

    # -- state helpers -----------------------------------------------------

    def snap(self):
        return dict(self.live)

    def restore(self, snap):
        self.live = dict(snap)

    def defer_check_ref(self, sym, tok):
        if not self.defer_cutoffs:
            return
        if (sym.id >= self.defer_cutoffs[0] or
                is_copy_value_type(sym.typ) or is_ref_type(sym.typ)):
            return
        self.fail_tok("E0357", tok,
                      detail="defer body cannot reference a non-Copy outer variable")

    def mark_borrow(self, sid, is_mut):
        if is_mut:
            self.borrow_m[sid] = self.borrow_m.get(sid, 0) + 1
        else:
            self.borrow_s[sid] = self.borrow_s.get(sid, 0) + 1
        self.marks.append((sid, is_mut))

    def release_marks(self, n):
        while len(self.marks) > n:
            sid, is_mut = self.marks.pop()
            if is_mut:
                self.borrow_m[sid] -= 1
            else:
                self.borrow_s[sid] -= 1

    def mark_lexical_borrow(self, sid, is_mut):
        if is_mut:
            self.borrow_m[sid] = self.borrow_m.get(sid, 0) + 1
        else:
            self.borrow_s[sid] = self.borrow_s.get(sid, 0) + 1
        self.lex_scopes[-1].append((sid, is_mut))

    def push_scope(self):
        self.scopes.append({})
        self.const_scopes.append({})
        self.lex_scopes.append([])

    def pop_scope(self):
        for sid, is_mut in self.lex_scopes.pop():
            if is_mut:
                self.borrow_m[sid] -= 1
            else:
                self.borrow_s[sid] -= 1
        self.scopes.pop()
        self.const_scopes.pop()

    def lookup_lexical(self, name):
        for si in range(len(self.scopes) - 1, -1, -1):
            if name in self.const_scopes[si]:
                return (self.const_scopes[si][name], "const")
            if name in self.scopes[si]:
                return (self.scopes[si][name], "sym")
        return (None, None)

    def check_prototype_signature(self, fn):
        if fn.type_params:
            self.fail_tok("E0359", fn.name_tok,
                          detail="function prototypes cannot be generic")
        if fn.clauses:
            self.fail_tok("E0359", fn.name_tok,
                          detail="function prototypes cannot have contract clauses")
        self.resolve_type_ref(fn.ret_type, True, True, False)
        fn.resolved_ret = fn.ret_type.resolved
        if self.top_conflict(fn, "prototype"):
            self.fail_tok("E0302", fn.name_tok)
        seen = set()
        for p in fn.params:
            self.resolve_type_ref(p.type_ref, True, False, False)
            ptyp = p.type_ref.resolved
            if p.name_tok.text in seen:
                self.fail_tok("E0313", p.name_tok)
            seen.add(p.name_tok.text)
            p.resolved_type = ptyp
        self.proto_names.add(fn.name_tok.text)

    def prototype_match_pass(self, program):
        for pr in program.protos:
            dfn = None
            for fn in program.funcs:
                if (fn.name_tok.text == pr.name_tok.text and
                        not fn.is_extern and not fn.is_export and
                        not fn.is_drop and not fn.type_params and
                        fn.body is not None):
                    dfn = fn
                    break
            if dfn is None:
                self.fail_tok("E0359", pr.name_tok,
                              detail="prototype has no matching definition")
            if (pr.resolved_ret != dfn.resolved_ret or
                    len(pr.params) != len(dfn.params) or
                    any(a.resolved_type != b.resolved_type
                        for a, b in zip(pr.params, dfn.params))):
                self.fail_tok("E0359", pr.name_tok,
                              detail="prototype does not match definition")

    def global_pass(self, program):
        for gd in program.globals:
            t = self.resolve_type_ref(gd.type_ref, False, False, False)
            if not (t == "bool" or is_int_type(t)):
                self.fail_tok("E0358", gd.type_ref.start_tok,
                              detail="global type must be bool or integer")
            gd.typ = t
            if self.top_conflict(gd, "other"):
                self.fail_tok("E0302", gd.name_tok)
        for gd in program.globals:
            old_mode = self.const_mode
            old_err = self.const_error
            old_depth = self.const_depth
            self.const_mode = True
            self.const_error = "E0358"
            self.const_depth = 0
            try:
                self.check(gd.init, gd.typ, "E0304")
                val = self.eval_const_expr(gd.init)
            finally:
                self.const_mode = old_mode
                self.const_error = old_err
                self.const_depth = old_depth
            gd.value = val
            self.globals[gd.name_tok.text] = gd

    # -- program checking --------------------------------------------------

    def check_program(self, program):
        self.program = program
        self.global_names = {gd.name_tok.text for gd in program.globals}
        self.item_order = {}
        for item_idx, (_kind, decl) in enumerate(program.items):
            self.item_order[id(decl)] = item_idx
        seen_type_names = set()
        for kind, decl in program.items:
            if kind != "struct" and kind != "enum":
                continue
            if decl.name_tok.text in ("Thread", "buf"):
                self.fail_tok("E0302", decl.name_tok)
            if decl.name_tok.text in seen_type_names:
                self.fail_tok("E0302", decl.name_tok)
            seen_type_names.add(decl.name_tok.text)
            if decl.type_params:
                self.type_templates[decl.name_tok.text] = decl
                continue
            self.types[decl.name_tok.text] = decl.typ
            if kind == "struct":
                self.structs[decl.name_tok.text] = decl
            else:
                self.enums[decl.name_tok.text] = decl
        for kind, decl in program.items:
            if kind not in ("struct", "enum") or decl.type_params:
                continue
            if kind == "struct":
                seen_fields = set()
                for fd in decl.fields:
                    self.resolve_type_ref(fd.type_ref, False, False, False)
                    self.check_type_aggregate_tree(
                        fd.type_ref.resolved, fd.type_ref.token)
                    if decl.repr_c and not is_ffi_safe_type(
                            fd.type_ref.resolved, self.structs):
                        self.fail_tok("E0351", fd.type_ref.token,
                                      detail="repr(c) struct fields must be C-compatible")
                    if fd.name_tok.text in seen_fields:
                        self.fail_tok("E0302", fd.name_tok)
                    seen_fields.add(fd.name_tok.text)
            else:
                seen_variants = set()
                for vd in decl.variants:
                    if vd.name_tok.text in seen_variants:
                        self.fail_tok("E0302", vd.name_tok)
                    seen_variants.add(vd.name_tok.text)
                    for ptr in vd.payload:
                        self.resolve_type_ref(ptr, False, False, False)
                        self.check_type_aggregate_tree(ptr.resolved, ptr.token)

        self.check_aggregate_cycles()

        # Function signature pass (definitions, externs, and prototypes)
        plain_funcs = []
        for ikind, fn in program.items:
            if ikind == "prototype":
                self.check_prototype_signature(fn)
                continue
            if ikind != "function":
                continue
            if fn.type_params:
                if self.top_conflict(fn, "function", True):
                    self.fail_tok("E0302", fn.name_tok)
                seen = set()
                for p in fn.params:
                    if p.name_tok.text in seen:
                        self.fail_tok("E0313", p.name_tok)
                    seen.add(p.name_tok.text)
                self.func_templates[fn.name_tok.text] = fn
                self.funcs[fn.name_tok.text] = fn
                continue
            if fn.is_extern or fn.is_export:
                if fn.abi != b"C":
                    self.fail_tok("E0330", fn.abi_tok)
                if fn.ret_type.is_ref:
                    self.fail_tok("E0330", fn.ret_type.start_tok)
                self.resolve_type_ref(fn.ret_type, False, True, False)
                ret = fn.ret_type.resolved
                if ret != "void" and not is_ffi_safe_type(ret, self.structs):
                    self.fail_tok("E0330", fn.ret_type.token)
                if self.top_conflict(fn, "other"):
                    self.fail_tok("E0302", fn.name_tok)
                seen = set()
                for p in fn.params:
                    if p.type_ref.is_ref:
                        self.fail_tok("E0330", p.type_ref.start_tok)
                    self.resolve_type_ref(p.type_ref, False, False, False)
                    ptyp = p.type_ref.resolved
                    if ptyp == "void" or not is_ffi_safe_type(ptyp, self.structs):
                        self.fail_tok("E0330", p.type_ref.token)
                    if p.name_tok.text in seen:
                        self.fail_tok("E0313", p.name_tok)
                    seen.add(p.name_tok.text)
                    p.resolved_type = ptyp
                    p.sym = Symbol(p.name_tok.text, ptyp)
                fn.resolved_ret = ret
                if fn.is_extern:
                    self.funcs[fn.name_tok.text] = fn
                    continue
                if fn.name_tok.text == "main":
                    self.fail_tok("E0315", fn.name_tok)
                # fall through to register the exported definition body
                plain_funcs.append(fn)
                self.funcs[fn.name_tok.text] = fn
                continue
            self.resolve_type_ref(fn.ret_type, True, True, False)
            if (not fn.is_drop and
                    self.top_conflict(fn, "function", False)):
                self.fail_tok("E0302", fn.name_tok)
            seen = set()
            for p in fn.params:
                self.resolve_type_ref(p.type_ref, True, False, False)
                ptyp = p.type_ref.resolved
                if p.name_tok.text in seen:
                    self.fail_tok("E0313", p.name_tok)
                seen.add(p.name_tok.text)
                p.resolved_type = ptyp
                p.sym = Symbol(p.name_tok.text, ptyp)
            fn.resolved_ret = fn.ret_type.resolved
            self.funcs[fn.name_tok.text] = fn
            plain_funcs.append(fn)

        self.prototype_match_pass(program)
        self.const_pass(program)
        self.global_pass(program)

        for fn in plain_funcs:
            if not fn.is_drop:
                continue
            if (len(fn.params) != 1 or fn.resolved_ret != "void" or
                    fn.params[0].type_ref.is_ref):
                self.fail_tok("E0349", fn.drop_type_tok)
            ptyp = fn.params[0].resolved_type
            if not is_struct_type(ptyp):
                self.fail_tok("E0349", fn.drop_type_tok,
                              detail="drop target must be a struct type")
            sd = self.structs.get(ptyp[1])
            if sd is None or sd.type_params:
                self.fail_tok("E0349", fn.drop_type_tok,
                              detail="drop target must be a non-generic struct")
            if sd.drop_fn is not None:
                self.fail_tok("E0349", fn.drop_type_tok,
                              detail="duplicate drop declaration")
            sd.drop_fn = fn
        for sd in list(self.structs.values()):
            if getattr(sd, "type_params", None) and sd.typ not in self.type_origins:
                continue
            for fd in sd.fields:
                if self.type_contains_drop(fd.type_ref.resolved):
                    self.fail_tok("E0349", fd.type_ref.token,
                                  detail="drop types cannot be stored in aggregates")
        for ed in list(self.enums.values()):
            if getattr(ed, "type_params", None) and ed.typ not in self.type_origins:
                continue
            for vd in ed.variants:
                for ptr in vd.payload:
                    if self.type_contains_drop(ptr.resolved):
                        self.fail_tok("E0349", ptr.token,
                                      detail="drop types cannot be stored in aggregates")

        main_fn = self.funcs.get("main")
        if main_fn is None or main_fn.type_params:
            self.fail("E0315", 1, 1)
        if (main_fn.is_extern or main_fn.resolved_ret != "i32"
                or len(main_fn.params) != 0):
            self.fail_tok("E0315", main_fn.name_tok)

        checked = set()
        idx = 0
        while idx < len(plain_funcs) or self.pending_fns:
            if idx < len(plain_funcs):
                fn = plain_funcs[idx]
                idx += 1
            else:
                fn = self.pending_fns.pop(0)
            name = fn.name_tok.text
            if name in checked:
                continue
            checked.add(name)
            self.check_function(fn)

    def eval_const_expr(self, e):
        if isinstance(e, IntLit):
            return e.value
        if isinstance(e, BoolLit):
            return e.value
        if isinstance(e, StrLit):
            return e.value
        if isinstance(e, Var):
            if not e.is_const:
                detail = ("global variable is not a compile-time constant"
                          if getattr(e, "is_global", False)
                          else "expression is not a compile-time constant")
                self.fail_tok(self.const_error, e.tok, detail=detail)
            return e.const_value
        if isinstance(e, Group):
            return self.eval_const_expr(e.inner)
        if isinstance(e, Unary):
            if e.op == "-":
                if e.folded_int is not None:
                    return e.folded_int
                v = self.eval_const_expr(e.operand)
                lo, _hi = TYPE_RANGES[e.typ]
                if v == lo:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="constant expression overflows")
                return -v
            if e.op == "!":
                return not self.eval_const_expr(e.operand)
            if e.op == "~":
                v = self.eval_const_expr(e.operand)
                return int_from_bits(~int_bits(v, e.typ), e.typ)
            self.fail_tok(self.const_error, e.tok,
                          detail="expression is not a compile-time constant")
        if isinstance(e, Binary):
            if e.op == "&&":
                a = self.eval_const_expr(e.left)
                if not a:
                    return False
                return self.eval_const_expr(e.right)
            if e.op == "||":
                a = self.eval_const_expr(e.left)
                if a:
                    return True
                return self.eval_const_expr(e.right)
            a = self.eval_const_expr(e.left)
            b = self.eval_const_expr(e.right)
            if e.op == "==":
                return a == b
            if e.op == "!=":
                return a != b
            if e.op == "<":
                return a < b
            if e.op == "<=":
                return a <= b
            if e.op == ">":
                return a > b
            if e.op == ">=":
                return a >= b
            T = e.typ
            if e.op in ("&", "|", "^"):
                ba = int_bits(a, T)
                bb = int_bits(b, T)
                if e.op == "&":
                    return int_from_bits(ba & bb, T)
                if e.op == "|":
                    return int_from_bits(ba | bb, T)
                return int_from_bits(ba ^ bb, T)
            if e.op in ("<<", ">>"):
                width = 32 if T in ("i32", "u32") else 64
                if b < 0 or b >= width:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="constant shift count out of range")
                if e.op == "<<":
                    return int_from_bits(int_bits(a, T) << b, T)
                if T in SIGNED_TYPES:
                    return a >> b
                return int_from_bits(int_bits(a, T) >> b, T)
            if T in SIGNED_TYPES:
                lo, hi = TYPE_RANGES[T]
                if e.op == "+":
                    r = a + b
                elif e.op == "-":
                    r = a - b
                elif e.op == "*":
                    r = a * b
                elif e.op == "/":
                    if b == 0:
                        self.fail_tok(self.const_error, e.tok,
                                      detail="constant division by zero")
                    if a == lo and b == -1:
                        self.fail_tok(self.const_error, e.tok,
                                      detail="constant expression overflows")
                    return trunc_div(a, b)
                elif e.op == "%":
                    if b == 0:
                        self.fail_tok(self.const_error, e.tok,
                                      detail="constant modulo by zero")
                    if a == lo and b == -1:
                        self.fail_tok(self.const_error, e.tok,
                                      detail="constant expression overflows")
                    q = trunc_div(a, b)
                    return a - q * b
                else:
                    raise AssertionError("unknown constant operator")
                if r < lo or r > hi:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="constant expression overflows")
                return r
            mask = MASK32 if T == "u32" else MASK64
            if e.op == "+":
                return (a + b) & mask
            if e.op == "-":
                return (a - b) & mask
            if e.op == "*":
                return (a * b) & mask
            if e.op == "/":
                if b == 0:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="constant division by zero")
                return a // b
            if e.op == "%":
                if b == 0:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="constant modulo by zero")
                return a % b
            raise AssertionError("unknown constant operator")
        if isinstance(e, Cast):
            v = self.eval_const_expr(e.operand)
            return cast_value(v, e.operand.typ, e.typ)
        self.fail_pos(self.const_error, e.pos,
                      detail="expression is not a compile-time constant")

    def contract_prewalk(self, e, fn, function_clause, is_ensures):
        if isinstance(e, (IntLit, BoolLit)):
            return
        if isinstance(e, StrLit):
            self.fail_pos("E0333", e.pos)
        if isinstance(e, Group):
            self.contract_prewalk(e.inner, fn, function_clause, is_ensures)
            return
        if isinstance(e, Binary):
            self.contract_prewalk(e.left, fn, function_clause, is_ensures)
            self.contract_prewalk(e.right, fn, function_clause, is_ensures)
            return
        if isinstance(e, Unary):
            if e.op == "*":
                self.fail_pos("E0333", e.pos)
            self.contract_prewalk(e.operand, fn, function_clause, is_ensures)
            return
        if isinstance(e, Var):
            if function_clause and e.name == "result":
                if not is_ensures:
                    self.fail_pos("E0333", e.pos)
                ret = fn.resolved_ret
                if not (ret == "bool" or is_int_type(ret)):
                    self.fail_pos("E0333", e.pos)
                if fn.result_sym is None:
                    fn.result_sym = Symbol("$result", ret)
                e.sym = fn.result_sym
                e.typ = ret
                return
            obj, kind = self.lookup_lexical(e.name)
            if kind == "sym":
                sym = obj
                if not (sym.typ == "bool" or is_int_type(sym.typ)):
                    self.fail_pos("E0333", e.pos)
                e.sym = sym
                e.typ = sym.typ
                return
            if kind == "const":
                cd = obj
                if not (cd.typ == "bool" or is_int_type(cd.typ)):
                    self.fail_pos("E0333", e.pos)
                return
            cd = self.consts.get(e.name)
            if cd is not None:
                if not (cd.typ == "bool" or is_int_type(cd.typ)):
                    self.fail_pos("E0333", e.pos)
                return
            if e.name in self.globals:
                self.fail_pos("E0333", e.pos,
                              detail="contract expressions cannot reference mutable globals")
            self.fail_pos("E0333", e.pos)
        if isinstance(e, Call):
            if not (function_clause and is_ensures and e.name == "old"
                    and len(e.args) == 1 and isinstance(e.args[0], Var)):
                self.fail_pos("E0333", e.pos)
            arg = e.args[0]
            found = None
            for p in fn.params:
                if p.name_tok.text == arg.name:
                    found = p
                    break
            if found is None:
                self.fail_pos("E0333", e.pos)
            pty = found.resolved_type
            if not (pty == "bool" or is_int_type(pty)):
                self.fail_pos("E0333", e.pos)
            if arg.name not in fn.old_syms:
                fn.old_syms[arg.name] = Symbol("$old_" + arg.name, pty)
            e.is_old = True
            e.old_sym = fn.old_syms[arg.name]
            e.typ = pty
            return
        self.fail_pos("E0333", e.pos)

    def contract_postwalk(self, e):
        if isinstance(e, (Var, Call, Unary, Binary, Group)):
            if not (e.typ == "bool" or (e.typ is not None and is_int_type(e.typ))):
                self.fail_pos("E0333", e.pos)
        if isinstance(e, Group):
            self.contract_postwalk(e.inner)
        elif isinstance(e, Unary):
            self.contract_postwalk(e.operand)
        elif isinstance(e, Binary):
            self.contract_postwalk(e.left)
            self.contract_postwalk(e.right)

    def check_contract_clause(self, fn, clause, function_clause, is_ensures):
        self.contract_mode = True
        self.contract_ensures = is_ensures
        self.contract_fn = fn
        try:
            self.contract_prewalk(clause.expr, fn, function_clause,
                                  is_ensures)
            if clause.kind == "decreases":
                r = self.synth(clause.expr)
                if r[0] in ("lit", "untyped"):
                    self.check(clause.expr, "i32", "E0333")
                elif r[0] == "real" and is_int_type(r[1]):
                    if clause.expr.typ is None:
                        clause.expr.typ = r[1]
                else:
                    self.fail_pos("E0333", clause.expr.pos)
            else:
                self.check(clause.expr, "bool", "E0333")
                if clause.expr.typ != "bool":
                    self.fail_pos("E0333", clause.expr.pos)
            self.contract_postwalk(clause.expr)
        except CompileError as err:
            if err.code != "E0333":
                raise CompileError(
                    "E0333",
                    DIAG_BASE["E0333"] + ": invalid contract expression",
                    err.line, err.col,
                )
            raise
        finally:
            self.contract_mode = False
            self.contract_ensures = False
            self.contract_fn = None

    def prepare_gotos(self, block):
        labels = []
        uses = []
        path = []
        in_defer = [False]

        def new_scope(parent):
            return {"parent": parent, "decl": []}

        def mark(scope, idx, is_decl):
            while len(scope["decl"]) <= idx:
                scope["decl"].append(False)
            if is_decl:
                scope["decl"][idx] = True

        def add_label(tok, is_loop, stmt, scope, idx):
            name = tok.text
            for old in labels:
                if old["name"] != name:
                    continue
                if not is_loop and not old["is_loop"]:
                    self.fail_tok("E0354", tok, detail="duplicate label")
                if not is_loop and old["is_loop"]:
                    self.fail_tok("E0354", tok,
                                  detail="label conflicts with a loop label")
                if is_loop and not old["is_loop"]:
                    self.fail_tok("E0354", tok,
                                  detail="loop label conflicts with a general label")
            labels.append({"name": name, "tok": tok, "is_loop": is_loop,
                           "stmt": stmt, "scope": scope, "item_idx": idx,
                           "backward": False})

        def is_decl_stmt(x):
            return isinstance(x, (LocalDecl, ConstDecl, DeferStmt))

        def visit_block(blk, scope):
            path.append([scope, 0])
            for i, item in enumerate(blk.items):
                path[-1][1] = i
                mark(scope, i, is_decl_stmt(item))
                visit_stmt(item, scope, i)
            path.pop()

        def visit_body(body, parent):
            if body is None:
                return
            child = new_scope(parent)
            path.append([child, 0])
            mark(child, 0, is_decl_stmt(body))
            visit_stmt(body, child, 0)
            path.pop()

        def visit_stmt(stmt, scope, idx):
            if stmt is None:
                return
            if isinstance(stmt, Block):
                child = new_scope(scope)
                visit_block(stmt, child)
            elif isinstance(stmt, IfStmt):
                visit_body(stmt.then_stmt, scope)
                visit_body(stmt.else_stmt, scope)
            elif isinstance(stmt, WhileStmt):
                if stmt.label_tok is not None:
                    add_label(stmt.label_tok, True, stmt, scope, idx)
                visit_body(stmt.body, scope)
            elif isinstance(stmt, ForStmt):
                if stmt.label_tok is not None:
                    add_label(stmt.label_tok, True, stmt, scope, idx)
                visit_body(stmt.body, scope)
            elif isinstance(stmt, LoopStmt):
                if stmt.label_tok is not None:
                    add_label(stmt.label_tok, True, stmt, scope, idx)
                visit_body(stmt.body, scope)
            elif isinstance(stmt, DoWhileStmt):
                if stmt.label_tok is not None:
                    add_label(stmt.label_tok, True, stmt, scope, idx)
                visit_body(stmt.body, scope)
            elif isinstance(stmt, MatchStmt):
                for arm in stmt.arms:
                    visit_body(arm.body, scope)
            elif isinstance(stmt, UncheckedStmt):
                visit_stmt(stmt.body, scope, idx)
            elif isinstance(stmt, DeferStmt):
                old = in_defer[0]
                in_defer[0] = True
                try:
                    visit_body(stmt.body, scope)
                finally:
                    in_defer[0] = old
            elif isinstance(stmt, LabeledStmt):
                add_label(stmt.label_tok, False, stmt, scope, idx)
                visit_stmt(stmt.body, scope, idx)
            elif isinstance(stmt, GotoStmt):
                if in_defer[0]:
                    self.fail_tok(
                        "E0357", stmt.tok,
                        detail="goto is not allowed inside a defer body")
                uses.append({
                    "stmt": stmt,
                    "name": stmt.label_tok.text,
                    "label_tok": stmt.label_tok,
                    "path": [(e[0], e[1]) for e in path],
                })

        root = new_scope(None)
        visit_block(block, root)
        for use in uses:
            matches = [lb for lb in labels if lb["name"] == use["name"]]
            if not matches:
                self.fail_tok("E0354", use["label_tok"],
                              detail="unknown goto label")
            if len(matches) > 1:
                self.fail_tok("E0354", use["label_tok"],
                              detail="ambiguous goto label")
            target = matches[0]
            fi = None
            for i, entry in enumerate(use["path"]):
                if entry[0] is target["scope"]:
                    fi = i
                    break
            if fi is None:
                self.fail_tok("E0361", use["stmt"].tok,
                              detail="goto cannot jump into a nested scope")
            source_item = use["path"][fi][1]
            target_item = target["item_idx"]
            decl = target["scope"]["decl"]
            if source_item >= target_item:
                for k in range(target_item, source_item + 1):
                    if k < len(decl) and decl[k]:
                        self.fail_tok(
                            "E0361", use["stmt"].tok,
                            detail="goto would re-enter a local, constant, or defer declaration")
                target["backward"] = True
            else:
                for k in range(source_item + 1, target_item):
                    if k < len(decl) and decl[k]:
                        self.fail_tok(
                            "E0361", use["stmt"].tok,
                            detail="goto would bypass a local, constant, or defer declaration")
        for lb in labels:
            if lb["backward"]:
                lb["stmt"].backward_target = True

    def check_function(self, fn):
        if fn.bindings is not None:
            self.tbind.append(fn.bindings)
        try:
            self._check_function_inner(fn)
        finally:
            if fn.bindings is not None:
                self.tbind.pop()

    def _check_function_inner(self, fn):
        self.current_fn = fn
        self.loop_depth = 0
        self.loop_labels = []
        self.scopes = [{}]
        self.const_scopes = [{}]
        self.lex_scopes = [[]]
        self.ref_external = {}
        self.live = {}
        self.borrow_s = {}
        self.borrow_m = {}
        self.marks = []
        self.loop_limits = []
        self.goto_limits = []
        self.defer_cutoffs = []
        self.defer_loop_watermarks = []
        self.contract_mode = False
        self.contract_ensures = False
        self.contract_fn = None
        fn.result_sym = None
        fn.old_syms = {}
        for p in fn.params:
            self.live[p.sym.id] = True
            self.borrow_s[p.sym.id] = 0
            self.borrow_m[p.sym.id] = 0
            self.scopes[0][p.name_tok.text] = p.sym
            if is_ref_type(getattr(p, "resolved_type", None)):
                self.ref_external[p.sym.id] = True
        for cl in fn.clauses:
            self.check_contract_clause(fn, cl, True, cl.kind == "ensures")
        self.prepare_gotos(fn.body)
        goto_mark = len(self.goto_limits)
        try:
            for item in fn.body.items:
                self.check_block_item(item)
        finally:
            del self.goto_limits[goto_mark:]
        if fn.resolved_ret != "void":
            if not guarantees_return(fn.body):
                self.fail_tok("E0312", fn.body.close_tok)

    def push_loop_label(self, stmt):
        lbl = stmt.label_tok
        if lbl is not None:
            for active in self.loop_labels:
                if active is not None and active.text == lbl.text:
                    self.fail_tok("E0354", lbl, detail="duplicate loop label")
        self.loop_labels.append(lbl)

    def check_jump_label(self, item):
        lbl = item.label_tok
        if lbl is not None:
            for idx in range(len(self.loop_labels) - 1, -1, -1):
                active = self.loop_labels[idx]
                if active is not None and active.text == lbl.text:
                    if (self.defer_loop_watermarks and
                            idx < self.defer_loop_watermarks[-1]):
                        self.fail_tok(
                            "E0357", item.tok,
                            detail="break or continue cannot transfer control out of a defer body")
                    return
            self.fail_tok("E0354", lbl, detail="unknown loop label")
        elif self.loop_depth == 0:
            self.fail_tok("E0309", item.tok)
        elif (self.defer_loop_watermarks and
              self.loop_depth <= self.defer_loop_watermarks[-1]):
            self.fail_tok(
                "E0357", item.tok,
                detail="break or continue cannot transfer control out of a defer body")

    def check_block(self, block):
        self.push_scope()
        goto_mark = len(self.goto_limits)
        try:
            for item in block.items:
                self.check_block_item(item)
        finally:
            del self.goto_limits[goto_mark:]
            self.pop_scope()

    def check_block_item(self, item):
        mark_n = len(self.marks)
        self._check_block_item(item)
        self.release_marks(mark_n)

    def _check_block_item(self, item):
        if isinstance(item, LocalDecl):
            self.check_local_decl(item)
        elif isinstance(item, ConstDecl):
            self.check_block_const(item)
        elif isinstance(item, Block):
            self.check_block(item)
        elif isinstance(item, IfStmt):
            mark_n = len(self.marks)
            self.check(item.cond, "bool", "E0307")
            self.release_marks(mark_n)
            pre = self.snap()
            self.check_stmt(item.then_stmt)
            then_live = dict(self.live)
            self.restore(pre)
            if item.else_stmt is not None:
                self.check_stmt(item.else_stmt)
            else_live = dict(self.live)
            self.live = {
                k: then_live.get(k, pre[k]) and else_live.get(k, pre[k])
                for k in pre
            }
        elif isinstance(item, WhileStmt):
            self.push_loop_label(item)
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            for cl in item.clauses:
                self.check_contract_clause(None, cl, False, False)
            pre = self.snap()
            self.loop_limits.append(Symbol.next_id)
            mark_n = len(self.marks)
            self.check(item.cond, "bool", "E0307")
            self.release_marks(mark_n)
            self.loop_depth += 1
            self.check_stmt(item.body)
            self.loop_depth -= 1
            self.loop_limits.pop()
            self.loop_labels.pop()
            self.live = dict(pre)
        elif isinstance(item, ForStmt):
            self.push_loop_label(item)
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            pre = self.snap()
            self.push_scope()
            self.loop_limits.append(Symbol.next_id)
            init_mark = len(self.marks)
            if item.init is not None:
                self.check_local_decl(item.init)
            self.release_marks(init_mark)
            for cl in item.clauses:
                self.check_contract_clause(None, cl, False, False)
            mark_n = len(self.marks)
            self.check(item.cond, "bool", "E0307")
            self.release_marks(mark_n)
            self.loop_depth += 1
            self.check_stmt(item.body)
            if item.step is not None:
                self.check_stmt(item.step)
            self.loop_depth -= 1
            self.loop_limits.pop()
            self.pop_scope()
            self.loop_labels.pop()
            self.live = dict(pre)
        elif isinstance(item, LoopStmt):
            self.push_loop_label(item)
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            pre = self.snap()
            self.loop_limits.append(Symbol.next_id)
            self.loop_depth += 1
            self.check_stmt(item.body)
            self.loop_depth -= 1
            self.loop_limits.pop()
            self.loop_labels.pop()
            self.live = dict(pre)
        elif isinstance(item, DoWhileStmt):
            self.push_loop_label(item)
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            pre = self.snap()
            self.loop_limits.append(Symbol.next_id)
            self.loop_depth += 1
            self.check_stmt(item.body)
            self.loop_depth -= 1
            mark_n = len(self.marks)
            self.check(item.cond, "bool", "E0307")
            self.release_marks(mark_n)
            self.loop_limits.pop()
            self.loop_labels.pop()
            self.live = dict(pre)
        elif isinstance(item, DeferStmt):
            cutoff = Symbol.next_id
            watermark = len(self.loop_labels)
            snap = self.snap()
            self.defer_cutoffs.append(cutoff)
            self.defer_loop_watermarks.append(watermark)
            try:
                self.check_stmt(item.body)
            finally:
                self.defer_cutoffs.pop()
                self.defer_loop_watermarks.pop()
                self.live = snap
        elif isinstance(item, ReturnStmt):
            if self.defer_cutoffs:
                self.fail_tok(
                    "E0357", item.tok,
                    detail="return cannot transfer control out of a defer body")
            ret = self.current_fn.resolved_ret
            if item.expr is None:
                if ret != "void":
                    self.fail_tok("E0308", item.tok)
            else:
                if ret == "void":
                    self.fail_tok("E0308", item.tok)
                else:
                    self.check(item.expr, ret, "E0308")
                    if is_ref_type(ret):
                        root = item.expr
                        while isinstance(root, Group):
                            root = root.inner
                        ok = False
                        if isinstance(root, Var):
                            sym, kind = self.lookup_lexical(root.name)
                            ok = (kind == "sym" and
                                  is_ref_type(sym.typ) and
                                  self.ref_external.get(sym.id, False))
                        if not ok:
                            self.fail_pos(
                                "E0408", item.expr.pos,
                                detail="returned reference must derive from a reference parameter")
        elif isinstance(item, BreakStmt):
            self.check_jump_label(item)
        elif isinstance(item, ContinueStmt):
            self.check_jump_label(item)
        elif isinstance(item, AssignStmt):
            self.check_assign(item)
        elif isinstance(item, ExprStmt):
            r = self.synth(item.expr)
            if r[0] in ("lit", "untyped"):
                self.check(item.expr, "i32", "E0304")
            elif r[0] in ("flit", "ufloat"):
                self.check(item.expr, "f64", "E0304")
            else:
                if isinstance(item.expr, Field):
                    self.consume_field_value(item.expr)
                if item.expr.typ == "Thread":
                    self.fail_pos("E0331", item.expr.pos)
        elif isinstance(item, UncheckedStmt):
            if not item.proof:
                self.fail_tok("E0350", item.proof_tok,
                              detail="unchecked requires a non-empty invariant/proof annotation")
            if b"\x00" in item.proof:
                self.fail_tok("E0350", item.proof_tok,
                              detail="unchecked annotation must not contain NUL")
            if any(c < 0x20 or c == 0x7F for c in item.proof):
                self.fail_tok("E0350", item.proof_tok,
                              detail="unchecked annotation must be printable")
            self.check_block(item.body)
        elif isinstance(item, EmptyStmt):
            pass
        elif isinstance(item, MatchStmt):
            self.check_match(item.scrutinee, item.arms, item.kw_tok, False,
                             None)
        elif isinstance(item, LabeledStmt):
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            self.check_stmt(item.body)
        elif isinstance(item, GotoStmt):
            if self.defer_cutoffs:
                self.fail_tok(
                    "E0357", item.tok,
                    detail="goto is not allowed inside a defer body")
        else:
            raise AssertionError("unknown statement node")

    def check_stmt(self, stmt):
        if isinstance(stmt, Block):
            self.check_block(stmt)
        elif isinstance(stmt, LocalDecl):
            self.fail_tok("E0204", stmt.type_ref.start_tok)
        else:
            goto_mark = len(self.goto_limits)
            try:
                self.check_block_item(stmt)
            finally:
                del self.goto_limits[goto_mark:]

    def check_local_decl(self, decl):
        T = self.resolve_type_ref(decl.type_ref, True, False, False)
        scope = self.scopes[-1]
        name = decl.name_tok.text
        if name in scope:
            self.fail_tok("E0302", decl.name_tok)
        self.check(decl.init, T, "E0304")
        external = False
        if is_ref_type(T):
            root = decl.init
            while isinstance(root, Group):
                root = root.inner
            if isinstance(root, Borrow):
                op = root.operand
                if not isinstance(op, Var):
                    self.fail_pos("E0408", decl.init.pos,
                                  detail="reference initializer has no valid target")
                self.mark_lexical_borrow(op.sym.id, root.is_mut)
                external = False
            elif isinstance(root, Var):
                if T[0] == "&mut":
                    self.fail_pos("E0402", decl.init.pos,
                                  detail="cannot copy a mutable reference; borrow directly or pass it as a reborrow")
                src, skind = self.lookup_lexical(root.name)
                external = (skind == "sym" and
                            self.ref_external.get(src.id, False))
            else:
                self.fail_pos("E0408", decl.init.pos,
                              detail="reference local initializer must be a borrow expression or a reference variable")
        sym = Symbol(name, T)
        decl.sym = sym
        self.live[sym.id] = True
        self.borrow_s[sym.id] = 0
        self.borrow_m[sym.id] = 0
        if is_ref_type(T):
            self.ref_external[sym.id] = external
        scope[name] = sym

    def check_block_const(self, decl):
        T = self.resolve_type_ref(decl.type_ref, False, False, False)
        if T not in ("bool", "i32", "i64", "u32", "u64", "str"):
            self.fail_tok("E0352", decl.type_ref.start_tok,
                          detail="constant type must be bool, integer, or str")
        decl.typ = T
        name = decl.name_tok.text
        if name in self.scopes[-1] or name in self.const_scopes[-1]:
            self.fail_tok("E0302", decl.name_tok)
        self.const_scopes[-1][name] = decl
        decl.state = 0
        self.eval_const_decl(decl)

    # -- assignments -------------------------------------------------------

    def check_assign_rhs(self, target, target_type, rhs, stmt):
        if stmt.op is not None:
            if is_float_type(target_type):
                if stmt.op not in ("+", "-", "*", "/"):
                    self.fail_tok("E0314", stmt.op_tok)
            elif not is_int_type(target_type):
                self.fail_tok("E0314", stmt.op_tok)
            try:
                self.check(rhs, target_type, "E0314")
            except CompileError as err:
                if (err.code == "E0314" and
                        (err.line, err.col) == rhs.pos):
                    raise CompileError(
                        "E0314", err.message,
                        stmt.op_tok.line, stmt.op_tok.col,
                    )
                raise
            return
        self.check(rhs, target_type, "E0311")

    def check_assign(self, stmt):
        target = stmt.target
        rhs = stmt.rhs
        if isinstance(target, Var):
            sym, kind = self.lookup_lexical(target.name)
            if kind == "const":
                self.fail_tok("E0352", target.tok,
                              detail="cannot assign to constant")
            if kind is None:
                if target.name in self.consts:
                    self.fail_tok("E0352", target.tok,
                                  detail="cannot assign to constant")
                gd = self.globals.get(target.name)
                if gd is not None:
                    self.check_assign_rhs(target, gd.typ, rhs, stmt)
                    target.is_global = True
                    target.typ = gd.typ
                    return
                if self.in_function_namespace(target.name):
                    self.fail_tok("E0316", target.tok)
                self.fail_tok("E0310", target.tok)
            self.defer_check_ref(sym, target.tok)
            if is_ref_type(sym.typ):
                self.fail_tok("E0406", target.tok)
            if self.borrow_s.get(sym.id, 0) > 0 or self.borrow_m.get(sym.id, 0) > 0:
                self.fail_tok("E0403", target.tok)
            self.check_assign_rhs(target, sym.typ, rhs, stmt)
            target.sym = sym
            target.typ = sym.typ
            self.live[sym.id] = True
            return
        if isinstance(target, Field):
            base = target.base
            while isinstance(base, Group):
                base = base.inner
            if not isinstance(base, Var):
                self.fail_tok("E0322", target.field_tok)
            root, kind = self.lookup_lexical(base.name)
            if kind == "const":
                self.fail_tok("E0352", base.tok,
                              detail="cannot assign to constant")
            if kind is None:
                if base.name in self.consts:
                    self.fail_tok("E0352", base.tok,
                                  detail="cannot assign to constant")
                if base.name in self.globals:
                    self.fail_tok("E0322", target.field_tok)
                if self.in_function_namespace(base.name):
                    self.fail_tok("E0316", base.tok)
                self.fail_tok("E0310", base.tok)
            rk = root.typ
            self.defer_check_ref(root, base.tok)
            if is_ref_type(rk) and rk[0] == "&":
                self.fail_tok("E0404", target.base.tok)
            if is_ref_type(rk) and rk[0] == "&mut":
                if self.borrow_m.get(root.id, 0) > 0 or self.borrow_s.get(root.id, 0) > 0:
                    self.fail_tok("E0402", target.base.tok)
                struct_tid = rk[1]
                if not is_struct_type(struct_tid):
                    self.fail_tok("E0322", target.field_tok)
            elif is_struct_type(rk):
                if not self.live.get(root.id, True):
                    self.fail_tok("E0401", target.base.tok)
                if self.borrow_m.get(root.id, 0) > 0 or self.borrow_s.get(root.id, 0) > 0:
                    self.fail_tok("E0403", target.base.tok)
                struct_tid = rk
            else:
                self.fail_tok("E0322", target.field_tok)
            sd = self.structs[struct_tid[1]]
            idx = None
            for i, fd in enumerate(sd.fields):
                if fd.name_tok.text == target.field_tok.text:
                    idx = i
                    break
            if idx is None:
                self.fail_tok("E0320", target.field_tok)
            ftype = sd.fields[idx].type_ref.resolved
            self.check_assign_rhs(target, ftype, rhs, stmt)
            target.sym = root
            target.field_index = idx
            target.typ = ftype
            base.sym = root
            base.typ = root.typ
            return
        if isinstance(target, Index):
            base = target.base
            while isinstance(base, Group):
                base = base.inner
            if not isinstance(base, Var):
                self.fail_tok("E0344", target.bracket_tok,
                              detail="index assignment requires an array variable")
            root, kind = self.lookup_lexical(base.name)
            if kind == "const":
                self.fail_tok("E0352", base.tok,
                              detail="cannot assign to constant")
            if kind is None:
                if base.name in self.consts:
                    self.fail_tok("E0352", base.tok,
                                  detail="cannot assign to constant")
                if base.name in self.globals:
                    self.fail_tok("E0344", target.bracket_tok,
                                  detail="index assignment requires an array variable")
                if self.in_function_namespace(base.name):
                    self.fail_tok("E0316", base.tok)
                self.fail_tok("E0310", base.tok)
            self.defer_check_ref(root, base.tok)
            if not is_array_type(root.typ):
                self.fail_tok("E0344", target.bracket_tok,
                              detail="index assignment requires an array variable")
            if self.borrow_s.get(root.id, 0) > 0 or self.borrow_m.get(root.id, 0) > 0:
                self.fail_tok("E0403", target.tok)
            self.check(target.idx, "i64", "E0344")
            elem = root.typ[1]
            self.check_assign_rhs(target, elem, rhs, stmt)
            target.sym = root
            target.array_type = root.typ
            target.typ = elem
            base.sym = root
            base.typ = root.typ
            return
        if isinstance(target, Unary) and target.op == "*":
            op = target.operand
            if not isinstance(op, Var):
                self.fail_tok("E0329", target.tok)
            sym, kind = self.lookup_lexical(op.name)
            if kind != "sym":
                if kind == "const":
                    self.fail_tok("E0329", target.tok)
                if kind is None and op.name in self.globals:
                    self.fail_tok("E0329", target.tok)
                if kind is None and self.in_function_namespace(op.name):
                    self.fail_tok("E0316", op.tok)
                self.fail_tok("E0310", op.tok)
            self.defer_check_ref(sym, op.tok)
            if not is_ref_type(sym.typ):
                self.fail_tok("E0329", target.tok)
            if sym.typ[0] == "&":
                self.fail_tok("E0404", target.tok)
            if self.borrow_m.get(sym.id, 0) > 0 or self.borrow_s.get(sym.id, 0) > 0:
                self.fail_tok("E0402", target.tok)
            base_t = sym.typ[1]
            self.check_assign_rhs(target, base_t, rhs, stmt)
            target.sym = sym
            target.typ = base_t
            op.sym = sym
            op.typ = sym.typ
            return
        self.fail_tok("E0310", target.tok)

    # -- match -------------------------------------------------------------

    def is_match_scrut_type(self, T):
        return T == "bool" or is_int_type(T) or is_enum_type(T)

    def match_int_bits(self, T, neg, mag):
        v = -mag if neg else mag
        return int_bits(v, T)

    def consume_expr_value(self, e):
        if isinstance(e, Group):
            self.consume_expr_value(e.inner)
        elif isinstance(e, Field):
            self.consume_field_value(e)

    def check_match(self, scrut, arms, kw_tok, is_expr, want):
        if is_expr and want == "void":
            self.fail_tok("E0356", kw_tok,
                          detail="match expression cannot have type void")
        local_sym = None
        scrut_ty = None
        if isinstance(scrut, Var):
            sym = self.lookup_value(scrut.name)
            if sym is not None:
                self.defer_check_ref(sym, scrut.tok)
                if is_move_type(sym.typ) and not self.live.get(sym.id, True):
                    self.fail_tok("E0401", scrut.tok)
                if not self.is_match_scrut_type(sym.typ):
                    self.fail_pos("E0326", scrut.pos)
                if self.borrow_m.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", scrut.tok)
                scrut.sym = sym
                scrut.typ = sym.typ
                scrut_ty = sym.typ
                local_sym = sym
                self.borrow_s[sym.id] = self.borrow_s.get(sym.id, 0) + 1
        if scrut_ty is None:
            r = self.synth(scrut)
            if r[0] in ("lit", "untyped"):
                self.check(scrut, "i32", "E0326")
                scrut_ty = "i32"
            elif r[0] in ("flit", "ufloat"):
                self.fail_pos(
                    "E0326", scrut.pos,
                    detail="match scrutinee must be an enum, bool, or integer")
            else:
                scrut_ty = r[1]
                self.consume_expr_value(scrut)
            if not self.is_match_scrut_type(scrut_ty):
                self.fail_pos("E0326", scrut.pos)
        if scrut_ty == "bool":
            cov = {"kind": "bool", "bools": {False: False, True: False},
                   "wild": False}
        elif is_int_type(scrut_ty):
            cov = {"kind": "int", "ints": set(), "wild": False}
        else:
            ed = self.enums[scrut_ty[1]]
            cov = {"kind": "enum", "ed": ed,
                   "seen": [False] * len(ed.variants), "wild": False}

        def cov_complete():
            if cov["wild"]:
                return True
            if cov["kind"] == "enum":
                return all(cov["seen"])
            if cov["kind"] == "bool":
                return cov["bools"][False] and cov["bools"][True]
            return False

        pre = self.snap()
        accum = dict(pre)
        rty = want if is_expr else None
        deferred = []
        for arm in arms:
            self.restore(pre)
            pat = arm.pattern
            guarded = arm.guard is not None
            pat.bind_syms = []
            if pat.kind == "wildcard":
                if cov["wild"] or cov_complete():
                    self.fail_tok("E0326", pat.tok)
                if not guarded:
                    cov["wild"] = True
            elif pat.kind == "bool":
                if scrut_ty != "bool":
                    self.fail_tok(
                        "E0326", pat.tok,
                        detail="bool pattern requires a bool scrutinee")
                key = pat.bool_value
                if cov["wild"] or cov_complete() or cov["bools"][key]:
                    self.fail_tok("E0326", pat.tok)
                if not guarded:
                    cov["bools"][key] = True
            elif pat.kind == "int":
                if not is_int_type(scrut_ty):
                    self.fail_tok(
                        "E0326", pat.tok,
                        detail="integer pattern requires an integer scrutinee")
                val = -pat.int_value if pat.int_neg else pat.int_value
                if not range_ok(val, scrut_ty):
                    self.fail_tok("E0317", pat.tok)
                bits = self.match_int_bits(scrut_ty, pat.int_neg,
                                           pat.int_value)
                if cov["wild"] or bits in cov["ints"]:
                    self.fail_tok("E0326", pat.tok)
                if not guarded:
                    cov["ints"].add(bits)
            else:
                if cov["kind"] != "enum":
                    self.fail_tok(
                        "E0326", pat.tok,
                        detail="enum pattern requires an enum scrutinee")
                ed = cov["ed"]
                if pat.enum_tok.text != ed.name_tok.text:
                    self.fail_tok("E0323", pat.enum_tok)
                vi = None
                for j, vd in enumerate(ed.variants):
                    if vd.name_tok.text == pat.variant_tok.text:
                        vi = j
                        break
                if vi is None:
                    self.fail_tok("E0323", pat.variant_tok)
                pat.variant_index = vi
                vd = ed.variants[vi]
                if cov["wild"] or cov["seen"][vi] or cov_complete():
                    self.fail_tok("E0326", pat.variant_tok)
                if len(pat.bind_toks) != len(vd.payload):
                    self.fail_tok("E0326", pat.variant_tok)
                if not guarded:
                    cov["seen"][vi] = True
            self.push_scope()
            mark_n = len(self.marks)
            if pat.kind == "enum":
                vd = cov["ed"].variants[pat.variant_index]
                for bi, btok in enumerate(pat.bind_toks):
                    if btok.text in self.scopes[-1]:
                        self.fail_tok("E0302", btok)
                    btyp = vd.payload[bi].resolved
                    bsym = Symbol(btok.text, btyp)
                    self.live[bsym.id] = True
                    self.borrow_s[bsym.id] = 0
                    self.borrow_m[bsym.id] = 0
                    self.scopes[-1][btok.text] = bsym
                    pat.bind_syms.append(bsym)
            if arm.guard is not None:
                self.check(arm.guard, "bool", "E0307")
                self.release_marks(mark_n)
            if is_expr:
                if rty is not None:
                    self.check(arm.value, rty, "E0356")
                else:
                    r = self.synth(arm.value)
                    if r[0] == "real":
                        if r[1] == "void":
                            self.fail_pos(
                                "E0356", arm.value.pos,
                                detail="match expression arm cannot have type void")
                        rty = r[1]
                        self.consume_expr_value(arm.value)
                    elif r[0] in ("lit", "untyped"):
                        deferred.append((arm, "int"))
                    elif r[0] in ("flit", "ufloat"):
                        deferred.append((arm, "float"))
            else:
                self.check_stmt(arm.body)
            self.release_marks(mark_n)
            self.pop_scope()
            for k in pre:
                accum[k] = accum[k] and self.live.get(k, pre[k])
        if local_sym is not None:
            self.borrow_s[local_sym.id] -= 1
        if not cov_complete():
            self.fail_tok("E0325", kw_tok)
        self.live = accum
        if not is_expr:
            return None
        if rty is None:
            if not deferred:
                self.fail_tok("E0356", kw_tok,
                              detail="match expression has no result type")
            first_float = deferred[0][1] == "float"
            for arm, kind in deferred:
                if (kind == "float") != first_float:
                    self.fail_pos("E0356", arm.value.pos,
                                  detail="match arm type mismatch")
            rty = "f64" if first_float else "i32"
        for arm, _kind in deferred:
            self.check(arm.value, rty, "E0356")
        return rty

    # -- expression typing -------------------------------------------------

    def synth(self, e):
        if self.const_mode:
            if isinstance(e, Call):
                self.fail_tok(
                    self.const_error, e.tok,
                    detail="function calls are not allowed in constant initializers")
            if isinstance(e, (Field, VariantCtor, StructLit, Borrow, Spawn,
                              Index, ArrayLit, TryExpr, MatchExpr)):
                self.fail_pos(self.const_error, e.pos,
                              detail="expression is not a compile-time constant")
            if isinstance(e, Interp):
                self.fail_pos("E0352", e.pos,
                              detail="interpolated string is not a compile-time constant")
            if isinstance(e, Unary) and e.op == "*":
                self.fail_tok(self.const_error, e.tok,
                              detail="dereference is not a compile-time constant")
        if isinstance(e, IntLit):
            return ("lit", e.value)
        if isinstance(e, FloatLit):
            return ("flit", e.text, False)
        if isinstance(e, BoolLit):
            e.typ = "bool"
            return ("real", "bool")
        if isinstance(e, StrLit):
            e.typ = "str"
            return ("real", "str")
        if isinstance(e, Interp):
            if self.const_mode:
                self.fail_pos("E0352", e.pos,
                              detail="interpolated string is not a compile-time constant")
            for pkind, pval, pspec in e.parts:
                if pkind != "expr":
                    continue
                r = self.synth(pval)
                if r[0] in ("lit", "untyped"):
                    self.check(pval, "i32", "E0306")
                    T = "i32"
                elif r[0] in ("flit", "ufloat"):
                    self.check(pval, "f64", "E0306")
                    T = "f64"
                elif r[0] == "real":
                    T = r[1]
                    if not (T == "str" or T == "bool" or
                            is_int_type(T) or is_float_type(T)):
                        self.fail_pos(
                            "E0306", pval.pos,
                            detail="interpolation requires a str, bool, integer, or float value")
                else:
                    self.fail_pos(
                        "E0306", pval.pos,
                        detail="interpolation requires a str, bool, integer, or float value")
                    T = None
                self.validate_format_spec(pspec, T)
            e.typ = "str"
            return ("real", "str")
        if isinstance(e, Var):
            if self.contract_mode and e.sym is not None:
                e.typ = e.sym.typ
                return ("real", e.sym.typ)
            if e.is_const:
                e.typ = e.typ
                return ("real", e.typ)
            obj, kind = self.lookup_lexical(e.name)
            if kind == "sym":
                if self.const_mode:
                    self.fail_tok(
                        self.const_error, e.tok,
                        detail="local variable is not a compile-time constant")
                sym = obj
                ty = sym.typ
                self.defer_check_ref(sym, e.tok)
                if self.borrow_m.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", e.tok)
                if not is_ref_type(ty) and is_move_type(ty):
                    if (self.current_fn is not None and self.current_fn.is_drop
                            and self.current_fn.params and
                            sym is self.current_fn.params[0].sym):
                        self.fail_tok("E0349", e.tok,
                                      detail="cannot move self in a drop body")
                    if not self.live.get(sym.id, True):
                        self.fail_tok("E0401", e.tok)
                    if self.loop_limits and sym.id < self.loop_limits[-1]:
                        self.fail_tok("E0401", e.tok)
                    if (self.goto_limits and
                            sym.id < self.goto_limits[-1]):
                        self.fail_tok(
                            "E0401", e.tok,
                            detail="cannot move outer value across a backward goto")
                    if self.borrow_s.get(sym.id, 0) > 0:
                        self.fail_tok("E0402", e.tok)
                    self.live[sym.id] = False
                    e.moved_out = True
                e.sym = sym
                e.typ = ty
                return ("real", ty)
            if kind == "const":
                cd = obj
                if cd.state == 1:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="cyclic constant declaration")
                if cd.state != 2:
                    self.eval_const_decl(cd)
                e.is_const = True
                e.const_value = cd.value
                e.typ = cd.typ
                return ("real", cd.typ)
            cd = self.consts.get(e.name)
            if cd is not None:
                if cd.state == 1:
                    self.fail_tok("E0352", e.tok,
                                  detail="cyclic constant declaration")
                if cd.state != 2:
                    self.eval_const_decl(cd)
                e.is_const = True
                e.const_value = cd.value
                e.typ = cd.typ
                return ("real", cd.typ)
            gd = self.globals.get(e.name)
            if gd is None and e.name in self.global_names:
                if self.const_mode:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="global variable is not a compile-time constant")
                self.fail_pos("E0301", e.pos)
            if gd is not None:
                if self.const_mode:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="global variable is not a compile-time constant")
                e.is_global = True
                e.typ = gd.typ
                return ("real", gd.typ)
            if self.in_function_namespace(e.name):
                self.fail_tok("E0316", e.tok)
            self.fail_tok("E0301", e.tok)
        if isinstance(e, Call):
            if self.contract_mode:
                if e.is_old:
                    e.typ = e.old_sym.typ
                    return ("real", e.old_sym.typ)
                self.fail_pos("E0333", e.pos)
            return self.synth_call(e)
        if isinstance(e, Unary):
            if e.op == "*":
                return self.synth_deref(e)
            if e.op == "!":
                self.check(e.operand, "bool", "E0314")
                e.typ = "bool"
                return ("real", "bool")
            if e.op == "~":
                r = self.synth(e.operand)
                if r[0] in ("lit", "untyped"):
                    return ("untyped",)
                T = r[1]
                if T in INT_TYPES:
                    e.typ = T
                    return ("real", T)
                self.fail_tok("E0314", e.tok)
            r = self.synth(e.operand)
            if r[0] == "lit":
                e.folded_int = -r[1]
                return ("lit", e.folded_int)
            if r[0] == "flit":
                return ("flit", r[1], not r[2])
            if r[0] == "untyped":
                return ("untyped",)
            if r[0] == "ufloat":
                return ("ufloat",)
            T = r[1]
            if T in SIGNED_TYPES or T in FLOAT_TYPES:
                e.typ = T
                return ("real", T)
            self.fail_tok("E0314", e.tok)
        if isinstance(e, Binary):
            if e.op in ("&&", "||"):
                self.check(e.left, "bool", "E0314")
                self.check(e.right, "bool", "E0314")
                e.typ = "bool"
                return ("real", "bool")
            if e.op in ("+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>"):
                lr = self.synth(e.left)
                rr = self.synth(e.right)
                lf = self.is_floatlike(lr)
                rf = self.is_floatlike(rr)
                if lf or rf:
                    if not (lf and rf):
                        self.fail_tok("E0314", e.tok)
                    if e.op not in ("+", "-", "*", "/"):
                        self.fail_tok("E0314", e.tok)
                    res = self.unify_float(e.left, lr, e.right, rr, e.tok)
                    if res[0] == "real":
                        e.typ = res[1]
                        return res
                    return ("ufloat",)
                res = self.unify_int(e.left, lr, e.right, rr, e.tok)
                if res[0] == "real":
                    e.typ = res[1]
                    return res
                return ("untyped",)
            if e.op in ("<", "<=", ">", ">="):
                lr = self.synth(e.left)
                rr = self.synth(e.right)
                if lr == ("real", "str") and rr == ("real", "str"):
                    e.typ = "bool"
                    return ("real", "bool")
                lf = self.is_floatlike(lr)
                rf = self.is_floatlike(rr)
                if lf or rf:
                    if not (lf and rf):
                        self.fail_tok("E0314", e.tok)
                    res = self.unify_float(e.left, lr, e.right, rr, e.tok)
                    if res[0] == "ufloat":
                        self.check(e.left, "f64", "E0314")
                        self.check(e.right, "f64", "E0314")
                else:
                    res = self.unify_int(e.left, lr, e.right, rr, e.tok)
                    if res[0] == "untyped":
                        self.check(e.left, "i32", "E0314")
                        self.check(e.right, "i32", "E0314")
                e.typ = "bool"
                return ("real", "bool")
            if e.op in ("==", "!="):
                lr = self.synth(e.left)
                rr = self.synth(e.right)
                if lr == ("real", "bool") and rr == ("real", "bool"):
                    e.typ = "bool"
                    return ("real", "bool")
                if lr == ("real", "str") and rr == ("real", "str"):
                    e.typ = "bool"
                    return ("real", "bool")
                lf = self.is_floatlike(lr)
                rf = self.is_floatlike(rr)
                if lf or rf:
                    if not (lf and rf):
                        self.fail_tok("E0314", e.tok)
                    res = self.unify_float(e.left, lr, e.right, rr, e.tok)
                    if res[0] == "ufloat":
                        self.check(e.left, "f64", "E0314")
                        self.check(e.right, "f64", "E0314")
                else:
                    res = self.unify_int(e.left, lr, e.right, rr, e.tok)
                    if res[0] == "untyped":
                        self.check(e.left, "i32", "E0314")
                        self.check(e.right, "i32", "E0314")
                e.typ = "bool"
                return ("real", "bool")
        if isinstance(e, Group):
            r = self.synth(e.inner)
            if r[0] == "real":
                e.typ = r[1]
            return r
        if isinstance(e, Field):
            return self.synth_field(e)
        if isinstance(e, Borrow):
            op = e.operand
            if not isinstance(op, Var):
                self.fail_tok("E0405", e.amp_tok)
            sym, kind = self.lookup_lexical(op.name)
            if kind == "const":
                self.fail_tok("E0405", e.amp_tok,
                              detail="cannot borrow a constant")
            if kind is None:
                if op.name in self.consts:
                    self.fail_tok("E0405", e.amp_tok,
                                  detail="cannot borrow a constant")
                if op.name in self.globals:
                    self.fail_tok("E0405", e.amp_tok,
                                  detail="cannot borrow a global variable")
                if self.in_function_namespace(op.name):
                    self.fail_tok("E0316", op.tok)
                self.fail_tok("E0301", op.tok)
            self.defer_check_ref(sym, op.tok)
            if is_ref_type(sym.typ):
                self.fail_tok("E0405", e.amp_tok)
            if is_move_type(sym.typ) and not self.live.get(sym.id, True):
                self.fail_tok("E0401", op.tok)
            if e.is_mut:
                if self.borrow_m.get(sym.id, 0) > 0 or self.borrow_s.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", e.amp_tok)
            else:
                if self.borrow_m.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", e.amp_tok)
            self.mark_borrow(sym.id, e.is_mut)
            op.sym = sym
            op.typ = sym.typ
            rtyp = ("&mut" if e.is_mut else "&", sym.typ)
            e.typ = rtyp
            return ("real", rtyp)
        if isinstance(e, Cast):
            return self.synth_cast(e)
        if isinstance(e, TryExpr):
            if self.defer_cutoffs:
                self.fail_tok(
                    "E0357", e.q_tok,
                    detail="'?' cannot transfer control out of a defer body")
            r = self.synth(e.operand)
            if r[0] != "real":
                self.fail_tok("E0348", e.q_tok,
                              detail="operand must have type Result[T, E]")
            t = r[1]
            origin = self.type_origins.get(t)
            if origin is None or origin[0] != "Result" or len(origin[1]) != 2:
                self.fail_tok("E0348", e.q_tok,
                              detail="operand must have type Result[T, E]")
            ok_t, err_t = origin[1]
            fn = self.current_fn
            if fn is None:
                self.fail_tok("E0348", e.q_tok,
                              detail="enclosing function must return Result[T, E]")
            ro = self.type_origins.get(fn.resolved_ret)
            if ro is None or ro[0] != "Result" or len(ro[1]) != 2:
                self.fail_tok("E0348", e.q_tok,
                              detail="enclosing function must return Result[T, E]")
            ret_ok, ret_err = ro[1]
            if ret_ok != ok_t or ret_err != err_t:
                self.fail_tok("E0348", e.q_tok,
                              detail="operand Result type must match enclosing return type")
            ed = self.enums[t[1]]
            oi = None
            ei = None
            for i, vd in enumerate(ed.variants):
                if vd.name_tok.text == "Ok":
                    oi = i
                elif vd.name_tok.text == "Err":
                    ei = i
            if oi is None or ei is None:
                self.fail_tok("E0348", e.q_tok)
            e.result_type = t
            e.ret_type = fn.resolved_ret
            e.ok_variant = oi
            e.err_variant = ei
            e.typ = ok_t
            return ("real", ok_t)
        if isinstance(e, StructLit):
            return self.synth_struct_lit(e)
        if isinstance(e, VariantCtor):
            return self.synth_variant(e)
        if isinstance(e, Spawn):
            return self.synth_spawn(e)
        if isinstance(e, Index):
            bst = self.synth(e.base)
            if bst[0] != "real" or not (is_array_type(bst[1]) or
                                        bst[1] == "str"):
                self.fail_tok("E0344", e.bracket_tok)
            self.check(e.idx, "i64", "E0344")
            e.sym = None
            if bst[1] == "str":
                e.str_index = True
                e.typ = "i32"
            else:
                e.array_type = bst[1]
                e.typ = bst[1][1]
            return ("real", e.typ)
        if isinstance(e, ArrayLit):
            self.fail_tok("E0344", e.tok)
        if isinstance(e, MatchExpr):
            rty = self.check_match(e.scrutinee, e.arms, e.kw_tok, True,
                                   None)
            e.typ = rty
            return ("real", rty)
        raise AssertionError("unknown expression node")

    def synth_spawn(self, e):
        if e.name_tok.text in BUILTIN_NAMES:
            self.fail_tok("E0331", e.name_tok)
        fn = self.funcs.get(e.name_tok.text)
        if fn is None:
            self.fail_tok("E0318", e.name_tok)
        if (fn.is_extern or fn.body is None or
                fn.resolved_ret != "void"):
            self.fail_tok("E0331", e.name_tok)
        if len(e.args) != len(fn.params):
            self.fail_tok("E0305", e.name_tok)
        for arg, p in zip(e.args, fn.params):
            want = p.resolved_type
            if not is_send_type(want, self.structs, self.enums):
                self.fail_pos("E0332", arg.pos)
            self.check(arg, want, "E0306")
        e.typ = "Thread"
        return ("real", "Thread")

    def synth_deref(self, e):
        op = e.operand
        if isinstance(op, Var):
            sym, kind = self.lookup_lexical(op.name)
            if kind == "const":
                self.fail_tok("E0329", e.tok)
            if kind is None:
                if op.name in self.consts:
                    self.fail_tok("E0329", e.tok)
                if op.name in self.globals:
                    self.fail_tok("E0329", e.tok)
                if self.in_function_namespace(op.name):
                    self.fail_tok("E0316", op.tok)
                self.fail_tok("E0301", op.tok)
            self.defer_check_ref(sym, op.tok)
            if not is_ref_type(sym.typ):
                self.fail_tok("E0329", e.tok)
            if self.borrow_m.get(sym.id, 0) > 0:
                self.fail_tok("E0402", e.tok)
            base = sym.typ[1]
            op.sym = sym
            op.typ = sym.typ
            e.sym = sym
        else:
            r = self.synth(op)
            if r[0] != "real" or not is_ref_type(r[1]):
                self.fail_tok("E0329", e.tok)
            base = r[1][1]
            e.sym = None
        if not is_copy_value_type(base) and not is_ref_type(base):
            self.fail_tok("E0407", e.tok)
        e.typ = base
        return ("real", base)

    def synth_field(self, e):
        base = e.base
        bv = base
        while isinstance(bv, Group):
            bv = bv.inner
        if isinstance(bv, Var):
            sym, kind = self.lookup_lexical(bv.name)
            if kind == "const":
                self.fail_tok("E0322", e.field_tok)
            if kind is None:
                if bv.name in self.consts:
                    self.fail_tok("E0322", e.field_tok)
                if bv.name in self.globals:
                    self.fail_tok("E0322", e.field_tok)
                if self.in_function_namespace(bv.name):
                    self.fail_tok("E0316", bv.tok)
                self.fail_tok("E0301", bv.tok)
            vtype = sym.typ
            self.defer_check_ref(sym, bv.tok)
            if not self.live.get(sym.id, True):
                self.fail_tok("E0401", bv.tok)
            if self.borrow_m.get(sym.id, 0) > 0:
                self.fail_tok("E0402", bv.tok)
            if is_ref_type(vtype):
                struct_tid = vtype[1]
            else:
                struct_tid = vtype
            if not is_struct_type(struct_tid):
                self.fail_tok("E0322", e.field_tok)
            bv.sym = sym
            bv.typ = vtype
            base.typ = vtype
        else:
            bst = self.synth(base)
            if bst[0] != "real":
                self.fail_tok("E0322", e.field_tok)
            struct_tid = bst[1]
            if is_ref_type(struct_tid):
                struct_tid = struct_tid[1]
            if not is_struct_type(struct_tid):
                self.fail_tok("E0322", e.field_tok)
        sd = self.structs[struct_tid[1]]
        idx = None
        for i, fd in enumerate(sd.fields):
            if fd.name_tok.text == e.field_tok.text:
                idx = i
                break
        if idx is None:
            self.fail_tok("E0320", e.field_tok)
        ftype = sd.fields[idx].type_ref.resolved
        e.field_index = idx
        e.typ = ftype
        return ("real", ftype)

    def consume_field_value(self, e):
        if not is_move_type(e.typ):
            return
        b = e.base
        while isinstance(b, Group):
            b = b.inner
        if not isinstance(b, Var):
            self.fail_pos("E0407", e.pos)
        sym, kind = self.lookup_lexical(b.name)
        if kind != "sym":
            self.fail_tok("E0301", b.tok)
        if not is_struct_type(sym.typ):
            if is_ref_type(sym.typ):
                self.fail_pos("E0407", e.pos)
            self.fail_tok("E0322", e.field_tok)
        if self.type_needs_drop(sym.typ):
            self.fail_tok("E0349", e.field_tok,
                          detail="cannot move a field out of a type with a destructor")
        if not self.live.get(sym.id, True):
            self.fail_pos("E0401", e.pos)
        if self.loop_limits and sym.id < self.loop_limits[-1]:
            self.fail_pos("E0401", e.pos)
        if self.goto_limits and sym.id < self.goto_limits[-1]:
            self.fail_pos(
                "E0401", e.pos,
                detail="cannot move outer value across a backward goto")
        if (self.borrow_s.get(sym.id, 0) > 0 or
                self.borrow_m.get(sym.id, 0) > 0):
            self.fail_pos("E0402", e.pos)
        self.live[sym.id] = False
        e.moved_sym = sym

    def synth_cast(self, e):
        r = self.synth(e.operand)
        target = self.resolve_type_ref(e.type_ref, False, True, False)
        if not (is_int_type(target) or is_float_type(target)):
            self.fail_tok("E0324", e.as_tok)
        if r[0] == "lit":
            src = target if is_int_type(target) and range_ok(r[1], target) else "i32"
            self.check(e.operand, src, "E0324")
        elif r[0] == "untyped":
            self.check(e.operand, "i32", "E0324")
            src = "i32"
        elif r[0] == "flit":
            src = target if is_float_type(target) else "f64"
            self.check(e.operand, src, "E0324")
        elif r[0] == "ufloat":
            src = target if is_float_type(target) else "f64"
            self.check(e.operand, src, "E0324")
        else:
            src = r[1]
            if not (is_int_type(src) or src == "bool" or is_float_type(src)):
                self.fail_tok("E0324", e.as_tok)
        e.operand.typ = src
        if not (is_int_type(src) or src == "bool" or is_float_type(src)):
            self.fail_tok("E0324", e.as_tok)
        e.typ = target
        return ("real", target)

    def synth_struct_lit(self, e):
        tid = self.resolve_expr_type_name(e.name_tok, e.type_args, False,
                                          e.name_tok)
        sd = self.structs[tid[1]]
        seen = [False] * len(sd.fields)
        for fi in e.fields:
            idx = None
            for i, fd in enumerate(sd.fields):
                if fd.name_tok.text == fi.name_tok.text:
                    idx = i
                    break
            if idx is None:
                self.fail_tok("E0320", fi.name_tok)
            if seen[idx]:
                self.fail_tok("E0302", fi.name_tok)
            seen[idx] = True
            ftype = sd.fields[idx].type_ref.resolved
            self.check(fi.value, ftype, "E0304")
            fi.field_index = idx
        for seen_flag in seen:
            if not seen_flag:
                self.fail_tok("E0321", e.name_tok)
        e.struct_type = tid
        e.typ = tid
        return ("real", tid)

    def synth_variant(self, e):
        tid = self.resolve_expr_type_name(e.name_tok, e.type_args, True,
                                          e.name_tok)
        ed = self.enums[tid[1]]
        vi = None
        for i, vd in enumerate(ed.variants):
            if vd.name_tok.text == e.variant_tok.text:
                vi = i
                break
        if vi is None:
            self.fail_tok("E0323", e.variant_tok)
        vd = ed.variants[vi]
        if len(e.args) != len(vd.payload):
            self.fail_tok("E0305", e.variant_tok)
        for arg, ptr in zip(e.args, vd.payload):
            self.check(arg, ptr.resolved, "E0306")
        e.variant_index = vi
        e.typ = tid
        return ("real", tid)

    def check_ref_argument(self, arg, ptype):
        want_mut = ptype[0] == "&mut"
        base = ptype[1]
        if isinstance(arg, Borrow):
            op = arg.operand
            if not isinstance(op, Var):
                self.fail_tok("E0405", arg.amp_tok)
            sym, kind = self.lookup_lexical(op.name)
            if kind == "const":
                self.fail_tok("E0405", arg.amp_tok,
                              detail="cannot borrow a constant")
            if kind is None:
                if op.name in self.consts:
                    self.fail_tok("E0405", arg.amp_tok,
                                  detail="cannot borrow a constant")
                if op.name in self.globals:
                    self.fail_tok("E0405", arg.amp_tok,
                                  detail="cannot borrow a global variable")
                if self.in_function_namespace(op.name):
                    self.fail_tok("E0316", op.tok)
                self.fail_tok("E0301", op.tok)
            if is_ref_type(sym.typ):
                self.fail_tok("E0405", arg.amp_tok)
            if is_move_type(sym.typ) and not self.live.get(sym.id, True):
                self.fail_tok("E0401", op.tok)
            if arg.is_mut:
                if self.borrow_m.get(sym.id, 0) > 0 or self.borrow_s.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", arg.amp_tok)
            else:
                if self.borrow_m.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", arg.amp_tok)
            if arg.is_mut != want_mut or sym.typ != base:
                self.fail_tok("E0306", arg.amp_tok)
            self.mark_borrow(sym.id, arg.is_mut)
            op.sym = sym
            op.typ = sym.typ
            arg.typ = ptype
            return
        if isinstance(arg, Var):
            sym, kind = self.lookup_lexical(arg.name)
            if (kind == "sym" and sym is not None and
                    sym.typ == ptype and is_ref_type(sym.typ)):
                if want_mut:
                    if self.borrow_m.get(sym.id, 0) > 0 or self.borrow_s.get(sym.id, 0) > 0:
                        self.fail_tok("E0402", arg.tok)
                    self.mark_borrow(sym.id, True)
                else:
                    if self.borrow_m.get(sym.id, 0) > 0:
                        self.fail_tok("E0402", arg.tok)
                    self.mark_borrow(sym.id, False)
                arg.sym = sym
                arg.typ = sym.typ
                return
        self.check(arg, ptype, "E0306")

    def is_slot_scalar(self, T):
        return T in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str")

    def synth_call(self, e):
        if e.name in ("slot_load", "slot_store"):
            if len(e.type_args) != 1:
                self.fail_tok("E0342", e.tok,
                              detail="slot_load/slot_store require exactly one type argument")
            T = self.resolve_type_ref(e.type_args[0], False, False, False)
            if not self.is_slot_scalar(T):
                self.fail_tok("E0343", e.tok,
                              detail="slot type must be a Copy scalar or str")
            is_load = (e.name == "slot_load")
            nparams = 2 if is_load else 3
            if len(e.args) != nparams:
                self.fail_tok("E0305", e.tok)
            self.check(e.args[0], "buf", "E0306")
            self.check(e.args[1], "i64", "E0306")
            if not is_load:
                self.check(e.args[2], T, "E0306")
            e.intrinsic_type = T
            e.resolved_name = e.name
            e.typ = T if is_load else "void"
            return ("real", e.typ)
        if e.name == "slot_get_opt":
            if len(e.type_args) != 1:
                self.fail_tok("E0342", e.tok,
                              detail="slot_get_opt requires exactly one type argument")
            T = self.resolve_type_ref(e.type_args[0], False, False, False)
            if not self.is_slot_scalar(T):
                self.fail_tok("E0343", e.tok,
                              detail="slot type must be a Copy scalar or str")
            if len(e.args) != 3:
                self.fail_tok("E0305", e.tok)
            for arg, want in zip(e.args, ("buf", "i64", "i64")):
                self.check(arg, want, "E0306")
            opt_ty = self.instantiate_type("Option", [T], e.tok)
            e.intrinsic_type = T
            e.resolved_name = e.name
            e.typ = opt_ty
            return ("real", e.typ)
        if e.name == "slot_try_push":
            if len(e.type_args) != 1:
                self.fail_tok("E0342", e.tok,
                              detail="slot_try_push requires exactly one type argument")
            T = self.resolve_type_ref(e.type_args[0], False, False, False)
            if not self.is_slot_scalar(T):
                self.fail_tok("E0343", e.tok,
                              detail="slot type must be a Copy scalar or str")
            if len(e.args) != 4:
                self.fail_tok("E0305", e.tok)
            self.check(e.args[0], "buf", "E0306")
            self.check(e.args[1], "i64", "E0306")
            self.check(e.args[2], "i64", "E0306")
            self.check(e.args[3], T, "E0306")
            e.intrinsic_type = T
            e.resolved_name = e.name
            e.typ = "i64"
            return ("real", e.typ)
        if e.name in self.func_templates:
            tmpl = self.func_templates[e.name]
            if len(e.type_args) != len(tmpl.type_params):
                self.fail_tok("E0342", e.tok)
            arg_types = []
            for tr in e.type_args:
                arg_types.append(self.resolve_type_ref(tr, False, False, False))
            inst = self.instantiate_function(e.name, arg_types)
            e.resolved_name = inst.name_tok.text
            param_types = [p.resolved_type for p in inst.params]
            ret_type = inst.resolved_ret
        elif e.type_args:
            self.fail_tok("E0342", e.tok)
        elif e.name in BUILTIN_SIGS:
            param_types, ret_type = BUILTIN_SIGS[e.name]
            e.resolved_name = e.name
        elif e.name in self.funcs:
            fn = self.funcs[e.name]
            if fn.type_params:
                self.fail_tok("E0342", e.tok)
            param_types = [p.resolved_type for p in fn.params]
            ret_type = fn.resolved_ret
            e.resolved_name = e.name
        else:
            self.fail_tok("E0318", e.tok)
        if len(e.args) != len(param_types):
            self.fail_tok("E0305", e.tok)
        mark_n = len(self.marks)
        for arg, ptype in zip(e.args, param_types):
            if is_ref_type(ptype):
                self.check_ref_argument(arg, ptype)
            else:
                self.check(arg, ptype, "E0306")
        if not is_ref_type(ret_type):
            self.release_marks(mark_n)
        e.typ = ret_type
        return ("real", ret_type)

    def is_floatlike(self, r):
        return ((r[0] == "real" and r[1] in FLOAT_TYPES) or
                r[0] in ("flit", "ufloat"))

    def unify_float(self, lhs, lr, rhs, rr, op_tok):
        def cat(r):
            if r[0] == "real":
                return "float" if r[1] in FLOAT_TYPES else "other"
            return r[0]

        lc = cat(lr)
        rc = cat(rr)
        if lc not in ("float", "flit", "ufloat"):
            self.fail_tok("E0314", op_tok)
        if rc not in ("float", "flit", "ufloat"):
            self.fail_tok("E0314", op_tok)
        if lc == "float" and rc == "float":
            if lr[1] != rr[1]:
                self.fail_tok("E0314", op_tok)
            return ("real", lr[1])
        if lc == "float":
            T = lr[1]
            self.check(rhs, T, "E0314")
            return ("real", T)
        if rc == "float":
            T = rr[1]
            self.check(lhs, T, "E0314")
            return ("real", T)
        return ("ufloat",)

    def unify_int(self, lhs, lr, rhs, rr, op_tok):
        def cat(r):
            if r[0] == "real":
                return "int" if is_int_type(r[1]) else "other"
            return r[0]

        lc = cat(lr)
        rc = cat(rr)
        if lc == "other" or rc == "other":
            self.fail_tok("E0314", op_tok)
        if lc == "int" and rc == "int":
            T, U = lr[1], rr[1]
            if T != U:
                self.fail_tok("E0314", op_tok)
            return ("real", T)
        if lc == "int" and rc == "lit":
            T = lr[1]
            if not range_ok(rr[1], T):
                self.fail_pos("E0317", rhs.pos)
            rhs.typ = T
            return ("real", T)
        if lc == "lit" and rc == "int":
            T = rr[1]
            if not range_ok(lr[1], T):
                self.fail_pos("E0317", lhs.pos)
            lhs.typ = T
            return ("real", T)
        if lc == "int" and rc == "untyped":
            T = lr[1]
            self.check(rhs, T, "E0314")
            return ("real", T)
        if lc == "untyped" and rc == "int":
            T = rr[1]
            self.check(lhs, T, "E0314")
            return ("real", T)
        return ("untyped",)

    def check_array_lit(self, e, T, C):
        if not is_array_type(T):
            self.fail_pos(C, e.pos)
        elem, n = T[1], T[2]
        if len(e.items) != n:
            self.fail_tok("E0344", e.tok,
                          detail="array literal length does not match array type")
        for item in e.items:
            self.check(item, elem, C)
        e.array_type = T
        e.typ = T

    def check(self, e, T, C):
        if isinstance(e, MatchExpr):
            rty = self.check_match(e.scrutinee, e.arms, e.kw_tok, True, T)
            e.typ = T
            return
        if isinstance(e, ArrayLit):
            self.check_array_lit(e, T, C)
            return
        if isinstance(e, Group) and isinstance(e.inner, ArrayLit):
            self.check_array_lit(e.inner, T, C)
            e.typ = T
            return
        r = self.synth(e)
        if r[0] == "lit":
            n = r[1]
            if is_int_type(T):
                if not range_ok(n, T):
                    self.fail_pos("E0317", e.pos)
                e.typ = T
            else:
                self.fail_pos(C, e.pos)
            return
        if r[0] == "flit":
            if T in FLOAT_TYPES:
                val = parse_float_literal(r[1], T, r[2])
                if val is None:
                    self.fail_pos("E0353", e.pos)
                e.typ = T
                e.folded_float = val
            else:
                self.fail_pos(C, e.pos)
            return
        if r[0] == "untyped":
            if is_int_type(T):
                self.check_untyped(e, T, C)
                e.typ = T
            else:
                self.fail_pos(C, e.pos)
            return
        if r[0] == "ufloat":
            if T in FLOAT_TYPES:
                self.check_untyped_float(e, T, C)
                e.typ = T
            else:
                self.fail_pos(C, e.pos)
            return
        S = r[1]
        if S != T:
            self.fail_pos(C, e.pos)
        e.typ = T
        if isinstance(e, Field):
            self.consume_field_value(e)

    def check_untyped(self, e, T, C):
        if isinstance(e, Group):
            self.check(e.inner, T, C)
            e.typ = T
            return
        if (isinstance(e, Binary) and
                e.op in ("+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>")):
            self.check(e.left, T, C)
            self.check(e.right, T, C)
            e.typ = T
            return
        if isinstance(e, Unary) and e.op in ("-", "~"):
            if e.op == "-" and T not in SIGNED_TYPES:
                self.fail_tok("E0314", e.tok)
            self.check(e.operand, T, C)
            e.typ = T
            return
        raise AssertionError("unexpected untyped expression")

    def check_untyped_float(self, e, T, C):
        if isinstance(e, Group):
            self.check(e.inner, T, C)
            e.typ = T
            return
        if (isinstance(e, Binary) and
                e.op in ("+", "-", "*", "/")):
            self.check(e.left, T, C)
            self.check(e.right, T, C)
            e.typ = T
            return
        if isinstance(e, Unary) and e.op == "-":
            self.check(e.operand, T, C)
            e.typ = T
            return
        raise AssertionError("unexpected untyped float expression")


def guarantees_return(stmt):
    if isinstance(stmt, ReturnStmt):
        return stmt.expr is not None
    if isinstance(stmt, Block):
        return any(guarantees_return(item) for item in stmt.items)
    if isinstance(stmt, IfStmt):
        return (
            stmt.else_stmt is not None
            and guarantees_return(stmt.then_stmt)
            and guarantees_return(stmt.else_stmt)
        )
    if isinstance(stmt, MatchStmt):
        return len(stmt.arms) > 0 and all(
            guarantees_return(a.body) for a in stmt.arms
        )
    if isinstance(stmt, UncheckedStmt):
        return guarantees_return(stmt.body)
    if isinstance(stmt, LabeledStmt):
        return guarantees_return(stmt.body)
    if isinstance(stmt, WhileStmt):
        return False
    return False


# ---------------------------------------------------------------------------
# Evaluator
# ---------------------------------------------------------------------------


class ReturnSignal(Exception):
    def __init__(self, value):
        self.value = value


class BreakSignal(Exception):
    def __init__(self, label=None):
        self.label = label


class ContinueSignal(Exception):
    def __init__(self, label=None):
        self.label = label


class GotoSignal(Exception):
    def __init__(self, label):
        self.label = label


def stmt_matches_label(stmt, name):
    while isinstance(stmt, LabeledStmt):
        if stmt.label_tok.text == name:
            return True
        stmt = stmt.body
    if isinstance(stmt, (WhileStmt, ForStmt, LoopStmt, DoWhileStmt)):
        return stmt.label_tok is not None and stmt.label_tok.text == name
    return False


def loop_signal_matches(sig, label):
    return sig.label is None or sig.label == label


class Cell:
    __slots__ = ("value", "live")

    def __init__(self, value, live=True):
        self.value = value
        self.live = live


class Ref:
    __slots__ = ("cell", "is_mut")

    def __init__(self, cell, is_mut):
        self.cell = cell
        self.is_mut = is_mut


class StructVal:
    __slots__ = ("fields",)

    def __init__(self, fields):
        self.fields = fields


class EnumVal:
    __slots__ = ("tag", "payload")

    def __init__(self, tag, payload):
        self.tag = tag
        self.payload = payload


class BufVal:
    __slots__ = ("slots", "cap")

    def __init__(self):
        self.slots = []
        self.cap = 0


def trunc_div(a, b):
    q = abs(a) // abs(b)
    if (a < 0) != (b < 0):
        q = -q
    return q


MASK64 = (1 << 64) - 1
MASK32 = (1 << 32) - 1


def _decimal_fraction(text):
    if "e" in text or "E" in text:
        idx = text.find("e") if "e" in text else text.find("E")
        mant = text[:idx]
        exp = int(text[idx + 1:])
    else:
        mant = text
        exp = 0
    if "." in mant:
        ip, fp = mant.split(".")
        digits = ip + fp
        exp -= len(fp)
    else:
        digits = mant
    trimmed = digits.lstrip("0")
    if not trimmed:
        return Fraction(0, 1), False
    trailing = len(trimmed) - len(trimmed.rstrip("0"))
    if trailing:
        trimmed = trimmed[:-trailing]
        exp += trailing
    n = int(trimmed)
    if exp >= 0:
        return Fraction(n * (10 ** exp), 1), True
    return Fraction(n, 10 ** (-exp)), True


def _f32_bits_nonneg(fr):
    """Round a positive Fraction to binary32; returns (status, bits)."""
    num = fr.numerator
    den = fr.denominator
    e = num.bit_length() - den.bit_length()
    if e >= 0:
        if num < (den << e):
            e -= 1
    else:
        if (num << (-e)) < den:
            e -= 1
    if e > 127:
        return ("overflow", 0)
    q = max(e - 23, -149)
    if q >= 0:
        scaled = fr / (1 << q)
    else:
        scaled = fr * (1 << (-q))
    n = scaled.numerator
    d = scaled.denominator
    quo, rem = divmod(n, d)
    twice = rem << 1
    if twice > d or (twice == d and (quo & 1)):
        quo += 1
    if quo == 0:
        return ("underflow", 0)
    if q == -149 and quo < (1 << 23):
        bits = quo
        return ("ok", bits)
    if quo >= (1 << 24):
        quo >>= 1
        q += 1
    exp_unbiased = q + 23
    if exp_unbiased > 127:
        return ("overflow", 0)
    bits = ((exp_unbiased + 127) << 23) | (quo & ((1 << 23) - 1))
    return ("ok", bits)


def _f32_from_bits(bits):
    return struct.unpack("<f", struct.pack("<I", bits & 0xFFFFFFFF))[0]


def _f32_value_from_fraction(fr):
    if fr == 0:
        return 0.0
    neg = fr < 0
    if neg:
        fr = -fr
    status, bits = _f32_bits_nonneg(fr)
    if status == "overflow":
        return float("-inf") if neg else float("inf")
    if status == "underflow":
        return -0.0 if neg else 0.0
    if neg:
        bits |= 0x80000000
    return _f32_from_bits(bits)


def _to_f32_value(v):
    if isinstance(v, int):
        if v == 0:
            return 0.0
        return _f32_value_from_fraction(Fraction(v, 1))
    if math.isnan(v):
        return float("nan")
    if math.isinf(v):
        return float("-inf") if v < 0 else float("inf")
    if v == 0.0:
        return v
    return _f32_value_from_fraction(Fraction.from_float(v))


def parse_float_literal(text, target, neg):
    fr, nonzero = _decimal_fraction(text)
    if target == "f32":
        if not nonzero:
            return -0.0 if neg else 0.0
        status, bits = _f32_bits_nonneg(fr)
        if status != "ok":
            return None
        if neg:
            bits |= 0x80000000
        return _f32_from_bits(bits)
    if not nonzero:
        return -0.0 if neg else 0.0
    try:
        val = float(text)
    except ValueError:
        return None
    if math.isinf(val) or math.isnan(val) or val == 0.0:
        return None
    return -val if neg else val


def _f64_div(a, b):
    if b == 0.0:
        if math.isnan(a) or a == 0.0:
            return float("nan")
        sign = math.copysign(1.0, a) != math.copysign(1.0, b)
        return float("-inf") if sign else float("inf")
    return a / b


def _f32_binop(op, a, b):
    if math.isnan(a) or math.isnan(b):
        return float("nan")
    if math.isinf(a) or math.isinf(b):
        if op == "/":
            r = _f64_div(a, b)
        elif op == "+":
            r = a + b
        elif op == "-":
            r = a - b
        else:
            r = a * b
        return _to_f32_value(r)
    if op == "/":
        if b == 0.0:
            if a == 0.0:
                return float("nan")
            sign = math.copysign(1.0, a) != math.copysign(1.0, b)
            return float("-inf") if sign else float("inf")
        if a == 0.0:
            sign = math.copysign(1.0, a) != math.copysign(1.0, b)
            return -0.0 if sign else 0.0
        return _f32_value_from_fraction(
            Fraction.from_float(a) / Fraction.from_float(b))
    if op == "+":
        r = a + b
        if r == 0.0:
            return r
        return _f32_value_from_fraction(
            Fraction.from_float(a) + Fraction.from_float(b))
    if op == "-":
        r = a - b
        if r == 0.0:
            return r
        return _f32_value_from_fraction(
            Fraction.from_float(a) - Fraction.from_float(b))
    if op == "*":
        if a == 0.0 or b == 0.0:
            sign = math.copysign(1.0, a) != math.copysign(1.0, b)
            return -0.0 if sign else 0.0
        return _f32_value_from_fraction(
            Fraction.from_float(a) * Fraction.from_float(b))
    raise AssertionError("bad f32 op")


def float_binop(op, a, b, typ):
    if typ == "f32":
        return _f32_binop(op, a, b)
    if op == "/":
        return _f64_div(a, b)
    if op == "+":
        return a + b
    if op == "-":
        return a - b
    if op == "*":
        return a * b
    raise AssertionError("bad float op")


def _float_to_int(v, target):
    if math.isnan(v):
        return 0
    lo, hi = TYPE_RANGES[target]
    if math.isinf(v):
        return hi if v > 0 else lo
    t = math.trunc(v)
    if t < lo:
        return lo
    if t > hi:
        return hi
    return t


def format_float(v, typ):
    if math.isnan(v):
        return "nan"
    if math.isinf(v):
        return "-inf" if v < 0 else "inf"
    if typ == "f32":
        return "%.9g" % v
    return "%.17g" % v


def format_interp_value(typ, v, spec):
    if spec is None:
        if typ == "str":
            return v
        if typ == "bool":
            return b"true" if v else b"false"
        if typ in INT_TYPES:
            return str(v).encode("ascii")
        if typ in FLOAT_TYPES:
            return format_float(v, typ).encode("ascii")
        raise AssertionError("bad interpolation value type")
    if typ == "str":
        core = v
        numeric = False
        special = False
    elif typ == "bool":
        core = b"true" if v else b"false"
        numeric = False
        special = False
    elif typ in INT_TYPES:
        numeric = True
        special = False
        neg = typ in SIGNED_TYPES and v < 0
        mag = -v if neg else v
        t = spec.typ or "d"
        if t == "d":
            digits = str(mag)
        elif t == "x":
            digits = format(mag, "x")
        elif t == "X":
            digits = format(mag, "X")
        elif t == "o":
            digits = format(mag, "o")
        elif t == "b":
            digits = format(mag, "b")
        else:
            raise AssertionError("bad integer format type")
        sign = b"-" if neg else (b"+" if spec.sign == "+" else b"")
        core = sign + digits.encode("ascii")
    elif typ in FLOAT_TYPES:
        numeric = True
        if math.isnan(v):
            core = b"nan"
            special = True
        elif math.isinf(v):
            special = True
            neg = v < 0
            sign = b"-" if neg else (b"+" if spec.sign == "+" else b"")
            core = sign + b"inf"
        else:
            special = False
            neg = math.copysign(1.0, v) < 0
            mag = abs(v)
            sign = b"-" if neg else (b"+" if spec.sign == "+" else b"")
            t = spec.typ
            if t is None and not spec.has_precision:
                digits = format_float(mag, typ)
            elif t is None:
                digits = "%.*g" % (spec.precision, mag)
            elif t == "f":
                p = spec.precision if spec.has_precision else 6
                digits = "%.*f" % (p, mag)
            elif t == "e":
                p = spec.precision if spec.has_precision else 6
                digits = "%.*e" % (p, mag)
            elif t == "E":
                p = spec.precision if spec.has_precision else 6
                digits = "%.*E" % (p, mag)
            elif t == "g":
                p = spec.precision if spec.has_precision else 6
                digits = "%.*g" % (p, mag)
            elif t == "G":
                p = spec.precision if spec.has_precision else 6
                digits = "%.*G" % (p, mag)
            else:
                raise AssertionError("bad float format type")
            core = sign + digits.encode("ascii")
    else:
        raise AssertionError("bad interpolation value type")
    width = spec.width if spec.present else 0
    total = max(len(core), width)
    if total <= len(core):
        return core
    pad = total - len(core)
    if numeric and spec.zero and not special:
        lead = 1 if core[:1] in (b"+", b"-") else 0
        return core[:lead] + b"0" * pad + core[lead:]
    align = spec.align
    if align is None:
        align = ">" if numeric else "<"
    if align == "<":
        left, right = 0, pad
    elif align == "^":
        left = pad // 2
        right = pad - left
    else:
        left, right = pad, 0
    return b" " * left + core + b" " * right


def cast_value(v, src_t, dst_t):
    if is_float_type(src_t):
        if dst_t == "f64":
            return float(v)
        if dst_t == "f32":
            return v if src_t == "f32" else _to_f32_value(v)
        if is_int_type(dst_t):
            return _float_to_int(v, dst_t)
        raise AssertionError("bad cast target")
    if src_t == "bool":
        iv = 1 if v else 0
    elif src_t in INT_TYPES:
        iv = v
    else:
        raise AssertionError("bad cast source")
    if is_float_type(dst_t):
        if dst_t == "f32":
            return _to_f32_value(iv)
        return float(iv)
    if src_t == "bool":
        bits = iv
    elif src_t == "i32":
        bits = iv & MASK64
    elif src_t == "i64":
        bits = iv & MASK64
    elif src_t == "u32":
        bits = iv & MASK32
    else:
        bits = iv & MASK64
    if dst_t == "i32":
        x = bits & MASK32
        return x - (1 << 32) if x >= (1 << 31) else x
    if dst_t == "u32":
        return bits & MASK32
    if dst_t == "i64":
        x = bits & MASK64
        return x - (1 << 64) if x >= (1 << 63) else x
    if dst_t == "u64":
        return bits & MASK64
    raise AssertionError("bad cast target")


def int_bits(v, T):
    mask = MASK32 if T in ("i32", "u32") else MASK64
    return v & mask


def int_from_bits(bits, T):
    if T in ("i32", "u32"):
        bits &= MASK32
        if T == "i32" and bits >= (1 << 31):
            return bits - (1 << 32)
        return bits
    bits &= MASK64
    if T == "i64" and bits >= (1 << 63):
        return bits - (1 << 64)
    return bits


def apply_shift(op, a, b, T, tok, trapper):
    width = 32 if T in ("i32", "u32") else 64
    mask = MASK32 if width == 32 else MASK64
    if b < 0 or b >= width:
        trapper.set_loc(tok.line, tok.col)
        trapper.trap("R0002", "integer overflow")
    if op == "<<":
        return int_from_bits((int_bits(a, T) << b) & mask, T)
    if T in SIGNED_TYPES:
        return a >> b
    return int_from_bits(int_bits(a, T) >> b, T)


# ---------------------------------------------------------------------------
# M2 runtime primitives (Python mirror of src/runtime/rt.c)
# ---------------------------------------------------------------------------


def wrap_i64(x):
    x &= (1 << 64) - 1
    return x - (1 << 64) if x >= (1 << 63) else x


class RtChan:
    def __init__(self, capacity):
        self.lock = threading.Lock()
        self.cond = threading.Condition(self.lock)
        self.cap = capacity if capacity > 0 else 0
        self.buf = deque()
        self.closed = False

    def send(self, value):
        with self.cond:
            while self.cap > 0 and len(self.buf) >= self.cap and not self.closed:
                self.cond.wait()
            if self.closed:
                return False
            self.buf.append(value)
            self.cond.notify_all()
            return True

    def recv(self):
        with self.cond:
            while not self.buf and not self.closed:
                self.cond.wait()
            if self.buf:
                value = self.buf.popleft()
                self.cond.notify_all()
                return True, value
            return False, 0

    def close(self):
        with self.cond:
            self.closed = True
            self.cond.notify_all()


class RtMutex:
    def __init__(self):
        self.lock = threading.Lock()

    def acquire(self):
        self.lock.acquire()

    def release(self):
        self.lock.release()


class RtAtomic:
    def __init__(self, initial):
        self.lock = threading.Lock()
        self.value = wrap_i64(initial)

    def load(self):
        with self.lock:
            return self.value

    def store(self, v):
        with self.lock:
            self.value = wrap_i64(v)

    def add(self, delta):
        with self.lock:
            prev = self.value
            self.value = wrap_i64(prev + delta)
            return prev

    def cas(self, expected, desired):
        with self.lock:
            prev = self.value
            if prev == wrap_i64(expected):
                self.value = wrap_i64(desired)
            return prev


class RtGlobal:
    def __init__(self, value):
        self.lock = threading.Lock()
        self.value = value

    def load(self):
        with self.lock:
            return self.value

    def store(self, value):
        with self.lock:
            self.value = value


class RtThreadHandle:
    def __init__(self, target):
        self.lock = threading.Lock()
        self.joined = False
        self.detached = False
        self.thread = threading.Thread(target=target, daemon=True)
        self.thread.start()

    def join(self):
        with self.lock:
            if self.joined or self.detached:
                raise AssertionError("invalid thread join")
            self.joined = True
        self.thread.join()

    def detach(self):
        with self.lock:
            if self.joined or self.detached:
                raise AssertionError("invalid thread detach")
            self.detached = True


def copy_value(v):
    if isinstance(v, StructVal):
        return StructVal([copy_value(x) for x in v.fields])
    if isinstance(v, EnumVal):
        return EnumVal(v.tag, [copy_value(x) for x in v.payload])
    if isinstance(v, list):
        return [copy_value(x) for x in v]
    return v


class Evaluator:
    def __init__(self, funcs, structs, path=None, globals_=None):
        self.program_args = []
        self.funcs = funcs
        self.structs = {decl.typ: decl for decl in structs.values()}
        self.globals = {}
        if globals_:
            for name, gd in globals_.items():
                self.globals[name] = RtGlobal(copy_value(gd.value))
        self.out = bytearray()
        self.out_lock = threading.Lock()
        self.path = path
        self.tls = threading.local()

    def _init_tls(self):
        if not hasattr(self.tls, "frames"):
            self.tls.frames = []
            self.tls.fn_stack = []
            self.tls.drop_scopes = []
            self.tls.aborting_trap = False

    def type_needs_drop(self, t):
        if not is_struct_type(t):
            return False
        sd = self.structs.get(t)
        return sd is not None and getattr(sd, "drop_fn", None) is not None

    def call_drop(self, value, t, depth):
        sd = self.structs.get(t) if is_struct_type(t) else None
        if sd is None or getattr(sd, "drop_fn", None) is None:
            return
        self.invoke_function(sd.drop_fn, [value], depth)

    def push_drop_scope(self):
        self._init_tls()
        self.tls.drop_scopes.append([])

    def register_drop(self, sym_id, typ):
        if self.type_needs_drop(typ):
            self.tls.drop_scopes[-1].append(("drop", sym_id, typ))

    def register_defer(self, stmt):
        self.tls.drop_scopes[-1].append(("defer", stmt.body))

    def pop_drop_scope(self, env, depth):
        self._init_tls()
        if not self.tls.drop_scopes:
            return
        scope = self.tls.drop_scopes.pop()
        if getattr(self.tls, "aborting_trap", False):
            return
        for entry in reversed(scope):
            if entry[0] == "defer":
                self.exec_stmt(entry[1], env, depth)
                continue
            sid = entry[1]
            typ = entry[2]
            cell = env.get(sid)
            if cell is not None and getattr(cell, "live", True):
                cell.live = False
                self.call_drop(cell.value, typ, depth)

    def set_loc(self, line, col):
        self._init_tls()
        if self.tls.frames:
            f = self.tls.frames[-1]
            f["line"] = line
            f["col"] = col

    def trap(self, code, msg):
        self._init_tls()
        self.tls.aborting_trap = True
        frames = self.tls.frames
        total = len(frames)
        cap = min(total, 32)
        snap = []
        for i in range(cap):
            f = frames[total - 1 - i]
            snap.append((f.get("file"), f.get("func"),
                         f.get("line", 0), f.get("col", 0)))
        raise Trap(code, msg, snap, total)

    def write_trap(self, t):
        lines = [f"runtime error[{t.code}]: {t.message}\n"]
        for file, func, line, col in t.frames:
            fname = file if file else "<unknown>"
            gname = func if func else "<unknown>"
            lines.append(f"  at {fname}:{line}:{col} in {gname}\n")
        if t.total_frames > len(t.frames):
            lines.append(
                f"  ... {t.total_frames - len(t.frames)} more frames\n"
            )
        with self.out_lock:
            sys.stderr.buffer.write("".join(lines).encode("utf-8"))
            sys.stderr.buffer.flush()

    def run_requires(self, fn, env, depth):
        for cl in fn.clauses:
            if cl.kind != "requires":
                continue
            self.set_loc(cl.tok.line, cl.tok.col)
            v = self.eval_expr(cl.expr, env, depth)
            self.set_loc(cl.tok.line, cl.tok.col)
            if not v:
                self.trap("R0006", "precondition failed")

    def run_ensures(self, fn, env, depth, result_val, has_result):
        if fn.result_sym is not None:
            env[fn.result_sym.id].value = result_val if has_result else None
        for cl in fn.clauses:
            if cl.kind != "ensures":
                continue
            self.set_loc(cl.tok.line, cl.tok.col)
            v = self.eval_expr(cl.expr, env, depth)
            self.set_loc(cl.tok.line, cl.tok.col)
            if not v:
                self.trap("R0007", "postcondition failed")

    def prepare_call_env(self, fn, vals):
        env = {}
        for p, v in zip(fn.params, vals):
            env[p.sym.id] = Cell(v)
        if fn.result_sym is not None:
            env[fn.result_sym.id] = Cell(None)
        for p, v in zip(fn.params, vals):
            name = p.name_tok.text
            if name in fn.old_syms:
                env[fn.old_syms[name].id] = Cell(v)
        return env

    def run_loop_clauses(self, stmt, env, depth, prev, entry):
        for cl in stmt.clauses:
            if cl.kind == "invariant":
                self.set_loc(cl.tok.line, cl.tok.col)
                v = self.eval_expr(cl.expr, env, depth)
                self.set_loc(cl.tok.line, cl.tok.col)
                if not v:
                    self.trap("R0008", "loop invariant failed")
            elif cl.kind == "decreases":
                self.set_loc(cl.tok.line, cl.tok.col)
                m = self.eval_expr(cl.expr, env, depth)
                self.set_loc(cl.tok.line, cl.tok.col)
                if entry:
                    if m < 0:
                        self.trap("R0009", "decreases violation")
                    prev[id(cl)] = m
                else:
                    if m < 0 or not (m < prev.get(id(cl), 0)):
                        self.trap("R0009", "decreases violation")
                    prev[id(cl)] = m

    def drop_scope_depth(self):
        self._init_tls()
        return len(self.tls.drop_scopes)

    def abort_drop_scopes(self, depth):
        self._init_tls()
        while len(self.tls.drop_scopes) > depth:
            self.tls.drop_scopes.pop()

    def run(self, main_fn):
        self._init_tls()
        self.tls.aborting_trap = False
        env = self.prepare_call_env(main_fn, [])
        self.tls.frames.append({"func": main_fn.name_tok.text,
                                "file": self.path, "line": 0, "col": 0})
        self.tls.fn_stack.append(main_fn)
        saved = self.drop_scope_depth()
        self.push_drop_scope()
        completed = False
        try:
            try:
                self.run_requires(main_fn, env, 1)
                self.push_drop_scope()
                self.exec_items(main_fn.body.items, env, 1)
                self.run_ensures(main_fn, env, 1, None, False)
                completed = True
                return 0
            except ReturnSignal as r:
                completed = True
                v = r.value if r.value is not None else 0
                return v & 0xFF
            finally:
                if completed:
                    self.pop_drop_scope(env, 1)
                    self.pop_drop_scope(env, 1)
                else:
                    self.abort_drop_scopes(saved)
                self.tls.frames.pop()
                self.tls.fn_stack.pop()
        except Trap as t:
            self.flush_out()
            self.write_trap(t)
            raise

    def flush_out(self):
        with self.out_lock:
            if self.out:
                sys.stdout.buffer.write(self.out)
                self.out.clear()
            sys.stdout.buffer.flush()

    def emit_out(self, data):
        with self.out_lock:
            self.out.extend(data)

    def worker_trap(self, t):
        self.flush_out()
        self.write_trap(t)
        os._exit(101)

    def invoke_function(self, fn, vals, caller_depth):
        self._init_tls()
        self.tls.aborting_trap = False
        if fn.is_extern:
            self.trap("R0005", "external call unavailable in VM")
        if caller_depth >= MAX_CALL_DEPTH:
            self.trap("R0003", "call depth limit exceeded")
        new_env = self.prepare_call_env(fn, vals)
        self.tls.frames.append({"func": fn.name_tok.text,
                                "file": self.path, "line": 0, "col": 0})
        self.tls.fn_stack.append(fn)
        saved_scope_depth = self.drop_scope_depth()
        self.push_drop_scope()
        for pi, p in enumerate(fn.params):
            if fn.is_drop and pi == 0:
                continue
            if self.type_needs_drop(p.resolved_type):
                self.tls.drop_scopes[-1].append(
                    ("drop", p.sym.id, p.resolved_type))
        completed = False
        try:
            self.run_requires(fn, new_env, caller_depth + 1)
            self.push_drop_scope()
            self.exec_items(fn.body.items, new_env, caller_depth + 1)
            self.run_ensures(fn, new_env, caller_depth + 1, None, False)
            completed = True
            return None
        except ReturnSignal as r:
            completed = True
            return r.value
        finally:
            if completed:
                self.pop_drop_scope(new_env, caller_depth + 1)
                self.pop_drop_scope(new_env, caller_depth + 1)
            else:
                # Contract failure traps before destructors; unwind tracking
                # scopes without running observable destructors.
                self.abort_drop_scopes(saved_scope_depth)
            self.tls.frames.pop()
            self.tls.fn_stack.pop()

    def exec_items(self, items, env, depth):
        pc = 0
        while pc < len(items):
            try:
                self.exec_stmt(items[pc], env, depth)
                pc += 1
            except GotoSignal as sig:
                found = None
                for j, item in enumerate(items):
                    if stmt_matches_label(item, sig.label):
                        found = j
                        break
                if found is None:
                    raise
                pc = found

    def exec_block(self, items, env, depth):
        self.push_drop_scope()
        try:
            self.exec_items(items, env, depth)
        finally:
            self.pop_drop_scope(env, depth)

    def deref_value(self, v):
        if isinstance(v, Ref):
            return v.cell.value
        return v

    def exec_stmt(self, stmt, env, depth):
        if isinstance(stmt, Block):
            self.exec_block(stmt.items, env, depth)
        elif isinstance(stmt, LocalDecl):
            v = self.eval_expr(stmt.init, env, depth)
            env[stmt.sym.id] = Cell(v)
            self.register_drop(stmt.sym.id, stmt.sym.typ)
        elif isinstance(stmt, ConstDecl):
            pass
        elif isinstance(stmt, AssignStmt):
            self.exec_assign(stmt, env, depth)
        elif isinstance(stmt, ExprStmt):
            v = self.eval_expr(stmt.expr, env, depth)
            et = getattr(stmt.expr, "typ", None)
            if et is not None and self.type_needs_drop(et):
                self.call_drop(v, et, depth)
        elif isinstance(stmt, UncheckedStmt):
            self.exec_block(stmt.body.items, env, depth)
        elif isinstance(stmt, DeferStmt):
            self.register_defer(stmt)
        elif isinstance(stmt, EmptyStmt):
            pass
        elif isinstance(stmt, IfStmt):
            cond = self.eval_expr(stmt.cond, env, depth)
            if cond:
                self.exec_stmt(stmt.then_stmt, env, depth)
            elif stmt.else_stmt is not None:
                self.exec_stmt(stmt.else_stmt, env, depth)
        elif isinstance(stmt, WhileStmt):
            label = stmt.label_tok.text if stmt.label_tok is not None else None
            while True:
                try:
                    prev = {}
                    self.run_loop_clauses(stmt, env, depth, prev, True)
                    while True:
                        cond = self.eval_expr(stmt.cond, env, depth)
                        if not cond:
                            break
                        try:
                            self.exec_stmt(stmt.body, env, depth)
                        except ContinueSignal as sig:
                            if not loop_signal_matches(sig, label):
                                raise
                        except BreakSignal as sig:
                            if not loop_signal_matches(sig, label):
                                raise
                            break
                        self.run_loop_clauses(stmt, env, depth, prev, False)
                    break
                except GotoSignal as sig:
                    if label is not None and sig.label == label:
                        continue
                    raise
        elif isinstance(stmt, ForStmt):
            label = stmt.label_tok.text if stmt.label_tok is not None else None
            while True:
                try:
                    prev = {}
                    self.push_drop_scope()
                    try:
                        if stmt.init is not None:
                            self.exec_stmt(stmt.init, env, depth)
                        self.run_loop_clauses(stmt, env, depth, prev, True)
                        while True:
                            cond = self.eval_expr(stmt.cond, env, depth)
                            if not cond:
                                break
                            try:
                                self.exec_stmt(stmt.body, env, depth)
                            except ContinueSignal as sig:
                                if not loop_signal_matches(sig, label):
                                    raise
                            except BreakSignal as sig:
                                if not loop_signal_matches(sig, label):
                                    raise
                                break
                            if stmt.step is not None:
                                self.exec_stmt(stmt.step, env, depth)
                            self.run_loop_clauses(stmt, env, depth, prev,
                                                  False)
                    finally:
                        self.pop_drop_scope(env, depth)
                    break
                except GotoSignal as sig:
                    if label is not None and sig.label == label:
                        continue
                    raise
        elif isinstance(stmt, LoopStmt):
            label = stmt.label_tok.text if stmt.label_tok is not None else None
            while True:
                try:
                    while True:
                        try:
                            self.exec_stmt(stmt.body, env, depth)
                        except ContinueSignal as sig:
                            if not loop_signal_matches(sig, label):
                                raise
                            continue
                        except BreakSignal as sig:
                            if not loop_signal_matches(sig, label):
                                raise
                            break
                    break
                except GotoSignal as sig:
                    if label is not None and sig.label == label:
                        continue
                    raise
        elif isinstance(stmt, DoWhileStmt):
            label = stmt.label_tok.text if stmt.label_tok is not None else None
            while True:
                try:
                    while True:
                        broke = False
                        try:
                            self.exec_stmt(stmt.body, env, depth)
                        except ContinueSignal as sig:
                            if not loop_signal_matches(sig, label):
                                raise
                        except BreakSignal as sig:
                            if not loop_signal_matches(sig, label):
                                raise
                            broke = True
                        if broke:
                            break
                        cond = self.eval_expr(stmt.cond, env, depth)
                        if not cond:
                            break
                    break
                except GotoSignal as sig:
                    if label is not None and sig.label == label:
                        continue
                    raise
        elif isinstance(stmt, LabeledStmt):
            lname = stmt.label_tok.text
            while True:
                try:
                    self.exec_stmt(stmt.body, env, depth)
                    break
                except GotoSignal as sig:
                    if sig.label == lname:
                        continue
                    raise
        elif isinstance(stmt, GotoStmt):
            raise GotoSignal(stmt.label_tok.text)
        elif isinstance(stmt, ReturnStmt):
            v = None
            if stmt.expr is not None:
                v = self.eval_expr(stmt.expr, env, depth)
            if self.tls.fn_stack:
                self.run_ensures(self.tls.fn_stack[-1], env, depth, v,
                                 stmt.expr is not None)
            raise ReturnSignal(v)
        elif isinstance(stmt, BreakStmt):
            raise BreakSignal(
                stmt.label_tok.text if stmt.label_tok is not None else None)
        elif isinstance(stmt, ContinueStmt):
            raise ContinueSignal(
                stmt.label_tok.text if stmt.label_tok is not None else None)
        elif isinstance(stmt, MatchStmt):
            v = self.eval_expr(stmt.scrutinee, env, depth)
            if isinstance(v, Ref):
                v = v.cell.value
            arm = self.eval_match_select(v, stmt.arms, env, depth)
            self.exec_stmt(arm.body, env, depth)
        else:
            raise AssertionError("unknown statement in evaluator")

    def apply_compound(self, op, a, b, typ, tok):
        self.set_loc(tok.line, tok.col)
        if typ in FLOAT_TYPES:
            return float_binop(op, a, b, typ)
        if op in ("&", "|", "^"):
            ba = int_bits(a, typ)
            bb = int_bits(b, typ)
            if op == "&":
                return int_from_bits(ba & bb, typ)
            if op == "|":
                return int_from_bits(ba | bb, typ)
            return int_from_bits(ba ^ bb, typ)
        if op in ("<<", ">>"):
            return apply_shift(op, a, b, typ, tok, self)
        if typ in SIGNED_TYPES:
            lo, hi = TYPE_RANGES[typ]
            if op == "+":
                r = a + b
                if r < lo or r > hi:
                    self.trap("R0002", "integer overflow")
                return r
            if op == "-":
                r = a - b
                if r < lo or r > hi:
                    self.trap("R0002", "integer overflow")
                return r
            if op == "*":
                r = a * b
                if r < lo or r > hi:
                    self.trap("R0002", "integer overflow")
                return r
            if op == "/":
                if b == 0:
                    self.trap("R0001", "division by zero")
                if a == lo and b == -1:
                    self.trap("R0002", "integer overflow")
                return trunc_div(a, b)
            if b == 0:
                self.trap("R0001", "modulo by zero")
            if a == lo and b == -1:
                self.trap("R0002", "integer overflow")
            q = trunc_div(a, b)
            return a - q * b
        mask = MASK32 if typ == "u32" else MASK64
        if op == "+":
            return (a + b) & mask
        if op == "-":
            return (a - b) & mask
        if op == "*":
            return (a * b) & mask
        if op == "/":
            if b == 0:
                self.trap("R0001", "division by zero")
            return a // b
        if b == 0:
            self.trap("R0001", "modulo by zero")
        return a % b

    def exec_assign(self, stmt, env, depth):
        target = stmt.target
        if isinstance(target, Var):
            if getattr(target, "is_global", False):
                rhs = self.eval_expr(stmt.rhs, env, depth)
                cell_g = self.globals[target.name]
                if stmt.op is not None:
                    rhs = self.apply_compound(stmt.op, cell_g.load(), rhs,
                                              target.typ, stmt.op_tok)
                cell_g.store(rhs)
                return
            cell = env[target.sym.id]
            rhs = self.eval_expr(stmt.rhs, env, depth)
            if stmt.op is not None:
                rhs = self.apply_compound(stmt.op, cell.value, rhs,
                                          target.sym.typ, stmt.op_tok)
            if (self.type_needs_drop(target.sym.typ) and
                    getattr(cell, "live", True)):
                cell.live = False
                self.call_drop(cell.value, target.sym.typ, depth)
            cell.value = rhs
            cell.live = True
        elif isinstance(target, Field):
            cell = env[target.sym.id]
            root = cell.value
            if isinstance(root, Ref):
                root = root.cell.value
            rhs = self.eval_expr(stmt.rhs, env, depth)
            if stmt.op is not None:
                rhs = self.apply_compound(
                    stmt.op, root.fields[target.field_index], rhs,
                    target.typ, stmt.op_tok)
            root.fields[target.field_index] = rhs
        elif isinstance(target, Index):
            root = env[target.sym.id].value
            if isinstance(root, Ref):
                root = root.cell.value
            idx = self.eval_expr(target.idx, env, depth)
            rhs = self.eval_expr(stmt.rhs, env, depth)
            if not isinstance(root, list):
                raise AssertionError("index assignment on non-array")
            if idx < 0 or idx >= len(root):
                self.trap("R0010", "array index out of bounds")
            if stmt.op is not None:
                rhs = self.apply_compound(stmt.op, root[idx], rhs,
                                          target.typ, stmt.op_tok)
            root[idx] = rhs
        elif isinstance(target, Unary) and target.op == "*":
            ref = env[target.sym.id].value
            if isinstance(ref, Ref):
                rhs = self.eval_expr(stmt.rhs, env, depth)
                if stmt.op is not None:
                    rhs = self.apply_compound(stmt.op, ref.cell.value, rhs,
                                              target.typ, stmt.op_tok)
                if (self.type_needs_drop(target.typ) and
                        getattr(ref.cell, "live", True)):
                    ref.cell.live = False
                    self.call_drop(ref.cell.value, target.typ, depth)
                ref.cell.value = rhs
                ref.cell.live = True
            else:
                raise AssertionError("deref assignment on non-reference")
        else:
            raise AssertionError("unknown assignment target")

    def match_pattern_matches(self, v, pat):
        if pat.kind == "wildcard":
            return True
        if pat.kind == "bool":
            return v == pat.bool_value
        if pat.kind == "int":
            want = -pat.int_value if pat.int_neg else pat.int_value
            return v == want
        return isinstance(v, EnumVal) and v.tag == pat.variant_index

    def eval_match_select(self, v, arms, env, depth):
        for arm in arms:
            pat = arm.pattern
            if not self.match_pattern_matches(v, pat):
                continue
            if pat.kind == "enum":
                for sym, pv in zip(pat.bind_syms, v.payload):
                    env[sym.id] = Cell(pv)
            if arm.guard is not None:
                g = self.eval_expr(arm.guard, env, depth)
                if not g:
                    continue
            return arm
        raise AssertionError("exhaustive match arm missing")

    def eval_expr(self, e, env, depth):
        if e.folded_float is not None:
            return e.folded_float
        if isinstance(e, IntLit):
            return e.value
        if isinstance(e, FloatLit):
            raise AssertionError("unresolved float literal")
        if isinstance(e, BoolLit):
            return e.value
        if isinstance(e, StrLit):
            return e.value
        if isinstance(e, Interp):
            out = bytearray()
            for pkind, pval, pspec in e.parts:
                if pkind == "lit":
                    out.extend(pval)
                    continue
                v = self.eval_expr(pval, env, depth)
                self.set_loc(e.pos[0], e.pos[1])
                text = format_interp_value(pval.typ, v, pspec)
                out.extend(text)
                if len(out) > MAX_STRING:
                    self.trap("R0013", "allocation failed")
            return bytes(out)
        if isinstance(e, Var):
            if e.is_const:
                return e.const_value
            if getattr(e, "is_global", False):
                return self.globals[e.name].load()
            cell = env[e.sym.id]
            v = cell.value
            if getattr(e, "moved_out", False):
                cell.live = False
            if is_array_type(e.typ):
                return list(v)
            return v
        if isinstance(e, MatchExpr):
            v = self.eval_expr(e.scrutinee, env, depth)
            if isinstance(v, Ref):
                v = v.cell.value
            arm = self.eval_match_select(v, e.arms, env, depth)
            return self.eval_expr(arm.value, env, depth)
        if isinstance(e, Group):
            return self.eval_expr(e.inner, env, depth)
        if isinstance(e, Field):
            base = self.eval_expr(e.base, env, depth)
            if isinstance(base, Ref):
                base = base.cell.value
            if not isinstance(base, StructVal):
                raise AssertionError("field access on non-struct")
            v = base.fields[e.field_index]
            if e.moved_sym is not None:
                env[e.moved_sym.id].live = False
            return v
        if isinstance(e, Borrow):
            return Ref(env[e.operand.sym.id], e.is_mut)
        if isinstance(e, Cast):
            v = self.eval_expr(e.operand, env, depth)
            return cast_value(v, e.operand.typ, e.typ)
        if isinstance(e, TryExpr):
            v = self.eval_expr(e.operand, env, depth)
            if not isinstance(v, EnumVal):
                raise AssertionError("try operand not enum")
            if v.tag == e.err_variant:
                err_val = v.payload[0]
                out = EnumVal(e.err_variant, [err_val])
                if self.tls.fn_stack:
                    self.run_ensures(self.tls.fn_stack[-1], env, depth,
                                     out, True)
                raise ReturnSignal(out)
            return v.payload[0]
        if isinstance(e, StructLit):
            sd = self.structs[e.struct_type]
            fields = [None] * len(sd.fields)
            vals = []
            for fi in e.fields:
                vals.append((fi.field_index, self.eval_expr(fi.value, env, depth)))
            for idx, val in vals:
                fields[idx] = val
            return StructVal(fields)
        if isinstance(e, VariantCtor):
            payload = [self.eval_expr(a, env, depth) for a in e.args]
            return EnumVal(e.variant_index, payload)
        if isinstance(e, Unary):
            if e.op == "*":
                ref = self.eval_expr(e.operand, env, depth)
                if not isinstance(ref, Ref):
                    raise AssertionError("deref on non-reference")
                return ref.cell.value
            if e.op == "!":
                return not self.eval_expr(e.operand, env, depth)
            if e.op == "~":
                v = self.eval_expr(e.operand, env, depth)
                return int_from_bits(~int_bits(v, e.typ), e.typ)
            if e.folded_int is not None:
                return e.folded_int
            v = self.eval_expr(e.operand, env, depth)
            self.set_loc(e.tok.line, e.tok.col)
            T = e.typ
            if T in FLOAT_TYPES:
                return -v
            lo, hi = TYPE_RANGES[T]
            if v == lo:
                self.trap("R0002", "integer overflow")
            return -v
        if isinstance(e, Binary):
            if e.op == "&&":
                a = self.eval_expr(e.left, env, depth)
                if not a:
                    return False
                return self.eval_expr(e.right, env, depth)
            if e.op == "||":
                a = self.eval_expr(e.left, env, depth)
                if a:
                    return True
                return self.eval_expr(e.right, env, depth)
            a = self.eval_expr(e.left, env, depth)
            b = self.eval_expr(e.right, env, depth)
            self.set_loc(e.tok.line, e.tok.col)
            if e.op == "==":
                return a == b
            if e.op == "!=":
                return a != b
            if e.op == "<":
                return a < b
            if e.op == "<=":
                return a <= b
            if e.op == ">":
                return a > b
            if e.op == ">=":
                return a >= b
            T = e.typ
            if T in FLOAT_TYPES:
                return float_binop(e.op, a, b, T)
            if e.op in ("&", "|", "^"):
                ba = int_bits(a, T)
                bb = int_bits(b, T)
                if e.op == "&":
                    return int_from_bits(ba & bb, T)
                if e.op == "|":
                    return int_from_bits(ba | bb, T)
                return int_from_bits(ba ^ bb, T)
            if e.op in ("<<", ">>"):
                return apply_shift(e.op, a, b, T, e.tok, self)
            if T in SIGNED_TYPES:
                lo, hi = TYPE_RANGES[T]
                if e.op == "+":
                    r = a + b
                    if r < lo or r > hi:
                        self.trap("R0002", "integer overflow")
                    return r
                if e.op == "-":
                    r = a - b
                    if r < lo or r > hi:
                        self.trap("R0002", "integer overflow")
                    return r
                if e.op == "*":
                    r = a * b
                    if r < lo or r > hi:
                        self.trap("R0002", "integer overflow")
                    return r
                if e.op == "/":
                    if b == 0:
                        self.trap("R0001", "division by zero")
                    if a == lo and b == -1:
                        self.trap("R0002", "integer overflow")
                    return trunc_div(a, b)
                if e.op == "%":
                    if b == 0:
                        self.trap("R0001", "modulo by zero")
                    if a == lo and b == -1:
                        self.trap("R0002", "integer overflow")
                    q = trunc_div(a, b)
                    return a - q * b
            else:
                mask = MASK32 if T == "u32" else MASK64
                if e.op == "+":
                    return (a + b) & mask
                if e.op == "-":
                    return (a - b) & mask
                if e.op == "*":
                    return (a * b) & mask
                if e.op == "/":
                    if b == 0:
                        self.trap("R0001", "division by zero")
                    return a // b
                if e.op == "%":
                    if b == 0:
                        self.trap("R0001", "modulo by zero")
                    return a % b
            raise AssertionError("unknown binary operator")
        if isinstance(e, Index):
            base = self.eval_expr(e.base, env, depth)
            if isinstance(base, Ref):
                base = base.cell.value
            idx = self.eval_expr(e.idx, env, depth)
            self.set_loc(e.bracket_tok.line, e.bracket_tok.col)
            if isinstance(base, bytes):
                if idx < 0 or idx >= len(base):
                    self.trap("R0011", "string index out of bounds")
                return base[idx]
            if not isinstance(base, list):
                raise AssertionError("index on non-array")
            if idx < 0 or idx >= len(base):
                self.trap("R0010", "array index out of bounds")
            return base[idx]
        if isinstance(e, ArrayLit):
            return [self.eval_expr(item, env, depth) for item in e.items]
        if isinstance(e, Call):
            if e.is_old:
                return env[e.old_sym.id].value
            vals = [self.eval_expr(arg, env, depth) for arg in e.args]
            self.set_loc(e.tok.line, e.tok.col)
            if e.name in ("slot_load", "slot_store"):
                b = vals[0]
                idx = vals[1]
                if not isinstance(b, BufVal):
                    raise AssertionError("slot op on non-buf")
                if idx < 0 or idx >= b.cap:
                    self.trap("R0010", "array index out of bounds")
                if e.name == "slot_load":
                    if b.slots[idx] is None:
                        self.trap("R0000", "internal VM error")
                    return b.slots[idx]
                b.slots[idx] = vals[2]
                return None
            if e.name == "slot_get_opt":
                b = vals[0]
                idx = vals[1]
                lim = vals[2]
                if not isinstance(b, BufVal):
                    raise AssertionError("slot op on non-buf")
                if lim <= 0 or idx < 0 or idx >= lim or idx >= b.cap:
                    return EnumVal(0, [])
                if b.slots[idx] is None:
                    self.trap("R0000", "internal VM error")
                return EnumVal(1, [b.slots[idx]])
            if e.name == "slot_try_push":
                b = vals[0]
                idx = vals[1]
                cap = vals[2]
                if not isinstance(b, BufVal):
                    raise AssertionError("slot op on non-buf")
                lim = cap if cap > 0 else 0
                if b.cap < lim:
                    lim = b.cap
                if idx < 0 or idx >= lim:
                    return -1
                b.slots[idx] = vals[3]
                return idx + 1
            cname = e.resolved_name if e.resolved_name is not None else e.name
            if cname in BUILTIN_SIGS:
                return self.call_builtin(cname, vals)
            fn = self.funcs[cname]
            return self.invoke_function(fn, vals, depth)
        if isinstance(e, Spawn):
            fn = self.funcs[e.name_tok.text]
            vals = [copy_value(self.eval_expr(arg, env, depth))
                    for arg in e.args]

            def worker():
                try:
                    self.invoke_function(fn, vals, 0)
                except Trap as t:
                    self.worker_trap(t)
            return RtThreadHandle(worker)
        raise AssertionError("unknown expression in evaluator")

    def call_builtin(self, name, vals):
        if name in ("print_i32", "print_i64", "print_u32", "print_u64"):
            self.emit_out(str(vals[0]).encode("ascii"))
            return None
        if name == "print_f32":
            self.emit_out(format_float(vals[0], "f32").encode("ascii"))
            return None
        if name == "print_f64":
            self.emit_out(format_float(vals[0], "f64").encode("ascii"))
            return None
        if name == "print_bool":
            self.emit_out(b"true" if vals[0] else b"false")
            return None
        if name == "print_str":
            self.emit_out(vals[0])
            return None
        if name == "print_nl":
            self.emit_out(b"\n")
            return None
        if name == "chan_create":
            return RtChan(vals[0])
        if name == "chan_send":
            return vals[0].send(vals[1])
        if name == "chan_recv":
            ok, v = vals[0].recv()
            ref = vals[1]
            if ok:
                if not isinstance(ref, Ref):
                    raise AssertionError("chan_recv out not reference")
                ref.cell.value = v
            return ok
        if name == "chan_close":
            vals[0].close()
            return None
        if name == "mutex_create":
            return RtMutex()
        if name == "mutex_lock":
            vals[0].acquire()
            return None
        if name == "mutex_unlock":
            vals[0].release()
            return None
        if name == "atomic_create":
            return RtAtomic(vals[0])
        if name == "atomic_load":
            return vals[0].load()
        if name == "atomic_store":
            vals[0].store(vals[1])
            return None
        if name == "atomic_add":
            return vals[0].add(vals[1])
        if name == "atomic_cas":
            return vals[0].cas(vals[1], vals[2])
        if name == "join":
            vals[0].join()
            return None
        if name == "detach":
            vals[0].detach()
            return None
        if name == "str_len":
            return len(vals[0])
        if name == "str_byte":
            data = vals[0]
            idx = vals[1]
            if idx < 0 or idx >= len(data):
                self.trap("R0011", "string index out of bounds")
            return data[idx]
        if name == "str_slice":
            data, start, count = vals[0], vals[1], vals[2]
            if start < 0 or count < 0 or start > len(data) or count > len(data) - start:
                self.trap("R0011", "string index out of bounds")
            return data[start:start + count]
        if name == "str_concat":
            return vals[0] + vals[1]
        if name == "str_eq":
            return vals[0] == vals[1]
        if name == "assert":
            if not vals[0]:
                self.trap("R0012", "assertion failed")
            return None
        if name == "buf_new":
            return BufVal()
        if name == "buf_reserve":
            buf = vals[0]
            cap = vals[1]
            if cap < 0:
                self.trap("R0010", "array index out of bounds")
            if cap > 0x7FFFFFFF:
                self.trap("R0013", "allocation failed")
            if cap > buf.cap:
                buf.slots.extend([None] * (cap - buf.cap))
                buf.cap = cap
            return None
        if name == "slot_get_opt":
            b = vals[0]
            idx = vals[1]
            lim = vals[2]
            if lim <= 0 or idx < 0 or idx >= lim or idx >= b.cap:
                return EnumVal(0, [])
            if b.slots[idx] is None:
                self.trap("R0000", "internal VM error")
            return EnumVal(1, [b.slots[idx]])
        if name == "slot_try_push":
            b = vals[0]
            idx = vals[1]
            cap = vals[2]
            lim = cap if cap > 0 else 0
            if b.cap < lim:
                lim = b.cap
            if idx < 0 or idx >= lim:
                return -1
            b.slots[idx] = vals[3]
            return idx + 1
        if name == "buf_free":
            buf = vals[0]
            buf.slots = []
            buf.cap = 0
            return None
        if name == "eprint_str":
            sys.stderr.buffer.write(vals[0])
            sys.stderr.buffer.flush()
            return None
        if name == "eprint_nl":
            sys.stderr.buffer.write(b"\n")
            sys.stderr.buffer.flush()
            return None
        if name == "fs_read_file":
            ref = vals[1]
            if not isinstance(ref, Ref):
                raise AssertionError("fs_read_file out not reference")
            try:
                with open(vals[0].decode("utf-8", "surrogateescape"), "rb") as f:
                    data = f.read(4194305)
                if len(data) > 4194304:
                    return False
            except OSError:
                return False
            ref.cell.value = data
            return True
        if name == "fs_write_file":
            try:
                with open(vals[0].decode("utf-8", "surrogateescape"), "wb") as f:
                    f.write(vals[1])
                return True
            except OSError:
                return False
        if name == "fs_exists":
            try:
                return os.path.exists(vals[0].decode("utf-8", "surrogateescape"))
            except OSError:
                return False
        if name == "arg_count":
            return self.program_args.__len__()
        if name == "arg_at":
            idx = vals[0]
            if idx < 0 or idx >= len(self.program_args):
                return b""
            return self.program_args[idx]
        raise AssertionError("unknown builtin")


# ---------------------------------------------------------------------------
# Diagnostics rendering and CLI
# ---------------------------------------------------------------------------


def render_diagnostic(path, data, err):
    display = data[3:] if data.startswith(BOM) else data
    lines = display.split(b"\n")
    if 1 <= err.line <= len(lines):
        text = lines[err.line - 1]
        text = text.rstrip(b"\r")
    else:
        text = b""
    prefix = bytearray()
    for i in range(err.col - 1):
        b = text[i] if i < len(text) else 0x20
        prefix.append(0x09 if b == 0x09 else 0x20)
    path_b = path.encode("utf-8", "surrogateescape")
    header = (
        path_b
        + f":{err.line}:{err.col}: error[{err.code}]: ".encode("ascii")
        + err.message.encode("utf-8", "replace")
        + b"\n"
    )
    return (
        header
        + b"  "
        + text
        + b"\n"
        + b"  "
        + bytes(prefix)
        + b"^\n"
    )


def usage_error(message):
    sys.stderr.buffer.write(
        f"lang: error: {message}\n{USAGE_LINE}\n".encode("utf-8", "replace")
    )
    sys.stderr.buffer.flush()
    return 2


def _merge_program(dst, src):
    dst.funcs.extend(src.funcs)
    dst.structs.extend(src.structs)
    dst.enums.extend(src.enums)
    dst.consts.extend(src.consts)
    dst.globals.extend(src.globals)
    dst.protos.extend(src.protos)
    dst.items.extend(src.items)


def _stdlib_candidates():
    roots = []
    env = os.environ.get("AEGIR_STDLIB")
    if env:
        roots.append(env)
    root = pathlib.Path(__file__).resolve().parents[2] / "stdlib"
    roots.append(str(root))
    return roots


def compile_source(path, data):
    if len(data) > MAX_FILE_SIZE:
        fail("E0205", 1, 1, "source file exceeds 16777216 bytes")
    tokens = Lexer(data).lex()
    program = Parser(tokens).parse_program()
    search_roots = [os.path.dirname(os.path.realpath(path))]
    search_roots.extend(_stdlib_candidates())
    loaded = set()
    stack = []

    def find_module(parts):
        rel = "/".join(parts)
        for r in search_roots:
            for cand in (os.path.join(r, rel + ".agr"),
                         os.path.join(r, rel, "mod.agr")):
                if os.path.isfile(cand):
                    return cand
        return None

    def load_imports(prog):
        for parts, tok in prog.imports:
            f = find_module(parts)
            if f is None:
                raise CompileError("E0341", DIAG_BASE["E0341"],
                                   tok.line, tok.col)
            canon = os.path.realpath(f)
            if canon in stack:
                raise CompileError("E0340", DIAG_BASE["E0340"],
                                   tok.line, tok.col)
            if canon in loaded:
                continue
            loaded.add(canon)
            try:
                with open(f, "rb") as fh:
                    d = fh.read()
            except OSError:
                raise CompileError("E0341", DIAG_BASE["E0341"],
                                   tok.line, tok.col)
            p2 = Parser(Lexer(d).lex()).parse_program()
            _merge_program(program, p2)
            stack.append(canon)
            try:
                load_imports(p2)
            finally:
                stack.pop()

    entry_canon = os.path.realpath(path)
    loaded.add(entry_canon)
    stack.append(entry_canon)
    # Auto-import stdlib prelude if available.
    prelude = find_module(["prelude"])
    if prelude is not None:
        pcanon = os.path.realpath(prelude)
        if pcanon not in loaded:
            loaded.add(pcanon)
            with open(prelude, "rb") as fh:
                pd = fh.read()
            pp = Parser(Lexer(pd).lex()).parse_program()
            _merge_program(program, pp)
            stack.append(pcanon)
            try:
                load_imports(pp)
            finally:
                stack.pop()
    load_imports(program)
    stack.pop()
    sema = Sema()
    sema.check_program(program)
    return program, sema


def read_source(path):
    if not path.endswith(".agr"):
        return None, usage_error("input file must have .agr extension")
    try:
        with open(path, "rb") as f:
            return f.read(), None
    except OSError as e:
        reason = e.strerror if e.strerror else str(e)
        return None, usage_error(f"cannot read '{path}': {reason}")


def main(argv):
    if len(argv) < 2:
        return usage_error("missing command")
    cmd = argv[1]
    rest = argv[2:]

    if cmd == "version":
        if rest:
            tok = rest[0]
            if tok.startswith("-"):
                return usage_error(f"unknown option '{tok}'")
            return usage_error(f"unexpected argument '{tok}'")
        sys.stdout.write(VERSION + "\n")
        return 0

    if cmd == "--help":
        if rest:
            tok = rest[0]
            if tok.startswith("-"):
                return usage_error(f"unknown option '{tok}'")
            return usage_error(f"unexpected argument '{tok}'")
        sys.stdout.write(HELP_TEXT)
        return 0

    if cmd == "run":
        if not rest:
            return usage_error("missing input file")
        if rest[0].startswith("-"):
            return usage_error(f"unknown option '{rest[0]}'")
        path = rest[0]
        prog_args = []
        if len(rest) > 1:
            if rest[1] == "--":
                prog_args = [a.encode("utf-8", "surrogateescape") for a in rest[2:]]
            else:
                return usage_error(f"unexpected argument '{rest[1]}'")
        data, rc = read_source(path)
        if rc is not None:
            return rc
        try:
            program, sema = compile_source(path, data)
        except CompileError as err:
            sys.stderr.buffer.write(render_diagnostic(path, data, err))
            sys.stderr.buffer.flush()
            return 1
        main_fn = sema.funcs["main"]
        ev = Evaluator(sema.funcs, sema.structs, path, sema.globals)
        ev.program_args = prog_args
        try:
            rc = ev.run(main_fn)
        except Trap:
            return 101
        ev.flush_out()
        return rc

    if cmd == "check":
        if not rest:
            return usage_error("missing input file")
        if rest[0].startswith("-"):
            return usage_error(f"unknown option '{rest[0]}'")
        path = rest[0]
        if len(rest) > 1:
            tok = rest[1]
            if tok.startswith("-"):
                return usage_error(f"unknown option '{tok}'")
            return usage_error(f"unexpected argument '{tok}'")
        data, rc = read_source(path)
        if rc is not None:
            return rc
        try:
            compile_source(path, data)
        except CompileError as err:
            sys.stderr.buffer.write(render_diagnostic(path, data, err))
            sys.stderr.buffer.flush()
            return 1
        return 0

    return usage_error(f"unknown command '{cmd}'")


if __name__ == "__main__":
    try:
        code = main(sys.argv)
    except BrokenPipeError:
        code = 1
    except SystemExit:
        raise
    except Exception as e:  # pragma: no cover - defensive internal error path
        sys.stderr.buffer.write(
            f"lang: internal error[E0000]: {e}\n".encode("utf-8", "replace")
        )
        sys.stderr.buffer.flush()
        code = 1
    sys.exit(code)
