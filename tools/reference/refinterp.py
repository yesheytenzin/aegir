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
import time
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
    "usage: aegir run <file.agr> [-- args...] | aegir check <file.agr> | "
    "aegir version | aegir --help"
)

HELP_TEXT = """aegir - Aegir reference interpreter (M2; run/check/version/--help)

usage:
  aegir run <file.agr> [-- args...]
  aegir check <file.agr>
  aegir version
  aegir --help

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
    "E0409": "invalid error conversion",
    "E0410": "invalid function value",
    "E0411": "invalid lambda expression",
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
    "E0362": "invalid trait declaration",
    "E0363": "unsatisfied trait bound",
    "E0364": "conflicting trait implementation",
    "E0365": "invalid trait implementation or method",
    "E0366": "unsupported trait or generic constraint form",
    "E0367": "recursive trait constraint",
    "E0368": "operation requires unchecked",
    "E0369": "invalid exception operation",
    "E0370": "invalid function type parameter",
    "E0371": "module-private declaration",
    "E0372": "invalid select statement",
    "E0373": "invalid atomic memory ordering",
    "E0419": "invalid associated type declaration or binding",
    "E0420": "invalid associated type projection",
    "E0421": "invalid generic trait declaration or argument",
    "E0422": "invalid higher-kinded type parameter or application",
    "E0423": "duplicate or conflicting inherent method",
    "E0424": "invalid inherent implementation or method",
    "E0439": "invalid Send/Share trait implementation",
    "E0440": "conflicting Send/Share trait implementation",
    "E0441": "invalid thread-local declaration",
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
    "chan_try_send": (["chan", "i64"], "bool"),
    "chan_try_recv": (["chan", ("&mut", "i64")], "bool"),
    "chan_is_closed": (["chan"], "bool"),
    "mutex_get": (["mutex", ("&mut", "i64")], "void"),
    "mutex_swap": (["mutex", "i64"], "i64"),
    "atomic_load_ord": (["atomic", "str"], "i64"),
    "atomic_store_ord": (["atomic", "i64", "str"], "void"),
    "atomic_add_ord": (["atomic", "i64", "str"], "i64"),
    "atomic_cas_ord": (["atomic", "i64", "i64", "str"], "i64"),
    "atomic_fence_ord": (["str"], "void"),
    "atomic_wait": (["atomic", "i64", "i64"], "bool"),
    "atomic_wake_one": (["atomic"], "void"),
    "atomic_wake_all": (["atomic"], "void"),
    "await": (["Thread"], "void"),
    "task_cancel": ([("&mut", "Thread")], "bool"),
    "task_cancelled": ([], "bool"),
    "task_sleep_ms": (["i64"], "bool"),
    "task_set_workers": (["i32"], "void"),
    "thread_yield": ([], "void"),
    "clock_now_ms": ([], "i64"),
    "timer_after": (["i64"], "i64"),
    "timer_expired": (["i64"], "bool"),
    "timer_remaining_ms": (["i64"], "i64"),
    "timer_wait": (["i64"], "bool"),
    "task_await_timeout": ([("&mut", "Thread"), "i64"], "bool"),
    "thread_alloc_setup": ([], "void"),
    "thread_alloc_reset": ([], "void"),
    "thread_alloc_active": ([], "bool"),
    "thread_alloc_count": ([], "i64"),
    "thread_alloc_bytes": ([], "i64"),
}

RAW_BUILTIN_SIGS = {
    "raw_alloc": (["i64"], ("ptr", "i64", True)),
    "raw_free": ([("ptr", "i64", True)], "void"),
    "ptr_addr": ([("ptr", "i64", True)], "u64"),
    "ptr_from_addr": (["u64"], ("ptr", "i64", True)),
    "ptr_atomic_load": ([("ptr", "i64", True)], "i64"),
    "ptr_atomic_store": ([("ptr", "i64", True), "i64"], "void"),
    "ptr_atomic_cas": ([("ptr", "i64", True), "i64", "i64"], "i64"),
    "ptr_atomic_add": ([("ptr", "i64", True), "i64"], "i64"),
}

BUILTIN_NAMES = set(BUILTIN_SIGS) | set(RAW_BUILTIN_SIGS) | {
    "slot_load", "slot_store", "slot_get_opt", "slot_try_push",
    "slice_len",
}

# These trust the caller about element types and initialized slots, so they are
# only available inside `unchecked`.
RAW_SLOT_BUILTINS = {
    "buf_reserve", "buf_free", "slot_load", "slot_store", "slot_get_opt",
    "slot_try_push",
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
    "trait": "KW",
    "impl": "KW",
    "fn": "KW",
    "throw": "KW",
    "try": "KW",
    "catch": "KW",
    "pub": "KW",
    "select": "KW",
    "scope": "KW",
    "async": "KW",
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
                       b"..", b"->", b"+=", b"-=", b"*=", b"/=", b"%=", b"<<", b">>",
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
        escapes = {ord("n"): 0x0A, ord("t"): 0x09, ord("r"): 0x0D, ord("\\"): 0x5C,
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
        escapes = {ord("n"): 0x0A, ord("t"): 0x09, ord("r"): 0x0D, ord("\\"): 0x5C,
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
                 "start_tok", "resolved", "type_args", "array_len",
                 "is_slice", "is_ptr", "ptr_mut", "is_fn", "fn_params",
                 "fn_ret", "is_projection", "proj_tok", "proj_name")

    def __init__(self, is_ref, ref_mut, is_builtin, name, token, start_tok,
                 type_args=None, array_len=0, is_slice=False, is_ptr=False,
                 ptr_mut=False):
        self.is_ref = is_ref
        self.ref_mut = ref_mut
        self.is_builtin = is_builtin
        self.name = name
        self.token = token          # base type token
        self.start_tok = start_tok  # '&' token for refs, else base token
        self.resolved = None
        self.type_args = type_args if type_args is not None else []
        self.array_len = array_len
        self.is_slice = is_slice
        self.is_ptr = is_ptr
        self.ptr_mut = ptr_mut
        self.is_fn = False
        self.fn_params = []
        self.fn_ret = None
        self.is_projection = False
        self.proj_tok = None
        self.proj_name = None


def view_arg_matches(have, want):
    """Same reference/slice type, or a mutable view passed as a shared one."""
    if have == want:
        return True
    if not isinstance(have, tuple) or not isinstance(want, tuple):
        return False
    if have[0] == "&mut" and want[0] == "&":
        return have[1] == want[1]
    return (have[0] == "slice" and want[0] == "slice" and
            have[1] == want[1] and have[2] and not want[2])


def is_ref_type(t):
    return isinstance(t, tuple) and t[0] in ("&", "&mut")


def is_slice_type(t):
    return isinstance(t, tuple) and t[0] == "slice"


def is_slice_mut_type(t):
    return is_slice_type(t) and t[2]


def is_ptr_type(t):
    return isinstance(t, tuple) and t[0] == "ptr"


def is_ptr_mut_type(t):
    return is_ptr_type(t) and t[2]


def is_ref_like_type(t):
    return is_ref_type(t) or is_slice_type(t)


def is_fn_type(t):
    return isinstance(t, tuple) and t[0] == "fn"


def is_array_type(t):
    return isinstance(t, tuple) and t[0] == "array"


def is_move_type(t):
    if t == "Thread":
        return True
    if isinstance(t, tuple) and t[0] == "array":
        return is_ref_type(t[1])
    return isinstance(t, tuple) and t[0] in ("struct", "enum")


def is_struct_type(t):
    return isinstance(t, tuple) and t[0] == "struct"


def is_enum_type(t):
    return isinstance(t, tuple) and t[0] == "enum"


def is_fn_param_ok(t):
    if t is None:
        return False
    if t in ("void", "Thread"):
        return False
    if is_ref_like_type(t) or is_ptr_type(t):
        return False
    if is_fn_type(t):
        params, ret = t[1], t[2]
        return (all(is_fn_param_ok(p) for p in params) and
                (ret == "void" or is_fn_param_ok(ret)))
    return True


def is_capture_ok(t):
    # Function values are Send, so a closure cannot carry a buf, which is not.
    return is_fn_type(t) or (
        is_copy_value_type(t) and t != "buf" and not is_ref_like_type(t) and
        not is_ptr_type(t) and not is_array_type(t))


def ref_base(t):
    return t[1]


def is_float_type(t):
    return t in FLOAT_TYPES


def is_numeric_type(t):
    return is_int_type(t) or is_float_type(t)


def is_scalar_type(t):
    return t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str")


def handle_kind_of(t):
    if t in ("chan", "mutex", "atomic"):
        return t
    if isinstance(t, tuple) and t[0] in ("chan", "mutex", "atomic"):
        return t[0]
    return None


def handle_payload(t):
    if t in ("chan", "atomic"):
        return "i64"
    if t == "mutex":
        return None
    if isinstance(t, tuple) and t[0] in ("chan", "mutex", "atomic"):
        return t[1]
    return None


def make_handle_type(kind, payload):
    if kind in ("chan", "atomic") and payload == "i64":
        return kind
    return (kind, payload)


def is_copy_value_type(t):
    if t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str",
             "chan", "mutex", "atomic", "buf"):
        return True
    if is_ref_like_type(t) or is_ptr_type(t):
        return True
    if isinstance(t, tuple) and t[0] in ("chan", "mutex", "atomic"):
        return True
    if is_array_type(t):
        return is_copy_value_type(t[1]) and not is_ref_type(t[1])
    if is_fn_type(t):
        return True
    return False


def is_share_type(t, structs=None, enums=None, seen=None):
    if t is None or is_ref_type(t) or t in ("Thread", "void", "buf"):
        return False
    if is_fn_type(t):
        return True
    if handle_kind_of(t) is not None:
        return True
    if is_array_type(t):
        return is_share_type(t[1], structs, enums, seen)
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
                return all(is_share_type(fd.type_ref.resolved, structs,
                                         enums, seen)
                           for fd in sd.fields)
            ed = enums.get(t[1])
            if ed is None:
                return False
            return all(is_share_type(ptr.resolved, structs, enums, seen)
                       for vd in ed.variants for ptr in vd.payload)
        finally:
            seen.discard(t)
    return t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str") or \
        handle_kind_of(t) is not None


def is_send_type(t, structs=None, enums=None, seen=None):
    if (t is None or is_ref_like_type(t) or is_ptr_type(t) or
            t in ("Thread", "void", "buf")):
        return False
    if is_fn_type(t):
        return True
    if handle_kind_of(t) is not None:
        return True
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
    if t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str"):
        return True
    if is_slice_type(t):
        return True
    if is_ptr_type(t) or is_ref_type(t):
        base = t[1]
        if base == "void":
            return is_ptr_type(t)
        if is_scalar_type(base):
            return True
        if is_struct_type(base):
            if seen is not None and base in seen:
                return True
            return is_ffi_safe_type(base, structs, seen)
        return False
    if is_fn_type(t):
        params, ret = t[1], t[2]
        if ret != "void" and not is_ffi_safe_type(ret, structs, seen):
            return False
        for pt in params:
            if pt == "void" or not is_ffi_safe_type(pt, structs, seen):
                return False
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


class GenericParam:
    __slots__ = ("name", "bounds", "tok", "kind_arity")

    def __init__(self, name, tok, bounds=None, kind_arity=0):
        self.name = name
        self.tok = tok
        self.bounds = bounds if bounds is not None else []
        self.kind_arity = kind_arity


class TraitDecl:
    __slots__ = ("name_tok", "supertraits", "methods", "tok", "index",
                 "is_pub", "module", "type_params", "assoc_types")

    def __init__(self, name_tok, supertraits, methods, tok, index=0,
                 type_params=None, assoc_types=None):
        self.name_tok = name_tok
        self.supertraits = supertraits  # list of (name, tok, type_args)
        self.methods = methods
        self.tok = tok
        self.index = index
        self.is_pub = False
        self.module = None
        self.type_params = type_params if type_params is not None else []
        self.assoc_types = assoc_types if assoc_types is not None else []


class ImplDecl:
    __slots__ = ("trait_tok", "type_params", "target", "methods", "tok",
                 "index", "resolved_trait", "self_typ", "target_resolved",
                 "is_negative", "bang_tok", "is_pub", "module",
                 "trait_args", "assoc_bindings", "is_inherent")

    def __init__(self, trait_tok, type_params, target, methods, tok,
                 index=0, trait_args=None, assoc_bindings=None,
                 is_inherent=False, is_negative=False, bang_tok=None):
        self.trait_tok = trait_tok
        self.is_negative = is_negative
        self.bang_tok = bang_tok
        self.type_params = type_params if type_params is not None else []
        self.target = target
        self.methods = methods
        self.tok = tok
        self.index = index
        self.resolved_trait = None
        self.self_typ = None
        self.target_resolved = False
        self.is_pub = False
        self.module = None
        self.trait_args = trait_args if trait_args is not None else []
        self.assoc_bindings = (assoc_bindings
                               if assoc_bindings is not None else [])
        self.is_inherent = is_inherent


class Param:
    __slots__ = ("type_ref", "name_tok", "resolved_type", "sym",
                 "is_fn_param", "fn_target")

    def __init__(self, type_ref, name_tok):
        self.type_ref = type_ref
        self.name_tok = name_tok
        self.resolved_type = None
        self.sym = None
        self.is_fn_param = False
        self.fn_target = None


class FieldDecl:
    __slots__ = ("type_ref", "name_tok", "is_pub")

    def __init__(self, type_ref, name_tok, is_pub=False):
        self.type_ref = type_ref
        self.name_tok = name_tok
        self.is_pub = is_pub


class VariantDecl:
    __slots__ = ("name_tok", "payload")

    def __init__(self, name_tok, payload):
        self.name_tok = name_tok
        self.payload = payload


class StructDecl:
    __slots__ = ("name_tok", "fields", "typ", "type_params", "drop_fn",
                 "repr_c", "is_pub", "module", "is_sealed")

    def __init__(self, name_tok, fields, type_params=None):
        self.name_tok = name_tok
        self.fields = fields
        self.is_sealed = any(fd.is_pub for fd in fields)
        self.typ = ("struct", name_tok.text)
        self.type_params = type_params if type_params is not None else []
        self.drop_fn = None
        self.repr_c = False
        self.is_pub = False
        self.module = None


class EnumDecl:
    __slots__ = ("name_tok", "variants", "typ", "type_params", "is_pub",
                 "module")

    def __init__(self, name_tok, variants, type_params=None):
        self.name_tok = name_tok
        self.variants = variants
        self.typ = ("enum", name_tok.text)
        self.type_params = type_params if type_params is not None else []
        self.is_pub = False
        self.module = None


class FunctionDecl:
    __slots__ = ("ret_type", "name_tok", "orig_name_tok", "params", "body",
                 "resolved_ret", "is_extern", "abi", "abi_tok", "clauses",
                 "result_sym", "old_syms", "type_params", "bindings",
                 "bind_gps", "is_drop", "drop_type_tok", "is_export",
                 "is_prototype", "is_impl_method", "impl_decl",
                 "trait_method", "may_throw", "is_pub", "module")

    def __init__(self, ret_type, name_tok, params, body, is_extern=False,
                 abi=None, abi_tok=None, clauses=None, type_params=None,
                 is_drop=False, drop_type_tok=None, is_export=False,
                 is_prototype=False):
        self.ret_type = ret_type
        self.name_tok = name_tok
        self.orig_name_tok = name_tok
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
        self.bind_gps = None
        self.is_drop = is_drop
        self.drop_type_tok = drop_type_tok
        self.is_export = is_export
        self.is_prototype = is_prototype
        self.is_impl_method = False
        self.impl_decl = None
        self.trait_method = None
        self.may_throw = False
        self.is_pub = False
        self.module = None


class ConstDecl:
    __slots__ = ("name_tok", "type_ref", "init", "kw_tok", "typ", "value",
                 "state", "is_pub", "module")

    def __init__(self, name_tok, type_ref, init, kw_tok):
        self.name_tok = name_tok
        self.type_ref = type_ref
        self.init = init
        self.kw_tok = kw_tok
        self.typ = None
        self.value = None
        self.state = 0
        self.is_pub = False
        self.module = None


class GlobalDecl:
    __slots__ = ("name_tok", "type_ref", "init", "kw_tok", "typ", "value",
                 "is_runtime_init", "needs_fini", "has_ref_target",
                 "ref_target", "ref_mut", "thread_local", "ref_borrowed",
                 "ref_borrowed_mut", "is_pub", "module")

    def __init__(self, name_tok, type_ref, init, kw_tok):
        self.name_tok = name_tok
        self.type_ref = type_ref
        self.init = init
        self.kw_tok = kw_tok
        self.typ = None
        self.value = None
        self.is_runtime_init = False
        self.needs_fini = False
        self.has_ref_target = False
        self.ref_target = None
        self.ref_mut = False
        self.thread_local = False
        self.ref_borrowed = False
        self.ref_borrowed_mut = False
        self.is_pub = False
        self.module = None


class Program:
    __slots__ = ("funcs", "structs", "enums", "consts", "globals", "protos",
                 "items", "imports", "traits", "impls")

    def __init__(self, funcs, structs, enums, items, imports=None,
                 consts=None, globals=None, protos=None, traits=None,
                 impls=None):
        self.funcs = funcs
        self.structs = structs
        self.enums = enums
        self.consts = consts if consts is not None else []
        self.globals = globals if globals is not None else []
        self.protos = protos if protos is not None else []
        self.items = items
        self.imports = imports if imports is not None else []
        self.traits = traits if traits is not None else []
        self.impls = impls if impls is not None else []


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


class ThrowStmt:
    __slots__ = ("kw_tok", "expr")

    def __init__(self, kw_tok, expr):
        self.kw_tok = kw_tok
        self.expr = expr


class TryStmt:
    __slots__ = ("kw_tok", "body", "catch_tok", "catch_name", "catch_body",
                 "catch_sym")

    def __init__(self, kw_tok, body, catch_tok, catch_name, catch_body):
        self.kw_tok = kw_tok
        self.body = body
        self.catch_tok = catch_tok
        self.catch_name = catch_name
        self.catch_body = catch_body
        self.catch_sym = None
class ScopeStmt:
    __slots__ = ("tok", "body")

    def __init__(self, tok, body):
        self.tok = tok
        self.body = body


class SelectArm:
    __slots__ = ("kind", "tok", "action", "body", "chan_type", "payload_type")

    def __init__(self, kind, tok, action, body):
        self.kind = kind
        self.tok = tok
        self.action = action
        self.body = body
        self.chan_type = None
        self.payload_type = None


class SelectStmt:
    __slots__ = ("tok", "arms")

    def __init__(self, tok, arms):
        self.tok = tok
        self.arms = arms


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
    __slots__ = ("kw_tok", "scrutinee", "arms", "close_tok", "owned_sym")

    def __init__(self, kw_tok, scrutinee, arms, close_tok):
        self.kw_tok = kw_tok
        self.scrutinee = scrutinee
        self.arms = arms
        self.close_tok = close_tok
        self.owned_sym = None  # hidden owner of a drop-managed scrutinee


class FieldInit:
    __slots__ = ("name_tok", "value", "field_index")

    def __init__(self, name_tok, value):
        self.name_tok = name_tok
        self.value = value
        self.field_index = None


class Expr:
    __slots__ = ("pos", "typ", "folded_float", "shared_view")

    def __init__(self, pos):
        self.pos = pos
        self.typ = None
        self.shared_view = False  # a mutable view passed as a shared one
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
                 "const_value", "is_global", "cb_target", "fn_ref")

    def __init__(self, name, tok):
        super().__init__((tok.line, tok.col))
        self.name = name
        self.tok = tok
        self.sym = None
        self.moved_out = False
        self.is_const = False
        self.const_value = None
        self.is_global = False
        self.cb_target = None
        self.fn_ref = None


class Call(Expr):
    __slots__ = ("name", "tok", "args", "is_old", "old_sym", "type_args",
                 "resolved_name", "intrinsic_type", "payload_type",
                 "order_code", "handle_type", "is_indirect", "cb_sym",
                 "indirect_sym", "indirect_global")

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
        self.payload_type = None
        self.order_code = None
        self.handle_type = None
        self.is_indirect = False
        self.cb_sym = None
        self.indirect_sym = None
        self.indirect_global = None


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


class MethodCall(Expr):
    __slots__ = ("receiver", "method_tok", "dot_tok", "args", "type_args",
                 "resolved_name", "typ")

    def __init__(self, receiver, method_tok, dot_tok, args, type_args=None):
        super().__init__(receiver.pos)
        self.receiver = receiver
        self.method_tok = method_tok
        self.dot_tok = dot_tok
        self.args = args
        self.type_args = type_args if type_args is not None else []
        self.resolved_name = None
        self.typ = None


class Borrow(Expr):
    __slots__ = ("is_mut", "amp_tok", "operand")

    def __init__(self, is_mut, amp_tok, operand):
        super().__init__((amp_tok.line, amp_tok.col))
        self.is_mut = is_mut
        self.amp_tok = amp_tok
        self.operand = operand


class Cast(Expr):
    __slots__ = ("operand", "as_tok", "type_ref", "null_ptr")

    def __init__(self, operand, as_tok, type_ref):
        super().__init__(operand.pos)
        self.operand = operand
        self.as_tok = as_tok
        self.type_ref = type_ref
        self.null_ptr = False


class Lambda(Expr):
    __slots__ = ("kw_tok", "params", "ret_type", "body", "fn_decl",
                 "captures", "lambda_type")

    def __init__(self, kw_tok, params, ret_type, body):
        super().__init__((kw_tok.line, kw_tok.col))
        self.kw_tok = kw_tok
        self.params = params
        self.ret_type = ret_type
        self.body = body
        self.fn_decl = None
        self.captures = []
        self.lambda_type = None


class TryExpr(Expr):
    __slots__ = ("q_tok", "operand", "result_type", "ret_type",
                 "ok_variant", "err_variant", "ret_err_variant",
                 "is_option", "conv_name", "typ")

    def __init__(self, q_tok, operand):
        super().__init__(operand.pos)
        self.q_tok = q_tok
        self.operand = operand
        self.result_type = None
        self.ret_type = None
        self.ok_variant = 0
        self.err_variant = 1
        self.ret_err_variant = 1
        self.is_option = False
        self.conv_name = None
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


class SliceExpr(Expr):
    __slots__ = ("base", "lo", "hi", "bracket_tok", "dotdot_tok",
                 "array_type", "slice_from_array", "base_sym")

    def __init__(self, base, lo, hi, bracket_tok, dotdot_tok):
        super().__init__(base.pos)
        self.base = base
        self.lo = lo
        self.hi = hi
        self.bracket_tok = bracket_tok
        self.dotdot_tok = dotdot_tok
        self.array_type = None
        self.slice_from_array = False
        self.base_sym = None


class ArrayLit(Expr):
    __slots__ = ("items", "tok", "array_type")

    def __init__(self, tok, items):
        super().__init__((tok.line, tok.col))
        self.items = items
        self.tok = tok
        self.array_type = None


class Spawn(Expr):
    __slots__ = ("name_tok", "args", "is_async", "is_scoped")

    def __init__(self, kw_tok, name_tok, args, is_async=False):
        super().__init__((kw_tok.line, kw_tok.col))
        self.name_tok = name_tok
        self.args = args
        self.is_async = is_async
        self.is_scoped = False
class MatchExpr(Expr):
    __slots__ = ("kw_tok", "scrutinee", "arms", "close_tok", "owned_sym")

    def __init__(self, kw_tok, scrutinee, arms, close_tok):
        super().__init__((kw_tok.line, kw_tok.col))
        self.kw_tok = kw_tok
        self.scrutinee = scrutinee
        self.arms = arms
        self.close_tok = close_tok
        self.owned_sym = None  # hidden owner of a drop-managed scrutinee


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
    def __init__(self, tokens, module=None):
        self.tokens = tokens
        self.idx = 0
        self.module_id = module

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
            if (self.cur.is_kw("const") or self.cur.is_kw("global") or
                    self.cur.is_kw("trait") or self.cur.is_kw("impl") or
                    self.cur.is_kw("pub")):
                self.error(
                    "E0347",
                    detail=f"'{self.cur.text}' is a reserved keyword; rename the identifier",
                )
            if (self.cur.is_kw("loop") or self.cur.is_kw("do") or
                    self.cur.is_kw("defer") or self.cur.is_kw("goto") or
                    self.cur.is_kw("fn") or self.cur.is_kw("throw") or
                    self.cur.is_kw("try") or self.cur.is_kw("catch")):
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

    def parse_bound_list(self):
        bounds = []
        while True:
            tok = self.cur
            if tok.kind != "IDENT":
                self.error("E0202", tok, detail="expected trait name")
            if len(bounds) == 16:
                self.error("E0205", tok, detail="too many trait bounds (max 16)")
            self.advance()
            bargs = []
            if self.cur.is_punct("["):
                bargs = self.parse_type_args()
            bounds.append((tok.text, tok, bargs))
            if self.cur.is_punct("+"):
                self.advance()
                continue
            break
        return bounds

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
            if len(params) == 8:
                self.error("E0205", tok,
                           detail="too many type parameters (max 8)")
            self.advance()
            for p in params:
                if p.name == tok.text:
                    self.error("E0302", tok, detail="duplicate type parameter")
            kind_arity = 0
            if self.cur.is_punct("["):
                self.advance()
                if self.cur.is_punct("]"):
                    self.error("E0422", self.cur,
                               detail="higher-kinded parameter requires at least one '_' hole")
                arity = 0
                while True:
                    hole = self.cur
                    if hole.kind != "IDENT" or hole.text != "_":
                        self.error("E0422", hole,
                                   detail="expected '_' kind hole")
                    if arity == 8:
                        self.error("E0205", hole,
                                   detail="too many kind holes (max 8)")
                    arity += 1
                    self.advance()
                    if self.cur.is_punct(","):
                        self.advance()
                        continue
                    if self.cur.is_punct("]"):
                        break
                    self.error("E0202", detail="expected ',' or ']'")
                self.advance()
                kind_arity = arity
            bounds = []
            if self.cur.is_punct(":"):
                self.advance()
                bounds = self.parse_bound_list()
            params.append(GenericParam(tok.text, tok, bounds, kind_arity))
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
        is_ptr = False
        ptr_mut = False
        if start.is_punct("*"):
            is_ptr = True
            self.advance()
            if self.cur.is_kw("mut"):
                ptr_mut = True
                self.advance()
        elif start.is_punct("&"):
            is_ref = True
            self.advance()
            if self.cur.is_kw("mut"):
                ref_mut = True
                self.advance()
            if self.cur.is_punct("["):
                self.advance()
                elem = self.parse_type()
                if (elem.is_ref or elem.is_slice or elem.is_ptr or
                        elem.array_len):
                    self.error("E0343", elem.start_tok,
                               detail="slice element type must be a Copy scalar")
                if not self.cur.is_punct("]"):
                    self.error("E0202", detail="expected ']'")
                self.advance()
                if self.cur.is_punct("["):
                    self.error("E0343", self.cur,
                               detail="slice types cannot have array suffixes")
                return TypeRef(True, ref_mut, elem.is_builtin, elem.name,
                               elem.token, start, is_slice=True)
        tok = self.cur
        if tok.kind == "KW" and tok.text == "fn":
            self.advance()
            self.expect_punct("(")
            fn_params = []
            if not self.cur.is_punct(")"):
                while True:
                    fn_params.append(self.parse_type())
                    if self.cur.is_punct(","):
                        self.advance()
                        continue
                    if self.cur.is_punct(")"):
                        break
                    self.error("E0202", detail="expected ',' or ')'")
            self.expect_punct(")")
            if not self.cur.is_punct("->"):
                self.error("E0202", detail="expected '->'")
            self.advance()
            fn_ret = self.parse_type()
            tr = TypeRef(is_ref, ref_mut, False, "fn", tok, start)
            tr.is_fn = True
            tr.fn_params = fn_params
            tr.fn_ret = fn_ret
            return tr
        if tok.kind == "TYPE":
            self.advance()
            tr = TypeRef(is_ref, ref_mut, True, tok.text, tok, start,
                         is_ptr=is_ptr, ptr_mut=ptr_mut)
        elif tok.kind == "IDENT":
            self.advance()
            tr = TypeRef(is_ref, ref_mut, False, tok.text, tok, start,
                         is_ptr=is_ptr, ptr_mut=ptr_mut)
        else:
            self.error("E0202", tok, detail="expected type")
        if self.cur.is_punct("["):
            if is_ptr:
                self.error("E0343", self.cur,
                           detail="pointer types cannot have array or type-argument suffixes")
            generic_ok = tok.kind == "IDENT" or tok.text in ("chan", "mutex", "atomic")
            if generic_ok and self.peek(1).kind != "INT":
                tr.type_args = self.parse_type_args()
                if self.cur.is_punct("[") and self.peek(1).kind != "INT":
                    self.error("E0422", self.cur,
                               detail="chained type applications are unsupported")
                if self.cur.is_punct("[") and self.peek(1).kind == "INT":
                    self.expect_punct("[")
                    num = self.cur
                    if num.kind != "INT":
                        self.error("E0202", num, detail="expected array length")
                    self.advance()
                    self.expect_punct("]")
                    if num.value == 0 or num.value > 65536:
                        self.error("E0343", num,
                                   detail="array length must be 1..65536")
                    tr.array_len = num.value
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
        if self.cur.is_punct("::"):
            cc = self.cur
            self.advance()
            proj = self.cur
            if proj.kind != "IDENT":
                self.error("E0202", proj,
                           detail="expected associated type name")
            tr.is_projection = True
            tr.proj_tok = cc
            tr.proj_name = proj.text
            self.advance()
            if self.cur.is_punct("::"):
                self.error("E0420", self.cur,
                           detail="chained associated type projections are unsupported")
        return tr

    def can_start_expr(self, tok):
        if tok.kind in ("INT", "FLOAT", "STR", "BOOL", "IDENT"):
            return True
        if tok.is_kw("spawn") or tok.is_kw("async"):
            return True
        if tok.is_kw("fn"):
            return True
        if tok.kind == "PUNCT" and tok.text in ("(", "[", "-", "!", "~", "*", "&"):
            return True
        return False

    def is_type_start(self, tok):
        return (tok.kind in ("TYPE", "IDENT") or tok.is_punct("&") or
                tok.is_punct("*") or tok.is_kw("fn"))

    def parse_program(self):
        funcs = []
        structs = []
        enums = []
        consts = []
        globals_ = []
        protos = []
        traits = []
        impls = []
        items = []
        imports = []
        def finish(decl, pub_tok):
            decl.is_pub = pub_tok is not None
            decl.module = self.module_id
            for m in getattr(decl, "methods", []) or []:
                m.module = self.module_id
            return decl
        while self.cur.kind != "EOF":
            pub_tok = None
            if self.cur.is_kw("pub"):
                pub_tok = self.advance()
                if (self.cur.kind == "EOF" or self.cur.is_kw("import") or
                        self.cur.is_kw("pub")):
                    self.error("E0201", pub_tok,
                               detail="expected declaration after 'pub'")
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
                sd = finish(self.parse_struct(), pub_tok)
                structs.append(sd)
                items.append(("struct", sd))
            elif self.cur.is_punct("@"):
                at = self.advance()
                an = self.cur
                if an.kind != "IDENT":
                    self.error("E0351", an, detail="expected attribute name")
                if an.text == "thread_local":
                    self.advance()
                    if not self.cur.is_kw("global"):
                        self.error("E0441", at,
                                   detail="@thread_local applies only to global declarations")
                    gd = finish(self.parse_global_decl(), pub_tok)
                    gd.thread_local = True
                    globals_.append(gd)
                    items.append(("global", gd))
                    continue
                if an.text != "repr":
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
                finish(sd, pub_tok)
                structs.append(sd)
                items.append(("struct", sd))
            elif self.cur.is_kw("enum"):
                ed = finish(self.parse_enum(), pub_tok)
                enums.append(ed)
                items.append(("enum", ed))
            elif self.cur.is_kw("extern"):
                fn = finish(self.parse_extern_decl(), pub_tok)
                funcs.append(fn)
                items.append(("function", fn))
            elif self.cur.is_kw("drop"):
                fn = finish(self.parse_drop_decl(), pub_tok)
                funcs.append(fn)
                items.append(("function", fn))
            elif self.cur.is_kw("const"):
                cd = finish(self.parse_const_decl(), pub_tok)
                consts.append(cd)
                items.append(("const", cd))
            elif self.cur.is_kw("global"):
                gd = finish(self.parse_global_decl(), pub_tok)
                globals_.append(gd)
                items.append(("global", gd))
            elif self.cur.is_kw("trait"):
                td = finish(self.parse_trait_decl(len(traits)), pub_tok)
                traits.append(td)
            elif self.cur.is_kw("impl"):
                im = finish(self.parse_impl_decl(len(impls)), pub_tok)
                impls.append(im)
            elif self.is_type_start(self.cur):
                fn = finish(self.parse_function_decl(), pub_tok)
                if fn.is_prototype:
                    protos.append(fn)
                    items.append(("prototype", fn))
                else:
                    funcs.append(fn)
                    items.append(("function", fn))
            else:
                self.error("E0201")
        return Program(funcs, structs, enums, items, imports, consts,
                       globals_, protos, traits, impls)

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

    def impl_has_trait_head(self):
        i = self.idx
        toks = self.tokens
        n = len(toks)
        if i >= n or toks[i].kind != "IDENT":
            return False
        i += 1
        if i < n and toks[i].is_punct("["):
            depth = 0
            while i < n:
                t = toks[i]
                if t.is_punct("["):
                    depth += 1
                elif t.is_punct("]"):
                    depth -= 1
                    if depth == 0:
                        i += 1
                        break
                elif t.kind == "EOF":
                    return False
                i += 1
            if depth != 0:
                return False
        return i < n and toks[i].is_kw("for")

    def parse_trait_decl(self, index):
        kw = self.advance()  # trait
        name_tok = self.cur
        if name_tok.kind != "IDENT":
            self.error("E0202", name_tok, detail="expected trait name")
        self.advance()
        type_params = self.parse_generic_params()
        supertraits = []
        if self.cur.is_punct(":"):
            self.advance()
            supertraits = self.parse_bound_list()
        self.expect_punct("{")
        assoc_types = []
        methods = []
        while not self.cur.is_punct("}"):
            tok = self.cur
            if tok.kind == "EOF":
                self.error("E0202", detail="expected '}'")
            if (tok.kind == "IDENT" and tok.text == "type" and
                    self.peek(1).kind == "IDENT"):
                self.advance()
                at = self.cur
                if at.kind != "IDENT":
                    self.error("E0202", at,
                               detail="expected associated type name")
                self.advance()
                if self.cur.is_punct("["):
                    self.error("E0419", self.cur,
                               detail="generic associated types are unsupported")
                if self.cur.is_punct("="):
                    self.error(
                        "E0419", self.cur,
                        detail="trait associated type declarations cannot have a binding")
                if not self.cur.is_punct(";"):
                    self.error("E0202", detail="expected ';'")
                self.advance()
                if any(x.text == at.text for x in assoc_types):
                    self.error("E0302", at, detail="duplicate associated type")
                assoc_types.append(at)
                continue
            m = self.parse_function_decl()
            if m.body is not None:
                self.error("E0362", m.name_tok,
                           detail="trait methods cannot have bodies")
            if m.clauses:
                self.error("E0362", m.name_tok,
                           detail="trait methods cannot have contract clauses")
            methods.append(m)
        self.advance()  # }
        return TraitDecl(name_tok, supertraits, methods, kw, index,
                         type_params=type_params, assoc_types=assoc_types)

    def parse_impl_decl(self, index):
        kw = self.advance()  # impl
        type_params = self.parse_generic_params()
        bang_tok = None
        if self.cur.is_punct("!"):
            bang_tok = self.advance()
        trait_tok = None
        trait_args = []
        is_inherent = False
        if self.impl_has_trait_head():
            trait_tok = self.cur
            if trait_tok.kind != "IDENT":
                self.error("E0202", trait_tok, detail="expected trait name")
            self.advance()
            if self.cur.is_punct("["):
                trait_args = self.parse_type_args()
            if not self.cur.is_kw("for"):
                self.error("E0202", detail="expected 'for'")
            self.advance()
        else:
            is_inherent = True
        target = self.parse_type()
        self.expect_punct("{")
        assoc_bindings = []
        methods = []
        while not self.cur.is_punct("}"):
            tok = self.cur
            if tok.kind == "EOF":
                self.error("E0202", detail="expected '}'")
            if (tok.kind == "IDENT" and tok.text == "type" and
                    self.peek(1).kind == "IDENT"):
                if is_inherent:
                    self.error("E0419", tok,
                               detail="inherent impls cannot declare associated types")
                self.advance()
                at = self.cur
                if at.kind != "IDENT":
                    self.error("E0202", at,
                               detail="expected associated type name")
                self.advance()
                if not self.cur.is_punct("="):
                    self.error("E0419", self.cur,
                               detail="associated type binding requires '='")
                self.advance()
                bty = self.parse_type()
                if not self.cur.is_punct(";"):
                    self.error("E0202", detail="expected ';'")
                self.advance()
                if any(x[0].text == at.text for x in assoc_bindings):
                    self.error("E0302", at,
                               detail="duplicate associated type binding")
                assoc_bindings.append((at, bty))
                continue
            m = self.parse_function_decl()
            if m.body is None or m.is_prototype:
                self.error("E0424" if is_inherent else "E0365", m.name_tok,
                           detail="impl methods must have a body")
            methods.append(m)
        self.advance()  # }
        return ImplDecl(trait_tok, type_params, target, methods, kw, index,
                        trait_args=trait_args,
                        assoc_bindings=assoc_bindings,
                        is_inherent=is_inherent,
                        is_negative=bang_tok is not None, bang_tok=bang_tok)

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
        type_params = self.parse_generic_params()
        type_tok = self.cur
        if type_tok.kind != "IDENT":
            self.error("E0202", type_tok, detail="expected type name after drop")
        self.advance()
        type_args = self.parse_type_args() if self.cur.is_punct("[") else []
        if not self.cur.is_punct("{"):
            self.error("E0202", detail="expected '{'")
        body = self.parse_block(1, 1)
        synth_name = Token("IDENT", "drop$" + type_tok.text, None,
                           type_tok.line, type_tok.col, type_tok.offset)
        void_tok = Token("TYPE", "void", None, kw.line, kw.col, kw.offset)
        ret = TypeRef(False, False, True, "void", void_tok, void_tok)
        self_ty = TypeRef(False, False, False, type_tok.text, type_tok,
                          type_tok, type_args=type_args)
        self_tok = Token("IDENT", "self", None, type_tok.line, type_tok.col,
                         type_tok.offset)
        params = [Param(self_ty, self_tok)]
        return FunctionDecl(ret, synth_name, params, body, is_drop=True,
                            drop_type_tok=type_tok, type_params=type_params)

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
            is_pub = self.cur.is_kw("pub")
            if is_pub:
                self.advance()
            tr = self.parse_type()
            ftok = self.cur
            if ftok.kind != "IDENT":
                self.error("E0202", ftok, detail="expected field name")
            self.advance()
            self.expect_punct(";")
            fields.append(FieldDecl(tr, ftok, is_pub))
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
        if toks[i].is_punct("*"):
            i += 1
            if i < n and toks[i].is_kw("mut"):
                i += 1
        elif toks[i].is_punct("&"):
            i += 1
            if i < n and toks[i].is_kw("mut"):
                i += 1
            if i < n and toks[i].is_punct("["):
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
                return (toks[i].kind == "IDENT" and
                        (toks[i + 1].is_punct("=") or
                         toks[i + 1].is_punct("(")))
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
        while (i + 1 < n and toks[i].is_punct("::") and
               toks[i + 1].kind == "IDENT"):
            i += 2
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

    def parse_throw(self, stmt_depth, block_depth):
        kw = self.advance()
        expr = self.parse_expression(0)
        self.expect_punct(";")
        return ThrowStmt(kw, expr)

    def parse_try(self, stmt_depth, block_depth):
        kw = self.advance()
        body = self.parse_block(block_depth + 1, stmt_depth + 1)
        if not self.cur.is_kw("catch"):
            self.error("E0202", self.cur, detail="expected 'catch'")
        catch_tok = self.advance()
        self.expect_punct("(")
        name_tok = self.expect_ident()
        self.expect_punct(")")
        catch_body = self.parse_block(block_depth + 1, stmt_depth + 1)
        return TryStmt(kw, body, catch_tok, name_tok, catch_body)

    def parse_block_item(self, stmt_depth, block_depth):
        if stmt_depth > MAX_STMT_DEPTH:
            self.error("E0205", detail="statement nesting depth exceeded")
        if self.cur.is_punct("{"):
            return self.parse_statement(stmt_depth, block_depth)
        if self.cur.is_kw("const"):
            return self.parse_const_decl()
        if self.cur.is_kw("defer"):
            return self.parse_defer(stmt_depth, block_depth)
        if self.cur.is_kw("fn"):
            return self.parse_local_decl()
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

    def parse_select(self, kw, stmt_depth, block_depth):
        self.advance()
        self.expect_punct("{")
        arms = []
        while True:
            if self.cur.kind == "EOF":
                self.error("E0202", detail="expected '}'")
            if self.cur.is_punct("}"):
                self.advance()
                break
            act = self.parse_expression(0)
            if not self.cur.is_punct("=>"):
                self.error("E0202", detail="expected '=>'")
            self.advance()
            body = self.parse_statement(stmt_depth + 1, block_depth)
            arms.append(SelectArm("?", act.tok, act, body))
            if self.cur.is_punct(","):
                self.advance()
        return SelectStmt(kw, arms)

    def parse_statement(self, stmt_depth, block_depth):
        if stmt_depth > MAX_STMT_DEPTH:
            self.error("E0205", detail="statement nesting depth exceeded")
        tok = self.cur
        if (self.looks_like_ref_local_decl() or tok.is_kw("struct") or
                tok.is_kw("enum") or tok.is_kw("extern") or
                tok.is_kw("const") or tok.is_kw("global") or
                tok.is_kw("trait") or tok.is_kw("impl") or
                tok.is_kw("fn")):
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
            if tok.text == "throw":
                return self.parse_throw(stmt_depth, block_depth)
            if tok.text == "try":
                return self.parse_try(stmt_depth, block_depth)
            if tok.text == "scope":
                self.advance()
                body = self.parse_block(block_depth + 1, stmt_depth + 1)
                return ScopeStmt(tok, body)
            if tok.text == "select":
                return self.parse_select(tok, stmt_depth, block_depth)
            if tok.text in ("spawn", "async"):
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
            return True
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

    def looks_like_method_call(self):
        i = self.idx
        toks = self.tokens
        n = len(toks)
        if i >= n:
            return False
        if toks[i].is_punct("("):
            return True
        if not toks[i].is_punct("["):
            return False
        depth = 0
        while i < n:
            t = toks[i]
            if t.is_punct("["):
                depth += 1
            elif t.is_punct("]"):
                depth -= 1
                if depth == 0:
                    return i + 1 < n and toks[i + 1].is_punct("(")
            elif t.kind == "EOF" or t.is_punct(";"):
                return False
            i += 1
        return False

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
                if self.looks_like_method_call():
                    targs = []
                    if self.cur.is_punct("["):
                        targs = self.parse_type_args()
                    if not self.cur.is_punct("("):
                        self.error("E0202", detail="expected '('")
                    if depth + 1 > MAX_EXPR_DEPTH:
                        self.error("E0205", self.cur,
                                   detail="expression nesting depth exceeded")
                    args = self.parse_arg_list(depth + 1)
                    e = MethodCall(e, ft, dot, args, targs)
                else:
                    e = Field(e, ft, dot)
            else:
                lb = self.advance()
                idx = self.parse_expression(depth + 1)
                if self.cur.is_punct(".."):
                    dd = self.advance()
                    hi = self.parse_expression(depth + 1)
                    self.expect_punct("]")
                    e = SliceExpr(e, idx, hi, lb, dd)
                    continue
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
        if tok.is_kw("spawn") or tok.is_kw("async"):
            is_async = tok.is_kw("async")
            self.advance()
            name = self.cur
            if name.kind != "IDENT":
                self.error("E0202", name,
                           detail=("expected function name after async" if is_async
                                   else "expected function name after spawn"))
            self.advance()
            if not self.cur.is_punct("("):
                self.error("E0202", detail="expected '('")
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok, detail="expression nesting depth exceeded")
            args = self.parse_arg_list(depth + 1)
            return Spawn(tok, name, args, is_async=is_async)
        if tok.is_kw("fn"):
            self.advance()
            if not self.cur.is_punct("("):
                self.error("E0202", detail="expected '('")
            self.advance()
            params = []
            if not self.cur.is_punct(")"):
                while True:
                    ptype = self.parse_type()
                    nt = self.expect_ident()
                    params.append(Param(ptype, nt))
                    if self.cur.is_punct(","):
                        self.advance()
                        continue
                    if self.cur.is_punct(")"):
                        break
                    self.error("E0202", detail="expected ',' or ')'")
            self.expect_punct(")")
            if not self.cur.is_punct("->"):
                self.error("E0202", detail="expected '->'")
            self.advance()
            ret_type = self.parse_type()
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok,
                           detail="expression nesting depth exceeded")
            body = self.parse_block(1, 1)
            return Lambda(tok, params, ret_type, body)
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


def _freeze_type(t):
    if isinstance(t, list):
        return tuple(_freeze_type(x) for x in t)
    if isinstance(t, tuple):
        return tuple(_freeze_type(x) for x in t)
    return t


def tpat_deref(pat, bindings):
    while (pat is not None and pat[0] == "var" and not pat[2] and
           pat[1] in bindings):
        pat = bindings[pat[1]]
    return pat


def tpat_occurs(pat, var, bindings):
    pat = tpat_deref(pat, bindings)
    if pat is None:
        return False
    tag = pat[0]
    if tag == "var":
        return (not pat[2]) and pat[1] == var
    if tag in ("ref", "array"):
        return tpat_occurs(pat[2], var, bindings)
    if tag == "named":
        return any(tpat_occurs(a, var, bindings) for a in pat[2])
    return False


def tpat_unify(a, b, bindings):
    a = tpat_deref(a, bindings)
    b = tpat_deref(b, bindings)
    if a is None or b is None:
        return False
    if a[0] == "var" and a[2]:
        if b[0] == "var" and b[2]:
            return a[1] == b[1]
        if b[0] == "var" and not b[2]:
            if tpat_occurs(a, b[1], bindings):
                return False
            bindings[b[1]] = a
            return True
        return False
    if b[0] == "var" and b[2]:
        if a[0] == "var" and not a[2]:
            if tpat_occurs(b, a[1], bindings):
                return False
            bindings[a[1]] = b
            return True
        return False
    if a[0] == "var":
        if tpat_occurs(b, a[1], bindings):
            return False
        bindings[a[1]] = b
        return True
    if b[0] == "var":
        if tpat_occurs(a, b[1], bindings):
            return False
        bindings[b[1]] = a
        return True
    if a[0] != b[0]:
        return False
    tag = a[0]
    if tag == "builtin":
        return a[1] == b[1]
    if tag == "named":
        if a[1] != b[1] or len(a[2]) != len(b[2]):
            return False
        return all(tpat_unify(x, y, bindings) for x, y in zip(a[2], b[2]))
    if tag == "ref":
        return a[1] == b[1] and tpat_unify(a[2], b[2], bindings)
    if tag == "array":
        return a[1] == b[1] and tpat_unify(a[2], b[2], bindings)
    return False


def tpat_equal(a, b):
    if a is None or b is None:
        return False
    if a[0] != b[0]:
        return False
    tag = a[0]
    if tag in ("var", "builtin"):
        return a[1] == b[1] and (tag != "var" or a[2] == b[2])
    if tag == "named":
        return (a[1] == b[1] and len(a[2]) == len(b[2]) and
                all(tpat_equal(x, y) for x, y in zip(a[2], b[2])))
    if tag in ("ref", "array"):
        return a[1] == b[1] and tpat_equal(a[2], b[2])
    return False


def tpat_has_rigid_var(pat):
    if pat is None:
        return False
    tag = pat[0]
    if tag == "var":
        return bool(pat[2])
    if tag in ("ref", "array"):
        return tpat_has_rigid_var(pat[2])
    if tag == "named":
        return any(tpat_has_rigid_var(a) for a in pat[2])
    return False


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



def walk_ast_expr(e, cb):
    if e is None:
        return
    cb(e)
    if isinstance(e, Group):
        walk_ast_expr(e.inner, cb)
    elif isinstance(e, (Unary, Borrow, Cast, TryExpr)):
        walk_ast_expr(e.operand, cb)
    elif isinstance(e, Binary):
        walk_ast_expr(e.left, cb)
        walk_ast_expr(e.right, cb)
    elif isinstance(e, Field):
        walk_ast_expr(e.base, cb)
    elif isinstance(e, Index):
        walk_ast_expr(e.base, cb)
        walk_ast_expr(e.idx, cb)
    elif isinstance(e, (Call, Spawn, VariantCtor, ArrayLit)):
        for a in e.args if isinstance(e, (Call, Spawn, VariantCtor)) else e.items:
            walk_ast_expr(a, cb)
    elif isinstance(e, StructLit):
        for fi in e.fields:
            walk_ast_expr(fi.value, cb)
    elif isinstance(e, MatchExpr):
        walk_ast_expr(e.scrutinee, cb)
        for arm in e.arms:
            if arm.guard is not None:
                walk_ast_expr(arm.guard, cb)
            walk_ast_expr(arm.value, cb)
    elif isinstance(e, Interp):
        for pkind, pval, _pspec in e.parts:
            if pkind == "expr":
                walk_ast_expr(pval, cb)


def walk_ast_clauses(clauses, cb):
    for cl in clauses or []:
        walk_ast_expr(cl.expr, cb)


def walk_ast_stmt(st, cb):
    if st is None:
        return
    if isinstance(st, Block):
        for it in st.items:
            walk_ast_stmt(it, cb)
    elif isinstance(st, UncheckedStmt):
        walk_ast_stmt(st.body, cb)
    elif isinstance(st, LocalDecl):
        walk_ast_expr(st.init, cb)
    elif isinstance(st, AssignStmt):
        walk_ast_expr(st.target, cb)
        walk_ast_expr(st.rhs, cb)
    elif isinstance(st, ExprStmt):
        walk_ast_expr(st.expr, cb)
    elif isinstance(st, DeferStmt):
        walk_ast_stmt(st.body, cb)
    elif isinstance(st, IfStmt):
        walk_ast_expr(st.cond, cb)
        walk_ast_stmt(st.then_stmt, cb)
        walk_ast_stmt(st.else_stmt, cb)
    elif isinstance(st, WhileStmt):
        walk_ast_expr(st.cond, cb)
        walk_ast_clauses(st.clauses, cb)
        walk_ast_stmt(st.body, cb)
    elif isinstance(st, ForStmt):
        walk_ast_stmt(st.init, cb)
        walk_ast_expr(st.cond, cb)
        walk_ast_stmt(st.step, cb)
        walk_ast_clauses(st.clauses, cb)
        walk_ast_stmt(st.body, cb)
    elif isinstance(st, LoopStmt):
        walk_ast_stmt(st.body, cb)
    elif isinstance(st, DoWhileStmt):
        walk_ast_stmt(st.body, cb)
        walk_ast_expr(st.cond, cb)
    elif isinstance(st, ReturnStmt):
        walk_ast_expr(st.expr, cb)
    elif isinstance(st, MatchStmt):
        walk_ast_expr(st.scrutinee, cb)
        for arm in st.arms:
            if arm.guard is not None:
                walk_ast_expr(arm.guard, cb)
            walk_ast_stmt(arm.body, cb)
    elif isinstance(st, ConstDecl):
        walk_ast_expr(st.init, cb)


def program_has_spawn(program):
    found = False

    def cb(e):
        nonlocal found
        if isinstance(e, Spawn):
            found = True

    for fn in program.funcs:
        if fn.body is not None:
            walk_ast_clauses(fn.clauses, cb)
            walk_ast_stmt(fn.body, cb)
    for gd in program.globals:
        walk_ast_expr(gd.init, cb)
    return found


def expr_const_candidate(e, globals_):
    if isinstance(e, (IntLit, BoolLit, StrLit)):
        return True
    if isinstance(e, FloatLit):
        return False
    if isinstance(e, Var):
        return e.name not in globals_
    if isinstance(e, Group):
        return expr_const_candidate(e.inner, globals_)
    if isinstance(e, Unary):
        return (e.op != "*" and
                expr_const_candidate(e.operand, globals_))
    if isinstance(e, Binary):
        return (expr_const_candidate(e.left, globals_) and
                expr_const_candidate(e.right, globals_))
    if isinstance(e, Cast):
        return expr_const_candidate(e.operand, globals_)
    return False


MOVED_WHOLE = 1 << 16
BORROW_OWNER_PENDING = "PENDING"


def typeref_may_hold_ref(tr):
    if tr is None:
        return False
    return (tr.is_ref or tr.is_slice or tr.is_projection or
            (not tr.is_builtin and not tr.is_ptr and not tr.is_fn))


def stmt_has_goto_or_label(st):
    if st is None:
        return False
    if isinstance(st, (GotoStmt, LabeledStmt)):
        return True
    if isinstance(st, Block):
        return any(stmt_has_goto_or_label(it) for it in st.items)
    if isinstance(st, IfStmt):
        return (stmt_has_goto_or_label(st.then_stmt) or
                stmt_has_goto_or_label(st.else_stmt))
    if isinstance(st, (WhileStmt, ForStmt, LoopStmt, DoWhileStmt,
                       UncheckedStmt, DeferStmt, ScopeStmt)):
        return stmt_has_goto_or_label(st.body)
    if isinstance(st, MatchStmt):
        return any(stmt_has_goto_or_label(a.body) for a in st.arms)
    if isinstance(st, TryStmt):
        return (stmt_has_goto_or_label(st.body) or
                stmt_has_goto_or_label(st.catch_body))
    if isinstance(st, SelectStmt):
        return any(stmt_has_goto_or_label(a.body) for a in st.arms)
    return False


def nll_expr_scan(e, name, in_defer, state):
    if e is None or (state[0] and state[1]):
        return
    if isinstance(e, Var):
        if e.name == name:
            state[0] = True
            if in_defer:
                state[1] = True
    elif isinstance(e, Call):
        if e.name == name:
            state[0] = True
            if in_defer:
                state[1] = True
        for arg in e.args:
            nll_expr_scan(arg, name, in_defer, state)
    elif isinstance(e, Unary):
        nll_expr_scan(e.operand, name, in_defer, state)
    elif isinstance(e, Binary):
        nll_expr_scan(e.left, name, in_defer, state)
        nll_expr_scan(e.right, name, in_defer, state)
    elif isinstance(e, Group):
        nll_expr_scan(e.inner, name, in_defer, state)
    elif isinstance(e, Field):
        nll_expr_scan(e.base, name, in_defer, state)
    elif isinstance(e, Borrow):
        nll_expr_scan(e.operand, name, in_defer, state)
    elif isinstance(e, Cast):
        nll_expr_scan(e.operand, name, in_defer, state)
    elif isinstance(e, StructLit):
        for fi in e.fields:
            nll_expr_scan(fi.value, name, in_defer, state)
    elif isinstance(e, VariantCtor):
        for arg in e.args:
            nll_expr_scan(arg, name, in_defer, state)
    elif isinstance(e, Spawn):
        for arg in e.args:
            nll_expr_scan(arg, name, in_defer, state)
    elif isinstance(e, Index):
        nll_expr_scan(e.base, name, in_defer, state)
        nll_expr_scan(e.idx, name, in_defer, state)
    elif isinstance(e, SliceExpr):
        nll_expr_scan(e.base, name, in_defer, state)
        nll_expr_scan(e.lo, name, in_defer, state)
        nll_expr_scan(e.hi, name, in_defer, state)
    elif isinstance(e, ArrayLit):
        for item in e.items:
            nll_expr_scan(item, name, in_defer, state)
    elif isinstance(e, TryExpr):
        nll_expr_scan(e.operand, name, in_defer, state)
    elif isinstance(e, MatchExpr):
        nll_expr_scan(e.scrutinee, name, in_defer, state)
        for arm in e.arms:
            shadowed = (arm.pattern.kind == "enum" and
                        any(bt.text == name for bt in arm.pattern.bind_toks))
            if not shadowed:
                nll_expr_scan(arm.guard, name, in_defer, state)
                nll_expr_scan(arm.value, name, in_defer, state)
    elif isinstance(e, MethodCall):
        nll_expr_scan(e.receiver, name, in_defer, state)
        for arg in e.args:
            nll_expr_scan(arg, name, in_defer, state)
    elif isinstance(e, Interp):
        for pkind, pval, _pspec in e.parts:
            if pkind == "expr":
                nll_expr_scan(pval, name, in_defer, state)
    elif isinstance(e, Lambda):
        shadowed = any(p.name_tok.text == name for p in e.params)
        if not shadowed:
            nll_stmt_scan(e.body, name, in_defer, state)


def nll_stmt_scan(st, name, in_defer, state):
    if st is None or (state[0] and state[1]):
        return
    if isinstance(st, Block):
        for item in st.items:
            if isinstance(item, LocalDecl) and item.name_tok.text == name:
                nll_expr_scan(item.init, name, in_defer, state)
                break
            if isinstance(item, ConstDecl) and item.name_tok.text == name:
                break
            nll_stmt_scan(item, name, in_defer, state)
    elif isinstance(st, LocalDecl):
        nll_expr_scan(st.init, name, in_defer, state)
    elif isinstance(st, IfStmt):
        nll_expr_scan(st.cond, name, in_defer, state)
        nll_stmt_scan(st.then_stmt, name, in_defer, state)
        nll_stmt_scan(st.else_stmt, name, in_defer, state)
    elif isinstance(st, WhileStmt):
        for cl in st.clauses:
            nll_expr_scan(cl.expr, name, in_defer, state)
        nll_expr_scan(st.cond, name, in_defer, state)
        nll_stmt_scan(st.body, name, in_defer, state)
    elif isinstance(st, ForStmt):
        if isinstance(st.init, LocalDecl) and st.init.name_tok.text == name:
            nll_expr_scan(st.init.init, name, in_defer, state)
            return
        nll_stmt_scan(st.init, name, in_defer, state)
        for cl in st.clauses:
            nll_expr_scan(cl.expr, name, in_defer, state)
        nll_expr_scan(st.cond, name, in_defer, state)
        nll_stmt_scan(st.body, name, in_defer, state)
        nll_stmt_scan(st.step, name, in_defer, state)
    elif isinstance(st, LoopStmt):
        nll_stmt_scan(st.body, name, in_defer, state)
    elif isinstance(st, DoWhileStmt):
        nll_stmt_scan(st.body, name, in_defer, state)
        nll_expr_scan(st.cond, name, in_defer, state)
    elif isinstance(st, ReturnStmt):
        nll_expr_scan(st.expr, name, in_defer, state)
    elif isinstance(st, AssignStmt):
        nll_expr_scan(st.target, name, in_defer, state)
        nll_expr_scan(st.rhs, name, in_defer, state)
    elif isinstance(st, ExprStmt):
        nll_expr_scan(st.expr, name, in_defer, state)
    elif isinstance(st, MatchStmt):
        nll_expr_scan(st.scrutinee, name, in_defer, state)
        for arm in st.arms:
            shadowed = (arm.pattern.kind == "enum" and
                        any(bt.text == name for bt in arm.pattern.bind_toks))
            if not shadowed:
                nll_expr_scan(arm.guard, name, in_defer, state)
                nll_stmt_scan(arm.body, name, in_defer, state)
    elif isinstance(st, UncheckedStmt):
        nll_stmt_scan(st.body, name, in_defer, state)
    elif isinstance(st, DeferStmt):
        nll_stmt_scan(st.body, name, True, state)
    elif isinstance(st, LabeledStmt):
        nll_stmt_scan(st.body, name, in_defer, state)
    elif isinstance(st, ThrowStmt):
        nll_expr_scan(st.expr, name, in_defer, state)
    elif isinstance(st, TryStmt):
        nll_stmt_scan(st.body, name, in_defer, state)
        if st.catch_name.text != name:
            nll_stmt_scan(st.catch_body, name, in_defer, state)
    elif isinstance(st, ScopeStmt):
        nll_stmt_scan(st.body, name, in_defer, state)
    elif isinstance(st, SelectStmt):
        for arm in st.arms:
            nll_expr_scan(arm.action, name, in_defer, state)
            nll_stmt_scan(arm.body, name, in_defer, state)


def nll_scan_block_last_uses(block, has_goto):
    items = block.items
    n = len(items)
    last_use = list(range(n))
    pinned = [True] * n
    for d in range(n):
        st = items[d]
        if not isinstance(st, LocalDecl) or not typeref_may_hold_ref(st.type_ref):
            continue
        name = st.name_tok.text
        last = d
        in_defer = False
        for j in range(d + 1, n):
            state = [False, False]
            nll_stmt_scan(items[j], name, False, state)
            if state[0]:
                last = j
            if state[1]:
                in_defer = True
        last_use[d] = last
        pinned[d] = has_goto or in_defer or (last == d)
    for d in range(n - 1, -1, -1):
        st = items[d]
        if not isinstance(st, LocalDecl) or not typeref_may_hold_ref(st.type_ref):
            continue
        name = st.name_tok.text
        for j in range(d + 1, n):
            st2 = items[j]
            if not isinstance(st2, LocalDecl) or not typeref_may_hold_ref(st2.type_ref):
                continue
            state = [False, False]
            nll_expr_scan(st2.init, name, False, state)
            if state[0]:
                if pinned[j]:
                    pinned[d] = True
                elif last_use[j] > last_use[d]:
                    last_use[d] = last_use[j]
    return last_use, pinned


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
        self.moved = {}
        self.borrow_s = {}
        self.shared_view_field = None
        self.borrow_m = {}
        self.marks = []
        self.nll_ctx = None
        self.cur_fn_has_goto = False
        self.nll_collecting_local = False
        self.thread_scopes = []
        self.scrutinee = None
        self.unchecked_depth = 0
        self.contract_mode = False
        self.contract_ensures = False
        self.contract_fn = None
        self.type_templates = {}
        self.type_instances = {}
        self.type_origins = {}
        self.func_templates = {}
        self.func_instances = {}
        self.tbind = []
        self.tbind_gp = []
        self.cur_trait = None
        self.cur_impl = None
        self.assoc_depth = 0
        self.pending_fns = []
        self.lambda_fns = []
        self.next_inst = 0
        self.inst_depth = 0
        self.inst_aggregates = []
        self.consts = {}
        self.globals = {}
        self.global_names = set()
        self.proto_names = set()
        self.has_spawn = False
        self.in_global_init = False
        self.allow_global_borrow_init = None
        self.global_init_order = []
        self.const_mode = False
        self.const_depth = 0
        self.const_error = "E0352"
        self.traits = {}
        self.impls = []
        self.impl_method_instances = {}
        self.unchecked_depth = 0
        self.ffi_ctx = 0
        self.local_fn_ctx = 0
        self.cur_module = None
        self.borrow_seq = 0
        self.carry = []
        self.active_matches = []
        self.slot_ref_src = {}

    def struct_is_foreign_sealed(self, sd):
        """Other modules may read the marked fields of a sealed struct and
        nothing else."""
        return sd.is_sealed and sd.module != self.cur_module

    def require_field_access(self, sd, idx, writes, tok):
        if not self.struct_is_foreign_sealed(sd):
            return
        if not sd.fields[idx].is_pub:
            self.fail_tok(
                "E0371", tok,
                detail="field is private to the module that defines its struct")
        if writes:
            self.fail_tok(
                "E0371", tok,
                detail="a sealed struct can only be modified in its defining module")

    def decl_visible(self, decl):
        if decl is None:
            return True
        if getattr(decl, "is_pub", False):
            return True
        return getattr(decl, "module", None) == self.cur_module

    def require_visible_decl(self, decl, tok):
        if not self.decl_visible(decl):
            self.fail_tok(
                "E0371", tok,
                detail="module-private declaration is not visible outside its module")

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

    def type_needs_drop(self, t, seen=None):
        """A type is drop-managed when it declares a destructor or
        transitively owns a value that does."""
        if is_array_type(t):
            return self.type_needs_drop(t[1], seen)
        if not (is_struct_type(t) or is_enum_type(t)):
            return False
        if seen is None:
            seen = set()
        if t in seen:
            return False
        seen.add(t)
        if is_struct_type(t):
            sd = self.structs.get(t[1])
            if sd is None:
                return False
            return sd.drop_fn is not None or any(
                self.type_needs_drop(fd.type_ref.resolved, seen)
                for fd in sd.fields)
        ed = self.enums.get(t[1])
        return ed is not None and any(
            self.type_needs_drop(ptr.resolved, seen)
            for vd in ed.variants for ptr in vd.payload)

    def type_has_drop_fields(self, t):
        sd = self.structs.get(t[1]) if is_struct_type(t) else None
        return sd is not None and any(
            self.type_needs_drop(fd.type_ref.resolved) for fd in sd.fields)

    def drop_attach_pass(self, program):
        """Attach destructors before any type is resolved. Invalid targets
        stay unattached and are diagnosed by the signature pass."""
        for ikind, fn in program.items:
            if ikind != "function" or not fn.is_drop:
                continue
            name = fn.drop_type_tok.text
            if fn.type_params:
                sd = self.type_templates.get(name)
                if (isinstance(sd, StructDecl) and sd.drop_fn is None and
                        (not sd.is_sealed or sd.module == fn.module) and
                        self.generic_drop_shape_error(fn, sd) is None):
                    sd.drop_fn = fn
                    self.func_templates[fn.name_tok.text] = fn
            else:
                sd = self.structs.get(name)
                if (sd is not None and sd.drop_fn is None and
                        (not sd.is_sealed or sd.module == fn.module)):
                    sd.drop_fn = fn

    def require_own_drop(self, sd, tok):
        if self.struct_is_foreign_sealed(sd):
            self.fail_tok(
                "E0371", tok,
                detail="a sealed struct gets its destructor from its defining module")

    def generic_drop_shape_error(self, fn, sd):
        args = fn.params[0].type_ref.type_args
        if not sd.type_params:
            return (fn.drop_type_tok,
                    "generic drop target must be a generic struct")
        if (len(sd.type_params) != len(fn.type_params) or
                len(args) != len(fn.type_params)):
            return (fn.drop_type_tok,
                    "generic drop must cover every type parameter of its struct")
        for gp, sgp, arg in zip(fn.type_params, sd.type_params, args):
            if gp.bounds:
                return (gp.tok,
                        "generic drop type parameters cannot have bounds")
            if (gp.kind_arity != sgp.kind_arity or arg.is_builtin or
                    arg.is_ref or arg.is_slice or arg.is_ptr or
                    arg.array_len or arg.is_fn or arg.is_projection or
                    arg.type_args or arg.name != gp.name):
                return (arg.start_tok,
                        "generic drop arguments must be its type parameters in order")
        return None

    def check_generic_drop_signature(self, fn):
        tok = fn.drop_type_tok
        sd = self.type_templates.get(tok.text)
        if sd is None:
            sd = self.structs.get(tok.text) or self.enums.get(tok.text)
        if sd is None:
            self.fail_tok("E0303", tok)
        if not isinstance(sd, StructDecl):
            self.fail_tok("E0349", tok,
                          detail="drop target must be a struct type")
        self.require_visible_decl(sd, tok)
        self.require_own_drop(sd, tok)
        bad = self.generic_drop_shape_error(fn, sd)
        if bad is None and sd.drop_fn is not fn:
            bad = (tok, "duplicate drop declaration")
        if bad is not None:
            self.fail_tok("E0349", bad[0], detail=bad[1])

    def check_drop_component(self, owner, tr):
        if self.type_contains_ref(tr.resolved):
            self.fail_tok("E0349", tr.start_tok,
                          detail="drop-managed types cannot contain references")
        if self.type_reaches(tr.resolved, owner):
            self.fail_tok("E0349", tr.start_tok,
                          detail="recursive aggregate types cannot be drop-managed")

    def check_drop_restrictions(self):
        for sd in list(self.structs.values()):
            if self.type_needs_drop(sd.typ):
                for fd in sd.fields:
                    self.check_drop_component(sd.typ, fd.type_ref)
        for ed in list(self.enums.values()):
            if self.type_needs_drop(ed.typ):
                for vd in ed.variants:
                    for ptr in vd.payload:
                        self.check_drop_component(ed.typ, ptr)

    def error_type(self, tok):
        T = self.types.get("Error")
        ed = self.enums.get("Error")
        if (T is None or ed is None or len(ed.variants) != 2 or
                ed.variants[0].name_tok.text != "Message" or
                len(ed.variants[0].payload) != 1 or
                ed.variants[0].payload[0].resolved != "str" or
                ed.variants[1].name_tok.text != "Code" or
                len(ed.variants[1].payload) != 1 or
                ed.variants[1].payload[0].resolved != "i64"):
            self.fail_tok("E0369", tok,
                          detail="prelude Error enum is unavailable")
        return T

    def type_contains_ref(self, t, want_mut=False, seen=None):
        if t is None:
            return False
        if is_ref_type(t):
            return t[0] == "&mut" if want_mut else True
        if is_array_type(t):
            return self.type_contains_ref(t[1], want_mut, seen)
        if is_struct_type(t) or is_enum_type(t):
            if seen is None:
                seen = set()
            if t in seen:
                return False
            seen.add(t)
            try:
                if is_struct_type(t):
                    sd = self.structs.get(t[1])
                    if sd is None:
                        return False
                    return any(self.type_contains_ref(
                        fd.type_ref.resolved, want_mut, seen)
                        for fd in sd.fields)
                ed = self.enums.get(t[1])
                if ed is None:
                    return False
                return any(self.type_contains_ref(ptr.resolved, want_mut, seen)
                           for vd in ed.variants for ptr in vd.payload)
            finally:
                seen.discard(t)
        return False

    def type_contains_mut_ref(self, t):
        return self.type_contains_ref(t, True)

    def slot_scope_get(self, sid):
        return self.slot_scopes.get(sid, len(self.scopes))

    def slot_ref_scope_get(self, sid):
        return self.slot_ref_scopes.get(sid, len(self.scopes))

    def mark_lexical_borrow_at(self, sid, is_mut, depth):
        if is_mut:
            self.borrow_m[sid] = self.borrow_m.get(sid, 0) + 1
        else:
            self.borrow_s[sid] = self.borrow_s.get(sid, 0) + 1
        idx = max(0, min(depth - 1, len(self.lex_scopes) - 1))
        owner = BORROW_OWNER_PENDING if self.nll_collecting_local else None
        self.lex_scopes[idx].append(
            (sid, is_mut, owner, None, self.next_borrow_seq()))

    def next_borrow_seq(self):
        self.borrow_seq += 1
        return self.borrow_seq - 1

    def borrow_path_ref_base(self, e):
        """The innermost reference-typed base of a field path, or None when
        the path stays inside one local variable."""
        while e is not None:
            if isinstance(e, Group):
                e = e.inner
            elif isinstance(e, Field):
                e = e.base
                if is_ref_type(getattr(e, "typ", None)):
                    return e
            else:
                return None
        return None

    def merge_ref_origins(self, exprs):
        has = False
        local = False
        scope = 0
        for x in exprs:
            o = self.expr_ref_origin(x)
            if o[0]:
                has = True
                if o[1]:
                    local = True
                    scope = max(scope, o[2])
        if not has:
            return (True, True, len(self.scopes))
        return (True, local, scope)

    def expr_ref_origin(self, e):
        if e is None or getattr(e, "typ", None) is None:
            return (False, False, 0)
        T = e.typ
        if not self.type_contains_ref(T):
            return (False, False, 0)
        cur = len(self.scopes)
        if isinstance(e, Group):
            return self.expr_ref_origin(e.inner)
        if isinstance(e, Var):
            sym = e.sym
            if sym is None:
                return (True, True, cur)
            if self.ref_external.get(sym.id, False):
                return (True, False, 0)
            scope = self.slot_ref_scope_get(sym.id)
            return (True, True, scope if scope else cur)
        if isinstance(e, Borrow):
            # A field reached through a reference lives where that reference
            # points, not in this function.
            via = self.borrow_path_ref_base(e.operand)
            if via is not None:
                o = self.expr_ref_origin(via)
                if o[0]:
                    return o
            return (True, True, cur)
        if isinstance(e, MethodCall):
            return self.merge_ref_origins([e.receiver] + e.args)
        if isinstance(e, (Field, Index)):
            base = e.base
            o = self.expr_ref_origin(base)
            if o[0]:
                return o
            return (True, True, cur)
        if isinstance(e, Unary) and e.op == "*":
            o = self.expr_ref_origin(e.operand)
            if o[0]:
                return o
            return (True, True, cur)
        if isinstance(e, StructLit):
            has = False
            local = False
            scope = 0
            for fi in e.fields:
                o = self.expr_ref_origin(fi.value)
                if o[0]:
                    has = True
                    if o[1]:
                        local = True
                        scope = max(scope, o[2])
            if not has:
                return (True, True, cur)
            return (True, local, scope)
        if isinstance(e, VariantCtor):
            has = False
            local = False
            scope = 0
            for arg in e.args:
                o = self.expr_ref_origin(arg)
                if o[0]:
                    has = True
                    if o[1]:
                        local = True
                        scope = max(scope, o[2])
            return (has, local, scope)
        if isinstance(e, ArrayLit):
            has = False
            local = False
            scope = 0
            for item in e.items:
                o = self.expr_ref_origin(item)
                if o[0]:
                    has = True
                    if o[1]:
                        local = True
                        scope = max(scope, o[2])
            if not has:
                return (True, True, cur)
            return (True, local, scope)
        if isinstance(e, Call):
            if e.resolved_name == "slot_load" and is_ref_type(T):
                # The enclosing `unchecked` block vouches for the buffer.
                return (True, False, 0)
            return self.merge_ref_origins(e.args)
        if isinstance(e, MatchExpr):
            has = False
            local = False
            scope = 0
            for arm in e.arms:
                o = self.expr_ref_origin(arm.value)
                if o[0]:
                    has = True
                    if o[1]:
                        local = True
                        scope = max(scope, o[2])
            return (has, local, scope)
        if isinstance(e, TryExpr):
            o = self.expr_ref_origin(e.operand)
            if o[0]:
                return o
            return (True, True, cur)
        return (False, False, 0)

    def in_shared_view(self, e):
        """True when `e` is on the path the current argument views as shared."""
        place = self.shared_view_field
        while place is not None and place is not e:
            if isinstance(place, Group):
                place = place.inner
            elif isinstance(place, Field):
                place = place.base
            else:
                return False
        return place is not None

    def expr_ref_holder_slot(self, e):
        while isinstance(e, Group):
            e = e.inner
        if isinstance(e, Var):
            obj, kind = self.lookup_lexical(e.name)
            return obj if kind == "sym" else None
        if isinstance(e, (Field, Index)):
            return self.expr_ref_holder_slot(e.base)
        if isinstance(e, Unary) and e.op == "*":
            return self.expr_ref_holder_slot(e.operand)
        return None

    def expr_place_has_call(self, e):
        while isinstance(e, Group):
            e = e.inner
        if e is None:
            return False
        if isinstance(e, (Call, MethodCall)):
            return True
        if isinstance(e, (Field, Index)):
            return self.expr_place_has_call(e.base)
        if isinstance(e, Unary) and e.op == "*":
            return self.expr_place_has_call(e.operand)
        return False

    def consume_mut_ref_value(self, e, pos):
        root = e
        while isinstance(root, Group):
            root = root.inner
        if root is None or not is_ref_type(getattr(root, "typ", None)) or root.typ[0] != "&mut":
            return
        if isinstance(root, (Borrow, Call, MethodCall)):
            return  # a new reference; its borrows are tracked by origin
        holder = self.expr_ref_holder_slot(root)
        if holder is not None:
            if self.borrow_s.get(holder.id, 0) > 0 or self.borrow_m.get(holder.id, 0) > 0:
                self.fail_pos("E0402", pos)
            self.mark_lexical_borrow_at(holder.id, True, self.slot_scope_get(holder.id))
            return
        self.fail_pos("E0402", pos,
                      detail="cannot copy a mutable reference; borrow directly or pass it as a reborrow")

    def stored_reborrow_scope(self, holder):
        """A stored reborrow can leave the current block through an
        assignment, so it lasts as long as the holder unless a new local owns
        it; pinning extends the local case when that local is copied out."""
        if self.nll_collecting_local:
            return len(self.scopes)
        return self.slot_scope_get(holder.id)

    def promote_borrow_place(self, e):
        """Record that the value of `e` keeps the root of a borrowed place
        borrowed."""
        op = e.operand
        if isinstance(op, Var):
            if op.sym is not None:
                self.mark_lexical_borrow(op.sym.id, e.is_mut)
            return
        if isinstance(op, SliceExpr) and op.slice_from_array:
            self.mark_lexical_borrow(op.base_sym.id, e.is_mut)
            return
        root = self.expr_ref_holder_slot(op)
        if root is None:
            self.promote_stored_refs(self.borrow_path_ref_base(op))
        elif self.borrow_path_ref_base(op) is not None:
            self.mark_lexical_borrow_at(root.id, e.is_mut,
                                        self.stored_reborrow_scope(root))
        else:
            self.mark_lexical_borrow(root.id, e.is_mut)

    def promote_call_arg(self, arg):
        if arg is None or not self.type_contains_ref(getattr(arg, "typ", None)):
            return
        root = arg
        while isinstance(root, Group):
            root = root.inner
        if (not isinstance(root, Borrow) and
                (arg.shared_view or (is_ref_type(root.typ) and
                                     root.typ[0] == "&mut"))):
            holder = self.expr_ref_holder_slot(root)
            if holder is not None:
                # A `&mut` view passed as shared stays borrowed as shared.
                self.mark_lexical_borrow_at(holder.id, not arg.shared_view,
                                            self.stored_reborrow_scope(holder))
        self.promote_stored_refs(arg)

    def promote_stored_refs(self, e):
        if e is None or getattr(e, "typ", None) is None:
            return
        if isinstance(e, Group):
            self.promote_stored_refs(e.inner)
        elif isinstance(e, Borrow):
            self.promote_borrow_place(e)
        elif isinstance(e, StructLit):
            for fi in e.fields:
                if fi.value is not None and self.type_contains_ref(fi.value.typ):
                    self.promote_stored_refs(fi.value)
        elif isinstance(e, VariantCtor):
            for arg in e.args:
                if arg is not None and self.type_contains_ref(arg.typ):
                    self.promote_stored_refs(arg)
        elif isinstance(e, ArrayLit):
            for item in e.items:
                if item is not None and self.type_contains_ref(item.typ):
                    self.promote_stored_refs(item)
        elif isinstance(e, (Field, Index)):
            if self.type_contains_ref(e.typ):
                self.promote_stored_refs(e.base)
        elif isinstance(e, Unary) and e.op == "*":
            if self.type_contains_ref(e.typ):
                self.promote_stored_refs(e.operand)
        elif isinstance(e, Call):
            if not self.type_contains_ref(e.typ):
                return
            for arg in e.args:
                self.promote_call_arg(arg)
        elif isinstance(e, MethodCall):
            if self.type_contains_ref(e.typ):
                for arg in [e.receiver] + e.args:
                    self.promote_call_arg(arg)
        elif isinstance(e, MatchExpr):
            if self.type_contains_ref(e.scrutinee.typ):
                self.promote_stored_refs(e.scrutinee)
            for arm in e.arms:
                if arm.value is not None and self.type_contains_ref(arm.value.typ):
                    self.promote_stored_refs(arm.value)
        elif isinstance(e, TryExpr):
            if (self.type_contains_ref(e.typ) or
                    self.type_contains_ref(e.operand.typ)):
                self.promote_stored_refs(e.operand)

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
            if is_fn_type(t):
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
        n_proto_g = 0
        n_proto_n = 0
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
                    if item.type_params:
                        n_proto_g += 1
                    else:
                        n_proto_n += 1
                elif item.type_params:
                    n_generic += 1
                else:
                    n_def += 1
            elif ikind == "prototype":
                if item.name_tok.text == name:
                    if item.type_params:
                        n_proto_g += 1
                    else:
                        n_proto_n += 1
            elif ikind == "const":
                if item.name_tok.text == name:
                    n_other += 1
            elif ikind == "global":
                if item.name_tok.text == name:
                    n_other += 1
        if n_other > 0:
            return True
        n_proto = n_proto_g + n_proto_n
        if kind == "prototype":
            return n_proto > 0 or n_def > 0 or n_generic > 0
        if kind == "function":
            if is_generic:
                return n_generic > 0 or n_def > 0 or n_proto > 1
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
        saved_module = self.cur_module
        self.cur_module = cd.module
        self.const_mode = True
        self.const_depth += 1
        try:
            self.check(cd.init, cd.typ, "E0304")
            val = self.eval_const_expr(cd.init)
        finally:
            self.const_depth -= 1
            self.const_mode = old_mode
            self.cur_module = saved_module
        cd.value = val
        cd.state = 2

    def const_pass(self, program):
        for i, cd in enumerate(program.consts):
            self.cur_module = cd.module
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
        drop_tmpl = getattr(tmpl, "drop_fn", None)
        if drop_tmpl is not None:
            tmpl.drop_fn = None
        inst = copy.deepcopy(tmpl)
        if drop_tmpl is not None:
            tmpl.drop_fn = drop_tmpl
        saved_module = self.cur_module
        self.cur_module = getattr(tmpl, "module", self.cur_module)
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
        self.tbind.append({gp.name: arg for gp, arg in
                           zip(tmpl.type_params, args)})
        self.tbind_gp.append({gp.name: gp for gp in tmpl.type_params})
        try:
            try:
                if kind == "struct":
                    seen = set()
                    for fd in inst.fields:
                        self.resolve_type_ref(fd.type_ref, True, False, False)
                        if is_slice_type(fd.type_ref.resolved):
                            self.fail_tok("E0327", fd.type_ref.start_tok)
                        self.check_type_aggregate_tree(
                            fd.type_ref.resolved, fd.type_ref.token)
                        if fd.name_tok.text in seen:
                            self.fail_tok("E0302", fd.name_tok)
                        seen.add(fd.name_tok.text)
                else:
                    seen = set()
                    for vd in inst.variants:
                        if vd.name_tok.text in seen:
                            self.fail_tok("E0302", vd.name_tok)
                        seen.add(vd.name_tok.text)
                        for ptr in vd.payload:
                            self.resolve_type_ref(ptr, True, False, False)
                            if is_slice_type(ptr.resolved):
                                self.fail_tok("E0327", ptr.start_tok)
                            self.check_type_aggregate_tree(ptr.resolved, ptr.token)
            finally:
                self.tbind.pop()
                self.tbind_gp.pop()
        finally:
            self.inst_depth -= 1
            self.cur_module = saved_module
        if drop_tmpl is not None:
            inst.drop_fn = self.instantiate_function(
                drop_tmpl.name_tok.text, args)
        if self.inst_depth == 0:
            self.check_instantiated_aggregate_cycles()
        return inst.typ

    def resolve_type_ref(self, tr, allow_ref, allow_void, scalar_only):
        if tr.is_slice:
            if not allow_ref:
                self.fail_tok("E0327", tr.start_tok)
            elem_tr = TypeRef(False, False, tr.is_builtin, tr.name,
                              tr.token, tr.token, type_args=tr.type_args,
                              array_len=tr.array_len)
            elem_tr.is_projection = tr.is_projection
            elem_tr.proj_tok = tr.proj_tok
            elem_tr.proj_name = tr.proj_name
            elem = self.resolve_type_ref(elem_tr, False, False, False)
            if elem == "void":
                self.fail_tok("E0319", tr.token)
            if not is_scalar_type(elem):
                self.fail_tok("E0343", tr.token,
                              detail="slice element type must be a Copy scalar or str")
            tr.resolved = ("slice", elem, tr.ref_mut)
            return tr.resolved
        if tr.is_ptr:
            elem_tr = TypeRef(False, False, tr.is_builtin, tr.name,
                              tr.token, tr.token, type_args=tr.type_args,
                              array_len=tr.array_len)
            elem_tr.is_projection = tr.is_projection
            elem_tr.proj_tok = tr.proj_tok
            elem_tr.proj_name = tr.proj_name
            elem = self.resolve_type_ref(elem_tr, False, True, False)
            if elem == "void":
                tr.resolved = ("ptr", "void", tr.ptr_mut)
                return tr.resolved
            if not is_scalar_type(elem) and not ((self.ffi_ctx > 0 or self.unchecked_depth > 0) and is_struct_type(elem)):
                self.fail_tok("E0343", tr.token,
                              detail="pointer target type must be a Copy scalar, str, void, or FFI struct")
            tr.resolved = ("ptr", elem, tr.ptr_mut)
            return tr.resolved
        if getattr(tr, "is_fn", False):
            if tr.is_ref or tr.is_ptr or tr.is_slice or tr.array_len:
                self.fail_tok(
                    "E0370", tr.token,
                    detail="function type cannot be wrapped by a reference, pointer, slice, or array")
            ptypes = []
            for ptr in tr.fn_params:
                T = self.resolve_type_ref(ptr, True, False, False)
                if T == "void":
                    if self.ffi_ctx > 0 and not ptr.is_ref:
                        self.fail_tok(
                            "E0330", ptr.start_tok,
                            detail="function pointer parameter cannot be void")
                    self.fail_tok("E0370", ptr.start_tok,
                                  detail="invalid function type parameter")
                if self.ffi_ctx > 0:
                    if (not is_fn_param_ok(T) and
                            not is_ffi_safe_type(T, self.structs)):
                        self.fail_tok("E0370", ptr.start_tok,
                                      detail="invalid function type parameter")
                elif not is_fn_param_ok(T):
                    self.fail_tok("E0370", ptr.start_tok,
                                  detail="invalid function type parameter")
                ptypes.append(T)
            if tr.fn_ret is None:
                self.fail_tok("E0370", tr.token,
                              detail="invalid function type")
            ret = self.resolve_type_ref(tr.fn_ret, True, True, False)
            if self.ffi_ctx > 0:
                if (ret != "void" and
                        not is_ffi_safe_type(ret, self.structs)):
                    self.fail_tok("E0370", tr.fn_ret.start_tok,
                                  detail="invalid function return type")
            elif ret != "void" and not is_fn_param_ok(ret):
                self.fail_tok("E0370", tr.fn_ret.start_tok,
                              detail="invalid function return type")
            tr.resolved = ("fn", tuple(ptypes), ret)
            return tr.resolved
        if tr.is_ref and not allow_ref:
            self.fail_tok("E0327", tr.start_tok)
        if tr.is_projection:
            base = self.resolve_projection(tr)
        elif tr.is_builtin:
            base = tr.name
            if tr.type_args:
                if tr.name not in ("chan", "mutex", "atomic"):
                    self.fail_tok("E0342", tr.token)
                if len(tr.type_args) != 1:
                    self.fail_tok("E0342", tr.token)
                payload = self.resolve_type_ref(tr.type_args[0], False, False, False)
                if payload == "void":
                    self.fail_tok("E0319", tr.type_args[0].token)
                if self.type_needs_drop(payload):
                    self.fail_tok("E0349", tr.type_args[0].token,
                                  detail="drop types cannot be stored in concurrency payloads")
                if tr.name == "atomic":
                    if payload not in ("bool", "i32", "i64", "u32", "u64"):
                        self.fail_tok("E0343", tr.type_args[0].token,
                                      detail="atomic payload must be bool or an integer type")
                elif not self.is_send_ty(payload):
                    self.fail_tok("E0332", tr.type_args[0].token)
                base = make_handle_type(tr.name, payload)
            elif base == "void" and not allow_void:
                self.fail_tok("E0319", tr.token)
        elif self.bind_lookup(tr.name)[0] is not None:
            val, gp = self.bind_lookup(tr.name)
            if gp is not None and gp.kind_arity > 0:
                if len(tr.type_args) != gp.kind_arity:
                    self.fail_tok("E0422", tr.token,
                                  detail="type constructor arity mismatch")
                if not (isinstance(val, tuple) and val and
                        val[0] == "ctor" and val[2] == gp.kind_arity):
                    self.fail_tok("E0422", tr.token,
                                  detail="invalid higher-kinded type parameter binding")
                tmpl = self.type_templates.get(val[1])
                arg_types = []
                for ai, a in enumerate(tr.type_args):
                    exp = (tmpl.type_params[ai]
                           if tmpl is not None and ai < len(tmpl.type_params)
                           else GenericParam("_", a.token))
                    arg_types.append(self.resolve_type_arg(a, exp, False,
                                                           a.start_tok))
                if tmpl is not None:
                    self.check_generic_bounds(tmpl.type_params, arg_types,
                                              tr.type_args, tr.token)
                    base = self.instantiate_type(val[1], arg_types, tr.token)
                else:
                    self.fail_tok("E0422", tr.token,
                                  detail="invalid type constructor")
            else:
                if tr.type_args:
                    self.fail_tok("E0422", tr.token,
                                  detail="type parameter does not accept type arguments")
                base = val
        elif tr.name in self.traits:
            self.require_visible_decl(self.traits[tr.name], tr.token)
            self.fail_tok(
                "E0366", tr.token,
                detail="traits cannot be used as value types (trait objects are unsupported)")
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
            self.require_visible_decl(tmpl, tr.token)
            if len(tr.type_args) != len(tmpl.type_params):
                self.fail_tok("E0342", tr.token)
            arg_types = []
            for ai, a in enumerate(tr.type_args):
                arg_types.append(self.resolve_type_arg(
                    a, tmpl.type_params[ai], allow_ref, a.start_tok))
            self.check_generic_bounds(tmpl.type_params, arg_types,
                                      tr.type_args, tr.token)
            base = self.instantiate_type(tr.name, arg_types, tr.token)
        elif tr.name in self.type_templates:
            self.fail_tok("E0342", tr.token)
        elif tr.name in self.types:
            if tr.name in self.structs:
                self.require_visible_decl(self.structs[tr.name], tr.token)
            elif tr.name in self.enums:
                self.require_visible_decl(self.enums[tr.name], tr.token)
            base = self.types[tr.name]
        else:
            self.fail_tok("E0303", tr.token)
        if tr.is_ref:
            if base == "void":
                self.fail_tok("E0319", tr.token)
            elem = ("&mut", base) if tr.ref_mut else ("&", base)
            if tr.array_len:
                if tr.array_len == 0 or tr.array_len > 65536:
                    self.fail_tok("E0343", tr.start_tok,
                                  detail="array length must be 1..65536")
                tr.resolved = ("array", elem, tr.array_len)
            else:
                tr.resolved = elem
        else:
            if tr.array_len:
                if not (base in ("bool", "i32", "i64", "u32", "u64", "f32",
                                 "f64", "str") or is_ref_type(base)):
                    self.fail_tok("E0343", tr.token)
                base = ("array", base, tr.array_len)
            tr.resolved = base
        if scalar_only:
            if tr.resolved == "void":
                self.fail_tok("E0319", tr.token)
            if tr.resolved not in ("bool", "i32", "i64", "u32", "u64",
                                   "f32", "f64", "str"):
                self.fail_tok("E0328", tr.token)
        return tr.resolved

    def instantiate_function(self, name, type_args, call_tok=None):
        key = (name, tuple(type_args))
        if key in self.func_instances:
            return self.func_instances[key]
        tmpl = self.func_templates[name]
        if call_tok is None:
            call_tok = tmpl.name_tok
        inst = copy.deepcopy(tmpl)
        saved_module = self.cur_module
        self.cur_module = getattr(tmpl, "module", self.cur_module)
        inst_name = f"{name}$g{self.next_inst}"
        self.next_inst += 1
        inst.name_tok = copy.copy(inst.name_tok)
        inst.name_tok.text = inst_name
        inst.type_params = []
        inst.bindings = {gp.name: arg for gp, arg in
                         zip(tmpl.type_params, type_args)}
        inst.bind_gps = list(tmpl.type_params)
        self.func_instances[key] = inst
        self.funcs[inst_name] = inst
        self.tbind.append(inst.bindings)
        self.tbind_gp.append({gp.name: gp for gp in tmpl.type_params})
        try:
            self.resolve_type_ref(inst.ret_type, True, True, False)
            seen = set()
            for p in inst.params:
                self.resolve_type_ref(p.type_ref, True, False, False)
                ptyp = p.type_ref.resolved
                p.resolved_type = ptyp
                if p.name_tok.text in seen:
                    self.fail_tok("E0313", p.name_tok)
                seen.add(p.name_tok.text)
                p.sym = Symbol(p.name_tok.text, ptyp)
            inst.resolved_ret = inst.ret_type.resolved
        finally:
            self.tbind.pop()
            self.tbind_gp.pop()
            self.cur_module = saved_module
        self.pending_fns.append(inst)
        return inst

    def resolve_expr_type_name(self, tok, type_args, expect_enum, err_tok):
        tparams = self.tbind[-1] if self.tbind else {}
        if tok.text in tparams and not type_args:
            tid = tparams[tok.text]
        elif tok.text in tparams and type_args:
            self.fail_tok("E0422", tok,
                          detail="type parameter does not accept type arguments")
        elif tok.text in self.traits:
            self.fail_tok(
                "E0366", tok,
                detail="traits cannot be used as value types (trait objects are unsupported)")
        elif type_args:
            if tok.text not in self.type_templates:
                self.fail_tok("E0342", err_tok)
            tmpl = self.type_templates[tok.text]
            self.require_visible_decl(tmpl, tok)
            if len(type_args) != len(tmpl.type_params):
                self.fail_tok("E0342", err_tok)
            arg_types = []
            for ai, a in enumerate(type_args):
                arg_types.append(self.resolve_type_arg(
                    a, tmpl.type_params[ai], True, a.start_tok))
            self.check_generic_bounds(tmpl.type_params, arg_types,
                                      type_args, err_tok)
            tid = self.instantiate_type(tok.text, arg_types, err_tok)
        elif tok.text in self.type_templates:
            self.fail_tok("E0342", err_tok)
        elif tok.text in self.types:
            if tok.text in self.structs:
                self.require_visible_decl(self.structs[tok.text], tok)
            elif tok.text in self.enums:
                self.require_visible_decl(self.enums[tok.text], tok)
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
        return dict(self.moved)

    def restore(self, snap):
        self.moved = dict(snap)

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
        self.marks.append((sid, is_mut, self.next_borrow_seq()))

    def release_marks(self, n):
        while len(self.marks) > n:
            sid, is_mut, _seq = self.marks.pop()
            if is_mut:
                self.borrow_m[sid] -= 1
            else:
                self.borrow_s[sid] -= 1

    def mark_lexical_borrow(self, sid, is_mut):
        if is_mut:
            self.borrow_m[sid] = self.borrow_m.get(sid, 0) + 1
        else:
            self.borrow_s[sid] = self.borrow_s.get(sid, 0) + 1
        owner = BORROW_OWNER_PENDING if self.nll_collecting_local else None
        self.lex_scopes[-1].append(
            (sid, is_mut, owner, None, self.next_borrow_seq()))

    def nll_current_release_after(self):
        ctx = self.nll_ctx
        if ctx is None:
            return None
        last_use, pinned, cur = ctx
        if cur >= len(last_use) or pinned[cur]:
            return None
        return last_use[cur]

    def nll_finalize_local_borrows(self, owner_sid, release_after, attach_owner):
        for sc_idx, sc in enumerate(self.lex_scopes):
            is_cur = (sc_idx == len(self.lex_scopes) - 1)
            for i, (sid, is_mut, owner, rel, seq) in enumerate(sc):
                if owner == BORROW_OWNER_PENDING:
                    if attach_owner and is_cur:
                        sc[i] = (sid, is_mut, owner_sid, release_after, seq)
                    else:
                        sc[i] = (sid, is_mut, None, None, seq)

    def nll_clear_pending_borrows(self):
        for sc in self.lex_scopes:
            for i, (sid, is_mut, owner, rel, seq) in enumerate(sc):
                if owner == BORROW_OWNER_PENDING:
                    sc[i] = (sid, is_mut, None, None, seq)

    def nll_release_after_stmt(self, stmt_idx):
        cur = self.lex_scopes[-1]
        kept = []
        for sid, is_mut, owner, rel, seq in cur:
            if (owner is not None and owner != BORROW_OWNER_PENDING and
                    rel is not None and stmt_idx >= rel):
                if is_mut:
                    self.borrow_m[sid] -= 1
                else:
                    self.borrow_s[sid] -= 1
            else:
                kept.append((sid, is_mut, owner, rel, seq))
        self.lex_scopes[-1] = kept

    def nll_pin_borrow_owner(self, owner_sid):
        """The value held by `owner_sid` is copied into a longer-lived place,
        so its borrows no longer end with the last use of that variable."""
        while owner_sid in self.slot_ref_src:
            owner_sid = self.slot_ref_src[owner_sid]

        def scope_of(sid, depth):
            typ = self.slot_types.get(sid)
            if typ is not None and is_ref_like_type(typ):
                return min(depth, self.slot_scope_get(sid) - 1)
            return depth

        for am in reversed(self.active_matches):
            if am["sid"] == owner_sid:
                self.nll_pin_rhs_borrow_owners(am["scrut"])
                # Borrows of a temporary scrutinee outlive the match now.
                for sid, is_mut, seq in am["held"]:
                    self.lex_scopes[scope_of(sid, am["depth"])].append(
                        (sid, is_mut, None, None, seq))
                am["held"] = []
                break
        for depth, sc in enumerate(self.lex_scopes):
            kept = []
            for sid, is_mut, owner, rel, seq in sc:
                if owner != owner_sid:
                    kept.append((sid, is_mut, owner, rel, seq))
                    continue
                to = scope_of(sid, depth)
                (kept if to == depth else self.lex_scopes[to]).append(
                    (sid, is_mut, owner, None, seq))
            sc[:] = kept

    def nll_pin_rhs_borrow_owners(self, e):
        if e is None or getattr(e, "typ", None) is None:
            return
        if isinstance(e, Group):
            self.nll_pin_rhs_borrow_owners(e.inner)
        elif isinstance(e, Var):
            if (not getattr(e, "is_global", False) and
                    e.sym is not None and self.type_contains_ref(e.typ)):
                self.nll_pin_borrow_owner(e.sym.id)
        elif isinstance(e, Borrow):
            self.nll_pin_rhs_borrow_owners(self.borrow_path_ref_base(e.operand))
        elif isinstance(e, MethodCall):
            if self.type_contains_ref(e.typ):
                for arg in [e.receiver] + e.args:
                    self.nll_pin_rhs_borrow_owners(arg)
        elif isinstance(e, (Field, Index, SliceExpr)):
            if self.type_contains_ref(e.typ):
                self.nll_pin_rhs_borrow_owners(e.base)
        elif isinstance(e, Unary) and e.op == "*":
            if self.type_contains_ref(e.typ):
                self.nll_pin_rhs_borrow_owners(e.operand)
        elif isinstance(e, StructLit):
            for fi in e.fields:
                if (fi.value is not None and
                        self.type_contains_ref(getattr(fi.value, "typ", None))):
                    self.nll_pin_rhs_borrow_owners(fi.value)
        elif isinstance(e, VariantCtor):
            for arg in e.args:
                if (arg is not None and
                        self.type_contains_ref(getattr(arg, "typ", None))):
                    self.nll_pin_rhs_borrow_owners(arg)
        elif isinstance(e, ArrayLit):
            for item in e.items:
                if (item is not None and
                        self.type_contains_ref(getattr(item, "typ", None))):
                    self.nll_pin_rhs_borrow_owners(item)
        elif isinstance(e, Call):
            if self.type_contains_ref(e.typ):
                for arg in e.args:
                    if (arg is not None and
                            self.type_contains_ref(getattr(arg, "typ", None))):
                        self.nll_pin_rhs_borrow_owners(arg)
        elif isinstance(e, MatchExpr):
            if self.type_contains_ref(getattr(e.scrutinee, "typ", None)):
                self.nll_pin_rhs_borrow_owners(e.scrutinee)
            for arm in e.arms:
                if (arm.value is not None and
                        self.type_contains_ref(getattr(arm.value, "typ", None))):
                    self.nll_pin_rhs_borrow_owners(arm.value)
        elif isinstance(e, TryExpr):
            if (self.type_contains_ref(e.typ) or
                    self.type_contains_ref(getattr(e.operand, "typ", None))):
                self.nll_pin_rhs_borrow_owners(e.operand)

    def push_scope(self):
        self.scopes.append({})
        self.const_scopes.append({})
        self.lex_scopes.append([])

    def pop_scope(self):
        for sid, is_mut, _owner, _rel, _seq in self.lex_scopes.pop():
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

    def validate_proto_typeref(self, tr, tparams, allow_ref):
        if tr.is_projection:
            self.validate_typeref_semantics(tr, False, tparams, None,
                                            allow_ref, False)
            return
        if tr.is_ref and not allow_ref:
            self.fail_tok("E0327", tr.start_tok)
        if tr.is_ref and tr.array_len:
            self.fail_tok("E0343", tr.start_tok)
        base_kind = None
        base_is_tp = False
        if tr.is_builtin:
            if tr.type_args:
                self.fail_tok("E0342", tr.token)
            base_kind = tr.name
        elif any(gp.name == tr.name for gp in tparams):
            base_is_tp = True
            gp = next(gp for gp in tparams if gp.name == tr.name)
            if gp.kind_arity > 0:
                if len(tr.type_args) != gp.kind_arity:
                    self.fail_tok("E0422", tr.token,
                                  detail="type constructor arity mismatch")
                for a in tr.type_args:
                    self.validate_proto_typeref(a, tparams, False)
            elif tr.type_args:
                self.fail_tok("E0422", tr.token)
        elif tr.name == "Thread":
            base_kind = "Thread"
            if tr.type_args:
                self.fail_tok("E0342", tr.token)
        elif tr.name == "buf":
            base_kind = "buf"
            if tr.type_args:
                self.fail_tok("E0342", tr.token)
        elif tr.name in self.type_templates:
            tmpl = self.type_templates[tr.name]
            if len(tr.type_args) != len(tmpl.type_params):
                self.fail_tok("E0342", tr.token)
            base_kind = "struct"
            for ai, a in enumerate(tr.type_args):
                gp = tmpl.type_params[ai]
                if gp.kind_arity > 0:
                    if (not a.is_builtin and not a.is_ref and not
                            a.array_len and not a.type_args and
                            not a.is_projection):
                        val, bgp = self.bind_lookup(a.name)
                        if val is not None:
                            if bgp is None or bgp.kind_arity != gp.kind_arity:
                                self.fail_tok("E0422", a.token)
                            continue
                        at = self.type_templates.get(a.name)
                        if at is not None and len(at.type_params) == gp.kind_arity:
                            continue
                    self.fail_tok("E0422", a.token,
                                  detail="higher-kinded type argument must be a type constructor")
                self.validate_proto_typeref(a, tparams, False)
        elif tr.name in self.types:
            if tr.type_args:
                self.fail_tok("E0342", tr.token)
            t = self.types[tr.name]
            base_kind = "struct" if is_struct_type(t) else "enum"
        else:
            self.fail_tok("E0303", tr.token)
        if tr.is_ref:
            if not base_is_tp and base_kind == "void":
                self.fail_tok("E0319", tr.token)
        elif tr.array_len:
            if not base_is_tp and base_kind == "void":
                self.fail_tok("E0319", tr.token)
            if (not base_is_tp and
                    base_kind not in ("bool", "i32", "i64", "u32", "u64",
                                      "f32", "f64", "str")):
                self.fail_tok("E0343", tr.token)
            if tr.array_len < 1 or tr.array_len > 65536:
                self.fail_tok("E0343", tr.start_tok)

    def typeref_alpha_equal(self, a, b, atp, btp):
        if (a.is_ref != b.is_ref or a.ref_mut != b.ref_mut or
                a.is_builtin != b.is_builtin or
                a.is_projection != b.is_projection or
                (a.is_projection and a.proj_name != b.proj_name) or
                (a.array_len != 0) != (b.array_len != 0) or
                (a.array_len != 0 and a.array_len != b.array_len)):
            return False
        if a.is_builtin:
            if a.name != b.name or len(a.type_args) != len(b.type_args):
                return False
        else:
            anames = [gp.name for gp in atp]
            bnames = [gp.name for gp in btp]
            ai = anames.index(a.name) if a.name in anames else -1
            bi = bnames.index(b.name) if b.name in bnames else -1
            if ai >= 0 or bi >= 0:
                if ai < 0 or bi < 0 or ai != bi:
                    return False
                if a.type_args or b.type_args:
                    return False
            elif a.name != b.name or len(a.type_args) != len(b.type_args):
                return False
        for x, y in zip(a.type_args, b.type_args):
            if not self.typeref_alpha_equal(x, y, atp, btp):
                return False
        return True

    def contract_expr_alpha_equal(self, a, b, afn, bfn):
        while isinstance(a, Group):
            a = a.inner
        while isinstance(b, Group):
            b = b.inner
        if type(a) is not type(b):
            return False
        if isinstance(a, IntLit):
            return a.value == b.value
        if isinstance(a, BoolLit):
            return a.value == b.value
        if isinstance(a, StrLit):
            return a.value == b.value
        if isinstance(a, FloatLit):
            return a.text == b.text
        if isinstance(a, Var):
            ai = None
            bi = None
            for i, p in enumerate(afn.params):
                if p.name_tok.text == a.name:
                    ai = i
                    break
            for i, p in enumerate(bfn.params):
                if p.name_tok.text == b.name:
                    bi = i
                    break
            if ai is not None or bi is not None:
                return ai is not None and bi is not None and ai == bi
            return a.name == b.name
        if isinstance(a, Unary):
            return (a.op == b.op and
                    self.contract_expr_alpha_equal(a.operand, b.operand,
                                                   afn, bfn))
        if isinstance(a, Binary):
            return (a.op == b.op and
                    self.contract_expr_alpha_equal(a.left, b.left, afn, bfn) and
                    self.contract_expr_alpha_equal(a.right, b.right, afn, bfn))
        if isinstance(a, Call):
            if a.name != b.name or len(a.args) != len(b.args):
                return False
            return all(self.contract_expr_alpha_equal(x, y, afn, bfn)
                       for x, y in zip(a.args, b.args))
        if isinstance(a, Cast):
            return (self.typeref_alpha_equal(
                        a.type_ref, b.type_ref, afn.type_params,
                        bfn.type_params) and
                    self.contract_expr_alpha_equal(a.operand, b.operand,
                                                   afn, bfn))
        if isinstance(a, Field):
            return (a.field_tok.text == b.field_tok.text and
                    self.contract_expr_alpha_equal(a.base, b.base, afn, bfn))
        return False

    def prototype_clauses_match(self, pr, dfn):
        if not pr.clauses:
            return True
        if len(dfn.clauses) < len(pr.clauses):
            return False
        used = [False] * len(dfn.clauses)
        for pcl in pr.clauses:
            found = False
            for i, dcl in enumerate(dfn.clauses):
                if used[i] or dcl.kind != pcl.kind:
                    continue
                if self.contract_expr_alpha_equal(pcl.expr, dcl.expr,
                                                  pr, dfn):
                    used[i] = True
                    found = True
                    break
            if not found:
                return False
        return True

    def check_prototype_signature(self, fn):
        generic = bool(fn.type_params)
        if generic:
            self.validate_proto_typeref(fn.ret_type, fn.type_params, True)
            seen = set()
            for p in fn.params:
                self.validate_proto_typeref(p.type_ref, fn.type_params, True)
                if p.name_tok.text in seen:
                    self.fail_tok("E0313", p.name_tok)
                seen.add(p.name_tok.text)
            if self.top_conflict(fn, "prototype"):
                self.fail_tok("E0302", fn.name_tok)
            self.proto_names.add(fn.name_tok.text)
            return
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
            generic = bool(pr.type_params)
            for fn in program.funcs:
                if (fn.name_tok.text == pr.name_tok.text and
                        not fn.is_extern and not fn.is_export and
                        not fn.is_drop and fn.body is not None):
                    if generic != bool(fn.type_params):
                        continue
                    dfn = fn
                    break
            if dfn is None:
                self.fail_tok("E0359", pr.name_tok,
                              detail="prototype has no matching definition")
            if generic:
                if (len(dfn.type_params) != len(pr.type_params) or
                        not self.typeref_alpha_equal(
                            pr.ret_type, dfn.ret_type, pr.type_params,
                            dfn.type_params) or
                        len(pr.params) != len(dfn.params) or
                        any(not self.typeref_alpha_equal(
                                a.type_ref, b.type_ref, pr.type_params,
                                dfn.type_params)
                            for a, b in zip(pr.params, dfn.params))):
                    self.fail_tok("E0359", pr.name_tok,
                                  detail="prototype does not match definition")
            elif (pr.resolved_ret != dfn.resolved_ret or
                    len(pr.params) != len(dfn.params) or
                    any(a.resolved_type != b.resolved_type
                        for a, b in zip(pr.params, dfn.params))):
                self.fail_tok("E0359", pr.name_tok,
                              detail="prototype does not match definition")
            if not self.prototype_clauses_match(pr, dfn):
                self.fail_tok("E0359", pr.name_tok,
                              detail="prototype contracts do not match definition")
            if pr.is_pub != dfn.is_pub:
                self.fail_tok("E0359", pr.name_tok,
                              detail="prototype visibility does not match definition")

    def global_type_pass(self, program):
        for gd in program.globals:
            self.cur_module = gd.module
            t = self.resolve_type_ref(gd.type_ref, True, False, False)
            gd.typ = t
            if gd.thread_local:
                if t not in ("bool", "i32", "i64", "u32", "u64"):
                    self.fail_tok("E0441", gd.type_ref.start_tok,
                                  detail="@thread_local requires a bool or integer scalar type")
                if self.top_conflict(gd, "other"):
                    self.fail_tok("E0302", gd.name_tok)
                self.globals[gd.name_tok.text] = gd
                continue
            if is_ref_type(t):
                inner = t[1]
                if inner in ("void", "Thread", "buf") or is_ref_type(inner):
                    self.fail_tok("E0358", gd.type_ref.start_tok,
                                  detail="reference global has unsupported target type")
                if self.has_spawn:
                    self.fail_tok("E0358", gd.type_ref.start_tok,
                                  detail="reference globals require a single-threaded program")
            else:
                if t in ("void", "Thread", "buf") or not self.is_send_ty(t):
                    self.fail_tok("E0358", gd.type_ref.start_tok,
                                  detail="global type must be readable and Send")
                if self.type_needs_drop(t) and self.has_spawn:
                    self.fail_tok("E0358", gd.type_ref.start_tok,
                                  detail="drop-managed globals require a single-threaded program")
            if self.top_conflict(gd, "other"):
                self.fail_tok("E0302", gd.name_tok)
            self.globals[gd.name_tok.text] = gd

    def global_ref_setup(self, program):
        order = {id(gd): i for i, gd in enumerate(program.globals)}
        for gd in program.globals:
            self.cur_module = gd.module
            if not is_ref_type(gd.typ):
                continue
            root = gd.init
            while isinstance(root, Group):
                root = root.inner
            if not isinstance(root, Borrow) or not isinstance(root.operand, Var):
                self.fail_pos("E0358", gd.init.pos if gd.init is not None else (gd.name_tok.line, gd.name_tok.col),
                              detail="reference global initializer must borrow a module global")
            op = root.operand
            target = self.globals.get(op.name)
            if target is None:
                self.fail_tok("E0358", op.tok,
                              detail="reference global initializer must borrow a module global")
            self.require_visible_decl(target, op.tok)
            inner = gd.typ[1]
            want_mut = gd.typ[0] == "&mut"
            if order[id(target)] >= order[id(gd)]:
                self.fail_tok("E0358", op.tok,
                              detail="reference global target must be declared earlier")
            if is_ref_type(target.typ) or target.typ != inner:
                self.fail_tok("E0358", op.tok,
                              detail="reference global target type mismatch")
            if getattr(target, "thread_local", False):
                self.fail_tok("E0441", op.tok,
                              detail="reference globals cannot alias thread-local globals")
            if root.is_mut != want_mut:
                self.fail_tok("E0358", root.amp_tok,
                              detail="reference global mutability mismatch")
            if target.ref_borrowed_mut or (want_mut and target.ref_borrowed):
                self.fail_tok("E0358", root.amp_tok,
                              detail="global is already borrowed by a reference global")
            target.ref_borrowed = True
            if want_mut:
                target.ref_borrowed_mut = True
            gd.has_ref_target = True
            gd.ref_target = target
            gd.ref_mut = want_mut
            gd.is_runtime_init = True

    def global_init_pass(self, program):
        old_module = self.cur_module
        for gd in program.globals:
            self.cur_module = gd.module
            scalar_ib = gd.typ in ("bool", "i32", "i64", "u32", "u64")
            use_static = (scalar_ib and not gd.has_ref_target and
                          expr_const_candidate(gd.init, self.globals))
            if gd.thread_local and not use_static:
                self.fail_pos(
                    "E0441",
                    gd.init.pos if gd.init is not None
                    else (gd.name_tok.line, gd.name_tok.col),
                    detail="thread-local global initializer must be a compile-time constant")
            if use_static:
                old_mode = self.const_mode
                old_err = self.const_error
                old_depth = self.const_depth
                old_init = self.in_global_init
                self.const_mode = True
                self.const_error = "E0441" if gd.thread_local else "E0358"
                self.const_depth = 1
                self.in_global_init = True
                try:
                    self.check(gd.init, gd.typ, "E0304")
                    val = self.eval_const_expr(gd.init)
                finally:
                    self.const_mode = old_mode
                    self.const_error = old_err
                    self.const_depth = old_depth
                    self.in_global_init = old_init
                gd.value = val
                gd.is_runtime_init = False
                gd.needs_fini = False
                continue
            self.scopes = [{}]
            self.const_scopes = [{}]
            self.lex_scopes = [[]]
            self.ref_external = {}
            self.moved = {}
            self.borrow_s = {}
            self.borrow_m = {}
            self.marks = []
            self.nll_ctx = None
            self.cur_fn_has_goto = False
            self.nll_collecting_local = False
            self.loop_limits = []
            self.defer_cutoffs = []
            self.defer_loop_watermarks = []
            self.current_fn = None
            self.contract_mode = False
            self.contract_ensures = False
            self.contract_fn = None
            old_init = self.in_global_init
            old_allow = self.allow_global_borrow_init
            self.in_global_init = True
            self.allow_global_borrow_init = (
                gd.ref_target.name_tok.text if gd.has_ref_target else None)
            try:
                self.check(gd.init, gd.typ, "E0304")
            finally:
                self.release_marks(0)
                self.in_global_init = old_init
                self.allow_global_borrow_init = old_allow
            gd.is_runtime_init = True
            gd.needs_fini = self.type_needs_drop(gd.typ)
        self.cur_module = old_module

    def global_dependency_pass(self, program):
        runtime = [gd for gd in program.globals if gd.is_runtime_init]
        for gd in runtime:
            gd.needs_fini = self.type_needs_drop(gd.typ)
        if not runtime:
            self.global_init_order = []
            return
        deps = {gd.name_tok.text: set() for gd in runtime}
        for gd in runtime:
            seen = set()
            offsets = {}
            fn_seen = set()
            saw_spawn = [False]

            def walk_fn(fn):
                if fn is None or fn.body is None or id(fn) in fn_seen:
                    return
                fn_seen.add(id(fn))
                walk_ast_stmt(fn.body, cb)

            def cb(e):
                if isinstance(e, Spawn):
                    saw_spawn[0] = True
                if isinstance(e, Var) and getattr(e, "is_global", False):
                    seen.add(e.name)
                    offsets.setdefault(e.name, e.tok)
                if (isinstance(e, Call) and
                        e.resolved_name not in BUILTIN_SIGS and
                        e.resolved_name is not None and
                        e.resolved_name in self.funcs):
                    walk_fn(self.funcs[e.resolved_name])

            walk_ast_expr(gd.init, cb)
            if saw_spawn[0]:
                self.fail_tok("E0358", gd.name_tok,
                              detail="global initializer cannot spawn threads")
            if gd.name_tok.text in seen:
                tok = offsets.get(gd.name_tok.text, gd.name_tok)
                self.fail_tok("E0358", tok,
                              detail="global initializer cannot reference itself")
            for name in seen:
                dep = self.globals.get(name)
                if dep is not None and dep.is_runtime_init:
                    deps[gd.name_tok.text].add(name)
        order = []
        done = set()
        for gd in program.globals:
            if not gd.is_runtime_init:
                done.add(gd.name_tok.text)
        while len(order) < len(runtime):
            pick = None
            for gd in runtime:
                name = gd.name_tok.text
                if name in done:
                    continue
                if all(d in done for d in deps[name]):
                    pick = gd
                    break
            if pick is None:
                for gd in runtime:
                    if gd.name_tok.text not in done:
                        self.fail_tok(
                            "E0358", gd.name_tok,
                            detail="cyclic global initialization dependency")
                break
            done.add(pick.name_tok.text)
            order.append(pick)
        self.global_init_order = order

    # -- program checking --------------------------------------------------

    # -- traits and constraints -------------------------------------------

    def _marker_explicit(self, ty, want_share, depth):
        pos = False
        neg = False
        impls = getattr(self, "impls", None)
        if impls is None:
            impls = getattr(getattr(self, "program", None), "impls", []) or []
        for impl in impls:
            name = impl.trait_tok.text
            if name not in ("Send", "Share"):
                continue
            bindings = {}
            try:
                if not self.match_impl_target(impl, ty, bindings):
                    continue
            except Exception:
                continue
            ok = True
            for gp in impl.type_params:
                if gp.name not in bindings:
                    ok = False
                    break
                for bname, _btok, _bargs in gp.bounds:
                    if bname not in ("Send", "Share"):
                        ok = False
                        break
                    if not self._effective_marker(
                            bindings[gp.name], bname == "Share",
                            depth + 1, set()):
                        ok = False
                        break
                if not ok:
                    break
            if not ok:
                continue
            if impl.is_negative:
                if name == "Send" or want_share:
                    neg = True
            else:
                if name == "Share" or not want_share:
                    pos = True
        return pos, neg

    def _effective_marker(self, t, want_share, depth=0, seen=None):
        if seen is None:
            seen = set()
        if depth > 512 or t is None:
            return False
        if t in ("bool", "i32", "i64", "u32", "u64", "f32", "f64", "str",
                 "chan", "mutex", "atomic"):
            return True
        if isinstance(t, tuple) and t and t[0] in ("chan", "mutex", "atomic"):
            return True
        if is_fn_type(t):
            return True
        if (t in ("Thread", "void", "buf") or is_ref_type(t) or
                is_slice_type(t) or is_ptr_type(t)):
            return False
        if is_array_type(t):
            return self._effective_marker(t[1], want_share, depth + 1, seen)
        pos, neg = self._marker_explicit(t, want_share, depth)
        if neg:
            return False
        if pos:
            return True
        if is_struct_type(t) or is_enum_type(t):
            if t in seen:
                return True
            seen.add(t)
            try:
                if is_struct_type(t):
                    sd = self.structs.get(t[1])
                    if sd is None:
                        return False
                    return all(self._effective_marker(fd.type_ref.resolved,
                                                      want_share, depth + 1,
                                                      seen)
                               for fd in sd.fields)
                ed = self.enums.get(t[1])
                if ed is None:
                    return False
                return all(self._effective_marker(ptr.resolved, want_share,
                                                  depth + 1, seen)
                           for vd in ed.variants for ptr in vd.payload)
            finally:
                seen.discard(t)
        return False

    def is_send_ty(self, t):
        return self._effective_marker(t, False, 0, set())

    def is_share_ty(self, t):
        return self._effective_marker(t, True, 0, set())

    def _marker_hidden_buf(self, sd, fd):
        """The module that defines a sealed struct may promise Send/Share for
        a buffer it keeps private, because no other code can reach it."""
        tr = fd.type_ref
        return (sd.is_sealed and not fd.is_pub and
                sd.module == self.cur_module and not tr.is_builtin and
                not (tr.is_ref or tr.is_slice or tr.is_ptr or tr.array_len or
                     tr.is_fn) and tr.name == "buf")

    def _marker_generic_state(self, name, want_share):
        """What the marker implementations of a generic type say about all of
        its instances: -1 opted out, 1 opted in when every type argument
        qualifies, 0 nothing."""
        state = 0
        for impl in self.impls:
            mark = impl.trait_tok.text if not impl.is_inherent else None
            if mark not in ("Send", "Share") or impl.target.name != name:
                continue
            if impl.is_negative:
                if mark == "Send" or want_share:
                    return -1
                continue
            if want_share and mark != "Share":
                continue
            args = impl.target.type_args
            plain = all(
                not (a.is_builtin or a.is_ref or a.is_slice or a.is_ptr or
                     a.array_len or a.is_fn or a.type_args) and
                self.generic_param_index(impl.type_params, a.name) >= 0
                for a in args)
            if args and plain and len({a.name for a in args}) == len(args):
                state = 1
        return state

    def _marker_scan_typeref(self, tr, env, impl, depth=0):
        if depth > 48:
            return False
        if tr.is_ref or tr.is_slice:
            return False
        if tr.is_ptr:
            return True
        if tr.array_len:
            b = copy.copy(tr)
            b.array_len = 0
            return self._marker_scan_typeref(b, env, impl, depth + 1)
        if getattr(tr, "is_fn", False):
            return True
        if tr.is_builtin:
            return tr.name != "void"
        nm = tr.name
        if nm in env:
            if env[nm] is tr:
                return True
            return self._marker_scan_typeref(env[nm], env, impl, depth + 1)
        if self.generic_param_index(impl.type_params, nm) >= 0:
            return True
        if nm in ("Thread", "buf"):
            return False
        decl = self.type_templates.get(nm)
        if decl is None:
            decl = self.structs.get(nm)
        if decl is None:
            decl = self.enums.get(nm)
        if decl is None:
            return False
        # Nested explicit negative marker opt-out.
        if (depth > 0 and not tr.type_args and
                (nm in self.structs or nm in self.enums)):
            cty = getattr(decl, "typ", None)
            if cty is None:
                cty = ("struct" if nm in self.structs else "enum", nm)
            pos, neg = self._marker_explicit(
                cty, impl.trait_tok.text == "Share", 0)
            if neg:
                return False
        if depth > 0 and tr.type_args:
            state = self._marker_generic_state(
                nm, impl.trait_tok.text == "Share")
            if state < 0:
                return False
            if state > 0:
                return all(self._marker_scan_typeref(a, env, impl, depth + 1)
                           for a in tr.type_args)
        next_env = dict(env)
        for i, gp in enumerate(decl.type_params):
            if i < len(tr.type_args):
                next_env[gp.name] = tr.type_args[i]
        if hasattr(decl, "fields"):
            for fd in decl.fields:
                if depth == 0 and self._marker_hidden_buf(decl, fd):
                    continue
                if not self._marker_scan_typeref(fd.type_ref, next_env, impl,
                                                 depth + 1):
                    return False
            return True
        for vd in decl.variants:
            for ptr in vd.payload:
                if not self._marker_scan_typeref(ptr, next_env, impl,
                                                 depth + 1):
                    return False
        return True

    def validate_marker_positive(self, impl, want_share):
        if not self._marker_scan_typeref(impl.target, {}, impl, 0):
            self.fail_tok(
                "E0439", impl.trait_tok,
                detail="cannot opt in a type containing references, slices, buf, or Thread")
        for gp in impl.type_params:
            bound_ok = False
            for bname, _btok, _bargs in gp.bounds:
                if want_share:
                    if bname == "Share":
                        bound_ok = True
                elif bname in ("Send", "Share"):
                    bound_ok = True
            if not bound_ok:
                self.fail_tok(
                    "E0439", gp.tok,
                    detail="generic Send/Share impl requires a Send/Share type-parameter bound")

    def trait_lookup(self, name):
        return self.traits.get(name)

    def trait_method_lookup(self, td, name):
        for m in td.methods:
            if m.name_tok.text == name:
                return m
        return None

    def trait_implies(self, from_td, want_name, depth=0):
        if from_td is None or depth > 64:
            return False
        if from_td.name_tok.text == want_name:
            return True
        for st_name, _st_tok, _st_args in from_td.supertraits:
            st = self.traits.get(st_name)
            if st is not None and self.trait_implies(st, want_name,
                                                     depth + 1):
                return True
        return False

    def trait_assoc_direct(self, td, name):
        if td is None:
            return False
        return any(t.text == name for t in td.assoc_types)

    def trait_find_assoc(self, td, name, depth=0):
        if td is None or depth > 64:
            return False
        if self.trait_assoc_direct(td, name):
            return True
        for st_name, _st_tok, _st_args in td.supertraits:
            st = self.traits.get(st_name)
            if st is not None and self.trait_find_assoc(st, name, depth + 1):
                return True
        return False

    def trait_declaring_assoc(self, td, name, depth=0):
        if td is None or depth > 64:
            return None
        if self.trait_assoc_direct(td, name):
            return td
        for st_name, _st_tok, _st_args in td.supertraits:
            st = self.traits.get(st_name)
            found = self.trait_declaring_assoc(st, name, depth + 1)
            if found is not None:
                return found
        return None

    def generic_param_index(self, params, name):
        if params is None:
            return -1
        for i, gp in enumerate(params):
            if gp.name == name:
                return i
        return -1

    def lookup_gp(self, p1, p2, name):
        p1 = p1 if p1 is not None else []
        p2 = p2 if p2 is not None else []
        idx = self.generic_param_index(p1, name)
        if idx >= 0:
            return p1[idx]
        idx = self.generic_param_index(p2, name)
        if idx >= 0:
            return p2[idx]
        return None

    def bind_lookup(self, name):
        for i in range(len(self.tbind) - 1, -1, -1):
            if name in self.tbind[i]:
                gp = self.tbind_gp[i].get(name) if i < len(self.tbind_gp) else None
                return self.tbind[i][name], gp
        return None, None

    def push_bind_dict(self, bindings, params):
        self.tbind.append(dict(bindings))
        self.tbind_gp.append({gp.name: gp for gp in (params or [])})

    def pop_bind(self):
        self.tbind.pop()
        self.tbind_gp.pop()

    def validate_generic_param_bounds(self, params, outer=None,
                                      allow_self=False):
        for gp in params:
            if gp.kind_arity > 0 and gp.bounds:
                self.fail_tok(
                    "E0422", gp.bounds[0][1],
                    detail="bounds on higher-kinded type parameters are unsupported")
            seen = set()
            for bname, btok, bargs in gp.bounds:
                td = self.traits.get(bname)
                if td is None:
                    self.fail_tok("E0362", btok,
                                  detail="unknown trait in bound")
                self.require_visible_decl(td, btok)
                if len(bargs) != len(td.type_params):
                    self.fail_tok("E0421", btok,
                                  detail="wrong number of trait arguments")
                for ai, arg in enumerate(bargs):
                    self.validate_typeref_with_kind(
                        arg, td.type_params[ai], allow_self, params, outer)
                if bname in seen:
                    self.fail_tok("E0362", btok,
                                  detail="duplicate trait bound")
                seen.add(bname)

    def validate_typeref_with_kind(self, tr, expected, allow_self, p1, p2):
        if expected is not None and expected.kind_arity > 0:
            if (tr.is_ref or tr.array_len or tr.is_ptr or tr.is_slice or
                    tr.is_projection):
                self.fail_tok(
                    "E0422", tr.start_tok,
                    detail="higher-kinded type argument must be a type constructor")
            if tr.is_builtin or tr.type_args:
                self.fail_tok(
                    "E0422", tr.token,
                    detail="higher-kinded type argument must be a type constructor")
            gp = self.lookup_gp(p1, p2, tr.name)
            if gp is not None:
                if gp.kind_arity != expected.kind_arity:
                    self.fail_tok("E0422", tr.token,
                                  detail="type constructor kind mismatch")
                return
            tmpl = self.type_templates.get(tr.name)
            if tmpl is not None:
                if len(tmpl.type_params) != expected.kind_arity:
                    self.fail_tok("E0422", tr.token,
                                  detail="type constructor arity mismatch")
                self.require_visible_decl(tmpl, tr.token)
                return
            self.fail_tok(
                "E0422", tr.token,
                detail="higher-kinded type argument must be a type constructor")
        self.validate_typeref_semantics(tr, allow_self, p1, p2, False, False)

    def validate_typeref_semantics(self, tr, allow_self, p1, p2,
                                   allow_ref, allow_void):
        p1 = p1 if p1 is not None else []
        p2 = p2 if p2 is not None else []
        if getattr(tr, "is_fn", False):
            if tr.is_ref:
                if not allow_ref:
                    self.fail_tok("E0327", tr.start_tok)
            for ptr in tr.fn_params:
                self.validate_typeref_semantics(
                    ptr, allow_self, p1, p2, True, False)
            if tr.fn_ret is not None:
                self.validate_typeref_semantics(
                    tr.fn_ret, allow_self, p1, p2, True, True)
            return
        if tr.is_ref:
            if not allow_ref:
                self.fail_tok("E0327", tr.start_tok)
            if tr.array_len:
                self.fail_tok("E0343", tr.start_tok,
                              detail="arrays cannot be the base of a reference type")
        if tr.is_projection:
            if not tr.is_builtin:
                nm = tr.name
                if allow_self and nm == "Self":
                    if tr.type_args:
                        self.fail_tok("E0422", tr.token,
                                      detail="Self cannot take type arguments")
                    if (self.cur_trait is not None and
                            not self.trait_find_assoc(self.cur_trait,
                                                      tr.proj_name)):
                        self.fail_tok("E0420", tr.proj_tok,
                                      detail="unknown associated type")
                    if self.cur_trait is None and self.cur_impl is not None:
                        td = self.cur_impl.resolved_trait
                        if (self.cur_impl.is_inherent or td is None or
                                not self.trait_find_assoc(td, tr.proj_name)):
                            self.fail_tok("E0420", tr.proj_tok,
                                          detail="unknown associated type")
                else:
                    gp = self.lookup_gp(p1, p2, nm)
                    if gp is not None:
                        if gp.kind_arity > 0:
                            if len(tr.type_args) != gp.kind_arity:
                                self.fail_tok(
                                    "E0422", tr.token,
                                    detail="invalid higher-kinded type application")
                        elif tr.type_args:
                            self.fail_tok(
                                "E0422", tr.token,
                                detail="type parameter does not accept type arguments")
                        found = False
                        for bname, _btok, _bargs in gp.bounds:
                            bd = self.traits.get(bname)
                            if (bd is not None and
                                    self.trait_find_assoc(bd, tr.proj_name)):
                                found = True
                                break
                        if not found:
                            self.fail_tok("E0420", tr.proj_tok,
                                          detail="unknown associated type")
                        for a in tr.type_args:
                            self.validate_typeref_semantics(
                                a, allow_self, p1, p2, False, False)
                    elif nm in self.traits:
                        self.fail_tok("E0420", tr.proj_tok,
                                      detail="trait projections are unsupported")
                    elif nm in ("Thread", "buf"):
                        self.fail_tok("E0420", tr.proj_tok,
                                      detail="unknown associated type")
                    else:
                        b = copy.copy(tr)
                        b.is_projection = False
                        b.is_ref = False
                        b.array_len = 0
                        b.is_ptr = False
                        b.is_slice = False
                        self.validate_typeref_semantics(
                            b, allow_self, p1, p2, False, False)
            elif tr.name == "void" and not allow_void:
                self.fail_tok("E0319", tr.token)
        elif not tr.is_builtin:
            nm = tr.name
            gp = self.lookup_gp(p1, p2, nm)
            if allow_self and nm == "Self":
                if tr.type_args:
                    self.fail_tok("E0422", tr.token,
                                  detail="Self cannot take type arguments")
            elif gp is not None:
                if gp.kind_arity > 0:
                    if len(tr.type_args) != gp.kind_arity:
                        self.fail_tok(
                            "E0422", tr.token,
                            detail="invalid higher-kinded type application")
                    for a in tr.type_args:
                        self.validate_typeref_semantics(
                            a, allow_self, p1, p2, False, False)
                elif tr.type_args:
                    self.fail_tok(
                        "E0422", tr.token,
                        detail="type parameter does not accept type arguments")
            elif nm in ("Thread", "buf"):
                if tr.type_args:
                    self.fail_tok("E0342", tr.token)
            elif nm in self.traits:
                self.require_visible_decl(self.traits[nm], tr.token)
                self.fail_tok(
                    "E0366", tr.token,
                    detail="traits cannot be used as value types (trait objects are unsupported)")
            elif nm in self.type_templates:
                tmpl = self.type_templates[nm]
                self.require_visible_decl(tmpl, tr.token)
                if len(tr.type_args) != len(tmpl.type_params):
                    self.fail_tok("E0342", tr.token)
                for ai, a in enumerate(tr.type_args):
                    self.validate_typeref_with_kind(
                        a, tmpl.type_params[ai], allow_self, p1, p2)
            elif nm in self.types:
                if nm in self.structs:
                    self.require_visible_decl(self.structs[nm], tr.token)
                elif nm in self.enums:
                    self.require_visible_decl(self.enums[nm], tr.token)
                if tr.type_args:
                    self.fail_tok("E0342", tr.token)
            else:
                self.fail_tok("E0303", tr.token)
        elif tr.name == "void" and not allow_void:
            self.fail_tok("E0319", tr.token)
        if tr.array_len:
            if tr.is_projection:
                pass
            elif not tr.is_builtin:
                gp = self.lookup_gp(p1, p2, tr.name)
                if not ((allow_self and tr.name == "Self") or
                        (gp is not None and not
                         (gp.kind_arity > 0 and not tr.type_args))):
                    self.fail_tok("E0343", tr.token,
                                  detail="array element type must be Copy scalar or str")
            elif tr.name == "void":
                self.fail_tok("E0319", tr.token)
            elif tr.name not in ("bool", "i32", "i64", "u32", "u64", "f32",
                                 "f64", "str"):
                self.fail_tok("E0343", tr.token,
                              detail="array element type must be Copy scalar or str")
            if tr.array_len == 0 or tr.array_len > 65536:
                self.fail_tok("E0343", tr.token,
                              detail="array length must be 1..65536")

    def build_tpat(self, tr, allow_self, self_pat, param_map, rigid,
                   trait_sub=None, impl_sub=None):
        if tr.is_builtin:
            base = ("builtin", tr.name)
        else:
            nm = tr.name
            if allow_self and nm == "Self":
                if self_pat is None:
                    return None
                base = self_pat
            elif (trait_sub is not None and impl_sub is not None and
                  self.generic_param_index(trait_sub.type_params, nm) >= 0):
                idx = self.generic_param_index(trait_sub.type_params, nm)
                if idx >= len(impl_sub.trait_args) or tr.type_args:
                    return None
                base = self.build_tpat(impl_sub.trait_args[idx], allow_self,
                                       self_pat, param_map, rigid)
                if base is None:
                    return None
            elif nm in param_map:
                base = ("var", param_map[nm], rigid)
            elif nm in ("Thread", "buf"):
                base = ("named", nm, ())
            else:
                if nm not in self.type_templates and nm not in self.types:
                    return None
                args = []
                for a in tr.type_args:
                    ap = self.build_tpat(a, allow_self, self_pat, param_map,
                                         rigid, trait_sub, impl_sub)
                    if ap is None:
                        return None
                    args.append(ap)
                base = ("named", nm, tuple(args))
        if tr.is_ref:
            base = ("ref", tr.ref_mut, base)
        if tr.array_len:
            base = ("array", tr.array_len, base)
        return base

    def resolve_bound_args_current(self, bound, tok):
        bname, _btok, bargs = bound
        td = self.traits.get(bname)
        if td is None:
            self.fail_tok("E0362", tok, detail="unknown trait")
        if len(bargs) != len(td.type_params):
            self.fail_tok("E0421", tok,
                          detail="wrong number of trait arguments")
        out = []
        for i, a in enumerate(bargs):
            out.append(self.resolve_type_arg(a, td.type_params[i], False,
                                             a.start_tok))
        return out

    def resolve_type_arg(self, tr, gp, allow_ref, tok):
        if gp is not None and gp.kind_arity > 0:
            if (tr.is_ref or tr.is_slice or tr.is_ptr or tr.array_len or
                    tr.is_projection or tr.is_builtin or tr.type_args):
                self.fail_tok(
                    "E0422", tr.start_tok,
                    detail="higher-kinded type argument must be a type constructor")
            val, bgp = self.bind_lookup(tr.name)
            if val is not None:
                if (bgp is None or bgp.kind_arity != gp.kind_arity or
                        not (isinstance(val, tuple) and
                             val[0] == "ctor" and val[2] == gp.kind_arity)):
                    self.fail_tok("E0422", tr.token,
                                  detail="type constructor kind mismatch")
                return val
            tmpl = self.type_templates.get(tr.name)
            if tmpl is not None:
                self.require_visible_decl(tmpl, tr.token)
                if len(tmpl.type_params) != gp.kind_arity:
                    self.fail_tok("E0422", tr.token,
                                  detail="type constructor arity mismatch")
                return ("ctor", tr.name, len(tmpl.type_params))
            if tr.name in self.traits:
                self.fail_tok("E0366", tr.token,
                              detail="traits cannot be used as type constructors")
            self.fail_tok(
                "E0422", tr.token,
                detail="higher-kinded type argument must be a type constructor")
        tmp = copy.copy(tr)
        tmp.resolved = None
        ty = self.resolve_type_ref(tmp, allow_ref, False, False)
        if isinstance(ty, tuple) and ty and ty[0] == "ctor":
            self.fail_tok("E0422", tr.token,
                          detail="type constructor requires type arguments")
        return ty

    def check_generic_bounds(self, params, arg_types, type_refs, err_tok):
        if not params:
            return
        self.push_bind_dict({gp.name: arg for gp, arg in
                             zip(params, arg_types)}, params)
        try:
            for i, gp in enumerate(params):
                if i >= len(arg_types):
                    break
                for bound in gp.bounds:
                    bname = bound[0]
                    if type_refs is not None and i < len(type_refs):
                        tok = type_refs[i].start_tok
                    else:
                        tok = err_tok
                    bargs = self.resolve_bound_args_current(bound, tok)
                    self.require_trait_impl(arg_types[i], bname, tok,
                                            trait_args=bargs)
        finally:
            self.pop_bind()

    def require_trait_impl(self, ty, trait_name, tok, emit=True, solve=None,
                           trait_args=None):
        if solve is None:
            solve = []
        if trait_args is None:
            trait_args = []
        if len(solve) >= 64:
            if emit:
                self.fail_tok("E0367", tok,
                              detail="recursive trait constraint")
            return False
        td = self.traits.get(trait_name)
        if td is None:
            if emit:
                self.fail_tok("E0362", tok, detail="unknown trait")
            return False
        if len(td.type_params) != len(trait_args):
            if emit:
                self.fail_tok("E0421", tok,
                              detail="wrong number of trait arguments")
            return False
        if (trait_name in ("Send", "Share", "Copy") and
                getattr(td, "index", 0) == -1):
            marker_ok = (is_copy_value_type(ty) if trait_name == "Copy"
                         else self.is_share_ty(ty) if trait_name == "Share"
                         else self.is_send_ty(ty))
            if not marker_ok and emit:
                self.fail_tok("E0363", tok,
                              detail="type does not implement required trait")
            return marker_ok
        key = (trait_name, ty, tuple(trait_args))
        if key in solve:
            if emit:
                self.fail_tok("E0367", tok,
                              detail="recursive trait constraint")
            return False
        solve.append(key)
        try:
            if td.type_params:
                self.push_bind_dict(
                    {gp.name: trait_args[i]
                     for i, gp in enumerate(td.type_params)},
                    td.type_params)
                try:
                    for i, gp in enumerate(td.type_params):
                        for bound in gp.bounds:
                            bargs = self.resolve_bound_args_current(bound, tok)
                            self.require_trait_impl(
                                trait_args[i], bound[0], tok, emit, solve,
                                bargs)
                finally:
                    self.pop_bind()
            nmatch = 0
            for impl in self.impls:
                if impl.is_inherent or impl.resolved_trait is not td:
                    continue
                if not self.decl_visible(impl):
                    continue
                bindings = {}
                if not self.match_impl_target(impl, ty, bindings):
                    continue
                if not self.impl_trait_args_match(impl, bindings, trait_args):
                    continue
                if not self.impl_bounds_hold(impl, bindings, tok, False,
                                             solve):
                    continue
                nmatch += 1
            if nmatch == 0:
                if emit:
                    self.fail_tok("E0363", tok,
                                  detail="type does not implement required trait")
                return False
            if nmatch > 1:
                if emit:
                    self.fail_tok("E0364", tok,
                                  detail="ambiguous trait implementation")
                return False
            if td.supertraits:
                if td.type_params:
                    self.push_bind_dict(
                        {gp.name: trait_args[i]
                         for i, gp in enumerate(td.type_params)},
                        td.type_params)
                try:
                    for st_name, _st_tok, _st_args in td.supertraits:
                        sb = self.supertrait_bound(td, st_name)
                        sargs = self.resolve_bound_args_current(sb, tok)
                        if not self.require_trait_impl(
                                ty, st_name, tok, emit, solve, sargs):
                            return False
                finally:
                    if td.type_params:
                        self.pop_bind()
            return True
        finally:
            solve.pop()

    def supertrait_bound(self, td, st_name):
        for st in td.supertraits:
            if st[0] == st_name:
                return st
        return (st_name, td.name_tok, [])

    def impl_trait_args_match(self, impl, bindings, req_args):
        td = impl.resolved_trait
        if td is None or len(td.type_params) != len(req_args):
            return False
        if len(impl.trait_args) != len(req_args):
            return False
        if not req_args:
            return True
        if impl.type_params:
            self.push_bind_dict(bindings, impl.type_params)
        try:
            for i, a in enumerate(impl.trait_args):
                got = self.resolve_type_arg(a, td.type_params[i], False,
                                            a.start_tok)
                if got != req_args[i]:
                    return False
        finally:
            if impl.type_params:
                self.pop_bind()
        return True

    def impl_bounds_hold(self, impl, bindings, tok, emit, solve):
        if impl.type_params:
            self.push_bind_dict(bindings, impl.type_params)
        try:
            for gp in impl.type_params:
                for bound in gp.bounds:
                    bargs = self.resolve_bound_args_current(bound, tok)
                    if not self.require_trait_impl(bindings[gp.name],
                                                   bound[0], tok, emit,
                                                   solve, bargs):
                        return False
            return True
        finally:
            if impl.type_params:
                self.pop_bind()

    def match_impl_target(self, impl, ty, bindings, require_all=True):
        impl_names = {gp.name for gp in impl.type_params}

        def match(tr, concrete):
            if tr.is_projection:
                return False
            if tr.is_ref:
                if not (isinstance(concrete, tuple) and
                        concrete[0] in ("&", "&mut")):
                    return False
                if (concrete[0] == "&mut") != tr.ref_mut:
                    return False
                b = copy.copy(tr)
                b.is_ref = False
                return match(b, concrete[1])
            if tr.array_len:
                if not (isinstance(concrete, tuple) and
                        concrete[0] == "array" and
                        concrete[2] == tr.array_len):
                    return False
                b = copy.copy(tr)
                b.array_len = 0
                return match(b, concrete[1])
            if tr.is_builtin:
                return concrete == tr.name
            nm = tr.name
            if nm in impl_names:
                if tr.type_args:
                    return False
                if nm in bindings:
                    return bindings[nm] == concrete
                bindings[nm] = concrete
                return True
            if nm in ("Thread", "buf"):
                return concrete == nm and not tr.type_args
            if nm in self.type_templates:
                tmpl = self.type_templates[nm]
                if len(tr.type_args) != len(tmpl.type_params):
                    return False
                if not tr.type_args and isinstance(concrete, tuple) and \
                        concrete and concrete[0] == "ctor":
                    return concrete[1] == nm
                if not (isinstance(concrete, tuple) and
                        concrete[0] in ("struct", "enum")):
                    return False
                origin = self.type_origins.get(concrete)
                if origin is None or origin[0] != nm:
                    return False
                args = origin[1]
                if len(args) != len(tr.type_args):
                    return False
                return all(match(tr.type_args[i], args[i])
                           for i in range(len(args)))
            if nm in self.types:
                return concrete == self.types[nm] and not tr.type_args
            return False

        if not match(impl.target, ty):
            return False
        if require_all:
            return all(gp.name in bindings for gp in impl.type_params)
        return True

    def impl_targets_overlap(self, a, b):
        if a.resolved_trait is not b.resolved_trait:
            return False
        ma = {gp.name: i for i, gp in enumerate(a.type_params)}
        mb = {gp.name: len(a.type_params) + i
              for i, gp in enumerate(b.type_params)}
        pa = self.build_tpat(a.target, False, None, ma, False)
        pb = self.build_tpat(b.target, False, None, mb, False)
        if pa is None or pb is None:
            return False
        bindings = {}
        if not tpat_unify(pa, pb, bindings):
            return False
        td = a.resolved_trait
        nargs = len(td.type_params) if td is not None else 0
        if len(a.trait_args) != nargs or len(b.trait_args) != nargs:
            return False
        for i in range(nargs):
            ta = self.build_tpat(a.trait_args[i], False, None, ma, False)
            tb = self.build_tpat(b.trait_args[i], False, None, mb, False)
            if ta is None or tb is None:
                return False
            if not tpat_unify(ta, tb, bindings):
                return False
        return True

    def typeref_shape_equal(self, a, b):
        if (a.is_ref != b.is_ref or a.ref_mut != b.ref_mut or
                a.is_slice != b.is_slice or a.is_ptr != b.is_ptr or
                a.ptr_mut != b.ptr_mut or a.array_len != b.array_len or
                a.is_builtin != b.is_builtin or a.name != b.name or
                a.is_projection != b.is_projection or
                a.proj_name != b.proj_name or
                len(a.type_args) != len(b.type_args)):
            return False
        return all(self.typeref_shape_equal(x, y)
                   for x, y in zip(a.type_args, b.type_args))

    @staticmethod
    def method_takes_self_ref(tm):
        """True when a trait method takes its receiver as `&Self`."""
        if not tm.params:
            return False
        tr = tm.params[0].type_ref
        return tr.is_ref and not tr.is_builtin and tr.name == "Self"

    @staticmethod
    def typeref_rewrap(tr, out):
        """Put the `&`, `[]`, `*` or `[N]` written around a type parameter
        back around the type that replaced it."""
        if (out is None or
                not (tr.is_ref or tr.is_slice or tr.is_ptr or tr.array_len)):
            return out
        if (out.is_ref or out.is_slice or out.is_ptr or out.array_len or
                out.is_fn):
            return None
        out = copy.copy(out)
        out.is_ref = tr.is_ref
        out.ref_mut = tr.ref_mut
        out.is_slice = tr.is_slice
        out.is_ptr = tr.is_ptr
        out.ptr_mut = tr.ptr_mut
        out.array_len = tr.array_len
        return out

    def subst_impl_typeref(self, impl, tr, trait_params, depth=0):
        if depth > 32:
            return None
        out = copy.copy(tr)
        out.resolved = None
        out.type_args = []
        out.fn_params = []
        out.fn_ret = None
        if tr.is_projection:
            if (not tr.is_builtin and tr.name == "Self"):
                for at, bty in impl.assoc_bindings:
                    if at.text == tr.proj_name:
                        return self.subst_impl_typeref(
                            impl, bty, trait_params, depth + 1)
                td = impl.resolved_trait
                dt = self.trait_declaring_assoc(td, tr.proj_name)
                if dt is not None and dt is not td:
                    for cand in self.impls:
                        if cand.is_inherent:
                            continue
                        ct = (cand.resolved_trait
                              if cand.resolved_trait is not None
                              else self.traits.get(cand.trait_tok.text))
                        if ct is not dt:
                            continue
                        for at, bty in cand.assoc_bindings:
                            if at.text == tr.proj_name:
                                if self.typeref_shape_equal(cand.target,
                                                            impl.target):
                                    return self.subst_impl_typeref(
                                        cand, bty, None, depth + 1)
                return None
            if tr.type_args:
                out.type_args = []
                for a in tr.type_args:
                    sub = self.subst_impl_typeref(impl, a, trait_params,
                                                  depth + 1)
                    if sub is None:
                        return None
                    out.type_args.append(sub)
            return out
        if not tr.is_builtin:
            if tr.name == "Self" and not tr.type_args:
                return self.typeref_rewrap(
                    tr, self.subst_impl_typeref(impl, impl.target, None,
                                                depth + 1))
            if trait_params is not None:
                for i, gp in enumerate(trait_params):
                    if gp.name == tr.name:
                        if i >= len(impl.trait_args):
                            return None
                        base = self.subst_impl_typeref(
                            impl, impl.trait_args[i], None, depth + 1)
                        if base is None:
                            return None
                        if not tr.type_args:
                            return self.typeref_rewrap(tr, base)
                        if (base.is_builtin or base.is_projection or
                                base.type_args):
                            return None
                        out2 = copy.copy(base)
                        out2.type_args = []
                        for a in tr.type_args:
                            sub = self.subst_impl_typeref(
                                impl, a, trait_params, depth + 1)
                            if sub is None:
                                return None
                            out2.type_args.append(sub)
                        return out2
        if tr.type_args:
            for a in tr.type_args:
                sub = self.subst_impl_typeref(impl, a, trait_params,
                                              depth + 1)
                if sub is None:
                    return None
                out.type_args.append(sub)
        return out

    def bounds_match_subst(self, impl, trait_params, a, b):
        if len(a.bounds) != len(b.bounds):
            return False
        for bname, _t, bargs in a.bounds:
            found = None
            for ob in b.bounds:
                if ob[0] == bname:
                    found = ob
                    break
            if found is None:
                return False
            if len(bargs) != len(found[2]):
                return False
            for x, y in zip(bargs, found[2]):
                sub = self.subst_impl_typeref(impl, x, trait_params)
                if sub is None or not self.typeref_shape_equal(sub, y):
                    return False
        return True

    def match_type_ref(self, impl, tr, concrete, bindings):
        impl_names = {gp.name for gp in impl.type_params}
        if tr.is_ref:
            if not (isinstance(concrete, tuple) and
                    concrete[0] in ("&", "&mut")):
                return False
            if (concrete[0] == "&mut") != tr.ref_mut:
                return False
            b = copy.copy(tr)
            b.is_ref = False
            return self.match_type_ref(impl, b, concrete[1], bindings)
        if tr.array_len:
            if not (isinstance(concrete, tuple) and
                    concrete[0] == "array" and
                    concrete[2] == tr.array_len):
                return False
            b = copy.copy(tr)
            b.array_len = 0
            return self.match_type_ref(impl, b, concrete[1], bindings)
        if tr.is_builtin:
            return concrete == tr.name
        nm = tr.name
        if nm in impl_names:
            if tr.type_args:
                return False
            if nm in bindings:
                return bindings[nm] == concrete
            bindings[nm] = concrete
            return True
        if nm in ("Thread", "buf"):
            return concrete == nm and not tr.type_args
        if nm in self.type_templates:
            tmpl = self.type_templates[nm]
            if len(tr.type_args) != len(tmpl.type_params):
                return False
            if not (isinstance(concrete, tuple) and
                    concrete[0] in ("struct", "enum")):
                return False
            origin = self.type_origins.get(concrete)
            if origin is None or origin[0] != nm:
                return False
            args = origin[1]
            if len(args) != len(tr.type_args):
                return False
            return all(self.match_type_ref(impl, tr.type_args[i], args[i],
                                           bindings)
                       for i in range(len(args)))
        if nm in self.types:
            return concrete == self.types[nm] and not tr.type_args
        return False

    def impl_trait_args_overlap(self, a, b):
        if len(a.trait_args) != len(b.trait_args):
            return False
        ma = {gp.name: i for i, gp in enumerate(a.type_params)}
        mb = {gp.name: len(a.type_params) + i
              for i, gp in enumerate(b.type_params)}
        for ta, tb in zip(a.trait_args, b.trait_args):
            pa = self.build_tpat(ta, False, None, ma, False)
            pb = self.build_tpat(tb, False, None, mb, False)
            if pa is None or pb is None or not tpat_unify(pa, pb, {}):
                return False
        return True

    def impl_method_signature_matches(self, impl, tm, m):
        if (len(tm.params) != len(m.params) or
                len(tm.type_params) != len(m.type_params)):
            return False
        td = impl.resolved_trait
        for i in range(len(tm.type_params)):
            if (tm.type_params[i].kind_arity !=
                    m.type_params[i].kind_arity):
                return False
            if not self.bounds_match_subst(
                    impl, td.type_params if td is not None else None,
                    tm.type_params[i], m.type_params[i]):
                return False
        impl_map = {gp.name: i for i, gp in enumerate(impl.type_params)}
        map_t = dict(impl_map)
        for i, gp in enumerate(tm.type_params):
            map_t[gp.name] = len(impl.type_params) + i
        map_i = dict(impl_map)
        for i, gp in enumerate(m.type_params):
            map_i[gp.name] = len(impl.type_params) + i
        sub_t = self.subst_impl_typeref(
            impl, tm.ret_type, td.type_params if td is not None else None)
        sub_i = self.subst_impl_typeref(impl, m.ret_type, None)
        if sub_t is None or sub_i is None:
            return False
        if not tpat_equal(self.build_tpat(sub_t, False, None, map_t, False),
                          self.build_tpat(sub_i, False, None, map_i, False)):
            return False
        for pt, pi in zip(tm.params, m.params):
            st = self.subst_impl_typeref(
                impl, pt.type_ref, td.type_params if td is not None else None)
            si = self.subst_impl_typeref(impl, pi.type_ref, None)
            if st is None or si is None:
                return False
            a = self.build_tpat(st, False, None, map_t, False)
            b = self.build_tpat(si, False, None, map_i, False)
            if not tpat_equal(a, b):
                return False
        return True

    def symbolic_satisfies_trait(self, outer, arg, bound, tok, depth):
        bname, _btok, bargs_refs = bound
        want = self.traits.get(bname)
        if want is None:
            self.fail_tok("E0362", tok, detail="unknown trait")
        if len(bargs_refs) != len(want.type_params):
            self.fail_tok("E0421", tok,
                          detail="wrong number of trait arguments")
        if depth > 32:
            self.fail_tok("E0367", tok, detail="recursive trait constraint")
        outer_map = {gp.name: i for i, gp in enumerate(outer.type_params)}
        if (not arg.is_builtin and not arg.is_ref and not arg.array_len and
                not arg.type_args and not arg.is_projection and
                arg.name in outer_map):
            gp = outer.type_params[outer_map[arg.name]]
            for ob in gp.bounds:
                have = self.traits.get(ob[0])
                if have is not None and self.trait_implies(have, bname):
                    if len(want.type_params) == 0:
                        return
                    if len(ob[2]) == len(want.type_params) and all(
                            self.typeref_shape_equal(x, y)
                            for x, y in zip(ob[2], bargs_refs)):
                        return
            self.fail_tok("E0363", arg.token,
                          detail="type parameter bound does not imply required trait")
        mentions_outer = self.typeref_mentions_outer(arg, outer.type_params) or \
            any(self.typeref_mentions_outer(x, outer.type_params)
                for x in bargs_refs)
        if not mentions_outer:
            tmp = copy.copy(arg)
            tmp.resolved = None
            tt = self.resolve_type_ref(tmp, False, False, False)
            bargs = [self.resolve_type_arg(x, want.type_params[i], False,
                                           x.start_tok)
                     for i, x in enumerate(bargs_refs)]
            self.require_trait_impl(tt, bname, arg.start_tok,
                                    trait_args=bargs)
            return
        probe = self.build_tpat(arg, False, None, outer_map, True)
        if probe is None:
            self.fail_tok("E0363", arg.start_tok,
                          detail="type does not implement required trait")
        want_pats = []
        for ref in bargs_refs:
            wp = self.build_tpat(ref, False, None, outer_map, True)
            if wp is None:
                self.fail_tok("E0363", arg.start_tok,
                              detail="type does not implement required trait")
            want_pats.append(wp)
        for cand_impl in self.impls:
            if cand_impl.is_inherent or cand_impl.resolved_trait is not want:
                continue
            if not self.decl_visible(cand_impl):
                continue
            cmap = {gp.name: i for i, gp in enumerate(cand_impl.type_params)}
            cpat = self.build_tpat(cand_impl.target, False, None, cmap,
                                   False)
            if cpat is None:
                continue
            bindings = {}
            if not tpat_unify(cpat, probe, bindings):
                continue
            if want.type_params:
                if len(cand_impl.trait_args) != len(want.type_params):
                    continue
                targs_ok = True
                for i, a in enumerate(cand_impl.trait_args):
                    ct = self.build_tpat(a, False, None, cmap, False)
                    if ct is None or not tpat_unify(ct, want_pats[i],
                                                     bindings):
                        targs_ok = False
                        break
                if not targs_ok:
                    continue
            bounds_ok = True
            for pi, gp in enumerate(cand_impl.type_params):
                bpat = bindings.get(pi)
                if bpat is not None:
                    bpat = tpat_deref(bpat, bindings)
                for cb in gp.bounds:
                    if bpat is not None and bpat[0] == "var" and bpat[2]:
                        idx = bpat[1]
                        if idx < 0 or idx >= len(outer.type_params):
                            bounds_ok = False
                            break
                        ogp = outer.type_params[idx]
                        cwt = self.traits.get(cb[0])
                        implied = False
                        for ob in ogp.bounds:
                            have = self.traits.get(ob[0])
                            if (have is None or
                                    not self.trait_implies(have, cb[0])):
                                continue
                            if cwt is None or not cwt.type_params:
                                implied = True
                                break
                            if len(ob[2]) == len(cwt.type_params) and \
                                    len(cb[2]) == len(cwt.type_params):
                                if all(self.typeref_shape_equal(x, y)
                                       for x, y in zip(ob[2], cb[2])):
                                    implied = True
                                    break
                        if not implied:
                            bounds_ok = False
                            break
                    else:
                        bounds_ok = False
                        break
                if not bounds_ok:
                    break
            if bounds_ok:
                return
        self.fail_tok("E0363", arg.start_tok,
                      detail="type does not implement required trait")

    def validate_impl_target_bounds(self, impl, tr, depth):
        if depth > 32:
            self.fail_tok("E0367", tr.start_tok,
                          detail="recursive trait constraint")
        if tr.is_ref or tr.array_len:
            b = copy.copy(tr)
            b.is_ref = False
            b.array_len = 0
            return self.validate_impl_target_bounds(impl, b, depth + 1)
        if tr.is_builtin:
            return
        nm = tr.name
        if any(gp.name == nm for gp in impl.type_params):
            return
        if nm in ("Thread", "buf"):
            return
        if nm in self.type_templates:
            tmpl = self.type_templates[nm]
            for i, gp in enumerate(tmpl.type_params):
                if i >= len(tr.type_args):
                    break
                arg = tr.type_args[i]
                self.validate_impl_target_bounds(impl, arg, depth + 1)
                if gp.kind_arity > 0:
                    continue
                for bound in gp.bounds:
                    self.symbolic_satisfies_trait(impl, arg, bound,
                                                  arg.start_tok, depth + 1)
        elif nm in self.types:
            return
        else:
            self.fail_tok("E0303", tr.token)

    def typeref_mentions_param(self, tr, name):
        if not tr.is_builtin and tr.name == name and not tr.is_projection:
            return True
        return any(self.typeref_mentions_param(a, name)
                   for a in tr.type_args)

    def typeref_mentions_outer(self, tr, params):
        if (not tr.is_builtin and not tr.is_projection and not tr.type_args
                and any(gp.name == tr.name for gp in params)):
            return True
        return any(self.typeref_mentions_outer(a, params)
                   for a in tr.type_args)

    def impl_assoc_lookup(self, impl, name):
        for at, bty in impl.assoc_bindings:
            if at.text == name:
                return bty
        return None

    def current_impl(self):
        if getattr(self, "cur_impl", None) is not None:
            return self.cur_impl
        fn = getattr(self, "current_fn", None)
        if fn is not None and getattr(fn, "is_impl_method", False):
            return fn.impl_decl
        return None

    def resolve_impl_assoc_binding(self, impl, self_ty, impl_bindings,
                                   use_current, assoc, tok):
        bty = self.impl_assoc_lookup(impl, assoc)
        if bty is None:
            self.fail_tok("E0420", tok, detail="unknown associated type")
        if self.assoc_depth > 32:
            self.fail_tok("E0419", tok,
                          detail="recursive associated type binding")
        tmp = copy.deepcopy(bty)
        tmp.resolved = None
        saved_impl = self.cur_impl
        self.cur_impl = impl
        self.assoc_depth += 1
        pushed = False
        try:
            if not use_current:
                self_gp = GenericParam("Self", impl.tok)
                params = [self_gp] + list(impl.type_params)
                bmap = {"Self": self_ty}
                if isinstance(impl_bindings, dict):
                    bmap.update(impl_bindings)
                self.push_bind_dict(bmap, params)
                pushed = True
            return self.resolve_type_ref(tmp, True, False, False)
        finally:
            if pushed:
                self.pop_bind()
            self.assoc_depth -= 1
            self.cur_impl = saved_impl

    def resolve_projection_with_trait(self, ty, decl_trait, req_args, assoc,
                                      tok):
        if decl_trait is None:
            self.fail_tok("E0420", tok, detail="unknown associated type")
        if len(decl_trait.type_params) != len(req_args):
            self.fail_tok("E0421", tok,
                          detail="wrong number of trait arguments")
        matches = []
        for impl in self.impls:
            if impl.is_inherent or impl.resolved_trait is not decl_trait:
                continue
            if self.impl_assoc_lookup(impl, assoc) is None:
                continue
            if not self.decl_visible(impl):
                continue
            bindings = {}
            if not self.match_impl_target(impl, ty, bindings):
                continue
            if not self.impl_trait_args_match(impl, bindings, req_args):
                continue
            if not self.impl_bounds_hold(impl, bindings, tok, False, []):
                continue
            matches.append((impl, bindings))
        if not matches:
            self.fail_tok("E0420", tok,
                          detail="associated type is not implemented for this type")
        if len(matches) > 1:
            self.fail_tok("E0420", tok,
                          detail="ambiguous associated type projection")
        impl, bindings = matches[0]
        return self.resolve_impl_assoc_binding(impl, ty, bindings, False,
                                               assoc, tok)

    def resolve_projection_any(self, base_ty, assoc, tok):
        matches = []
        for impl in self.impls:
            if (impl.is_inherent or impl.resolved_trait is None or
                    self.impl_assoc_lookup(impl, assoc) is None or
                    not self.trait_assoc_direct(impl.resolved_trait, assoc)):
                continue
            if not self.decl_visible(impl):
                continue
            bindings = {}
            if not self.match_impl_target(impl, base_ty, bindings):
                continue
            if not self.impl_bounds_hold(impl, bindings, tok, False, []):
                continue
            matches.append((impl, bindings))
        if not matches:
            self.fail_tok("E0420", tok,
                          detail="associated type is not implemented for this type")
        if len(matches) > 1:
            self.fail_tok("E0420", tok,
                          detail="ambiguous associated type projection")
        impl, bindings = matches[0]
        return self.resolve_impl_assoc_binding(impl, base_ty, bindings, False,
                                               assoc, tok)

    def resolve_projection(self, tr):
        tok = tr.proj_tok
        assoc = tr.proj_name
        if tr.is_builtin:
            b = copy.copy(tr)
            b.is_projection = False
            b.is_ref = False
            b.is_slice = False
            b.is_ptr = False
            b.array_len = 0
            b.resolved = None
            base_ty = self.resolve_type_ref(b, False, False, False)
            return self.resolve_projection_any(base_ty, assoc, tok)
        if tr.name == "Self":
            impl = self.current_impl()
            if impl is None:
                self.fail_tok(
                    "E0420", tok,
                    detail="Self associated type projection outside implementation")
            cur_map = self.tbind[-1] if self.tbind else {}
            self_ty = None
            if "Self" in cur_map:
                self_ty = cur_map["Self"]
                if self.impl_assoc_lookup(impl, assoc) is not None:
                    return self.resolve_impl_assoc_binding(
                        impl, self_ty, None, True, assoc, tok)
            elif impl.target_resolved:
                self_ty = impl.self_typ
                return self.resolve_impl_assoc_binding(
                    impl, self_ty, {}, False, assoc, tok)
            elif not impl.type_params:
                tmp = copy.copy(impl.target)
                tmp.resolved = None
                self_ty = self.resolve_type_ref(tmp, True, False, False)
                if self.impl_assoc_lookup(impl, assoc) is not None:
                    return self.resolve_impl_assoc_binding(
                        impl, self_ty, {}, False, assoc, tok)
            else:
                self.fail_tok(
                    "E0420", tok,
                    detail="associated type projection requires a concrete implementation")
            td = impl.resolved_trait
            dt = self.trait_declaring_assoc(td, assoc)
            if dt is not None and dt is not td:
                if not dt.type_params:
                    return self.resolve_projection_with_trait(
                        self_ty, dt, [], assoc, tok)
                ctargs = []
                if td.type_params:
                    for i, a in enumerate(impl.trait_args):
                        ctargs.append(self.resolve_type_arg(
                            a, td.type_params[i], False, a.start_tok))
                pushed = False
                if td.type_params:
                    self.push_bind_dict(
                        {gp.name: ctargs[i]
                         for i, gp in enumerate(td.type_params)},
                        td.type_params)
                    pushed = True
                try:
                    for stb in td.supertraits:
                        st = self.traits.get(stb[0])
                        if st is dt:
                            sargs = self.resolve_bound_args_current(stb, tok)
                            return self.resolve_projection_with_trait(
                                self_ty, st, sargs, assoc, tok)
                finally:
                    if pushed:
                        self.pop_bind()
            self.fail_tok("E0420", tok, detail="unknown associated type")
        val, gp = self.bind_lookup(tr.name)
        if val is not None:
            if gp is not None and gp.kind_arity > 0 and \
                    len(tr.type_args) == gp.kind_arity:
                b = copy.copy(tr)
                b.is_projection = False
                b.is_ref = False
                b.is_slice = False
                b.is_ptr = False
                b.array_len = 0
                b.resolved = None
                base_ty = self.resolve_type_ref(b, False, False, False)
                return self.resolve_projection_any(base_ty, assoc, tok)
            if gp is None or gp.kind_arity != 0 or tr.type_args:
                self.fail_tok("E0422", tr.token,
                              detail="invalid higher-kinded type application")
            decl_trait = None
            decl_args = []
            ambiguous = False
            for bound in gp.bounds:
                bd = self.traits.get(bound[0])
                if bd is None:
                    continue
                dt = self.trait_declaring_assoc(bd, assoc)
                if dt is None:
                    continue
                targs = self.resolve_bound_args_current(bound, tok)
                if dt is not bd:
                    if dt.type_params:
                        self.fail_tok(
                            "E0420", tok,
                            detail="associated type on a generic supertrait requires an explicit impl")
                    targs = []
                if decl_trait is None:
                    decl_trait = dt
                    decl_args = list(targs)
                elif decl_trait is not dt or decl_args != targs:
                    ambiguous = True
            if ambiguous:
                self.fail_tok("E0420", tok,
                              detail="ambiguous associated type projection")
            if decl_trait is None:
                self.fail_tok("E0420", tok,
                              detail="unknown associated type")
            return self.resolve_projection_with_trait(
                val, decl_trait, decl_args, assoc, tok)
        if tr.array_len:
            b = copy.copy(tr)
            b.is_projection = False
            b.is_ref = False
            b.is_slice = False
            b.is_ptr = False
            b.resolved = None
            base_ty = self.resolve_type_ref(b, False, False, False)
            tr.array_len = 0
        else:
            b = copy.copy(tr)
            b.is_projection = False
            b.is_ref = False
            b.is_slice = False
            b.is_ptr = False
            b.array_len = 0
            b.resolved = None
            base_ty = self.resolve_type_ref(b, False, False, False)
        return self.resolve_projection_any(base_ty, assoc, tok)

    def validate_impl_assoc_bindings(self, impl):
        td = impl.resolved_trait
        if impl.is_inherent:
            if impl.assoc_bindings:
                self.fail_tok(
                    "E0419", impl.assoc_bindings[0][0],
                    detail="inherent impls cannot declare associated types")
            return
        for at in td.assoc_types:
            if not any(bt.text == at.text for bt, _tr in impl.assoc_bindings):
                self.fail_tok("E0419", impl.trait_tok,
                              detail="missing associated type binding")
        for at, bty in impl.assoc_bindings:
            if not self.trait_find_assoc(td, at.text):
                self.fail_tok("E0419", at,
                              detail="associated type does not exist in trait")
            self.validate_typeref_semantics(
                bty, True, impl.type_params, None, True, False)

    def impl_method_receiver_matches(self, impl, m, inherent):
        if not m.params:
            self.fail_tok("E0424" if inherent else "E0365", m.name_tok,
                          detail="impl methods require a leading receiver parameter")
        by_ref = False
        if not inherent:
            td = impl.resolved_trait
            tm = (self.trait_method_lookup(td, m.name_tok.text)
                  if td is not None else None)
            if tm is not None and tm.params:
                p0tr = tm.params[0].type_ref
                trait_self = (not p0tr.is_builtin and p0tr.name == "Self" and
                              not (p0tr.is_ref and p0tr.ref_mut) and
                              not p0tr.array_len and
                              not p0tr.type_args and not p0tr.is_projection)
                if not trait_self:
                    return
                by_ref = p0tr.is_ref
        sub = self.subst_impl_typeref(impl, m.params[0].type_ref, None)
        if sub is None:
            self.fail_tok("E0420", m.params[0].type_ref.start_tok,
                          detail="unknown associated type")
        if by_ref:
            if not sub.is_ref or sub.ref_mut:
                self.fail_tok("E0365", m.name_tok,
                              detail="impl method receiver does not match target")
            sub = copy.copy(sub)
            sub.is_ref = False
        impl_map = {gp.name: i for i, gp in enumerate(impl.type_params)}
        self_pat = self.build_tpat(impl.target, False, None, impl_map, False)
        p0_pat = self.build_tpat(sub, False, None, impl_map, False)
        if self_pat is None or p0_pat is None or not tpat_equal(self_pat,
                                                                p0_pat):
            self.fail_tok(
                "E0424" if inherent else "E0365", m.name_tok,
                detail=("inherent method first parameter must match impl target"
                        if inherent else "impl method receiver does not match target"))

    def trait_impl_structural_pass(self, program):
        self.traits = {}
        for i, td in enumerate(program.traits):
            nm = td.name_tok.text
            if nm in ("Thread", "buf", "Send", "Share", "Copy"):
                self.fail_tok("E0302", td.name_tok)
            if nm in self.traits:
                self.fail_tok("E0302", td.name_tok)
            other_tok = None
            if nm in self.type_templates:
                other_tok = self.type_templates[nm].name_tok
            elif nm in self.structs:
                other_tok = self.structs[nm].name_tok
            elif nm in self.enums:
                other_tok = self.enums[nm].name_tok
            if other_tok is not None:
                self.fail_tok(
                    "E0302",
                    other_tok if other_tok.offset > td.name_tok.offset
                    else td.name_tok)
            self.traits[nm] = td
        for bnm in ("Send", "Share", "Copy"):
            btok = Token("IDENT", bnm, bnm, 0, 0, 0)
            btd = TraitDecl(btok,
                            [("Send", btok, [])] if bnm == "Share" else [],
                            [], btok, -1)
            btd.is_pub = True
            btd.module = None
            self.traits[bnm] = btd
        self.impls = list(program.impls)
        for kind, decl in program.items:
            if kind in ("struct", "enum", "function", "prototype"):
                self.cur_module = decl.module
                self.validate_generic_param_bounds(decl.type_params)
        for td in program.traits:
            self.cur_module = td.module
            self.cur_trait = td
            self.cur_impl = None
            self.validate_generic_param_bounds(td.type_params)
            seen_st = set()
            for bname, btok, bargs in td.supertraits:
                if bname not in self.traits:
                    self.fail_tok("E0362", btok,
                                  detail="unknown supertrait")
                st = self.traits[bname]
                self.require_visible_decl(st, btok)
                if len(bargs) != len(st.type_params):
                    self.fail_tok("E0421", btok,
                                  detail="wrong number of trait arguments")
                for ai, a in enumerate(bargs):
                    self.validate_typeref_with_kind(
                        a, st.type_params[ai], False, td.type_params, None)
                if bname in seen_st:
                    self.fail_tok("E0362", btok,
                                  detail="duplicate supertrait")
                seen_st.add(bname)
            self.cur_trait = None
        state = {}

        def dfs(td):
            state[td.name_tok.text] = 1
            for bname, _btok, _bargs in td.supertraits:
                st = self.traits.get(bname)
                if st is None:
                    continue
                st_state = state.get(bname, 0)
                if st_state == 1:
                    self.fail_tok("E0367", _btok,
                                  detail="recursive trait supertrait constraint")
                if st_state == 0:
                    dfs(st)
            state[td.name_tok.text] = 2

        for td in program.traits:
            if state.get(td.name_tok.text, 0) == 0:
                dfs(td)
        for td in program.traits:
            self.cur_module = td.module
            self.cur_trait = td
            self.cur_impl = None
            seen_methods = set()
            for m in td.methods:
                if m.name_tok.text in seen_methods:
                    self.fail_tok("E0302", m.name_tok)
                seen_methods.add(m.name_tok.text)
                if m.body is not None or m.clauses:
                    self.fail_tok("E0362", m.name_tok,
                                  detail="trait methods must be signature-only declarations")
                self.validate_generic_param_bounds(m.type_params,
                                                   td.type_params, True)
                self.validate_typeref_semantics(
                    m.ret_type, True, td.type_params, m.type_params, True,
                    True)
                if not td.type_params and not m.params:
                    self.fail_tok("E0362", m.name_tok,
                                  detail="trait methods require a leading Self parameter")
                seen_params = set()
                for p in m.params:
                    self.validate_typeref_semantics(
                        p.type_ref, True, td.type_params, m.type_params,
                        True, False)
                    if p.name_tok.text in seen_params:
                        self.fail_tok("E0313", p.name_tok)
                    seen_params.add(p.name_tok.text)
                if not td.type_params:
                    p0 = m.params[0].type_ref
                    if (p0.is_builtin or p0.name != "Self" or
                            (p0.is_ref and p0.ref_mut) or p0.is_slice or
                            p0.is_ptr or p0.array_len or p0.type_args or
                            p0.is_projection):
                        self.fail_tok("E0362", p0.start_tok,
                                      detail="trait method first parameter must have type Self or &Self")
            self.cur_trait = None
        # Impl declarations.
        for impl in program.impls:
            self.cur_module = impl.module
            self.cur_trait = None
            self.cur_impl = impl
            td = None
            if not impl.is_inherent:
                td = self.traits.get(impl.trait_tok.text)
                if td is None:
                    self.fail_tok("E0365", impl.trait_tok,
                                  detail="unknown trait in implementation")
                self.require_visible_decl(td, impl.trait_tok)
                impl.resolved_trait = td
                if len(impl.trait_args) != len(td.type_params):
                    self.fail_tok("E0421", impl.trait_tok,
                                  detail="wrong number of trait arguments")
                for ai, a in enumerate(impl.trait_args):
                    self.validate_typeref_with_kind(
                        a, td.type_params[ai], False, impl.type_params, None)
            else:
                impl.resolved_trait = None
            self.validate_generic_param_bounds(impl.type_params)
            self.validate_typeref_semantics(
                impl.target, False, impl.type_params, None, True, False)
            tg = impl.target
            is_marker_impl = (not impl.is_inherent and
                              impl.trait_tok.text in ("Send", "Share") and
                              getattr(td, "index", 0) == -1)
            if td is not None and td is self.traits["Copy"]:
                self.fail_tok(
                    "E0366", impl.trait_tok,
                    detail="Copy is decided by the type and cannot be implemented")
            if impl.is_negative and not is_marker_impl:
                self.fail_tok(
                    "E0366", impl.trait_tok,
                    detail="negative implementations are only supported for Send/Share")
            if is_marker_impl:
                if impl.methods:
                    self.fail_tok(
                        "E0439", impl.methods[0].name_tok,
                        detail="Send/Share implementations cannot declare methods")
                if (tg.is_builtin or tg.is_ref or tg.is_ptr or tg.array_len or
                        tg.name in ("Thread", "buf") or
                        self.generic_param_index(impl.type_params, tg.name) >= 0 or
                        (tg.name not in self.type_templates and
                         tg.name not in self.structs and
                         tg.name not in self.enums)):
                    self.fail_tok(
                        "E0439", tg.start_tok,
                        detail="Send/Share impl target must be a declared struct or enum")
                if not impl.is_negative:
                    self.validate_marker_positive(
                        impl, impl.trait_tok.text == "Share")
                for prev in program.impls[:impl.index]:
                    if (prev.resolved_trait is td and
                            self.impl_targets_overlap(prev, impl)):
                        self.fail_tok(
                            "E0440", impl.trait_tok,
                            detail="conflicting or overlapping Send/Share implementation")
                continue
            if (not tg.is_builtin and not tg.is_ref and not tg.array_len and
                    not tg.type_args and not tg.is_projection and
                    self.generic_param_index(impl.type_params, tg.name) >= 0):
                self.fail_tok(
                    "E0424" if impl.is_inherent else "E0366", tg.start_tok,
                    detail=("inherent implementation target cannot be a bare type parameter"
                            if impl.is_inherent else
                            "blanket trait implementations for a bare type parameter are unsupported"))
            if not impl.is_inherent:
                for gp in impl.type_params:
                    if gp.kind_arity > 0:
                        self.fail_tok(
                            "E0422", gp.tok,
                            detail="higher-kinded impl type parameters are unsupported")
            for gp in impl.type_params:
                used = self.typeref_mentions_param(impl.target, gp.name)
                if not used:
                    used = any(self.typeref_mentions_param(ta, gp.name)
                               for ta in impl.trait_args)
                if not used:
                    self.fail_tok("E0365", gp.tok,
                                  detail="impl type parameter is not used in target")
            self.validate_impl_assoc_bindings(impl)
            if not impl.is_inherent:
                for ai, gp in enumerate(td.type_params):
                    for bound in gp.bounds:
                        self.symbolic_satisfies_trait(
                            impl, impl.trait_args[ai], bound,
                            impl.trait_args[ai].start_tok, 0)
            seen_methods = set()
            for m in impl.methods:
                if m.name_tok.text in seen_methods:
                    self.fail_tok("E0302", m.name_tok)
                seen_methods.add(m.name_tok.text)
                if m.body is None or m.is_prototype:
                    self.fail_tok("E0424" if impl.is_inherent else "E0365",
                                  m.name_tok,
                                  detail="impl methods must have a body")
                self.validate_generic_param_bounds(m.type_params,
                                                   impl.type_params, True)
                for gp in m.type_params:
                    if (self.generic_param_index(impl.type_params,
                                                 gp.name) >= 0):
                        self.fail_tok("E0302", gp.tok,
                                      detail="duplicate type parameter")
                self.validate_typeref_semantics(
                    m.ret_type, True, impl.type_params, m.type_params,
                    True, True)
                seen_params = set()
                for p in m.params:
                    self.validate_typeref_semantics(
                        p.type_ref, True, impl.type_params, m.type_params,
                        True, False)
                    if p.name_tok.text in seen_params:
                        self.fail_tok("E0313", p.name_tok)
                    seen_params.add(p.name_tok.text)
                self.impl_method_receiver_matches(impl, m, impl.is_inherent)
                if impl.is_inherent:
                    continue
                tm = self.trait_method_lookup(td, m.name_tok.text)
                if tm is None:
                    self.fail_tok("E0365", m.name_tok,
                                  detail="impl method does not exist in trait")
                if not self.impl_method_signature_matches(impl, tm, m):
                    self.fail_tok("E0365", m.name_tok,
                                  detail="impl method signature does not match trait method")
                m.trait_method = tm
            if not impl.is_inherent:
                for tm in td.methods:
                    if not any(m.name_tok.text == tm.name_tok.text
                               for m in impl.methods):
                        self.fail_tok("E0365", impl.trait_tok,
                                      detail="missing required trait method")
            for prev in program.impls[:impl.index]:
                if impl.is_inherent and prev.is_inherent:
                    if not self.impl_targets_overlap(prev, impl):
                        continue
                    for m in impl.methods:
                        for pm in prev.methods:
                            if m.name_tok.text == pm.name_tok.text:
                                self.fail_tok(
                                    "E0423", m.name_tok,
                                    detail="duplicate inherent method across overlapping implementations")
                    continue
                if (not impl.is_inherent and not prev.is_inherent and
                        prev.resolved_trait is td and
                        self.impl_targets_overlap(prev, impl) and
                        self.impl_trait_args_overlap(prev, impl)):
                    if impl.trait_tok.text in ("Send", "Share"):
                        self.fail_tok(
                            "E0440", impl.trait_tok,
                            detail="conflicting or overlapping Send/Share implementation")
                    self.fail_tok("E0364", impl.trait_tok,
                                  detail="conflicting or overlapping trait implementation")
            self.cur_impl = None

    def resolve_impl_trait_args(self, impl, self_ty, impl_bindings):
        args = []
        trait = impl.resolved_trait
        trait_params = list(trait.type_params) if trait is not None else []
        bind = {"Self": self_ty}
        bind.update({gp.name: impl_bindings[gp.name]
                     for gp in impl.type_params})
        self.push_bind_dict(
            bind, [GenericParam("Self", impl.tok)] + trait_params +
            list(impl.type_params))
        try:
            for i, ta in enumerate(impl.trait_args):
                gp = trait_params[i] if i < len(trait_params) else None
                args.append(self.resolve_type_arg(ta, gp, True, ta.start_tok))
        finally:
            self.pop_bind()
        return args

    def instantiate_impl_method(self, impl, tmpl, self_ty, impl_bindings,
                                method_args):
        trait = impl.resolved_trait
        trait_params = list(trait.type_params) if trait is not None else []
        trait_arg_types = self.resolve_impl_trait_args(
            impl, self_ty, impl_bindings)
        combined_params = ([GenericParam("Self", tmpl.name_tok)] +
                           trait_params +
                           list(impl.type_params) + list(tmpl.type_params))
        if impl_bindings is None:
            impl_bindings = {}
        combined_args = ([self_ty] + trait_arg_types +
                         [impl_bindings[gp.name]
                          for gp in impl.type_params] + list(method_args))
        key = (impl.index, tmpl.orig_name_tok.text,
               tuple(_freeze_type(a) for a in combined_args))
        if key in self.impl_method_instances:
            return self.impl_method_instances[key]
        saved_impl = tmpl.impl_decl
        saved_tm = tmpl.trait_method
        tmpl.impl_decl = None
        tmpl.trait_method = None
        try:
            inst = copy.deepcopy(tmpl)
        finally:
            tmpl.impl_decl = saved_impl
            tmpl.trait_method = saved_tm
        inst_name = f"{tmpl.name_tok.text}$g{self.next_inst}"
        self.next_inst += 1
        inst.name_tok = copy.copy(inst.name_tok)
        inst.name_tok.text = inst_name
        inst.orig_name_tok = copy.copy(inst.orig_name_tok)
        inst.type_params = []
        inst.bindings = {gp.name: arg for gp, arg in
                         zip(combined_params, combined_args)}
        inst.bind_gps = combined_params
        inst.is_impl_method = True
        inst.impl_decl = impl
        inst.trait_method = saved_tm
        self.impl_method_instances[key] = inst
        self.funcs[inst_name] = inst
        saved_cur_impl = self.cur_impl
        self.cur_impl = impl
        self.tbind.append(inst.bindings)
        self.tbind_gp.append({gp.name: gp for gp in combined_params})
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
            self.tbind_gp.pop()
            self.cur_impl = saved_cur_impl
        self.pending_fns.append(inst)
        return inst

    def impl_finalize_pass(self):
        for impl in self.impls:
            self.cur_module = impl.module
            self.cur_impl = impl
            if not impl.type_params:
                tmp = copy.copy(impl.target)
                tmp.resolved = None
                ty = self.resolve_type_ref(tmp, True, False, False)
                if ty == "void":
                    self.fail_tok("E0319", impl.target.token)
                impl.self_typ = ty
                impl.target_resolved = True
                impl.target.resolved = ty
                if not impl.is_inherent and impl.trait_tok.text not in ("Send", "Share"):
                    td = impl.resolved_trait
                    targs = [self.resolve_type_arg(
                        a, td.type_params[i], False, a.start_tok)
                        for i, a in enumerate(impl.trait_args)]
                    self.require_trait_impl(
                        ty, td.name_tok.text, impl.trait_tok,
                        trait_args=targs)
                for at, _bty in impl.assoc_bindings:
                    self.resolve_impl_assoc_binding(
                        impl, ty, {}, False, at.text, at)
            elif impl.is_inherent or impl.trait_tok.text not in ("Send", "Share"):
                self.validate_impl_target_bounds(impl, impl.target, 0)
            for mi, m in enumerate(impl.methods):
                m.is_impl_method = True
                m.impl_decl = impl
                if getattr(m, "orig_name_tok", None) is None:
                    m.orig_name_tok = m.name_tok
                m.orig_name_tok = copy.copy(m.orig_name_tok)
                m.name_tok = copy.copy(m.name_tok)
                m.name_tok.text = f"$impl${impl.index}${mi}"
            if not impl.type_params:
                for m in impl.methods:
                    if m.type_params:
                        continue
                    self.instantiate_impl_method(impl, m, impl.self_typ, {}, [])
            self.cur_impl = None

    def impl_method_lookup_name(self, impl, name):
        for m in impl.methods:
            nm = (m.orig_name_tok.text
                  if getattr(m, "orig_name_tok", None) is not None
                  else m.name_tok.text)
            if nm == name:
                return m
        return None

    def synth_method_call(self, e):
        mark_n = len(self.marks)
        r = self.synth(e.receiver)
        if r[0] != "real":
            self.fail_tok("E0365", e.method_tok,
                          detail="method receiver must have a concrete type")
        recv_ty = r[1]
        matches = []
        nstructural = 0
        inherent_structural = 0
        for impl in self.impls:
            if not impl.is_inherent:
                continue
            if not self.decl_visible(impl):
                continue
            im = self.impl_method_lookup_name(impl, e.method_tok.text)
            if im is None:
                continue
            bindings = {}
            if not self.match_impl_target(impl, recv_ty, bindings):
                continue
            inherent_structural += 1
            if not self.impl_bounds_hold(impl, bindings, e.method_tok,
                                         False, []):
                continue
            matches.append((impl, None, im, bindings))
        if len(matches) > 1:
            self.fail_tok("E0423", e.method_tok,
                          detail="ambiguous inherent method dispatch")
        if not matches:
            for impl in self.impls:
                td = impl.resolved_trait
                if impl.is_inherent or td is None:
                    continue
                if not self.decl_visible(impl):
                    continue
                tm = self.trait_method_lookup(td, e.method_tok.text)
                if tm is None:
                    continue
                bindings = {}
                target = recv_ty
                if self.method_takes_self_ref(tm):
                    if not is_ref_type(recv_ty) or recv_ty[0] != "&":
                        continue
                    target = recv_ty[1]
                if not self.match_impl_target(impl, target, bindings):
                    continue
                nstructural += 1
                if not self.impl_bounds_hold(impl, bindings, e.method_tok,
                                             False, []):
                    continue
                im = None
                for m in impl.methods:
                    if m.trait_method is tm:
                        im = m
                        break
                if im is None:
                    continue
                matches.append((impl, tm, im, bindings))
        if not matches:
            if nstructural > 0 or inherent_structural > 0:
                self.fail_tok("E0363", e.method_tok,
                              detail="receiver does not satisfy trait bounds")
            self.fail_tok("E0365", e.method_tok,
                          detail="no trait impl or inherent impl provides this method")
        if len(matches) > 1:
            self.fail_tok("E0364", e.method_tok,
                          detail="ambiguous trait method dispatch")
        impl, tm, im, bindings = matches[0]
        self_ty = (recv_ty[1]
                   if tm is not None and self.method_takes_self_ref(tm)
                   else recv_ty)
        sel_type_params = (im.type_params if tm is None else tm.type_params)
        if len(e.type_args) != len(sel_type_params):
            self.fail_tok("E0342", e.method_tok,
                          detail="wrong number of method type arguments")
        method_args = []
        for tr in e.type_args:
            method_args.append(self.resolve_type_ref(
                tr, False, False, False))
        td = None if impl.is_inherent else impl.resolved_trait
        trait_ids = []
        if td is not None and td.type_params:
            if impl.type_params:
                self.push_bind_dict(bindings, impl.type_params)
            try:
                for i, a in enumerate(impl.trait_args):
                    trait_ids.append(self.resolve_type_arg(
                        a, td.type_params[i], False, a.start_tok))
            finally:
                if impl.type_params:
                    self.pop_bind()
        if impl.type_params:
            self.push_bind_dict(bindings, impl.type_params)
        if td is not None and td.type_params:
            self.push_bind_dict(
                {gp.name: trait_ids[i] for i, gp in enumerate(td.type_params)},
                td.type_params)
        try:
            self.check_generic_bounds(sel_type_params, method_args,
                                      e.type_args, e.method_tok)
        finally:
            if td is not None and td.type_params:
                self.pop_bind()
            if impl.type_params:
                self.pop_bind()
        inst = self.instantiate_impl_method(impl, im, self_ty, bindings,
                                            method_args)
        if len(inst.params) != len(e.args) + 1:
            self.fail_tok("E0305", e.method_tok)
        if inst.params[0].resolved_type != recv_ty:
            self.fail_tok("E0365", e.method_tok,
                          detail="method receiver type mismatch")
        recv = e.receiver
        while isinstance(recv, Group):
            recv = recv.inner
        if is_move_type(recv_ty) and isinstance(recv, Field):
            self.consume_field_value(recv)
        for arg, p in zip(e.args, inst.params[1:]):
            ptype = p.resolved_type
            if is_ref_like_type(ptype):
                self.check_ref_argument(arg, ptype)
            else:
                self.check(arg, ptype, "E0306")
        if not (is_ref_like_type(inst.resolved_ret) or
                self.type_contains_ref(inst.resolved_ret)):
            self.release_marks(mark_n)
        e.resolved_name = inst.name_tok.text
        e.typ = inst.resolved_ret
        return ("real", inst.resolved_ret)

    def check_program(self, program):
        self.program = program
        self.has_spawn = program_has_spawn(program)
        self.global_names = {gd.name_tok.text for gd in program.globals}
        self.item_order = {}
        for item_idx, (_kind, decl) in enumerate(program.items):
            self.item_order[id(decl)] = item_idx
        seen_type_names = set()
        for kind, decl in program.items:
            if kind != "struct" and kind != "enum":
                continue
            if decl.name_tok.text in ("Thread", "buf", "Send", "Share",
                                      "Copy"):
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
        self.drop_attach_pass(program)
        self.trait_impl_structural_pass(program)
        for kind, decl in program.items:
            if kind not in ("struct", "enum") or decl.type_params:
                continue
            self.cur_module = decl.module
            if kind == "struct":
                seen_fields = set()
                if decl.repr_c:
                    self.ffi_ctx += 1
                try:
                    for fd in decl.fields:
                        self.resolve_type_ref(fd.type_ref, True, False, False)
                        if (is_slice_type(fd.type_ref.resolved) and
                                not decl.repr_c):
                            self.fail_tok("E0327", fd.type_ref.start_tok)
                        self.check_type_aggregate_tree(
                            fd.type_ref.resolved, fd.type_ref.token)
                        if decl.repr_c and not is_ffi_safe_type(
                                fd.type_ref.resolved, self.structs):
                            self.fail_tok("E0351", fd.type_ref.start_tok,
                                          detail="repr(c) struct fields must be C-compatible")
                        if fd.name_tok.text in seen_fields:
                            self.fail_tok("E0302", fd.name_tok)
                        seen_fields.add(fd.name_tok.text)
                finally:
                    if decl.repr_c:
                        self.ffi_ctx -= 1
            else:
                seen_variants = set()
                for vd in decl.variants:
                    if vd.name_tok.text in seen_variants:
                        self.fail_tok("E0302", vd.name_tok)
                    seen_variants.add(vd.name_tok.text)
                    for ptr in vd.payload:
                        self.resolve_type_ref(ptr, True, False, False)
                        if is_slice_type(ptr.resolved):
                            self.fail_tok("E0327", ptr.start_tok)
                        self.check_type_aggregate_tree(ptr.resolved, ptr.token)

        self.check_aggregate_cycles()

        # Function signature pass (definitions, externs, and prototypes)
        plain_funcs = []
        for ikind, fn in program.items:
            if ikind == "prototype":
                self.cur_module = fn.module
                self.check_prototype_signature(fn)
                continue
            if ikind != "function":
                continue
            self.cur_module = fn.module
            if fn.type_params and fn.is_drop:
                self.check_generic_drop_signature(fn)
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
                self.ffi_ctx += 1
                try:
                    self.resolve_type_ref(fn.ret_type, True, True, False)
                    ret = fn.ret_type.resolved
                    if ret != "void" and not is_ffi_safe_type(ret, self.structs):
                        self.fail_tok("E0330", fn.ret_type.token)
                    if self.top_conflict(fn, "other"):
                        self.fail_tok("E0302", fn.name_tok)
                    seen = set()
                    for p in fn.params:
                        self.resolve_type_ref(p.type_ref, True, True, False)
                        ptyp = p.type_ref.resolved
                        if ptyp == "void" or not is_ffi_safe_type(ptyp, self.structs):
                            self.fail_tok("E0330", p.type_ref.token)
                        if p.name_tok.text in seen:
                            self.fail_tok("E0313", p.name_tok)
                        seen.add(p.name_tok.text)
                        p.resolved_type = ptyp
                        p.sym = Symbol(p.name_tok.text, ptyp)
                finally:
                    self.ffi_ctx -= 1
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
            self.cur_module = fn.module
            self.require_own_drop(sd, fn.drop_type_tok)
            if sd.drop_fn is not fn:
                self.fail_tok("E0349", fn.drop_type_tok,
                              detail="duplicate drop declaration")

        self.prototype_match_pass(program)
        self.const_pass(program)
        self.impl_finalize_pass()
        self.global_type_pass(program)
        self.global_ref_setup(program)
        self.global_init_pass(program)
        self.check_drop_restrictions()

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
        self.check_drop_restrictions()
        self.global_dependency_pass(program)
        self.exception_effect_pass()

    def scan_expr_effect(self, e, in_cleanup, collect):
        saw = False
        if e is None:
            return True, False
        if isinstance(e, Call):
            target = self.funcs.get(e.resolved_name)
            indirect = (e.indirect_sym is not None or
                        e.indirect_global is not None)
            if indirect and getattr(self.current_fn, "is_export", False):
                indirect = False
            maybe = (indirect or
                     e.name in ("join", "await") or
                     e.resolved_name in ("join", "await"))
            if target is not None and getattr(target, "may_throw", False):
                maybe = True
            if maybe:
                if collect:
                    saw = True
                elif in_cleanup:
                    self.fail_tok(
                        "E0369", e.tok,
                        detail="cannot call a throwing function from a destructor or defer body")
                    return False, saw
            for arg in e.args:
                ok, s = self.scan_expr_effect(arg, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(e, (Group, Unary, Field, Borrow, Cast, TryExpr)):
            if isinstance(e, Group):
                inner = e.inner
            elif isinstance(e, Unary):
                inner = e.operand
            elif isinstance(e, Field):
                inner = e.base
            elif isinstance(e, Borrow):
                inner = e.operand
            elif isinstance(e, Cast):
                inner = e.operand
            else:
                inner = e.operand
            return self.scan_expr_effect(inner, in_cleanup, collect)
        if isinstance(e, Binary):
            ok, s1 = self.scan_expr_effect(e.left, in_cleanup, collect)
            if not ok:
                return False, s1
            ok, s2 = self.scan_expr_effect(e.right, in_cleanup, collect)
            return ok, s1 or s2
        if isinstance(e, StructLit):
            for fi in e.fields:
                ok, s = self.scan_expr_effect(fi.value, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(e, VariantCtor):
            for arg in e.args:
                ok, s = self.scan_expr_effect(arg, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(e, Spawn):
            for arg in e.args:
                ok, s = self.scan_expr_effect(arg, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(e, Index):
            ok, s1 = self.scan_expr_effect(e.base, in_cleanup, collect)
            if not ok:
                return False, s1
            ok, s2 = self.scan_expr_effect(e.idx, in_cleanup, collect)
            return ok, s1 or s2
        if isinstance(e, ArrayLit):
            for item in e.items:
                ok, s = self.scan_expr_effect(item, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(e, MatchExpr):
            ok, saw = self.scan_expr_effect(e.scrutinee, in_cleanup, collect)
            if not ok:
                return False, saw
            for arm in e.arms:
                if arm.guard is not None:
                    ok, s = self.scan_expr_effect(arm.guard, in_cleanup,
                                                  collect)
                    if not ok:
                        return False, saw or s
                    saw = saw or s
                ok, s = self.scan_expr_effect(arm.value, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(e, Lambda):
            return True, False
        if isinstance(e, Interp):
            for pkind, pval, _pspec in e.parts:
                if pkind != "expr":
                    continue
                ok, s = self.scan_expr_effect(pval, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(e, Var):
            target = getattr(e, "cb_target", None)
            if target is not None:
                if getattr(target, "may_throw", False) and not collect:
                    self.fail_tok(
                        "E0369", e.tok,
                        detail="throwing function cannot be used as an FFI callback")
                    return False, saw
            return True, False
        return True, False

    def scan_stmt_effect(self, st, in_cleanup, collect):
        saw = False
        if st is None:
            return True, False
        if isinstance(st, Block):
            for item in st.items:
                ok, s = self.scan_stmt_effect(item, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(st, LocalDecl):
            return self.scan_expr_effect(st.init, in_cleanup, collect)
        if isinstance(st, ConstDecl):
            return self.scan_expr_effect(st.init, in_cleanup, collect)
        if isinstance(st, AssignStmt):
            ok, s1 = self.scan_expr_effect(st.target, in_cleanup, collect)
            if not ok:
                return False, s1
            ok, s2 = self.scan_expr_effect(st.rhs, in_cleanup, collect)
            return ok, s1 or s2
        if isinstance(st, ExprStmt):
            return self.scan_expr_effect(st.expr, in_cleanup, collect)
        if isinstance(st, IfStmt):
            ok, saw = self.scan_expr_effect(st.cond, in_cleanup, collect)
            if not ok:
                return False, saw
            ok, s = self.scan_stmt_effect(st.then_stmt, in_cleanup, collect)
            if not ok:
                return False, saw or s
            saw = saw or s
            ok, s = self.scan_stmt_effect(st.else_stmt, in_cleanup, collect)
            return ok, saw or s
        if isinstance(st, WhileStmt):
            ok, saw = self.scan_expr_effect(st.cond, in_cleanup, collect)
            if not ok:
                return False, saw
            for cl in st.clauses:
                ok, s = self.scan_expr_effect(cl.expr, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            ok, s = self.scan_stmt_effect(st.body, in_cleanup, collect)
            return ok, saw or s
        if isinstance(st, ForStmt):
            ok, saw = self.scan_stmt_effect(st.init, in_cleanup, collect)
            if not ok:
                return False, saw
            ok, s = self.scan_expr_effect(st.cond, in_cleanup, collect)
            if not ok:
                return False, saw or s
            saw = saw or s
            for cl in st.clauses:
                ok, s = self.scan_expr_effect(cl.expr, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            ok, s = self.scan_stmt_effect(st.step, in_cleanup, collect)
            if not ok:
                return False, saw or s
            saw = saw or s
            ok, s = self.scan_stmt_effect(st.body, in_cleanup, collect)
            return ok, saw or s
        if isinstance(st, (LoopStmt, UncheckedStmt)):
            return self.scan_stmt_effect(st.body, in_cleanup, collect)
        if isinstance(st, DoWhileStmt):
            ok, saw = self.scan_stmt_effect(st.body, in_cleanup, collect)
            if not ok:
                return False, saw
            ok, s = self.scan_expr_effect(st.cond, in_cleanup, collect)
            return ok, saw or s
        if isinstance(st, ReturnStmt):
            return self.scan_expr_effect(st.expr, in_cleanup, collect)
        if isinstance(st, MatchStmt):
            ok, saw = self.scan_expr_effect(st.scrutinee, in_cleanup,
                                            collect)
            if not ok:
                return False, saw
            for arm in st.arms:
                if arm.guard is not None:
                    ok, s = self.scan_expr_effect(arm.guard, in_cleanup,
                                                  collect)
                    if not ok:
                        return False, saw or s
                    saw = saw or s
                ok, s = self.scan_stmt_effect(arm.body, in_cleanup, collect)
                if not ok:
                    return False, saw or s
                saw = saw or s
            return True, saw
        if isinstance(st, DeferStmt):
            return self.scan_stmt_effect(st.body, True, collect)
        if isinstance(st, ThrowStmt):
            if collect:
                saw = True
            elif in_cleanup:
                self.fail_tok(
                    "E0357", st.kw_tok,
                    detail="throw cannot transfer control out of a defer body")
                return False, saw
            ok, s = self.scan_expr_effect(st.expr, in_cleanup, collect)
            return ok, saw or s
        if isinstance(st, TryStmt):
            if not collect and in_cleanup:
                self.fail_tok(
                    "E0369", st.kw_tok,
                    detail="try is not allowed in a destructor or defer body")
                return False, False
            ok, s1 = self.scan_stmt_effect(st.body, in_cleanup, collect)
            if not ok:
                return False, s1
            ok, s2 = self.scan_stmt_effect(st.catch_body, in_cleanup,
                                           collect)
            return ok, s1 or s2
        return True, False

    def exception_effect_pass(self):
        seen_ids = set()
        funcs = []
        for fn in list(self.funcs.values()) + list(self.lambda_fns):
            if id(fn) in seen_ids:
                continue
            seen_ids.add(id(fn))
            funcs.append(fn)
        for fn in funcs:
            fn.may_throw = False
        changed = True
        saved_current_fn = self.current_fn
        try:
            while changed:
                changed = False
                for fn in funcs:
                    if (getattr(fn, "type_params", None) or fn.is_extern or
                            fn.body is None or
                            getattr(fn, "is_prototype", False)):
                        continue
                    if fn.may_throw:
                        continue
                    self.current_fn = fn
                    ok, saw = self.scan_stmt_effect(fn.body, False, True)
                    if not ok:
                        return False
                    if saw:
                        if fn.is_drop:
                            self.fail_tok("E0369", fn.name_tok,
                                          detail="destructor body may throw")
                            return False
                        fn.may_throw = True
                        changed = True
            for fn in funcs:
                if (getattr(fn, "type_params", None) or fn.is_extern or
                        fn.body is None or
                        getattr(fn, "is_prototype", False)):
                    continue
                if (getattr(fn, "is_export", False) and
                        getattr(fn, "may_throw", False)):
                    self.fail_tok("E0369", fn.name_tok,
                                  detail="exported FFI function may throw")
                    return False
                self.current_fn = fn
                ok, _saw = self.scan_stmt_effect(fn.body, fn.is_drop, False)
                if not ok:
                    return False
            return True
        finally:
            self.current_fn = saved_current_fn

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
                if not self.decl_visible(cd):
                    self.fail_tok("E0368", e.tok,
                                  detail="module-private declaration is not visible outside its module")
                if not (cd.typ == "bool" or is_int_type(cd.typ)):
                    self.fail_pos("E0333", e.pos)
                return
            if e.name in self.globals:
                gd = self.globals.get(e.name)
                if gd is not None and not self.decl_visible(gd):
                    self.fail_tok("E0368", e.tok,
                                  detail="module-private declaration is not visible outside its module")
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
        saved_module = self.cur_module
        self.cur_module = getattr(fn, "module", self.cur_module)
        if fn.bindings is not None:
            self.tbind.append(fn.bindings)
            self.tbind_gp.append(
                {gp.name: gp for gp in (getattr(fn, "bind_gps", None) or [])})
        try:
            self._check_function_inner(fn)
        finally:
            if fn.bindings is not None:
                self.tbind.pop()
                self.tbind_gp.pop()
            self.cur_module = saved_module

    def _check_function_inner(self, fn):
        self.current_fn = fn
        saved_ffi = self.ffi_ctx
        if getattr(fn, "is_export", False):
            self.ffi_ctx = saved_ffi + 1
        self.loop_depth = 0
        self.loop_labels = []
        self.scopes = [{}]
        self.const_scopes = [{}]
        self.lex_scopes = [[]]
        self.ref_external = {}
        self.slot_scopes = {}
        self.slot_ref_scopes = {}
        self.slot_ref_src = {}
        self.slot_types = {}
        self.active_matches = []
        self.carry = []
        self.moved = {}
        self.borrow_s = {}
        self.borrow_m = {}
        self.marks = []
        saved_nll_ctx = self.nll_ctx
        saved_has_goto = self.cur_fn_has_goto
        saved_nll_collect = self.nll_collecting_local
        self.nll_ctx = None
        self.cur_fn_has_goto = stmt_has_goto_or_label(fn.body)
        self.nll_collecting_local = False
        self.loop_limits = []
        self.goto_limits = []
        self.defer_cutoffs = []
        self.defer_loop_watermarks = []
        self.contract_mode = False
        self.contract_ensures = False
        self.contract_fn = None
        self.unchecked_depth = 0
        fn.result_sym = None
        fn.old_syms = {}
        for p in fn.params:
            self.moved[p.sym.id] = 0
            self.borrow_s[p.sym.id] = 0
            self.borrow_m[p.sym.id] = 0
            self.scopes[0][p.name_tok.text] = p.sym
            self.slot_scopes[p.sym.id] = len(self.scopes)
            self.slot_ref_scopes[p.sym.id] = len(self.scopes)
            self.slot_types[p.sym.id] = p.sym.typ
            if (is_ref_like_type(getattr(p, "resolved_type", None)) or
                    self.type_contains_ref(getattr(p, "resolved_type", None))):
                self.ref_external[p.sym.id] = True
        for cl in fn.clauses:
            self.check_contract_clause(fn, cl, True, cl.kind == "ensures")
        self.prepare_gotos(fn.body)
        goto_mark = len(self.goto_limits)
        try:
            self.check_block_items(fn.body)
        finally:
            del self.goto_limits[goto_mark:]
            self.nll_ctx = saved_nll_ctx
            self.cur_fn_has_goto = saved_has_goto
            self.nll_collecting_local = saved_nll_collect
            self.ffi_ctx = saved_ffi
        if fn.resolved_ret != "void":
            if not guarantees_return(fn.body):
                self.fail_tok("E0312", fn.body.close_tok)

    def carry_enter(self):
        """Code from here on may run again: remember which variables live
        outside it and which borrows began before it."""
        self.carry.append((Symbol.next_id, self.borrow_seq))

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

    def check_block_items(self, block):
        last_use, pinned = nll_scan_block_last_uses(block, self.cur_fn_has_goto)
        saved_ctx = self.nll_ctx
        try:
            for i, item in enumerate(block.items):
                self.nll_ctx = (last_use, pinned, i)
                self.check_block_item(item)
                self.nll_release_after_stmt(i)
        finally:
            self.nll_ctx = saved_ctx

    def check_block(self, block):
        self.push_scope()
        goto_mark = len(self.goto_limits)
        carry_mark = len(self.carry)
        try:
            self.check_block_items(block)
        finally:
            del self.goto_limits[goto_mark:]
            del self.carry[carry_mark:]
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
            then_moved = dict(self.moved)
            self.restore(pre)
            if item.else_stmt is not None:
                self.check_stmt(item.else_stmt)
            else_moved = dict(self.moved)
            self.moved = {
                k: then_moved.get(k, pre[k]) | else_moved.get(k, pre[k])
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
            self.carry_enter()
            mark_n = len(self.marks)
            self.check(item.cond, "bool", "E0307")
            self.release_marks(mark_n)
            self.loop_depth += 1
            self.check_stmt(item.body)
            self.loop_depth -= 1
            self.loop_limits.pop()
            self.carry.pop()
            self.loop_labels.pop()
            self.moved = dict(pre)
        elif isinstance(item, ForStmt):
            self.push_loop_label(item)
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            pre = self.snap()
            self.push_scope()
            self.loop_limits.append(Symbol.next_id)
            self.carry_enter()
            init_mark = len(self.marks)
            if item.init is not None:
                saved_ctx = self.nll_ctx
                self.nll_ctx = None
                try:
                    self.check_local_decl(item.init)
                finally:
                    self.nll_ctx = saved_ctx
            self.release_marks(init_mark)
            # The initializer runs once; its variables live across rounds.
            self.carry.pop()
            self.carry_enter()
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
            self.carry.pop()
            self.pop_scope()
            self.loop_labels.pop()
            self.moved = dict(pre)
        elif isinstance(item, LoopStmt):
            self.push_loop_label(item)
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            pre = self.snap()
            self.loop_limits.append(Symbol.next_id)
            self.carry_enter()
            self.loop_depth += 1
            self.check_stmt(item.body)
            self.loop_depth -= 1
            self.loop_limits.pop()
            self.carry.pop()
            self.loop_labels.pop()
            self.moved = dict(pre)
        elif isinstance(item, DoWhileStmt):
            self.push_loop_label(item)
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
            pre = self.snap()
            self.loop_limits.append(Symbol.next_id)
            self.carry_enter()
            self.loop_depth += 1
            self.check_stmt(item.body)
            self.loop_depth -= 1
            mark_n = len(self.marks)
            self.check(item.cond, "bool", "E0307")
            self.release_marks(mark_n)
            self.loop_limits.pop()
            self.carry.pop()
            self.loop_labels.pop()
            self.moved = dict(pre)
        elif isinstance(item, ThrowStmt):
            if self.defer_cutoffs:
                self.fail_tok(
                    "E0357", item.kw_tok,
                    detail="throw cannot transfer control out of a defer body")
            if self.current_fn is not None and self.current_fn.is_drop:
                self.fail_tok("E0369", item.kw_tok,
                              detail="cannot throw from a destructor")
            err = self.error_type(item.kw_tok)
            self.check(item.expr, err, "E0369")
        elif isinstance(item, TryStmt):
            if self.defer_cutoffs:
                self.fail_tok(
                    "E0357", item.kw_tok,
                    detail="try cannot transfer control out of a defer body")
            if self.current_fn is not None and self.current_fn.is_drop:
                self.fail_tok("E0369", item.kw_tok,
                              detail="try is not allowed in a destructor")
            err = self.error_type(item.kw_tok)
            pre = self.snap()
            self.check_stmt(item.body)
            try_moved = dict(self.moved)
            self.moved = dict(pre)
            self.push_scope()
            sym = Symbol(item.catch_name.text, err)
            item.catch_sym = sym
            self.moved[sym.id] = 0
            self.borrow_s[sym.id] = 0
            self.borrow_m[sym.id] = 0
            self.scopes[-1][item.catch_name.text] = sym
            self.check_stmt(item.catch_body)
            self.pop_scope()
            catch_moved = dict(self.moved)
            self.moved = {
                k: (pre[k] | try_moved.get(k, pre[k]) |
                    catch_moved.get(k, pre[k]))
                for k in pre
            }
        elif isinstance(item, DeferStmt):
            cutoff = Symbol.next_id
            watermark = len(self.loop_labels)
            snap = self.snap()
            saved_ctx = self.nll_ctx
            self.defer_cutoffs.append(cutoff)
            self.defer_loop_watermarks.append(watermark)
            self.nll_ctx = None
            try:
                self.check_stmt(item.body)
            finally:
                self.nll_ctx = saved_ctx
                self.defer_cutoffs.pop()
                self.defer_loop_watermarks.pop()
                self.moved = snap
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
                        origin = self.expr_ref_origin(root)
                        place = (root is not None and
                                 not self.expr_place_has_call(root) and
                                 (isinstance(root, (Var, Field, Index)) or
                                  (isinstance(root, Unary) and root.op == "*")))
                        if isinstance(root, (Borrow, Call, MethodCall)):
                            place = True
                        ok = (place and not getattr(root, "is_global", False) and
                              is_ref_type(getattr(root, "typ", None)) and
                              origin[0] and not origin[1])
                        if not ok:
                            self.fail_pos(
                                "E0408", item.expr.pos,
                                detail="returned reference must derive from a reference parameter")
                    elif is_slice_type(ret):
                        root = item.expr
                        while isinstance(root, Group):
                            root = root.inner
                        ok = isinstance(root, ArrayLit)
                        if isinstance(root, Var):
                            sym, kind = self.lookup_lexical(root.name)
                            ok = (kind == "sym" and
                                  is_slice_type(sym.typ) and
                                  self.ref_external.get(sym.id, False))
                        elif isinstance(root, SliceExpr):
                            base = root.base
                            if isinstance(base, Var):
                                sym, kind = self.lookup_lexical(base.name)
                                ok = (kind == "sym" and
                                      is_slice_type(sym.typ) and
                                      self.ref_external.get(sym.id, False))
                            elif isinstance(base, ArrayLit):
                                ok = True
                        if not ok:
                            self.fail_pos(
                                "E0408", item.expr.pos,
                                detail="returned slice must derive from a slice parameter or slice literal")
                    elif self.type_contains_ref(ret):
                        origin = self.expr_ref_origin(item.expr)
                        if origin[0] and origin[1]:
                            self.fail_pos(
                                "E0408", item.expr.pos,
                                detail="returned value may contain a reference to local storage")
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
            self.unchecked_depth += 1
            try:
                self.check_block(item.body)
            finally:
                self.unchecked_depth -= 1
        elif isinstance(item, ScopeStmt):
            if len(self.thread_scopes) >= 64:
                self.fail_tok("E0205", item.tok,
                              detail="scope nesting limit exceeded")
            self.thread_scopes.append({
                "cutoff": Symbol.next_id,
                "lex": len(self.lex_scopes),
            })
            try:
                self.check_stmt(item.body)
            finally:
                self.thread_scopes.pop()
        elif isinstance(item, SelectStmt):
            self.check_select_stmt(item)
        elif isinstance(item, EmptyStmt):
            pass
        elif isinstance(item, MatchStmt):
            self.check_match(item, item.scrutinee, item.arms, item.kw_tok, False,
                             None)
        elif isinstance(item, LabeledStmt):
            if item.backward_target:
                self.goto_limits.append(Symbol.next_id)
                self.carry_enter()
            self.check_stmt(item.body)
        elif isinstance(item, GotoStmt):
            if self.defer_cutoffs:
                self.fail_tok(
                    "E0357", item.tok,
                    detail="goto is not allowed inside a defer body")
        else:
            raise AssertionError("unknown statement node")

    def check_select_stmt(self, item):
        if not item.arms:
            self.fail_tok("E0372", item.tok,
                          detail="select requires at least one arm")
        seen_default = False
        for arm in item.arms:
            act = arm.action
            if isinstance(act, Var) and act.name == "default":
                if seen_default:
                    self.fail_pos("E0372", act.pos,
                                  detail="duplicate default arm in select")
                seen_default = True
                arm.kind = "default"
                act.typ = "void"
                continue
            if (isinstance(act, Call) and not act.type_args and
                    act.name in ("chan_recv", "chan_send", "chan_closed")):
                wantn = 1 if act.name == "chan_closed" else 2
                if len(act.args) != wantn:
                    self.fail_tok("E0305", act.tok)
                H = self.handle_channel_arg(act.args[0])
                T = handle_payload(H)
                if act.name == "chan_recv":
                    mark_n = len(self.marks)
                    self.check_ref_argument(act.args[1], ("&mut", T))
                    self.release_marks(mark_n)
                    arm.kind = "recv"
                elif act.name == "chan_send":
                    self.check(act.args[1], T, "E0306")
                    arm.kind = "send"
                else:
                    arm.kind = "closed"
                arm.chan_type = H
                arm.payload_type = T
                act.typ = "bool"
                continue
            self.fail_pos(
                "E0372", act.pos,
                detail="select arm must be chan_recv(c, &mut v), chan_send(c, v), chan_closed(c), or default")
        base = dict(self.moved)
        accum = dict(base)
        for arm in item.arms:
            self.moved = dict(base)
            self.check_stmt(arm.body)
            for k in base:
                accum[k] = accum[k] | self.moved.get(k, base[k])
        self.moved = dict(accum)

    def check_stmt(self, stmt):
        if isinstance(stmt, Block):
            self.check_block(stmt)
        elif isinstance(stmt, LocalDecl):
            self.fail_tok("E0204", stmt.type_ref.start_tok)
        else:
            goto_mark = len(self.goto_limits)
            carry_mark = len(self.carry)
            try:
                self.check_block_item(stmt)
            finally:
                del self.goto_limits[goto_mark:]
                del self.carry[carry_mark:]

    def check_local_decl(self, decl):
        self.local_fn_ctx += 1
        try:
            T = self.resolve_type_ref(decl.type_ref, True, False, False)
        finally:
            self.local_fn_ctx -= 1
        scope = self.scopes[-1]
        name = decl.name_tok.text
        if name in scope:
            self.fail_tok("E0302", decl.name_tok)
        prev_collect = self.nll_collecting_local
        self.nll_collecting_local = True
        try:
            self.check(decl.init, T, "E0304")
            external = False
            local_ref_scope = len(self.scopes)
            has_ref = is_ref_like_type(T) or self.type_contains_ref(T)
            if is_ref_type(T):
                root = decl.init
                while isinstance(root, Group):
                    root = root.inner
                if isinstance(root, Borrow):
                    op = root.operand
                    origin = self.expr_ref_origin(root)
                    if not isinstance(op, (Var, Field)):
                        self.fail_pos("E0408", decl.init.pos,
                                      detail="reference initializer has no valid target")
                    if getattr(op, "is_global", False):
                        self.fail_pos("E0408", decl.init.pos,
                                      detail="reference local cannot borrow a global variable")
                    self.promote_borrow_place(root)
                    external = not origin[1]
                    if origin[1]:
                        local_ref_scope = origin[2]
                elif T[0] == "&mut":
                    self.fail_pos("E0402", decl.init.pos,
                                  detail="cannot copy a mutable reference; borrow directly or pass it as a reborrow")
                elif (isinstance(root, (Var, Field, Index)) or
                      (isinstance(root, Unary) and root.op == "*")):
                    origin = self.expr_ref_origin(root)
                    if not origin[0]:
                        self.fail_pos("E0408", decl.init.pos,
                                      detail="reference local initializer must be a borrow expression or a reference variable")
                    external = not origin[1]
                    if origin[1]:
                        local_ref_scope = origin[2] or len(self.scopes)
                else:
                    self.fail_pos("E0408", decl.init.pos,
                                  detail="reference local initializer must be a borrow expression or a reference variable")
            elif is_slice_type(T):
                root = decl.init
                while isinstance(root, Group):
                    root = root.inner
                if isinstance(root, Borrow):
                    op = root.operand
                    sym = None
                    if isinstance(op, Var):
                        sym = op.sym
                    elif isinstance(op, SliceExpr) and op.slice_from_array:
                        sym = op.base_sym
                    if sym is None:
                        self.fail_pos("E0408", decl.init.pos,
                                      detail="slice local initializer must borrow a local fixed array or use a slice literal")
                    self.mark_lexical_borrow(sym.id, root.is_mut)
                    external = False
                elif isinstance(root, ArrayLit):
                    external = True
                elif isinstance(root, SliceExpr):
                    base = root.base
                    if (not isinstance(base, Var) or base.sym is None or
                            not is_slice_type(base.sym.typ)):
                        self.fail_pos("E0408", decl.init.pos,
                                      detail="slice local initializer must derive from a local slice variable")
                    if is_slice_mut_type(base.sym.typ):
                        self.mark_lexical_borrow(base.sym.id, True)
                    external = self.ref_external.get(base.sym.id, False)
                elif isinstance(root, Var):
                    if is_slice_mut_type(T):
                        self.fail_pos("E0402", decl.init.pos,
                                      detail="cannot copy a mutable slice; borrow or slice directly")
                    src, skind = self.lookup_lexical(root.name)
                    if (skind != "sym" or src is None or
                            not is_slice_type(src.typ) or
                            is_slice_mut_type(src.typ)):
                        self.fail_pos("E0408", decl.init.pos,
                                      detail="slice local initializer must be a slice variable")
                    external = self.ref_external.get(src.id, False)
                else:
                    self.fail_pos("E0408", decl.init.pos,
                                  detail="slice local initializer must be a borrow, slice literal, or slice variable")
            elif self.type_contains_ref(T):
                origin = self.expr_ref_origin(decl.init)
                self.promote_stored_refs(decl.init)
                if origin[0] and origin[1]:
                    external = False
                    local_ref_scope = origin[2] or len(self.scopes)
                else:
                    external = True
            sym = Symbol(name, T)
            release_after = self.nll_current_release_after()
            self.nll_finalize_local_borrows(sym.id, release_after, has_ref)
        except BaseException:
            self.nll_clear_pending_borrows()
            raise
        finally:
            self.nll_collecting_local = prev_collect
        decl.sym = sym
        self.moved[sym.id] = 0
        self.borrow_s[sym.id] = 0
        self.borrow_m[sym.id] = 0
        self.slot_scopes[sym.id] = len(self.scopes)
        self.slot_types[sym.id] = T
        self.slot_ref_scopes[sym.id] = local_ref_scope
        if has_ref:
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
            if is_ptr_type(target_type):
                if self.unchecked_depth == 0:
                    self.fail_tok("E0368", stmt.op_tok,
                                  detail="pointer arithmetic requires an unchecked block")
                if stmt.op not in ("+", "-"):
                    self.fail_tok("E0314", stmt.op_tok)
                self.check(rhs, "i64", "E0314")
                return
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

    def ref_slot_takes_local(self, sid, scope):
        """A variable that may hold a reference to local storage of scope
        `scope`. It keeps the mark when it is assigned again, because the
        assignment may not run on every path."""
        self.ref_external[sid] = False
        if self.slot_ref_scopes.get(sid, 0) < scope:
            self.slot_ref_scopes[sid] = scope

    def check_carried_borrow(self, target, rhs):
        """The next round of a loop starts with the values the last one left
        behind, but the checker reads the body once. A variable declared
        outside the loop therefore cannot take a reference whose borrow began
        inside it."""
        if not self.carry:
            return
        outer, first = self.carry[-1]
        holder = self.expr_ref_holder_slot(target)
        if holder is None or holder.id >= outer:
            return
        for sc in self.lex_scopes:
            for sid, _is_mut, _owner, rel, seq in sc:
                if (seq >= first and rel is None and isinstance(sid, int) and
                        sid < outer):
                    self.fail_pos(
                        "E0408", rhs.pos,
                        detail="a reference taken inside a loop cannot be kept for its next round")

    def check_ref_assignment_storage(self, target, target_type, rhs):
        if rhs is None:
            return
        target_ref = is_ref_type(target_type)
        if not (target_ref or self.type_contains_ref(target_type)):
            return
        self.nll_pin_rhs_borrow_owners(rhs)
        prev_collect = self.nll_collecting_local
        self.nll_collecting_local = False
        try:
            self.promote_stored_refs(rhs)
            if target_ref and target_type[0] == "&mut":
                self.consume_mut_ref_value(rhs, rhs.pos)
        finally:
            self.nll_collecting_local = prev_collect
        self.check_carried_borrow(target, rhs)
        origin = self.expr_ref_origin(rhs)
        if origin[0] and origin[1]:
            if isinstance(target, Var):
                sym = target.sym
                if (target.is_global or is_ref_type(target_type) or
                        sym is None):
                    self.fail_pos("E0408", rhs.pos,
                                  detail="cannot store a reference to a local in this target")
                if self.slot_scope_get(sym.id) < origin[2]:
                    self.fail_pos("E0408", rhs.pos,
                                  detail="reference may outlive its target")
                self.ref_slot_takes_local(sym.id, origin[2])
                return
            if isinstance(target, Field):
                base = target.base
                while isinstance(base, Group):
                    base = base.inner
                if (not isinstance(base, Var) or base.sym is None or
                        is_ref_type(base.sym.typ)):
                    self.fail_pos(
                        "E0408", rhs.pos,
                        detail="cannot store a local reference through a reference or outer aggregate")
                if self.slot_scope_get(base.sym.id) < origin[2]:
                    self.fail_pos("E0408", rhs.pos,
                                  detail="reference may outlive its target")
                self.ref_slot_takes_local(base.sym.id, origin[2])
                return
            if isinstance(target, Index):
                base = target.base
                while isinstance(base, Group):
                    base = base.inner
                if (not isinstance(base, Var) or base.sym is None or
                        is_ref_type(base.sym.typ)):
                    self.fail_pos(
                        "E0408", rhs.pos,
                        detail="cannot store a local reference through a reference or outer aggregate")
                if self.slot_scope_get(base.sym.id) < origin[2]:
                    self.fail_pos("E0408", rhs.pos,
                                  detail="reference may outlive its target")
                self.ref_slot_takes_local(base.sym.id, origin[2])
                return
            self.fail_pos(
                "E0408", rhs.pos,
                detail="cannot store a reference to local storage through a reference")
        if origin[0]:
            if isinstance(target, Var):
                return
            if isinstance(target, Field):
                base = target.base
                while isinstance(base, Group):
                    base = base.inner
                if (not isinstance(base, Var) or base.sym is None or
                        is_ref_type(base.sym.typ)):
                    self.fail_pos(
                        "E0408", rhs.pos,
                        detail="cannot store a reference value through a reference")
                return
            if isinstance(target, Index):
                base = target.base
                while isinstance(base, Group):
                    base = base.inner
                if (not isinstance(base, Var) or base.sym is None or
                        is_ref_type(base.sym.typ)):
                    self.fail_pos(
                        "E0408", rhs.pos,
                        detail="cannot store a reference value through a reference")
                return
            self.fail_pos(
                "E0408", rhs.pos,
                detail="cannot store a reference value through a reference")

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
                    self.require_visible_decl(self.consts[target.name], target.tok)
                    self.fail_tok("E0352", target.tok,
                                  detail="cannot assign to constant")
                gd = self.globals.get(target.name)
                if gd is not None:
                    self.require_visible_decl(gd, target.tok)
                    if is_ref_type(gd.typ):
                        self.fail_tok("E0406", target.tok)
                    if gd.ref_borrowed or gd.ref_borrowed_mut:
                        self.fail_tok("E0402", target.tok,
                                      detail="global is borrowed by a reference global")
                    bid = ("global", target.name)
                    if self.borrow_s.get(bid, 0) > 0 or self.borrow_m.get(bid, 0) > 0:
                        self.fail_tok("E0403", target.tok)
                    self.check_assign_rhs(target, gd.typ, rhs, stmt)
                    target.is_global = True
                    target.typ = gd.typ
                    self.check_ref_assignment_storage(target, gd.typ, rhs)
                    return
                if self.in_function_namespace(target.name):
                    self.fail_tok("E0316", target.tok)
                self.fail_tok("E0310", target.tok)
            self.defer_check_ref(sym, target.tok)
            if is_ref_like_type(sym.typ):
                self.fail_tok("E0406", target.tok,
                              detail="cannot assign to a slice binding"
                              if is_slice_type(sym.typ) else None)
            if self.borrow_s.get(sym.id, 0) > 0 or self.borrow_m.get(sym.id, 0) > 0:
                self.fail_tok("E0403", target.tok)
            self.check_assign_rhs(target, sym.typ, rhs, stmt)
            if (self.current_fn is not None and self.current_fn.is_drop and
                    sym is self.current_fn.params[0].sym and
                    self.type_has_drop_fields(sym.typ)):
                self.fail_tok("E0349", target.tok,
                              detail="cannot replace self in a drop body while its fields own destructors")
            target.sym = sym
            target.typ = sym.typ
            self.check_ref_assignment_storage(target, sym.typ, rhs)
            self.moved[sym.id] = 0
            return
        if isinstance(target, Field):
            base = target.base
            while isinstance(base, Group):
                base = base.inner
            root = None
            bty = None
            if not isinstance(base, Var):
                if self.expr_place_has_call(target.base):
                    self.fail_pos("E0408", target.pos,
                                  detail="cannot assign through a returned reference")
                bst = self.synth(target.base)
                if bst[0] != "real" or not is_ref_type(bst[1]):
                    self.fail_tok("E0322", target.field_tok)
                if bst[1][0] == "&":
                    self.fail_pos("E0404", target.pos)
                bty = bst[1]
                struct_tid = bty[1]
                if not is_struct_type(struct_tid):
                    self.fail_tok("E0322", target.field_tok)
                target.base.typ = bty
            else:
                root, kind = self.lookup_lexical(base.name)
                if kind == "const":
                    self.fail_tok("E0352", base.tok,
                                  detail="cannot assign to constant")
                if kind is None:
                    if base.name in self.consts:
                        self.fail_tok("E0352", base.tok,
                                      detail="cannot assign to constant")
                    gd = self.globals.get(base.name)
                    if gd is not None:
                        if gd.ref_borrowed or gd.ref_borrowed_mut:
                            self.fail_tok("E0402", base.tok,
                                          detail="global is borrowed by a reference global")
                        rk = gd.typ
                        if is_ref_type(rk) and rk[0] == "&":
                            self.fail_tok("E0404", target.base.tok)
                        if is_ref_type(rk):
                            struct_tid = rk[1]
                        else:
                            bid = ("global", base.name)
                            if self.borrow_s.get(bid, 0) > 0 or self.borrow_m.get(bid, 0) > 0:
                                self.fail_tok("E0403", target.base.tok)
                            struct_tid = rk
                        if not is_struct_type(struct_tid):
                            self.fail_tok("E0322", target.field_tok)
                        base.is_global = True
                        base.typ = rk
                        base.sym = None
                        sd = self.structs[struct_tid[1]]
                        idx = None
                        for i, fd in enumerate(sd.fields):
                            if fd.name_tok.text == target.field_tok.text:
                                idx = i
                                break
                        if idx is None:
                            self.fail_tok("E0320", target.field_tok)
                        self.require_field_access(sd, idx, True,
                                                  target.field_tok)
                        ftype = sd.fields[idx].type_ref.resolved
                        self.check_assign_rhs(target, ftype, rhs, stmt)
                        target.sym = None
                        target.field_index = idx
                        target.typ = ftype
                        self.check_ref_assignment_storage(target, ftype, rhs)
                        return
                    if self.in_function_namespace(base.name):
                        self.fail_tok("E0316", base.tok)
                    self.fail_tok("E0310", base.tok)
                rk = root.typ
                bty = rk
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
                    if (self.moved.get(root.id, 0) & MOVED_WHOLE) != 0:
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
            self.require_field_access(sd, idx, True, target.field_tok)
            ftype = sd.fields[idx].type_ref.resolved
            self.check_assign_rhs(target, ftype, rhs, stmt)
            target.sym = root
            target.field_index = idx
            target.typ = ftype
            if isinstance(base, Var) and root is not None:
                base.sym = root
                base.typ = root.typ
            self.check_ref_assignment_storage(target, ftype, rhs)
            if (isinstance(base, Var) and root is not None and
                    not getattr(base, "is_global", False) and
                    is_struct_type(root.typ)):
                fbit = (1 << idx) if idx < 16 else MOVED_WHOLE
                self.moved[root.id] = self.moved.get(root.id, 0) & ~fbit
            return
        if isinstance(target, Index):
            base = target.base
            while isinstance(base, Group):
                base = base.inner
            if not isinstance(base, Var):
                self.fail_tok("E0344", target.bracket_tok,
                              detail="index assignment requires an array or slice variable")
            root, kind = self.lookup_lexical(base.name)
            if kind == "const":
                self.fail_tok("E0352", base.tok,
                              detail="cannot assign to constant")
            if kind is None:
                if base.name in self.consts:
                    self.fail_tok("E0352", base.tok,
                                  detail="cannot assign to constant")
                gd = self.globals.get(base.name)
                if gd is not None:
                    if gd.ref_borrowed or gd.ref_borrowed_mut:
                        self.fail_tok("E0402", base.tok,
                                      detail="global is borrowed by a reference global")
                    bid = ("global", base.name)
                    if self.borrow_s.get(bid, 0) > 0 or self.borrow_m.get(bid, 0) > 0:
                        self.fail_tok("E0403", target.bracket_tok)
                    if not is_array_type(gd.typ):
                        self.fail_tok("E0344", target.bracket_tok,
                                      detail="index assignment requires an array variable")
                    self.check(target.idx, "i64", "E0344")
                    elem = gd.typ[1]
                    self.check_assign_rhs(target, elem, rhs, stmt)
                    base.is_global = True
                    base.typ = gd.typ
                    base.sym = None
                    target.sym = None
                    target.array_type = gd.typ
                    target.typ = elem
                    self.check_ref_assignment_storage(target, elem, rhs)
                    return
                if self.in_function_namespace(base.name):
                    self.fail_tok("E0316", base.tok)
                self.fail_tok("E0310", base.tok)
            self.defer_check_ref(root, base.tok)
            if is_slice_type(root.typ):
                if not is_slice_mut_type(root.typ):
                    self.fail_tok("E0404", base.tok,
                                  detail="cannot write through a shared slice")
            elif not is_array_type(root.typ):
                self.fail_tok("E0344", target.bracket_tok,
                              detail="index assignment requires an array or slice variable")
            if self.borrow_s.get(root.id, 0) > 0 or self.borrow_m.get(root.id, 0) > 0:
                self.fail_tok("E0403", base.tok)
            self.check(target.idx, "i64", "E0344")
            elem = root.typ[1]
            self.check_assign_rhs(target, elem, rhs, stmt)
            target.sym = root
            target.array_type = root.typ
            target.typ = elem
            base.sym = root
            base.typ = root.typ
            self.check_ref_assignment_storage(target, elem, rhs)
            return
        if isinstance(target, Unary) and target.op == "*":
            op = target.operand
            if isinstance(op, Var):
                sym, kind = self.lookup_lexical(op.name)
                if kind != "sym":
                    if kind == "const":
                        self.fail_tok("E0329", target.tok)
                    gd = self.globals.get(op.name) if kind is None else None
                    if gd is not None:
                        if gd.ref_borrowed or gd.ref_borrowed_mut:
                            self.fail_tok("E0402", op.tok,
                                          detail="global is borrowed by a reference global")
                        if is_ptr_type(gd.typ):
                            if self.unchecked_depth == 0:
                                self.fail_tok("E0368", target.tok,
                                              detail="raw pointer write requires an unchecked block")
                            if not is_ptr_mut_type(gd.typ):
                                self.fail_tok("E0404", target.tok,
                                              detail="cannot write through *T; use *mut T")
                            base_t = gd.typ[1]
                            self.check_assign_rhs(target, base_t, rhs, stmt)
                            op.is_global = True
                            op.typ = gd.typ
                            op.sym = None
                            target.sym = None
                            target.typ = base_t
                            return
                        if not is_ref_type(gd.typ):
                            self.fail_tok("E0329", target.tok)
                        if gd.typ[0] != "&mut":
                            self.fail_tok("E0404", target.tok)
                        base_t = gd.typ[1]
                        self.check_assign_rhs(target, base_t, rhs, stmt)
                        op.is_global = True
                        op.typ = gd.typ
                        op.sym = None
                        target.sym = None
                        target.typ = base_t
                        self.check_ref_assignment_storage(target, base_t, rhs)
                        return
                    if kind is None and self.in_function_namespace(op.name):
                        self.fail_tok("E0316", op.tok)
                    self.fail_tok("E0310", op.tok)
                self.defer_check_ref(sym, op.tok)
                if is_ptr_type(sym.typ):
                    if self.unchecked_depth == 0:
                        self.fail_tok("E0368", target.tok,
                                      detail="raw pointer write requires an unchecked block")
                    if not is_ptr_mut_type(sym.typ):
                        self.fail_tok("E0404", target.tok,
                                      detail="cannot write through *T; use *mut T")
                    base_t = sym.typ[1]
                    self.check_assign_rhs(target, base_t, rhs, stmt)
                    target.sym = sym
                    target.typ = base_t
                    op.sym = sym
                    op.typ = sym.typ
                    return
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
                self.check_ref_assignment_storage(target, base_t, rhs)
                return
            if self.expr_place_has_call(op):
                self.fail_pos("E0408", target.pos,
                              detail="cannot assign through a returned reference")
            r = self.synth(op)
            if r[0] != "real" or not (is_ref_type(r[1]) or is_ptr_type(r[1])):
                self.fail_tok("E0329", target.tok)
            if is_ptr_type(r[1]):
                if self.unchecked_depth == 0:
                    self.fail_tok("E0368", target.tok,
                                  detail="raw pointer write requires an unchecked block")
                if not is_ptr_mut_type(r[1]):
                    self.fail_tok("E0404", target.tok,
                                  detail="cannot write through *T; use *mut T")
                base_t = r[1][1]
                self.check_assign_rhs(target, base_t, rhs, stmt)
                op.typ = r[1]
                target.sym = None
                target.typ = base_t
                return
            if r[1][0] == "&":
                self.fail_tok("E0404", target.tok)
            base_t = r[1][1]
            self.check_assign_rhs(target, base_t, rhs, stmt)
            target.sym = None
            target.typ = base_t
            self.check_ref_assignment_storage(target, base_t, rhs)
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

    def match_binds_drop_payload(self, scrut_ty, arms):
        if not is_enum_type(scrut_ty) or not self.type_needs_drop(scrut_ty):
            return False
        payloads = {vd.name_tok.text: vd.payload
                    for vd in self.enums[scrut_ty[1]].variants}
        return any(
            arm.pattern.kind == "enum" and arm.pattern.bind_toks and
            any(self.type_needs_drop(ptr.resolved)
                for ptr in payloads.get(arm.pattern.variant_tok.text, ()))
            for arm in arms)

    def match_peeks_through_ref(self, scrut, scrut_ty, arms):
        """Reading an enum through a reference copies it, so a match may do
        that as long as no arm would take a non-Copy payload away from the
        owner."""
        if not is_enum_type(scrut_ty):
            return False
        while isinstance(scrut, Group):
            scrut = scrut.inner
        if not ((isinstance(scrut, Unary) and scrut.op == "*" and
                 is_ref_type(getattr(scrut.operand, "typ", None))) or
                (isinstance(scrut, Field) and
                 self.borrow_path_ref_base(scrut) is not None)):
            return False
        payloads = {vd.name_tok.text: vd.payload
                    for vd in self.enums[scrut_ty[1]].variants}
        for arm in arms:
            if arm.pattern.kind != "enum" or not arm.pattern.bind_toks:
                continue
            for ptr in payloads.get(arm.pattern.variant_tok.text, ()):
                if (not is_copy_value_type(ptr.resolved) or
                        self.type_contains_mut_ref(ptr.resolved)):
                    return False
        return True

    def suspend_borrows(self, entries):
        """Lift borrows while an arm that binds no reference runs: nothing in
        it can reach the scrutinee any more."""
        for sid, is_mut, _seq in entries:
            (self.borrow_m if is_mut else self.borrow_s)[sid] -= 1

    def resume_borrows(self, entries):
        for sid, is_mut, _seq in entries:
            (self.borrow_m if is_mut else self.borrow_s)[sid] += 1

    def check_match(self, node, scrut, arms, kw_tok, is_expr, want):
        """Check a match; the borrows of a temporary scrutinee last as long as
        its arms (statement) or its value (expression)."""
        active = {"sid": None, "scrut": scrut, "held": [],
                  "depth": len(self.lex_scopes) - 1}
        try:
            return self.check_match_inner(node, scrut, arms, kw_tok, is_expr,
                                          want, active)
        finally:
            if active in self.active_matches:
                self.active_matches.remove(active)
            self.suspend_borrows(active["held"])
            active["held"] = []

    def check_match_inner(self, node, scrut, arms, kw_tok, is_expr, want,
                          active):
        scrut_mark = len(self.marks)
        owned = False
        if is_expr and want == "void":
            self.fail_tok("E0356", kw_tok,
                          detail="match expression cannot have type void")
        local_sym = None
        scrut_ty = None
        node.owned_sym = None
        if isinstance(scrut, Var):
            sym = self.lookup_value(scrut.name)
            if sym is not None and self.match_binds_drop_payload(
                    sym.typ, arms):
                # Binding a drop-managed payload takes ownership.
                sym = None
            if sym is not None:
                self.defer_check_ref(sym, scrut.tok)
                if is_move_type(sym.typ) and self.moved.get(sym.id, 0) != 0:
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
            # The match, not the dereference, decides whether `*r` is a move.
            outer = self.scrutinee
            self.scrutinee = scrut
            while isinstance(self.scrutinee, Group):
                self.scrutinee = self.scrutinee.inner
            deref = self.scrutinee
            r = self.synth(scrut)
            self.scrutinee = outer
            if r[0] in ("lit", "untyped"):
                self.check(scrut, "i32", "E0326")
                scrut_ty = "i32"
            elif r[0] in ("flit", "ufloat"):
                self.fail_pos(
                    "E0326", scrut.pos,
                    detail="match scrutinee must be an enum, bool, or integer")
            else:
                scrut_ty = r[1]
                peek = self.match_peeks_through_ref(scrut, scrut_ty, arms)
                owned = not peek
                if not peek:
                    if (isinstance(deref, Unary) and deref.op == "*" and
                            is_move_type(scrut_ty)):
                        self.fail_tok("E0407", deref.tok)
                    self.consume_expr_value(scrut)
                inner = scrut
                while isinstance(inner, Group):
                    inner = inner.inner
                if (isinstance(inner, Var) and is_move_type(scrut_ty) and
                        getattr(inner, "is_global", False)):
                    self.fail_pos("E0401", inner.pos,
                                  detail="cannot move out of a global variable")
            if not self.is_match_scrut_type(scrut_ty):
                self.fail_pos("E0326", scrut.pos)
            if owned and self.type_needs_drop(scrut_ty):
                node.owned_sym = Symbol("", scrut_ty)
            if not self.type_contains_ref(scrut_ty):
                self.release_marks(scrut_mark)
        scrut_sid = (local_sym if local_sym is not None else
                     node.owned_sym if node.owned_sym is not None else
                     Symbol("", scrut_ty)).id
        scrut_borrows = self.marks[scrut_mark:] if local_sym is None else []
        if local_sym is None and not is_expr:
            # The arms read a temporary scrutinee, so what it borrows stays
            # borrowed until the match ends.
            active["sid"] = scrut_sid
            active["held"] = scrut_borrows
            del self.marks[scrut_mark:]
            self.active_matches.append(active)
        if self.type_contains_ref(scrut_ty):
            if local_sym is not None:
                local = not self.ref_external.get(local_sym.id, False)
                rs = self.slot_ref_scope_get(local_sym.id) if local else 0
                scr_orig = (True, local, rs if rs else len(self.scopes))
            else:
                o = self.expr_ref_origin(scrut)
                if not o[0]:
                    scr_orig = (True, True, len(self.scopes))
                else:
                    scr_orig = o
        else:
            scr_orig = (False, False, 0)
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
        stash = []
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
                for bi, btok in enumerate(pat.bind_toks):
                    if (not owned and
                            self.type_contains_mut_ref(vd.payload[bi].resolved)):
                        self.fail_tok(
                            "E0402", btok,
                            detail="cannot bind a mutable reference through a shared match scrutinee")
                if not guarded:
                    cov["seen"][vi] = True
            self.push_scope()
            mark_n = len(self.marks)
            binds_ref = False
            if pat.kind == "enum":
                vd = cov["ed"].variants[pat.variant_index]
                for bi, btok in enumerate(pat.bind_toks):
                    if btok.text in self.scopes[-1]:
                        self.fail_tok("E0302", btok)
                    btyp = vd.payload[bi].resolved
                    bsym = Symbol(btok.text, btyp)
                    self.moved[bsym.id] = 0
                    self.borrow_s[bsym.id] = 0
                    self.borrow_m[bsym.id] = 0
                    self.slot_scopes[bsym.id] = len(self.scopes)
                    self.slot_types[bsym.id] = btyp
                    local = (not scr_orig[0]) or scr_orig[1]
                    rs = scr_orig[2] if local and scr_orig[2] else len(self.scopes)
                    self.slot_ref_scopes[bsym.id] = rs
                    if self.type_contains_ref(btyp):
                        self.ref_external[bsym.id] = not local
                        self.slot_ref_src[bsym.id] = scrut_sid
                        binds_ref = True
                    self.scopes[-1][btok.text] = bsym
                    pat.bind_syms.append(bsym)
            if arm.guard is not None:
                self.check(arm.guard, "bool", "E0307")
                for bsym in pat.bind_syms:
                    if self.moved.get(bsym.id, 0) != 0:
                        self.fail_pos(
                            "E0401", arm.guard.pos,
                            detail="cannot move a pattern binding in a match guard")
                for k in pre:
                    pre[k] |= self.moved.get(k, 0)
                self.release_marks(mark_n)
            lifted = [] if binds_ref else list(
                scrut_borrows if is_expr else active["held"])
            self.suspend_borrows(lifted)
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
            self.resume_borrows(lifted)
            if (is_expr and
                    self.type_contains_ref(getattr(arm.value, "typ", None))):
                # The arms are alternatives, so they do not conflict with each
                # other, but the borrows of an arm that yields a reference
                # last while the match result is in use.
                stash.extend(self.marks[mark_n:])
            self.release_marks(mark_n)
            self.pop_scope()
            for k in pre:
                accum[k] = accum[k] | self.moved.get(k, pre[k])
        if is_expr:
            if self.type_contains_ref(rty):
                for sid, is_mut, _seq in stash:
                    self.mark_borrow(sid, is_mut)
            else:
                self.release_marks(scrut_mark)
        if local_sym is not None:
            self.borrow_s[local_sym.id] -= 1
        if not cov_complete():
            self.fail_tok("E0325", kw_tok)
        self.moved = accum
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

    def result_like_type(self, t):
        if not is_enum_type(t):
            return None
        origin = self.type_origins.get(t)
        name = origin[0] if origin is not None else t[1]
        ed = self.enums.get(t[1])
        if ed is None or len(ed.variants) != 2:
            return None
        v0 = ed.variants[0]
        v1 = ed.variants[1]
        if name == "Option":
            if (v0.name_tok.text == "None" and len(v0.payload) == 0 and
                    v1.name_tok.text == "Some" and len(v1.payload) == 1):
                return ("option", v1.payload[0].resolved)
            return None
        if name == "Error" and origin is None:
            return None
        if len(v0.payload) != 1 or len(v1.payload) != 1:
            return None
        return ("result", v0.payload[0].resolved, v1.payload[0].resolved)

    def find_from_conversion(self, from_t, to_t, tok):
        td = self.traits.get("From")
        if (td is None or len(td.type_params) != 1 or
                not self.decl_visible(td)):
            self.fail_tok(
                "E0409", tok,
                detail="prelude From[E] conversion trait is unavailable")
        tm = self.trait_method_lookup(td, "from")
        if tm is None or len(tm.params) != 1 or tm.type_params:
            self.fail_tok(
                "E0409", tok,
                detail="prelude From trait has an invalid method signature")
        found = None
        for impl in self.impls:
            if impl.resolved_trait is not td or not self.decl_visible(impl):
                continue
            if len(impl.trait_args) != 1:
                continue
            bindings = {}
            if not self.match_impl_target(impl, to_t, bindings,
                                          require_all=False):
                continue
            if not self.match_type_ref(impl, impl.trait_args[0], from_t,
                                       bindings):
                continue
            if any(gp.name not in bindings for gp in impl.type_params):
                continue
            if not self.impl_bounds_hold(impl, bindings, tok, False, []):
                continue
            im = None
            for m in impl.methods:
                if m.trait_method is tm:
                    im = m
                    break
            if im is None:
                continue
            if found is not None:
                self.fail_tok("E0409", tok,
                              detail="ambiguous From error conversion")
            found = (impl, im, bindings)
        if found is None:
            self.fail_tok(
                "E0409", tok,
                detail="no From conversion between the operand and return error types")
        impl, im, bindings = found
        inst = self.instantiate_impl_method(impl, im, to_t, bindings, [])
        if (len(inst.params) != 1 or
                inst.params[0].resolved_type != from_t or
                inst.resolved_ret != to_t):
            self.fail_tok(
                "E0409", tok,
                detail="From conversion method must convert the operand error type to the return error type")
        return inst

    def lambda_collect_captures(self, body, param_names):
        locals_ = list(param_names)
        marks = []
        caps = []
        cap_ids = set()

        def declare(name):
            locals_.append(name)

        def push():
            marks.append(len(locals_))

        def pop():
            del locals_[marks.pop():]

        def capture_var(tok, name):
            if name in locals_:
                return
            obj, kind = self.lookup_lexical(name)
            if kind == "const":
                self.fail_tok(
                    "E0411", tok,
                    detail="lambda cannot capture a block-scoped constant")
            if kind != "sym":
                return
            if not is_capture_ok(obj.typ):
                self.fail_tok(
                    "E0411", tok,
                    detail="lambda capture requires a Copy scalar, str, handle, or function value")
            if obj.id in cap_ids:
                return
            cap_ids.add(obj.id)
            caps.append((obj, tok))

        def walk_expr(x):
            if x is None:
                return
            if isinstance(x, Var):
                capture_var(x.tok, x.name)
            elif isinstance(x, Call):
                capture_var(x.tok, x.name)
                for a in x.args:
                    walk_expr(a)
            elif isinstance(x, Binary):
                walk_expr(x.left)
                walk_expr(x.right)
            elif isinstance(x, (Unary, Cast, Borrow, TryExpr)):
                walk_expr(x.operand)
            elif isinstance(x, Group):
                walk_expr(x.inner)
            elif isinstance(x, Field):
                walk_expr(x.base)
            elif isinstance(x, Index):
                walk_expr(x.base)
                walk_expr(x.idx)
            elif isinstance(x, SliceExpr):
                walk_expr(x.base)
                walk_expr(x.lo)
                walk_expr(x.hi)
            elif isinstance(x, ArrayLit):
                for it in x.items:
                    walk_expr(it)
            elif isinstance(x, StructLit):
                for fi in x.fields:
                    walk_expr(fi.value)
            elif isinstance(x, VariantCtor):
                for a in x.args:
                    walk_expr(a)
            elif isinstance(x, Spawn):
                for a in x.args:
                    walk_expr(a)
            elif isinstance(x, MethodCall):
                walk_expr(x.receiver)
                for a in x.args:
                    walk_expr(a)
            elif isinstance(x, Interp):
                for pkind, pval, _ps in x.parts:
                    if pkind == "expr":
                        walk_expr(pval)
            elif isinstance(x, MatchExpr):
                walk_expr(x.scrutinee)
                walk_arms(x.arms)
            elif isinstance(x, Lambda):
                push()
                try:
                    for p in x.params:
                        declare(p.name_tok.text)
                    walk_stmt(x.body)
                finally:
                    pop()

        def walk_arms(arms):
            for arm in arms:
                push()
                try:
                    for bt in arm.pattern.bind_toks:
                        declare(bt.text)
                    if arm.guard is not None:
                        walk_expr(arm.guard)
                    if arm.body is not None:
                        walk_stmt(arm.body)
                    if arm.value is not None:
                        walk_expr(arm.value)
                finally:
                    pop()

        def walk_stmt(st):
            if st is None:
                return
            if isinstance(st, Block):
                push()
                try:
                    for it in st.items:
                        walk_stmt(it)
                finally:
                    pop()
            elif isinstance(st, LocalDecl):
                walk_expr(st.init)
                declare(st.name_tok.text)
            elif isinstance(st, ConstDecl):
                walk_expr(st.init)
                declare(st.name_tok.text)
            elif isinstance(st, AssignStmt):
                walk_expr(st.target)
                walk_expr(st.rhs)
            elif isinstance(st, ExprStmt):
                walk_expr(st.expr)
            elif isinstance(st, IfStmt):
                walk_expr(st.cond)
                walk_stmt(st.then_stmt)
                walk_stmt(st.else_stmt)
            elif isinstance(st, WhileStmt):
                walk_expr(st.cond)
                for cl in st.clauses:
                    walk_expr(cl.expr)
                walk_stmt(st.body)
            elif isinstance(st, ForStmt):
                push()
                try:
                    walk_stmt(st.init)
                    walk_expr(st.cond)
                    for cl in st.clauses:
                        walk_expr(cl.expr)
                    walk_stmt(st.step)
                    walk_stmt(st.body)
                finally:
                    pop()
            elif isinstance(st, LoopStmt):
                walk_stmt(st.body)
            elif isinstance(st, DoWhileStmt):
                walk_stmt(st.body)
                walk_expr(st.cond)
            elif isinstance(st, ReturnStmt):
                walk_expr(st.expr)
            elif isinstance(st, MatchStmt):
                walk_expr(st.scrutinee)
                walk_arms(st.arms)
            elif isinstance(st, UncheckedStmt):
                walk_stmt(st.body)
            elif isinstance(st, DeferStmt):
                walk_stmt(st.body)
            elif isinstance(st, ThrowStmt):
                walk_expr(st.expr)
            elif isinstance(st, TryStmt):
                walk_stmt(st.body)
                push()
                try:
                    declare(st.catch_name.text)
                    walk_stmt(st.catch_body)
                finally:
                    pop()
            elif isinstance(st, ScopeStmt):
                walk_stmt(st.body)
            elif isinstance(st, SelectStmt):
                for arm in st.arms:
                    walk_expr(arm.action)
                    walk_stmt(arm.body)
            elif isinstance(st, LabeledStmt):
                walk_stmt(st.body)

        walk_stmt(body)
        return caps

    def synth_lambda(self, e):
        if self.const_mode:
            self.fail_tok(
                "E0411", e.kw_tok,
                detail="lambda expression is not a compile-time constant")
        names = set()
        ptypes = []
        params = []
        for p in e.params:
            nm = p.name_tok.text
            if nm in names:
                self.fail_tok("E0313", p.name_tok)
            names.add(nm)
            T = self.resolve_type_ref(p.type_ref, True, False, False)
            if not is_fn_param_ok(T):
                self.fail_tok("E0370", p.type_ref.start_tok,
                              detail="invalid function type parameter")
            ptypes.append(T)
            params.append(p)
        ret = self.resolve_type_ref(e.ret_type, True, True, False)
        if ret != "void" and not is_fn_param_ok(ret):
            self.fail_tok("E0370", e.ret_type.start_tok,
                          detail="invalid function return type")
        fnty = ("fn", tuple(ptypes), ret)
        caps = self.lambda_collect_captures(e.body, [p.name_tok.text
                                                      for p in params])
        for p, T in zip(params, ptypes):
            p.resolved_type = T
            p.sym = Symbol(p.name_tok.text, T)
        for sym, tok in caps:
            tr = TypeRef(False, False, False, "__capture__", tok, tok)
            tr.resolved = sym.typ
            cp = Param(tr, tok)
            cp.resolved_type = sym.typ
            cp.sym = Symbol(tok.text, sym.typ)
            params.append(cp)
        tok = Token("IDENT", f"lambda$g{self.next_inst}", None,
                    e.kw_tok.line, e.kw_tok.col, e.kw_tok.offset)
        self.next_inst += 1
        dummy_ret = TypeRef(False, False, False, "fn", e.kw_tok, e.kw_tok)
        dummy_ret.resolved = ret
        fn = FunctionDecl(dummy_ret, tok, params, e.body)
        fn.resolved_ret = ret
        merged = {}
        for b in self.tbind:
            merged.update(b)
        fn.bindings = merged
        fn.module = self.cur_module
        fn.is_pub = False
        self.pending_fns.append(fn)
        self.lambda_fns.append(fn)
        e.fn_decl = fn
        e.captures = caps
        e.lambda_type = fnty
        e.typ = fnty
        return ("real", fnty)

    def synth(self, e):
        if self.const_mode:
            if isinstance(e, Call):
                self.fail_tok(
                    self.const_error, e.tok,
                    detail="function calls are not allowed in constant initializers")
            if isinstance(e, MethodCall):
                self.fail_tok(self.const_error, e.method_tok,
                              detail="method calls are not a compile-time constant")
            if isinstance(e, (Field, VariantCtor, StructLit, Borrow, Spawn,
                              Index, ArrayLit, TryExpr, MatchExpr,
                              SliceExpr, Lambda)):
                self.fail_pos(self.const_error, e.pos,
                              detail="expression is not a compile-time constant")
            if isinstance(e, Interp):
                self.fail_pos("E0352", e.pos,
                              detail="interpolated string is not a compile-time constant")
            if isinstance(e, Unary) and e.op == "*":
                self.fail_tok(self.const_error, e.tok,
                              detail="dereference is not a compile-time constant")
        if isinstance(e, Lambda):
            return self.synth_lambda(e)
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
                    if self.moved.get(sym.id, 0) != 0:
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
                    self.moved[sym.id] = MOVED_WHOLE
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
                self.require_visible_decl(cd, e.tok)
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
            if gd is not None:
                self.require_visible_decl(gd, e.tok)
            if gd is None and e.name in self.global_names:
                if self.const_mode:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="global variable is not a compile-time constant")
                self.fail_pos("E0301", e.pos)
            if gd is not None:
                if self.const_mode:
                    self.fail_tok(self.const_error, e.tok,
                                  detail="global variable is not a compile-time constant")
                if gd.ref_borrowed or gd.ref_borrowed_mut:
                    self.fail_tok("E0402", e.tok,
                                  detail="global is borrowed by a reference global")
                if self.borrow_m.get(("global", e.name), 0) > 0:
                    self.fail_tok("E0402", e.tok,
                                  detail="global is mutably borrowed")
                e.is_global = True
                e.typ = gd.typ
                return ("real", gd.typ)
            if e.name in BUILTIN_SIGS or e.name in BUILTIN_NAMES:
                self.fail_tok("E0316", e.tok)
            if e.name in self.funcs:
                fn = self.funcs[e.name]
                self.require_visible_decl(fn, e.tok)
                ffi_cb = (fn.is_export and
                          (self.unchecked_depth > 0 or self.ffi_ctx > 0))
                if (fn.is_extern or fn.is_drop or
                        getattr(fn, "is_prototype", False) or
                        (getattr(fn, "is_export", False) and not ffi_cb) or
                        fn.body is None or
                        getattr(fn, "type_params", None)):
                    self.fail_tok(
                        "E0410", e.tok,
                        detail="function cannot be used as a value")
                if self.ffi_ctx > 0 and self.unchecked_depth == 0:
                    self.fail_tok(
                        "E0368", e.tok,
                        detail="taking a function pointer requires an unchecked block")
                ptypes = []
                for p in fn.params:
                    ok = is_fn_param_ok(p.resolved_type)
                    if ffi_cb and not ok:
                        ok = is_ffi_safe_type(p.resolved_type, self.structs)
                    if not ok:
                        self.fail_tok(
                            "E0410", e.tok,
                            detail="function parameter type is not allowed in a function value")
                    ptypes.append(p.resolved_type)
                ret_ok = True
                if fn.resolved_ret != "void":
                    ret_ok = is_fn_param_ok(fn.resolved_ret)
                    if ffi_cb and not ret_ok:
                        ret_ok = is_ffi_safe_type(fn.resolved_ret, self.structs)
                if not ret_ok:
                    self.fail_tok(
                        "E0410", e.tok,
                        detail="function return type is not allowed in a function value")
                fnty = ("fn", tuple(ptypes), fn.resolved_ret)
                e.fn_ref = fn
                e.typ = fnty
                return ("real", fnty)
            if self.in_function_namespace(e.name):
                self.fail_tok("E0410", e.tok,
                              detail="function cannot be used as a value")
            self.fail_tok("E0301", e.tok)
        if isinstance(e, Call):
            if self.contract_mode:
                if e.is_old:
                    e.typ = e.old_sym.typ
                    return ("real", e.old_sym.typ)
                self.fail_pos("E0333", e.pos)
            return self.synth_call(e)
        if isinstance(e, MethodCall):
            if self.contract_mode:
                self.fail_tok("E0333", e.method_tok)
            return self.synth_method_call(e)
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
                if lr[0] == "real" and is_ptr_type(lr[1]):
                    if e.op not in ("+", "-"):
                        self.fail_tok("E0314", e.tok)
                    if self.unchecked_depth == 0:
                        self.fail_tok("E0368", e.tok,
                                      detail="pointer arithmetic requires an unchecked block")
                    if rr[0] == "real":
                        if rr[1] != "i64":
                            self.fail_tok("E0314", e.tok)
                    elif rr[0] in ("lit", "untyped"):
                        self.check(e.right, "i64", "E0314")
                    else:
                        self.fail_tok("E0314", e.tok)
                    e.typ = lr[1]
                    return ("real", lr[1])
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
        if isinstance(e, Borrow) and isinstance(e.operand, Field):
            return self.synth_field_borrow(e)
        if isinstance(e, Borrow):
            op = e.operand
            ranged = False
            base_var = op
            if isinstance(op, SliceExpr):
                ranged = True
                base_var = op.base
            if not isinstance(base_var, Var):
                self.fail_tok("E0405", e.amp_tok)
            sym, kind = self.lookup_lexical(base_var.name)
            if kind == "const":
                self.fail_tok("E0405", e.amp_tok,
                              detail="cannot borrow a constant")
            if kind is None:
                if base_var.name in self.consts:
                    self.fail_tok("E0405", e.amp_tok,
                                  detail="cannot borrow a constant")
                gd = self.globals.get(base_var.name)
                if gd is not None:
                    if ranged:
                        self.fail_tok("E0405", e.amp_tok,
                                      detail="slice range borrow requires a fixed array local")
                    if is_array_type(gd.typ):
                        self.fail_tok("E0405", e.amp_tok,
                                      detail="cannot borrow a global array as a slice")
                    if (self.in_global_init and
                            self.allow_global_borrow_init == base_var.name):
                        if is_ref_type(gd.typ) or is_slice_type(gd.typ):
                            self.fail_tok("E0405", e.amp_tok)
                        base_var.is_global = True
                        base_var.typ = gd.typ
                        rtyp = ("&mut" if e.is_mut else "&", gd.typ)
                        e.typ = rtyp
                        return ("real", rtyp)
                    if is_ref_type(gd.typ) or is_slice_type(gd.typ):
                        self.fail_tok("E0405", e.amp_tok,
                                      detail="cannot borrow a reference global")
                    if self.has_spawn:
                        self.fail_tok("E0405", e.amp_tok,
                                      detail="cannot borrow a global in a program that spawns threads")
                    if gd.ref_borrowed or gd.ref_borrowed_mut:
                        self.fail_tok("E0402", e.amp_tok,
                                      detail="global is borrowed by a reference global")
                    bid = ("global", base_var.name)
                    if e.is_mut:
                        if self.borrow_m.get(bid, 0) > 0 or self.borrow_s.get(bid, 0) > 0:
                            self.fail_tok("E0402", e.amp_tok)
                    else:
                        if self.borrow_m.get(bid, 0) > 0:
                            self.fail_tok("E0402", e.amp_tok)
                    self.mark_borrow(bid, e.is_mut)
                    base_var.is_global = True
                    base_var.typ = gd.typ
                    rtyp = ("&mut" if e.is_mut else "&", gd.typ)
                    e.typ = rtyp
                    return ("real", rtyp)
                if self.in_function_namespace(base_var.name):
                    self.fail_tok("E0316", base_var.tok)
                self.fail_tok("E0301", base_var.tok)
            self.defer_check_ref(sym, base_var.tok)
            if is_ref_like_type(sym.typ):
                self.fail_tok("E0405", e.amp_tok)
            if is_move_type(sym.typ) and self.moved.get(sym.id, 0) != 0:
                self.fail_tok("E0401", base_var.tok)
            if e.is_mut:
                if self.borrow_m.get(sym.id, 0) > 0 or self.borrow_s.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", e.amp_tok)
            else:
                if self.borrow_m.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", e.amp_tok)
            self.mark_borrow(sym.id, e.is_mut)
            base_var.sym = sym
            base_var.typ = sym.typ
            if is_array_type(sym.typ):
                rtyp = ("slice", sym.typ[1], e.is_mut)
                if ranged:
                    self.check(op.lo, "i64", "E0344")
                    self.check(op.hi, "i64", "E0344")
                    op.slice_from_array = True
                    op.array_type = sym.typ
                    op.base_sym = sym
                    op.typ = rtyp
                else:
                    op.typ = sym.typ
            else:
                if ranged:
                    self.fail_tok("E0405", e.amp_tok,
                                  detail="slice range borrow requires a fixed array local")
                rtyp = ("&mut" if e.is_mut else "&", sym.typ)
                op.typ = sym.typ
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
                              detail="operand must have type Result[T, E], Option[T], or a result-like enum")
            t = r[1]
            shape = self.result_like_type(t)
            if shape is None:
                self.fail_tok("E0348", e.q_tok,
                              detail="operand must have type Result[T, E], Option[T], or a result-like enum")
            fn = self.current_fn
            if fn is None:
                self.fail_tok("E0348", e.q_tok,
                              detail="enclosing function must return a Result-like enum")
            rshape = self.result_like_type(fn.resolved_ret)
            if shape[0] == "option":
                ok_t = shape[1]
                if rshape is None or rshape[0] != "option":
                    self.fail_tok("E0348", e.q_tok,
                                  detail="Option ? requires enclosing function returning Option[T]")
                if rshape[1] != ok_t:
                    self.fail_tok("E0348", e.q_tok,
                                  detail="operand Option payload type must match enclosing return type")
                e.result_type = t
                e.ret_type = fn.resolved_ret
                e.is_option = True
                e.ok_variant = 1
                e.err_variant = 0
                e.ret_err_variant = 0
                e.conv_name = None
                e.typ = ok_t
                return ("real", ok_t)
            if rshape is None or rshape[0] != "result":
                self.fail_tok("E0348", e.q_tok,
                              detail="enclosing function must return a Result-like enum")
            ok_t, err_t = shape[1], shape[2]
            ret_ok, ret_err = rshape[1], rshape[2]
            if ret_ok != ok_t:
                self.fail_tok("E0348", e.q_tok,
                              detail="operand success type must match enclosing return type")
            conv_name = None
            if err_t != ret_err:
                inst = self.find_from_conversion(err_t, ret_err, e.q_tok)
                conv_name = inst.name_tok.text
            ed = self.enums[t[1]]
            oi = 0
            ei = 1
            e.result_type = t
            e.ret_type = fn.resolved_ret
            e.is_option = False
            e.ok_variant = oi
            e.err_variant = ei
            e.ret_err_variant = 1
            e.conv_name = conv_name
            e.typ = ok_t
            return ("real", ok_t)
        if isinstance(e, StructLit):
            return self.synth_struct_lit(e)
        if isinstance(e, VariantCtor):
            return self.synth_variant(e)
        if isinstance(e, Spawn):
            return self.synth_spawn(e)
        if isinstance(e, SliceExpr):
            return self.synth_slice(e)
        if isinstance(e, Index):
            if isinstance(e.base, Var):
                base = e.base
                sym, kind = self.lookup_lexical(base.name)
                if kind == "sym":
                    self.defer_check_ref(sym, base.tok)
                    if is_move_type(sym.typ) and self.moved.get(sym.id, 0) != 0:
                        self.fail_tok("E0401", base.tok)
                    if self.borrow_m.get(sym.id, 0) > 0:
                        self.fail_tok("E0402", base.tok)
                    base.sym = sym
                    base.typ = sym.typ
                    bst = ("real", sym.typ)
                else:
                    bst = self.synth(e.base)
            else:
                bst = self.synth(e.base)
            if bst[0] != "real" or not (is_array_type(bst[1]) or
                                        bst[1] == "str" or
                                        is_slice_type(bst[1])):
                self.fail_tok("E0344", e.bracket_tok)
            self.check(e.idx, "i64", "E0344")
            e.sym = None
            if bst[1] == "str":
                e.str_index = True
                e.typ = "i32"
            else:
                e.array_type = bst[1]
                e.typ = bst[1][1]
                if self.type_contains_mut_ref(e.typ):
                    holder = self.expr_ref_holder_slot(e.base)
                    if (holder is not None and
                            (self.borrow_s.get(holder.id, 0) > 0 or
                             self.borrow_m.get(holder.id, 0) > 0)):
                        self.fail_pos("E0402", e.base.pos)
            return ("real", e.typ)
        if isinstance(e, ArrayLit):
            self.fail_tok("E0344", e.tok)
        if isinstance(e, MatchExpr):
            rty = self.check_match(e, e.scrutinee, e.arms, e.kw_tok, True,
                                   None)
            e.typ = rty
            return ("real", rty)
        raise AssertionError("unknown expression node")

    def synth_spawn(self, e):
        if self.in_global_init:
            self.fail_pos("E0358", e.pos,
                          detail="global initializer cannot spawn threads")
        if e.name_tok.text in BUILTIN_NAMES:
            self.fail_tok("E0331", e.name_tok)
        fn = self.funcs.get(e.name_tok.text)
        if fn is None:
            self.fail_tok("E0318", e.name_tok)
        self.require_visible_decl(fn, e.name_tok)
        if (fn.is_extern or fn.body is None or
                fn.resolved_ret != "void"):
            self.fail_tok("E0331", e.name_tok)
        if len(e.args) != len(fn.params):
            self.fail_tok("E0305", e.name_tok)
        e.is_scoped = (not e.is_async and bool(self.thread_scopes))
        for arg, p in zip(e.args, fn.params):
            want = p.resolved_type
            if e.is_scoped and is_ref_type(want):
                root = arg
                while isinstance(root, Group):
                    root = root.inner
                if not isinstance(root, Borrow) or not isinstance(root.operand, Var):
                    self.fail_pos("E0332", arg.pos)
                op = root.operand
                sym, kind = self.lookup_lexical(op.name)
                scope = self.thread_scopes[-1]
                if kind != "sym" or sym.id >= scope["cutoff"]:
                    self.fail_pos(
                        "E0331", arg.pos,
                        detail="scoped spawn may only borrow locals declared outside the scope")
                if not self.is_share_ty(sym.typ):
                    self.fail_pos("E0332", arg.pos)
                want_mut = want[0] == "&mut"
                if root.is_mut != want_mut or sym.typ != want[1]:
                    self.fail_pos("E0306", arg.pos)
                if is_move_type(sym.typ) and self.moved.get(sym.id, 0) != 0:
                    self.fail_tok("E0401", op.tok)
                if root.is_mut:
                    if (self.borrow_m.get(sym.id, 0) > 0 or
                            self.borrow_s.get(sym.id, 0) > 0):
                        self.fail_pos("E0402", arg.pos)
                    self.borrow_m[sym.id] = self.borrow_m.get(sym.id, 0) + 1
                else:
                    if self.borrow_m.get(sym.id, 0) > 0:
                        self.fail_pos("E0402", arg.pos)
                    self.borrow_s[sym.id] = self.borrow_s.get(sym.id, 0) + 1
                self.lex_scopes[scope["lex"]].append(
                    (sym.id, root.is_mut, None, None, self.next_borrow_seq()))
                op.sym = sym
                op.typ = sym.typ
                root.typ = want
                arg.typ = want
                continue
            if not self.is_send_ty(want):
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
                gd = self.globals.get(op.name)
                if gd is not None and is_ref_type(gd.typ):
                    if gd.ref_borrowed or gd.ref_borrowed_mut:
                        self.fail_tok("E0402", op.tok,
                                      detail="global is borrowed by a reference global")
                    base = gd.typ[1]
                    op.is_global = True
                    op.typ = gd.typ
                    e.sym = None
                    if not is_copy_value_type(base) and not is_ref_type(base):
                        self.fail_tok("E0407", e.tok)
                    e.typ = base
                    return ("real", base)
                if gd is not None:
                    self.fail_tok("E0329", e.tok)
                if self.in_function_namespace(op.name):
                    self.fail_tok("E0316", op.tok)
                self.fail_tok("E0301", op.tok)
            self.defer_check_ref(sym, op.tok)
            if is_ptr_type(sym.typ):
                if self.unchecked_depth == 0:
                    self.fail_tok("E0368", e.tok,
                                  detail="raw pointer dereference requires an unchecked block")
                base = sym.typ[1]
                op.sym = sym
                op.typ = sym.typ
                e.sym = sym
            elif is_ref_type(sym.typ):
                if self.borrow_m.get(sym.id, 0) > 0:
                    self.fail_tok("E0402", e.tok)
                base = sym.typ[1]
                op.sym = sym
                op.typ = sym.typ
                e.sym = sym
            else:
                self.fail_tok("E0329", e.tok)
        else:
            r = self.synth(op)
            if r[0] != "real" or not (is_ref_type(r[1]) or
                                       is_ptr_type(r[1])):
                self.fail_tok("E0329", e.tok)
            if is_ptr_type(r[1]) and self.unchecked_depth == 0:
                self.fail_tok("E0368", e.tok,
                              detail="raw pointer dereference requires an unchecked block")
            base = r[1][1]
            e.sym = None
        if (not is_copy_value_type(base) and not is_ref_type(base) and
                self.scrutinee is not e):
            self.fail_tok("E0407", e.tok)
        e.typ = base
        return ("real", base)

    def synth_slice(self, e):
        r = self.synth(e.base)
        if r[0] != "real":
            self.fail_tok("E0344", e.bracket_tok)
        bt = r[1]
        if is_array_type(bt):
            self.fail_tok("E0344", e.bracket_tok,
                          detail="fixed array slicing requires an explicit '&' or '&mut'")
        if not is_slice_type(bt):
            self.fail_tok("E0344", e.bracket_tok,
                          detail="slice range requires a slice value")
        self.check(e.lo, "i64", "E0344")
        self.check(e.hi, "i64", "E0344")
        if is_slice_mut_type(bt) and isinstance(e.base, Var):
            sym = e.base.sym
            if sym is not None:
                if (self.borrow_m.get(sym.id, 0) > 0 or
                        self.borrow_s.get(sym.id, 0) > 0):
                    self.fail_tok("E0402", e.bracket_tok)
                self.mark_borrow(sym.id, True)
        e.typ = bt
        e.array_type = bt
        return ("real", bt)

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
                gd = self.globals.get(bv.name)
                if gd is not None:
                    if gd.ref_borrowed or gd.ref_borrowed_mut:
                        self.fail_tok("E0402", bv.tok,
                                      detail="global is borrowed by a reference global")
                    bv.is_global = True
                    bv.typ = gd.typ
                    bv.sym = None
                    vtype = gd.typ
                    struct_tid = vtype[1] if is_ref_type(vtype) else vtype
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
                    self.require_field_access(sd, idx, False, e.field_tok)
                    ftype = sd.fields[idx].type_ref.resolved
                    e.field_index = idx
                    e.typ = ftype
                    return ("real", ftype)
                if self.in_function_namespace(bv.name):
                    self.fail_tok("E0316", bv.tok)
                self.fail_tok("E0301", bv.tok)
            vtype = sym.typ
            self.defer_check_ref(sym, bv.tok)
            if is_ref_type(vtype):
                if self.moved.get(sym.id, 0) != 0:
                    self.fail_tok("E0401", bv.tok)
                struct_tid = vtype[1]
            else:
                if (self.moved.get(sym.id, 0) & MOVED_WHOLE) != 0:
                    self.fail_tok("E0401", bv.tok)
                struct_tid = vtype
            if self.borrow_m.get(sym.id, 0) > 0:
                self.fail_tok("E0402", bv.tok)
            if not is_struct_type(struct_tid):
                self.fail_tok("E0322", e.field_tok)
            bv.sym = sym
            bv.typ = vtype
            base.typ = vtype
        else:
            bst = self.synth(base)
            if bst[0] != "real":
                self.fail_tok("E0322", e.field_tok)
            vtype = bst[1]
            struct_tid = vtype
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
        self.require_field_access(sd, idx, False, e.field_tok)
        if (isinstance(bv, Var) and bv.sym is not None and
                not is_ref_type(vtype) and is_struct_type(vtype)):
            fbit = (1 << idx) if idx < 16 else MOVED_WHOLE
            if (self.moved.get(bv.sym.id, 0) & fbit) != 0:
                self.fail_pos("E0401", e.pos)
        ftype = sd.fields[idx].type_ref.resolved
        if (is_ref_type(vtype) and vtype[0] == "&" and
                self.type_contains_mut_ref(ftype) and
                not (is_ref_type(ftype) and self.in_shared_view(e))):
            self.fail_tok("E0404", e.field_tok)
        if self.type_contains_mut_ref(ftype):
            holder = self.expr_ref_holder_slot(e.base)
            if (holder is not None and
                    ((not self.in_shared_view(e) and
                      self.borrow_s.get(holder.id, 0) > 0) or
                     self.borrow_m.get(holder.id, 0) > 0)):
                self.fail_tok("E0402", e.field_tok)
        e.field_index = idx
        e.typ = ftype
        return ("real", ftype)

    def resolve_borrow_path(self, p, is_mut, amp):
        """Type and borrow-checked root variable of the field path of `&p`,
        without moving anything out of it."""
        if isinstance(p, Group):
            typ, root = self.resolve_borrow_path(p.inner, is_mut, amp)
            p.typ = typ
            return typ, root
        if isinstance(p, Var):
            sym, kind = self.lookup_lexical(p.name)
            if kind is None:
                if p.name in self.consts or p.name in self.globals:
                    self.fail_tok("E0405", amp,
                                  detail="cannot borrow a field of a global variable")
                if self.in_function_namespace(p.name):
                    self.fail_tok("E0316", p.tok)
                self.fail_tok("E0301", p.tok)
            if kind == "const":
                self.fail_tok("E0405", amp, detail="cannot borrow a constant")
            self.defer_check_ref(sym, p.tok)
            if (self.moved.get(sym.id, 0) & MOVED_WHOLE) != 0:
                self.fail_tok("E0401", p.tok)
            p.sym = sym
            p.typ = sym.typ
            return sym.typ, sym
        if isinstance(p, (Call, MethodCall)):
            # A returned reference; the call has borrowed what it needs.
            r = self.synth(p)
            if r[0] == "real" and is_ref_type(r[1]):
                return r[1], None
        if not isinstance(p, Field):
            self.fail_tok("E0405", amp,
                          detail="a borrow must name a variable or a field path of one")
        bty, root = self.resolve_borrow_path(p.base, is_mut, amp)
        sty = bty
        if is_ref_type(bty):
            if is_mut and bty[0] != "&mut":
                self.fail_tok("E0404", amp,
                              detail="cannot borrow mutably through a shared reference")
            sty = bty[1]
        if not is_struct_type(sty):
            self.fail_tok("E0322", p.field_tok)
        sd = self.structs[sty[1]]
        for i, fd in enumerate(sd.fields):
            if fd.name_tok.text != p.field_tok.text:
                continue
            self.require_field_access(sd, i, is_mut, p.field_tok)
            base = p.base
            while isinstance(base, Group):
                base = base.inner
            if isinstance(base, Var) and not is_ref_type(bty):
                fbit = (1 << i) if i < 16 else MOVED_WHOLE
                if (self.moved.get(base.sym.id, 0) & fbit) != 0:
                    self.fail_pos("E0401", p.pos)
            p.field_index = i
            p.typ = fd.type_ref.resolved
            return p.typ, root
        self.fail_tok("E0320", p.field_tok)

    def synth_field_borrow(self, e):
        typ, root = self.resolve_borrow_path(e.operand, e.is_mut, e.amp_tok)
        if is_ref_like_type(typ) or is_array_type(typ):
            self.fail_tok("E0405", e.amp_tok,
                          detail="cannot borrow a reference, slice, or array field")
        if root is not None:
            if (self.borrow_m.get(root.id, 0) > 0 or
                    (e.is_mut and self.borrow_s.get(root.id, 0) > 0)):
                self.fail_tok("E0402", e.amp_tok)
            self.mark_borrow(root.id, e.is_mut)
        e.typ = ("&mut" if e.is_mut else "&", typ)
        return ("real", e.typ)

    def consume_field_value(self, e):
        if not is_move_type(e.typ):
            return
        b = e.base
        while isinstance(b, Group):
            b = b.inner
        if not isinstance(b, Var):
            self.fail_pos("E0407", e.pos)
        sym, kind = self.lookup_lexical(b.name)
        if kind is None and b.name in self.globals:
            self.fail_pos("E0407", e.pos,
                          detail="cannot move a field out of a global variable")
        if kind != "sym":
            self.fail_tok("E0301", b.tok)
        if not is_struct_type(sym.typ):
            if is_ref_type(sym.typ):
                self.fail_pos("E0407", e.pos)
            self.fail_tok("E0322", e.field_tok)
        if self.type_needs_drop(sym.typ):
            self.fail_tok("E0349", e.field_tok,
                          detail="cannot move a field out of a type with a destructor")
        fidx = e.field_index
        fbit = (1 << fidx) if (fidx is not None and fidx < 16) else MOVED_WHOLE
        if (self.moved.get(sym.id, 0) & (MOVED_WHOLE | fbit)) != 0:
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
        self.moved[sym.id] = self.moved.get(sym.id, 0) | fbit
        e.moved_sym = sym

    def synth_cast(self, e):
        r = self.synth(e.operand)
        target = self.resolve_type_ref(e.type_ref, False, True, False)
        if is_ptr_type(target):
            if self.unchecked_depth == 0:
                self.fail_tok("E0368", e.as_tok,
                              detail="raw pointer creation requires an unchecked block")
            if r[0] == "lit" and r[1] == 0:
                e.operand.typ = "i64"
                e.null_ptr = True
            elif r[0] == "real" and (is_ref_type(r[1]) or
                                     is_slice_type(r[1]) or
                                     is_ptr_type(r[1])):
                sk = r[1]
                if is_ptr_type(sk):
                    src_mut = is_ptr_mut_type(sk)
                else:
                    if sk[1] != target[1]:
                        self.fail_tok("E0324", e.as_tok)
                    src_mut = (sk[0] in ("&mut",) or is_slice_mut_type(sk))
                if is_ptr_mut_type(target) and not src_mut:
                    self.fail_tok("E0324", e.as_tok)
                e.operand.typ = sk
            else:
                self.fail_tok("E0324", e.as_tok)
            e.typ = target
            return ("real", target)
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
        if self.struct_is_foreign_sealed(sd):
            self.fail_tok(
                "E0371", e.name_tok,
                detail="a sealed struct can only be built in its defining module")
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
            if is_ref_type(ftype) and ftype[0] == "&mut":
                self.consume_mut_ref_value(fi.value, fi.value.pos)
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
            if is_ref_type(ptr.resolved) and ptr.resolved[0] == "&mut":
                self.consume_mut_ref_value(arg, arg.pos)
        e.variant_index = vi
        e.typ = tid
        return ("real", tid)

    def check_ref_argument(self, arg, ptype):
        if is_slice_type(ptype):
            if isinstance(arg, Var):
                sym, kind = self.lookup_lexical(arg.name)
                if (kind == "sym" and sym is not None and
                        view_arg_matches(sym.typ, ptype)):
                    if is_slice_mut_type(ptype):
                        if (self.borrow_m.get(sym.id, 0) > 0 or
                                self.borrow_s.get(sym.id, 0) > 0):
                            self.fail_tok("E0402", arg.tok)
                        self.mark_borrow(sym.id, True)
                    else:
                        if self.borrow_m.get(sym.id, 0) > 0:
                            self.fail_tok("E0402", arg.tok)
                        self.mark_borrow(sym.id, False)
                    arg.sym = sym
                    arg.typ = ptype
                    arg.shared_view = sym.typ != ptype
                    return
            self.check(arg, ptype, "E0306")
            return
        want_mut = ptype[0] == "&mut"
        base = ptype[1]
        if isinstance(arg, Borrow):
            op = arg.operand
            if isinstance(op, Field):
                self.check(arg, ptype, "E0306")
                return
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
                gd = self.globals.get(op.name)
                if gd is not None:
                    if is_ref_type(gd.typ):
                        self.fail_tok("E0405", arg.amp_tok,
                                      detail="cannot borrow a reference global")
                    if self.has_spawn:
                        self.fail_tok("E0405", arg.amp_tok,
                                      detail="cannot borrow a global in a program that spawns threads")
                    if gd.ref_borrowed or gd.ref_borrowed_mut:
                        self.fail_tok("E0402", arg.amp_tok,
                                      detail="global is borrowed by a reference global")
                    if arg.is_mut != want_mut or gd.typ != base:
                        self.fail_tok("E0306", arg.amp_tok)
                    bid = ("global", op.name)
                    if arg.is_mut:
                        if self.borrow_m.get(bid, 0) > 0 or self.borrow_s.get(bid, 0) > 0:
                            self.fail_tok("E0402", arg.amp_tok)
                    else:
                        if self.borrow_m.get(bid, 0) > 0:
                            self.fail_tok("E0402", arg.amp_tok)
                    self.mark_borrow(bid, arg.is_mut)
                    op.is_global = True
                    op.typ = gd.typ
                    arg.typ = ptype
                    return
                if self.in_function_namespace(op.name):
                    self.fail_tok("E0316", op.tok)
                self.fail_tok("E0301", op.tok)
            if is_ref_type(sym.typ):
                self.fail_tok("E0405", arg.amp_tok)
            if is_move_type(sym.typ) and self.moved.get(sym.id, 0) != 0:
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
            if kind is None and arg.name in self.globals:
                gd = self.globals[arg.name]
                if is_ref_type(gd.typ) and gd.typ == ptype:
                    if gd.ref_borrowed or gd.ref_borrowed_mut:
                        self.fail_tok("E0402", arg.tok,
                                      detail="global is borrowed by a reference global")
                    arg.is_global = True
                    arg.typ = gd.typ
                    return
            if (kind == "sym" and sym is not None and
                    view_arg_matches(sym.typ, ptype)):
                if want_mut:
                    if self.borrow_m.get(sym.id, 0) > 0 or self.borrow_s.get(sym.id, 0) > 0:
                        self.fail_tok("E0402", arg.tok)
                    self.mark_borrow(sym.id, True)
                else:
                    if self.borrow_m.get(sym.id, 0) > 0:
                        self.fail_tok("E0402", arg.tok)
                    self.mark_borrow(sym.id, False)
                arg.sym = sym
                arg.typ = ptype
                arg.shared_view = sym.typ != ptype
                return
        root = arg
        while isinstance(root, Group):
            root = root.inner
        if (isinstance(root, (Var, Field, Index)) or
                (isinstance(root, Unary) and root.op == "*")):
            saved_view = self.shared_view_field
            self.shared_view_field = None if want_mut else root
            r = self.synth(arg)
            self.shared_view_field = saved_view
            if r[0] == "real" and view_arg_matches(r[1], ptype):
                holder = self.expr_ref_holder_slot(root)
                if holder is not None:
                    if want_mut:
                        if (self.borrow_m.get(holder.id, 0) > 0 or
                                self.borrow_s.get(holder.id, 0) > 0):
                            self.fail_pos("E0402", arg.pos)
                    else:
                        if self.borrow_m.get(holder.id, 0) > 0:
                            self.fail_pos("E0402", arg.pos)
                    self.mark_borrow(holder.id, want_mut)
                arg.typ = ptype
                arg.shared_view = r[1] != ptype
                return
            self.fail_pos("E0306", arg.pos)
        self.check(arg, ptype, "E0306")

    def type_is_storable(self, t, seen):
        """A slot outlives every borrow the checker can see and may be moved
        to another thread with its buffer, so it cannot hold references,
        slices or threads."""
        if t is None or t in ("void", "Thread") or is_ref_like_type(t):
            return False
        if is_array_type(t):
            return self.type_is_storable(t[1], seen)
        if not (is_struct_type(t) or is_enum_type(t)) or t in seen:
            return True
        seen.add(t)
        if is_struct_type(t):
            parts = [fd.type_ref.resolved for fd in self.structs[t[1]].fields]
        else:
            parts = [ptr.resolved for vd in self.enums[t[1]].variants
                     for ptr in vd.payload]
        return all(self.type_is_storable(p, seen) for p in parts)

    def resolve_slot_type(self, e, need_copy, allow_ref=False):
        """Element type of a raw slot operation, and the reference type asked
        for by `slot_load[&T]` or `slot_load[&mut T]`."""
        tr = e.type_args[0]
        slot_ref = None
        if allow_ref and tr.is_ref:
            elem = copy.copy(tr)
            elem.is_ref = False
            elem.ref_mut = False
            elem.start_tok = tr.token
            elem.resolved = None
            T = self.resolve_type_ref(elem, False, False, False)
            slot_ref = ("&mut" if tr.ref_mut else "&", T)
        else:
            T = self.resolve_type_ref(tr, False, False, False)
        if not self.type_is_storable(T, set()):
            self.fail_tok("E0343", e.tok,
                          detail="slot type cannot contain a reference, slice, or Thread")
        if need_copy and not is_copy_value_type(T):
            self.fail_tok("E0343", e.tok, detail="slot type must be Copy")
        return T, slot_ref

    def synth_typed_buf_call(self, e):
        """`buf_reserve[T](b, n)`, `buf_free[T](b, lo, hi)` and
        `buf_free[T](b)`."""
        if len(e.type_args) != 1:
            self.fail_tok("E0342", e.tok,
                          detail="wrong number of type arguments")
        T, _ref = self.resolve_slot_type(e, False)
        want = (2 if e.name == "buf_reserve" else
                1 if len(e.args) == 1 else 3)
        if len(e.args) != want:
            self.fail_tok("E0305", e.tok)
        for i, arg in enumerate(e.args):
            self.check(arg, "buf" if i == 0 else "i64", "E0306")
        e.intrinsic_type = T
        e.resolved_name = e.name
        e.typ = "void"
        return ("real", "void")

    def validate_handle_payload(self, kind, payload, tok):
        if payload == "void":
            self.fail_tok("E0319", tok)
        if is_ref_type(payload):
            self.fail_tok("E0327", tok)
        if self.type_needs_drop(payload):
            self.fail_tok("E0349", tok,
                          detail="drop types cannot be stored in concurrency payloads")
        if kind == "atomic":
            if payload not in ("bool", "i32", "i64", "u32", "u64"):
                self.fail_tok("E0343", tok,
                              detail="atomic payload must be bool or an integer type")
        elif not self.is_send_ty(payload):
            self.fail_tok("E0332", tok)

    def parse_order_arg(self, arg, allowed):
        root = arg
        while isinstance(root, Group):
            root = root.inner
        if not isinstance(root, StrLit):
            self.fail_pos("E0373", arg.pos,
                          detail="atomic ordering must be a string literal")
        names = {b"relaxed": 0, b"acquire": 1, b"release": 2,
                 b"acq_rel": 3, b"seq_cst": 4}
        code = names.get(root.value)
        if code is None:
            self.fail_pos("E0373", arg.pos,
                          detail="unknown atomic memory ordering")
        if code not in allowed:
            self.fail_pos("E0373", arg.pos,
                          detail="memory ordering is not allowed for this atomic operation")
        self.check(arg, "str", "E0306")
        return code

    def handle_channel_arg(self, arg):
        r = self.synth(arg)
        if r[0] != "real" or handle_kind_of(r[1]) != "chan":
            self.fail_pos("E0306", arg.pos,
                          detail="argument must be a channel handle")
        arg.typ = r[1]
        return r[1]

    def handle_mutex_arg(self, arg):
        r = self.synth(arg)
        if r[0] != "real" or handle_kind_of(r[1]) != "mutex":
            self.fail_pos("E0306", arg.pos,
                          detail="argument must be a mutex handle")
        arg.typ = r[1]
        return r[1]

    def handle_atomic_arg(self, arg):
        r = self.synth(arg)
        if r[0] != "real" or handle_kind_of(r[1]) != "atomic":
            self.fail_pos("E0306", arg.pos,
                          detail="argument must be an atomic handle")
        arg.typ = r[1]
        return r[1]

    def synth_handle_builtin(self, e):
        name = e.name
        names = {
            "chan_create", "chan_send", "chan_recv", "chan_close",
            "chan_try_send", "chan_try_recv", "chan_is_closed",
            "mutex_create", "mutex_lock", "mutex_unlock", "mutex_get",
            "mutex_swap", "atomic_create", "atomic_load", "atomic_store",
            "atomic_add", "atomic_cas", "atomic_load_ord",
            "atomic_store_ord", "atomic_add_ord", "atomic_cas_ord",
            "atomic_fence_ord", "atomic_wait", "atomic_wake_one",
            "atomic_wake_all",
        }
        if name not in names:
            return None
        mark_n = len(self.marks)
        if name in ("chan_create", "mutex_create", "atomic_create"):
            kind = name.split("_")[0]
            if len(e.type_args) > 1:
                self.fail_tok("E0342", e.tok)
            if len(e.type_args) == 1:
                T = self.resolve_type_ref(e.type_args[0], False, False, False)
                self.validate_handle_payload(kind, T, e.type_args[0].token)
                H = make_handle_type(kind, T)
            elif kind == "chan":
                H = "chan"
                T = "i64"
            elif kind == "atomic":
                H = "atomic"
                T = "i64"
            else:
                H = "mutex"
                T = None
            if kind == "mutex" and T is None:
                if len(e.args) != 0:
                    self.fail_tok("E0305", e.tok)
            else:
                if len(e.args) != 1:
                    self.fail_tok("E0305", e.tok)
                if kind == "chan":
                    self.check(e.args[0], "i32", "E0306")
                else:
                    self.check(e.args[0], T, "E0306")
            e.handle_type = H
            e.payload_type = T
            e.typ = H
            self.release_marks(mark_n)
            return ("real", H)
        if e.type_args:
            self.fail_tok("E0342", e.tok)
        if name in ("chan_send", "chan_recv", "chan_close",
                    "chan_try_send", "chan_try_recv", "chan_is_closed"):
            wantn = 1 if name in ("chan_close", "chan_is_closed") else 2
            if len(e.args) != wantn:
                self.fail_tok("E0305", e.tok)
            H = self.handle_channel_arg(e.args[0])
            T = handle_payload(H)
            e.handle_type = H
            e.payload_type = T
            if name in ("chan_send", "chan_try_send"):
                self.check(e.args[1], T, "E0306")
            elif name in ("chan_recv", "chan_try_recv"):
                self.check_ref_argument(e.args[1], ("&mut", T))
            ret = "void" if name == "chan_close" else "bool"
        elif name in ("mutex_lock", "mutex_unlock"):
            if len(e.args) != 1:
                self.fail_tok("E0305", e.tok)
            H = self.handle_mutex_arg(e.args[0])
            e.handle_type = H
            e.payload_type = handle_payload(H)
            ret = "void"
        elif name in ("mutex_get", "mutex_swap"):
            if len(e.args) != 2:
                self.fail_tok("E0305", e.tok)
            H = self.handle_mutex_arg(e.args[0])
            T = handle_payload(H)
            if T is None:
                self.fail_pos("E0306", e.args[0].pos,
                              detail="operation requires a payload mutex[T] handle")
            e.handle_type = H
            e.payload_type = T
            if name == "mutex_get":
                if not is_copy_value_type(T):
                    self.fail_tok("E0343", e.tok,
                                  detail="mutex_get requires a Copy payload type")
                self.check_ref_argument(e.args[1], ("&mut", T))
                ret = "void"
            else:
                self.check(e.args[1], T, "E0306")
                ret = T
        elif name in ("atomic_load", "atomic_store", "atomic_add",
                      "atomic_cas", "atomic_load_ord", "atomic_store_ord",
                      "atomic_add_ord", "atomic_cas_ord",
                      "atomic_fence_ord", "atomic_wait", "atomic_wake_one",
                      "atomic_wake_all"):
            if name in ("atomic_wait", "atomic_wake_one", "atomic_wake_all"):
                if self.unchecked_depth == 0:
                    self.fail_tok("E0350", e.tok,
                                  detail="atomic wait/wake is only allowed inside an unchecked boundary")
            if name == "atomic_fence_ord":
                if len(e.args) != 1:
                    self.fail_tok("E0305", e.tok)
                e.order_code = self.parse_order_arg(
                    e.args[0], {1, 2, 3, 4})
                e.handle_type = None
                e.payload_type = None
                ret = "void"
            else:
                ordered = name.endswith("_ord")
                if name in ("atomic_load", "atomic_load_ord"):
                    wantn = 2 if ordered else 1
                elif name in ("atomic_store", "atomic_store_ord",
                              "atomic_add", "atomic_add_ord"):
                    wantn = 3 if ordered else 2
                elif name in ("atomic_cas", "atomic_cas_ord"):
                    wantn = 4 if ordered else 3
                elif name == "atomic_wait":
                    wantn = 3
                else:
                    wantn = 1
                if len(e.args) != wantn:
                    self.fail_tok("E0305", e.tok)
                H = self.handle_atomic_arg(e.args[0])
                T = handle_payload(H)
                e.handle_type = H
                e.payload_type = T
                base_name = name[:-4] if ordered else name
                if base_name == "atomic_load" or name == "atomic_wake_one" or name == "atomic_wake_all":
                    ret = T if base_name == "atomic_load" else "void"
                elif base_name == "atomic_store":
                    self.check(e.args[1], T, "E0306")
                    ret = "void"
                elif base_name == "atomic_add":
                    if T == "bool":
                        self.fail_tok("E0343", e.tok,
                                      detail="atomic_add requires an integer payload type")
                    self.check(e.args[1], T, "E0306")
                    ret = T
                elif base_name == "atomic_cas":
                    self.check(e.args[1], T, "E0306")
                    self.check(e.args[2], T, "E0306")
                    ret = T
                else:
                    self.check(e.args[1], T, "E0306")
                    self.check(e.args[2], "i64", "E0306")
                    ret = "bool"
                if ordered:
                    if base_name == "atomic_load":
                        allowed = {0, 1, 4}
                    elif base_name == "atomic_store":
                        allowed = {0, 2, 4}
                    else:
                        allowed = {0, 1, 2, 3, 4}
                    e.order_code = self.parse_order_arg(
                        e.args[-1], allowed)
                else:
                    e.order_code = 4
        else:
            raise AssertionError("unhandled generic builtin")
        self.release_marks(mark_n)
        e.typ = ret
        return ("real", ret)

    def type_needs_ffi_unchecked(self, t, seen=None):
        if (t in ("str",) or is_ptr_type(t) or is_ref_type(t) or
                is_slice_type(t) or is_fn_type(t)):
            return True
        if is_struct_type(t):
            sd = self.structs.get(t[1])
            if sd is None:
                return False
            if seen is None:
                seen = set()
            if t in seen:
                return False
            seen.add(t)
            try:
                return any(self.type_needs_ffi_unchecked(
                    fd.type_ref.resolved, seen) for fd in sd.fields)
            finally:
                seen.discard(t)
        if is_array_type(t):
            return self.type_needs_ffi_unchecked(t[1], seen)
        return False

    def synth_indirect_call(self, e, fn_ty, sym=None, global_name=None):
        if e.type_args:
            self.fail_tok("E0342", e.tok,
                          detail="function value is not generic")
        if self.ffi_ctx > 0 and self.unchecked_depth == 0:
            self.fail_tok("E0368", e.tok,
                          detail="calling a function pointer requires an unchecked block")
        param_types = list(fn_ty[1])
        ret_type = fn_ty[2]
        if len(e.args) != len(param_types):
            self.fail_tok("E0305", e.tok)
        mark_n = len(self.marks)
        for arg, ptype in zip(e.args, param_types):
            if is_ref_like_type(ptype):
                self.check_ref_argument(arg, ptype)
            else:
                self.check(arg, ptype, "E0306")
        if not (is_ref_like_type(ret_type) or self.type_contains_ref(ret_type)):
            self.release_marks(mark_n)
        e.indirect_sym = sym
        e.indirect_global = global_name
        e.typ = ret_type
        return ("real", ret_type)

    def synth_call(self, e):
        obj, kind = self.lookup_lexical(e.name)
        if kind == "sym" and obj is not None and is_fn_type(obj.typ):
            return self.synth_indirect_call(e, obj.typ, sym=obj)
        if kind is None:
            gd = self.globals.get(e.name)
            if gd is not None and is_fn_type(gd.typ):
                self.require_visible_decl(gd, e.tok)
                if gd.ref_borrowed or gd.ref_borrowed_mut:
                    self.fail_tok(
                        "E0402", e.tok,
                        detail="global is borrowed by a reference global")
                return self.synth_indirect_call(
                    e, gd.typ, global_name=e.name)
        if e.name == "slice_len":
            if e.type_args:
                self.fail_tok("E0342", e.tok,
                              detail="slice_len takes no type arguments")
            if len(e.args) != 1:
                self.fail_tok("E0305", e.tok)
            r = self.synth(e.args[0])
            if r[0] != "real" or not is_slice_type(r[1]):
                self.fail_pos("E0306", e.args[0].pos,
                              detail="slice_len requires a slice argument")
            e.resolved_name = "slice_len"
            e.typ = "i64"
            return ("real", "i64")
        if e.name == "detach" and self.thread_scopes:
            self.fail_tok("E0331", e.tok,
                          detail="cannot detach a thread inside a scope")
        if e.name in RAW_BUILTIN_SIGS:
            if e.type_args:
                self.fail_tok("E0342", e.tok)
            if self.unchecked_depth == 0:
                self.fail_tok("E0368", e.tok,
                              detail="raw memory operation requires an unchecked block")
            param_types, ret_type = RAW_BUILTIN_SIGS[e.name]
            e.resolved_name = e.name
            return self.finish_call(e, param_types, ret_type)
        hb = self.synth_handle_builtin(e)
        if hb is not None:
            return hb
        if e.name in RAW_SLOT_BUILTINS:
            if self.unchecked_depth == 0:
                self.fail_tok("E0368", e.tok,
                              detail="raw slot operations require an unchecked block")
            if e.name in ("buf_reserve", "buf_free") and e.type_args:
                return self.synth_typed_buf_call(e)
        if e.name in ("slot_load", "slot_store"):
            if len(e.type_args) != 1:
                self.fail_tok("E0342", e.tok,
                              detail="slot_load/slot_store require exactly one type argument")
            is_load = (e.name == "slot_load")
            T, slot_ref = self.resolve_slot_type(e, False, is_load)
            nparams = 2 if is_load else 3
            if len(e.args) != nparams:
                self.fail_tok("E0305", e.tok)
            self.check(e.args[0], "buf", "E0306")
            self.check(e.args[1], "i64", "E0306")
            if not is_load:
                self.check(e.args[2], T, "E0306")
            e.intrinsic_type = T
            e.resolved_name = e.name
            e.typ = "void" if not is_load else slot_ref or T
            return ("real", e.typ)
        if e.name == "slot_get_opt":
            if len(e.type_args) != 1:
                self.fail_tok("E0342", e.tok,
                              detail="slot_get_opt requires exactly one type argument")
            T, _ref = self.resolve_slot_type(e, True)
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
            T, _ref = self.resolve_slot_type(e, True)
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
            self.require_visible_decl(tmpl, e.tok)
            if len(e.type_args) != len(tmpl.type_params):
                self.fail_tok("E0342", e.tok)
            arg_types = []
            for ai, tr in enumerate(e.type_args):
                arg_types.append(self.resolve_type_arg(
                    tr, tmpl.type_params[ai], True, tr.start_tok))
            self.check_generic_bounds(tmpl.type_params, arg_types,
                                      e.type_args, e.tok)
            inst = self.instantiate_function(e.name, arg_types, e.tok)
            e.resolved_name = inst.name_tok.text
            param_types = [p.resolved_type for p in inst.params]
            ret_type = inst.resolved_ret
            return self.finish_call(e, param_types, ret_type)
        if e.type_args:
            self.fail_tok("E0342", e.tok)
        if e.name in BUILTIN_SIGS:
            param_types, ret_type = BUILTIN_SIGS[e.name]
            e.resolved_name = e.name
        elif e.name in self.funcs:
            fn = self.funcs[e.name]
            self.require_visible_decl(fn, e.tok)
            if fn.type_params:
                self.fail_tok("E0342", e.tok)
            param_types = [p.resolved_type for p in fn.params]
            ret_type = fn.resolved_ret
            e.resolved_name = e.name
            if fn.is_extern or fn.is_export:
                need = (ret_type != "void" and
                        self.type_needs_ffi_unchecked(ret_type))
                if not need:
                    need = any(self.type_needs_ffi_unchecked(pt)
                               for pt in param_types)
                if need and self.unchecked_depth == 0:
                    self.fail_tok(
                        "E0368", e.tok,
                        detail="FFI call with pointer, slice, string, or callback types requires an unchecked block")
        else:
            self.fail_tok("E0318", e.tok)
        return self.finish_call(e, param_types, ret_type)

    def finish_call(self, e, param_types, ret_type):
        if len(e.args) != len(param_types):
            self.fail_tok("E0305", e.tok)
        mark_n = len(self.marks)
        for arg, ptype in zip(e.args, param_types):
            if is_ref_like_type(ptype):
                self.check_ref_argument(arg, ptype)
            else:
                self.check(arg, ptype, "E0306")
        if not (is_ref_like_type(ret_type) or self.type_contains_ref(ret_type)):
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
        if is_array_type(T):
            elem, n = T[1], T[2]
            if len(e.items) != n:
                self.fail_tok("E0344", e.tok,
                              detail="array literal length does not match array type")
        elif is_slice_type(T):
            elem = T[1]
            if len(e.items) > 65536:
                self.fail_tok("E0344", e.tok,
                              detail="slice literal exceeds 65536 elements")
        else:
            self.fail_pos(C, e.pos)
        for item in e.items:
            self.check(item, elem, C)
            if is_ref_type(elem) and elem[0] == "&mut":
                self.consume_mut_ref_value(item, item.pos)
        e.array_type = T
        e.typ = T

    def check(self, e, T, C):
        if isinstance(e, MatchExpr):
            rty = self.check_match(e, e.scrutinee, e.arms, e.kw_tok, True, T)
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
            if is_fn_type(S) or is_fn_type(T):
                self.fail_pos("E0370", e.pos,
                              detail="function value type mismatch")
            self.fail_pos(C, e.pos)
        e.typ = T
        if isinstance(e, Var) and e.is_global and is_move_type(S):
            self.fail_pos("E0401", e.pos,
                          detail="cannot move out of a global variable")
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
    if isinstance(stmt, ThrowStmt):
        return True
    if isinstance(stmt, TryStmt):
        return (guarantees_return(stmt.body) and
                guarantees_return(stmt.catch_body))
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
    if isinstance(stmt, ScopeStmt):
        return guarantees_return(stmt.body)
    if isinstance(stmt, SelectStmt):
        return len(stmt.arms) > 0 and all(
            guarantees_return(a.body) for a in stmt.arms)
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


class ThrowSignal(Exception):
    def __init__(self, value, frames=None, total_frames=0):
        self.value = value
        self.frames = frames or []
        self.total_frames = total_frames


def loop_signal_matches(sig, label):
    return sig.label is None or sig.label == label


class Cell:
    __slots__ = ("value", "live")

    def __init__(self, value, live=True):
        self.value = value
        self.live = live


class PartCell:
    """A struct field or buffer slot seen as a cell, so that a reference can
    point at it."""
    __slots__ = ("items", "index")

    def __init__(self, items, index):
        self.items = items
        self.index = index

    @property
    def value(self):
        return self.items[self.index]

    @value.setter
    def value(self, v):
        self.items[self.index] = v

    @property
    def live(self):
        return True

    @live.setter
    def live(self, _flag):
        """Assignment ends the old value and stores the new one at once."""


class Ref:
    __slots__ = ("cell", "is_mut")

    def __init__(self, cell, is_mut):
        self.cell = cell
        self.is_mut = is_mut


class SliceVal:
    __slots__ = ("data", "offset", "length", "is_mut")

    def __init__(self, data, offset, length, is_mut):
        self.data = data
        self.offset = offset
        self.length = length
        self.is_mut = is_mut


class RawBlock:
    __slots__ = ("data", "size", "base", "lock", "alive")

    def __init__(self, size, base):
        self.size = size
        self.data = bytearray(size)
        self.base = base
        self.lock = threading.RLock()
        self.alive = True


_RAW_MU = threading.Lock()
_RAW_BLOCKS = {}
_RAW_NEXT_BASE = 1 << 40
_PTR_TOKENS = {}
_PTR_TOKEN_NEXT = 1 << 60


class PtrVal:
    __slots__ = ("cell", "data", "index", "raw")

    def __init__(self, cell=None, data=None, index=0, raw=None):
        self.cell = cell
        self.data = data
        self.index = index
        self.raw = raw

    def is_null(self):
        return self.cell is None and self.data is None and self.raw is None


def _raw_new_block(size):
    global _RAW_NEXT_BASE
    step = 1 << 20
    with _RAW_MU:
        base = _RAW_NEXT_BASE
        while any(b.base <= base < b.base + max(b.size, 8)
                  for b in _RAW_BLOCKS.values()):
            base += step
        _RAW_NEXT_BASE = base + step
        blk = RawBlock(size, base)
        _RAW_BLOCKS[base] = blk
    return blk


def _raw_lookup_addr(addr):
    with _RAW_MU:
        for blk in _RAW_BLOCKS.values():
            if blk.base <= addr < blk.base + max(blk.size, 1):
                return blk
            if blk.size == 0 and addr == blk.base:
                return blk
    return None


def _raw_read_i64(blk, index):
    off = index * 8
    if index < 0 or off + 8 > max(blk.size, 8) or not blk.alive:
        raise AssertionError("raw pointer out of bounds")
    with blk.lock:
        return int.from_bytes(blk.data[off:off + 8], "little", signed=True)


def _raw_write_i64(blk, index, value):
    off = index * 8
    if index < 0 or off + 8 > max(blk.size, 8) or not blk.alive:
        raise AssertionError("raw pointer out of bounds")
    ib = int(value) & ((1 << 64) - 1)
    with blk.lock:
        blk.data[off:off + 8] = ib.to_bytes(8, "little", signed=False)


_CLOCK_BASE = time.monotonic()
_ALLOC_TLS = threading.local()


def _clock_now_ms():
    return max(0, int((time.monotonic() - _CLOCK_BASE) * 1000.0))


class FnPtrVal:
    __slots__ = ("fn",)

    def __init__(self, fn):
        self.fn = fn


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


_CUR_CTX = threading.local()
_TASK_CTX_SEQ = 0


class _TaskSlot:
    __slots__ = ("handle", "job", "event", "state", "pending", "cancelable",
                 "seq")

    def __init__(self, handle, job, seq):
        self.handle = handle
        self.job = job
        self.event = threading.Event()
        self.state = "ready"
        self.pending = False
        self.cancelable = False
        self.seq = seq


class _TaskWaiter:
    __slots__ = ("ctx",)

    def __init__(self, ctx):
        self.ctx = ctx


def _ctx_current():
    return getattr(_CUR_CTX, "v", None)


def _ctx_resume(ctx):
    _TASK_SCHED.resume(ctx)


def _task_block(ctx):
    with _TASK_SCHED.mu:
        ctx.event.clear()
        if ctx.state == "running":
            if ctx.pending:
                ctx.pending = False
                return
            ctx.state = "blocked"
            _TASK_SCHED.running -= 1
            _TASK_SCHED._grant_locked()
    ctx.event.wait()
    ctx.event.clear()


def _task_block_timeout(ctx, timeout):
    if timeout is None:
        _task_block(ctx)
        return
    with _TASK_SCHED.mu:
        ctx.event.clear()
        if ctx.state == "running":
            if ctx.pending:
                ctx.pending = False
                return
            ctx.state = "blocked"
            _TASK_SCHED.running -= 1
            _TASK_SCHED._grant_locked()
    if not ctx.event.wait(max(0.0, timeout)):
        with _TASK_SCHED.mu:
            if ctx.state == "blocked":
                if _TASK_SCHED.running < _TASK_SCHED.desired:
                    ctx.state = "running"
                    _TASK_SCHED.running += 1
                    ctx.event.set()
                else:
                    ctx.state = "ready"
                    _TASK_SCHED.readyq.append(ctx)
                    _TASK_SCHED._grant_locked()
        ctx.event.wait()
    ctx.event.clear()


def _task_yield_current(ctx):
    with _TASK_SCHED.mu:
        ctx.event.clear()
        if ctx.state == "running":
            ctx.state = "ready"
            _TASK_SCHED.running -= 1
            _TASK_SCHED.readyq.append(ctx)
            _TASK_SCHED._grant_locked()
    ctx.event.wait()
    ctx.event.clear()


def _cv_wait(cv, waiters, timeout=None, cancelable=False):
    ctx = _ctx_current()
    if ctx is None:
        if timeout is None:
            cv.wait()
        else:
            cv.wait(max(0.0, timeout))
        return
    w = _TaskWaiter(ctx)
    waiters.append(w)
    if cancelable:
        ctx.cancelable = True
    cv.release()
    try:
        if timeout is None:
            _task_block(ctx)
        else:
            _task_block_timeout(ctx, timeout)
    finally:
        if cancelable:
            ctx.cancelable = False
    cv.acquire()
    try:
        waiters.remove(w)
    except ValueError:
        pass


def _cv_notify(cv, waiters, one=False):
    if one:
        if waiters:
            w = waiters.pop(0)
            _ctx_resume(w.ctx)
        cv.notify()
    else:
        while waiters:
            w = waiters.pop(0)
            _ctx_resume(w.ctx)
        cv.notify_all()


class RtChan:
    def __init__(self, capacity):
        self.cv = threading.Condition(threading.Lock())
        self.cap = capacity if capacity > 0 else 0
        self.buf = deque()
        self.closed = False
        self.waiters_empty = []
        self.waiters_full = []

    def send(self, value):
        with self.cv:
            while self.cap > 0 and len(self.buf) >= self.cap and not self.closed:
                _cv_wait(self.cv, self.waiters_full)
            if self.closed:
                return False
            self.buf.append(copy_value(value))
            _cv_notify(self.cv, self.waiters_empty, one=True)
        _sel_notify()
        return True

    def try_send(self, value):
        with self.cv:
            if self.closed or (self.cap > 0 and len(self.buf) >= self.cap):
                return False
            self.buf.append(copy_value(value))
            _cv_notify(self.cv, self.waiters_empty, one=True)
        _sel_notify()
        return True

    def recv(self):
        with self.cv:
            while not self.buf and not self.closed:
                _cv_wait(self.cv, self.waiters_empty)
            if self.buf:
                value = self.buf.popleft()
                _cv_notify(self.cv, self.waiters_full, one=True)
            else:
                return False, None
        _sel_notify()
        return True, value

    def try_recv(self):
        with self.cv:
            if not self.buf:
                return False, None
            value = self.buf.popleft()
            _cv_notify(self.cv, self.waiters_full, one=True)
        _sel_notify()
        return True, value

    def is_closed(self):
        with self.cv:
            return self.closed

    def close(self):
        with self.cv:
            self.closed = True
            _cv_notify(self.cv, self.waiters_empty, one=False)
            _cv_notify(self.cv, self.waiters_full, one=False)
        _sel_notify()


class RtMutex:
    def __init__(self):
        self.cv = threading.Condition(threading.Lock())
        self.owner = None
        self.waiters = []
        self.has_payload = False
        self.payload = None

    def _cur_owner(self):
        ctx = _ctx_current()
        if ctx is not None:
            return ("task", ctx.seq)
        return ("thread", threading.get_ident())

    def acquire(self):
        me = self._cur_owner()
        with self.cv:
            while self.owner is not None:
                _cv_wait(self.cv, self.waiters)
            self.owner = me

    def release(self):
        with self.cv:
            self.owner = None
            _cv_notify(self.cv, self.waiters, one=True)

    def set_payload(self, value):
        self.has_payload = True
        self.payload = copy_value(value)

    def _enter_payload(self):
        if self.owner == self._cur_owner():
            return False
        self.acquire()
        return True

    def _leave_payload(self, acquired):
        if acquired:
            self.release()

    def payload_get(self):
        acquired = self._enter_payload()
        try:
            return copy_value(self.payload)
        finally:
            self._leave_payload(acquired)

    def payload_swap(self, value):
        acquired = self._enter_payload()
        try:
            old = copy_value(self.payload)
            self.payload = copy_value(value)
            return old
        finally:
            self._leave_payload(acquired)


class RtAtomic:
    def __init__(self, initial, typ="i64"):
        self.cv = threading.Condition(threading.Lock())
        self.typ = typ
        self.value = wrap_for_type(initial, typ)
        self.wake_gen = 0
        self.waiters = []

    def load(self):
        with self.cv:
            return self.value

    def store(self, v):
        with self.cv:
            self.value = wrap_for_type(v, self.typ)

    def add(self, delta):
        with self.cv:
            prev = self.value
            self.value = wrap_for_type(prev + delta, self.typ)
            return prev

    def cas(self, expected, desired):
        with self.cv:
            prev = self.value
            if prev == wrap_for_type(expected, self.typ):
                self.value = wrap_for_type(desired, self.typ)
            return prev

    def wait(self, expected, timeout_ms):
        expected = wrap_for_type(expected, self.typ)
        with self.cv:
            if self.value != expected:
                return True
            if timeout_ms == 0:
                return False
            gen = self.wake_gen
            deadline = None if timeout_ms < 0 else time.monotonic() + timeout_ms / 1000.0
            while True:
                if self.value != expected:
                    return True
                if self.wake_gen != gen:
                    return True
                if deadline is None:
                    _cv_wait(self.cv, self.waiters)
                else:
                    rem = deadline - time.monotonic()
                    if rem <= 0:
                        return False
                    _cv_wait(self.cv, self.waiters, timeout=rem)

    def wake_one(self):
        with self.cv:
            self.wake_gen += 1
            _cv_notify(self.cv, self.waiters, one=True)

    def wake_all(self):
        with self.cv:
            self.wake_gen += 1
            _cv_notify(self.cv, self.waiters, one=False)


class RtGlobal:
    def __init__(self, value):
        self.lock = threading.Lock()
        self.cell = Cell(copy_value(value))

    def load(self):
        with self.lock:
            return copy_value(self.cell.value)

    def store(self, value):
        with self.lock:
            self.cell.value = value
            self.cell.live = True


class RtThreadHandle:
    def __init__(self, target):
        self.lock = threading.Lock()
        self.joined = False
        self.detached = False
        self.exc = None
        self.thread = threading.Thread(target=lambda: target(self), daemon=True)
        self.thread.start()

    def store_exception(self, sig):
        with self.lock:
            self.exc = sig
            return self.detached

    def _raise_stored(self, suppress):
        with self.lock:
            sig = self.exc
            self.exc = None
        if sig is not None and not suppress:
            raise ThrowSignal(sig.value, sig.frames, sig.total_frames)

    def join(self):
        with self.lock:
            if self.joined or self.detached:
                raise AssertionError("invalid thread join")
            self.joined = True
        self.thread.join()
        self._raise_stored(False)

    def join_if_pending(self, suppress=False):
        with self.lock:
            if self.joined or self.detached:
                return
            self.joined = True
        self.thread.join()
        self._raise_stored(suppress)

    def detach(self):
        with self.lock:
            if self.joined or self.detached:
                raise AssertionError("invalid thread detach")
            self.detached = True
            return self.exc

    def cancel(self):
        return False

    def cancelled(self):
        return False


class RtTaskHandle:
    def __init__(self):
        self.cv = threading.Condition(threading.Lock())
        self.state = 0  # 0 pending, 1 running, 2 done, 3 cancelled
        self.cancel_requested = False
        self.done = False
        self.joined = False
        self.detached = False
        self.waiters = []
        self.ctx = None
        self.exc = None

    def start(self):
        with self.cv:
            if self.state == 0:
                self.state = 1
                return True
            return False

    def finish(self):
        with self.cv:
            if self.state != 3:
                self.state = 2
            self.done = True
            _cv_notify(self.cv, self.waiters, one=False)

    def _wait_done(self, timeout_ms=None, cancel_aware=False):
        with self.cv:
            if self.done:
                return True
            deadline = None
            if timeout_ms is not None:
                if timeout_ms <= 0:
                    return False
                deadline = _clock_now_ms() + timeout_ms
            while not self.done:
                if cancel_aware:
                    cctx = _ctx_current()
                    if (cctx is not None and
                            getattr(cctx.handle, "cancelled", lambda: False)()):
                        return False
                if deadline is not None:
                    rem = deadline - _clock_now_ms()
                    if rem <= 0:
                        return False
                    _cv_wait(self.cv, self.waiters, timeout=rem / 1000.0,
                             cancelable=cancel_aware)
                else:
                    _cv_wait(self.cv, self.waiters)
            return True

    def store_exception(self, sig):
        with self.cv:
            self.exc = sig
            return self.detached

    def _raise_stored(self, suppress):
        with self.cv:
            sig = self.exc
            self.exc = None
        if sig is not None and not suppress:
            raise ThrowSignal(sig.value, sig.frames, sig.total_frames)

    def join(self):
        with self.cv:
            if self.joined or self.detached:
                raise AssertionError("invalid thread join")
            self.joined = True
        self._wait_done()
        self._raise_stored(False)

    def join_if_pending(self, suppress=False):
        with self.cv:
            if self.joined or self.detached:
                return
            self.joined = True
        self._wait_done()
        self._raise_stored(suppress)

    def detach(self):
        with self.cv:
            if self.joined or self.detached:
                raise AssertionError("invalid thread detach")
            self.detached = True
            return self.exc

    def cancel(self):
        with self.cv:
            if self.state == 0:
                self.state = 3
                self.done = True
                _cv_notify(self.cv, self.waiters, one=False)
                return True
            if self.state == 1:
                self.cancel_requested = True
                ctx = self.ctx
                if ctx is not None and ctx.cancelable:
                    _ctx_resume(ctx)
                return True
            return False

    def cancelled(self):
        return self.cancel_requested

    def await_timeout(self, timeout_ms):
        return self._wait_done(timeout_ms=timeout_ms, cancel_aware=True)


class RtTaskScheduler:
    def __init__(self):
        self.mu = threading.Lock()
        self.desired = 1
        self.running = 0
        self.readyq = deque()
        self.next_seq = 1
        self.launchq = deque()
        self.launch_cv = threading.Condition(threading.Lock())
        self.launcher = None
        self.started_ctx = set()

    def set_workers(self, n):
        if n < 1:
            n = 1
        if n > 64:
            n = 64
        with self.mu:
            self.desired = n
            self._grant_locked()

    def _grant_locked(self):
        while self.running < self.desired and self.readyq:
            ctx = self.readyq.popleft()
            if ctx.state != "ready":
                continue
            ctx.state = "running"
            self.running += 1
            ctx.event.set()
            if id(ctx) not in self.started_ctx:
                self.started_ctx.add(id(ctx))
                with self.launch_cv:
                    self.launchq.append(ctx)
                    self.launch_cv.notify()

    def _launcher_main(self):
        while True:
            with self.launch_cv:
                while not self.launchq:
                    self.launch_cv.wait()
                ctx = self.launchq.popleft()
            t = threading.Thread(target=self._task_thread, args=(ctx,),
                                 daemon=True)
            t.start()

    def resume(self, ctx):
        with self.mu:
            if ctx.state == "blocked":
                if self.running < self.desired:
                    ctx.state = "running"
                    self.running += 1
                    ctx.event.set()
                else:
                    ctx.state = "ready"
                    self.readyq.append(ctx)
            elif ctx.state == "running":
                ctx.pending = True

    def submit(self, job):
        h = RtTaskHandle()
        with self.mu:
            seq = self.next_seq
            self.next_seq += 1
            ctx = _TaskSlot(h, job, seq)
            h.ctx = ctx
            self.readyq.append(ctx)
            if self.launcher is None:
                self.launcher = threading.Thread(target=self._launcher_main,
                                                 daemon=True)
                self.launcher.start()
            self._grant_locked()
        return h

    def _task_thread(self, ctx):
        ctx.event.wait()
        ctx.event.clear()
        _CUR_CTX.v = ctx
        try:
            if ctx.handle.start():
                try:
                    ctx.job(ctx.handle)
                finally:
                    ctx.handle.finish()
            else:
                ctx.handle.finish()
        finally:
            _CUR_CTX.v = None
            with self.mu:
                if ctx.state == "running":
                    ctx.state = "done"
                    self.running -= 1
                    self._grant_locked()
                else:
                    ctx.state = "done"


_SEL_LOCK = threading.Lock()
_SEL_COND = threading.Condition(_SEL_LOCK)
_SEL_GEN = 0
_SEL_CURSOR = 0
_SEL_WAITERS = []


def _sel_notify():
    global _SEL_GEN
    with _SEL_COND:
        _SEL_GEN += 1
        _cv_notify(_SEL_COND, _SEL_WAITERS, one=False)


def _sel_next_start(n):
    global _SEL_CURSOR
    with _SEL_COND:
        v = _SEL_CURSOR
        _SEL_CURSOR += 1
        return v % n


_TASK_SCHED = RtTaskScheduler()


def wrap_for_type(v, typ):
    if typ == "bool":
        return bool(v)
    if typ in INT_TYPES:
        return int_from_bits(int_bits(int(v), typ), typ)
    if typ in FLOAT_TYPES:
        return v
    return v


class FnVal:
    __slots__ = ("fn", "env")

    def __init__(self, fn, env):
        self.fn = fn
        self.env = env


def copy_value(v):
    if isinstance(v, StructVal):
        return StructVal([copy_value(x) for x in v.fields])
    if isinstance(v, EnumVal):
        return EnumVal(v.tag, [copy_value(x) for x in v.payload])
    if isinstance(v, SliceVal):
        return SliceVal(v.data, v.offset, v.length, v.is_mut)
    if isinstance(v, PtrVal):
        return PtrVal(v.cell, v.data, v.index, v.raw)
    if isinstance(v, list):
        return [copy_value(x) for x in v]
    return v


class Evaluator:
    def __init__(self, funcs, structs, path=None, globals_=None, sema=None):
        self.program_args = []
        self.funcs = funcs
        self.structs = {decl.typ: decl for decl in structs.values()}
        self.sema = sema
        self.drop_types = {}
        self.globals = {}
        self.global_init_order = []
        source = sema.globals if sema is not None else globals_
        self.global_specs = dict(source) if source else {}
        if source:
            for name, gd in source.items():
                runtime = sema is not None and getattr(
                    gd, "is_runtime_init", False)
                init_val = None if runtime else getattr(gd, "value", None)
                self.globals[name] = RtGlobal(copy_value(init_val))
        if sema is not None:
            self.global_init_order = list(sema.global_init_order)
        self.globals_initialized = False
        self.out = bytearray()
        self.out_lock = threading.Lock()
        self.path = path
        self.tls = threading.local()

    def run_global_initializers(self):
        if self.globals_initialized:
            return
        for gd in self.global_init_order:
            val = self.eval_expr(gd.init, {}, 1)
            self.globals[gd.name_tok.text].store(val)
        self.globals_initialized = True

    def run_global_cleanup(self):
        for gd in reversed(self.global_init_order):
            if not getattr(gd, "needs_fini", False):
                continue
            g = self.globals.get(gd.name_tok.text)
            if g is None:
                continue
            cell = g.cell
            if getattr(cell, "live", True):
                cell.live = False
                self.call_drop(cell.value, gd.typ, 1)

    def _init_tls(self):
        if not hasattr(self.tls, "frames"):
            self.tls.frames = []
            self.tls.fn_stack = []
            self.tls.drop_scopes = []
            self.tls.aborting_trap = False
            self.tls.current_task = None
            self.tls.thread_scopes = []
            self.tls.thread_globals = {}

    def _global_obj(self, name):
        gd = self.global_specs.get(name)
        if gd is not None and getattr(gd, "thread_local", False):
            self._init_tls()
            tg = self.tls.thread_globals
            if name not in tg:
                tg[name] = RtGlobal(copy_value(gd.value))
            return tg[name]
        return self.globals[name]

    def type_needs_drop(self, t):
        if not (is_struct_type(t) or is_enum_type(t)):
            return False
        known = self.drop_types.get(t)
        if known is None:
            known = self.sema is not None and self.sema.type_needs_drop(t)
            self.drop_types[t] = known
        return known

    def call_drop(self, value, t, depth):
        """Run the type's own destructor, then destroy what the value still
        owns: struct fields or the active payload, last first."""
        if not self.type_needs_drop(t):
            return
        if is_struct_type(t):
            sd = self.structs[t]
            if sd.drop_fn is not None:
                self.invoke_function(sd.drop_fn, [value], depth)
            elif depth >= MAX_CALL_DEPTH:
                self.trap("R0003", "call depth limit exceeded")
            parts = [(fv, fd.type_ref.resolved)
                     for fv, fd in zip(value.fields, sd.fields)]
        else:
            if depth >= MAX_CALL_DEPTH:
                self.trap("R0003", "call depth limit exceeded")
            vd = self.sema.enums[t[1]].variants[value.tag]
            parts = [(pv, ptr.resolved)
                     for pv, ptr in zip(value.payload, vd.payload)]
        for part, part_ty in reversed(parts):
            self.call_drop(part, part_ty, depth + 1)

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

    def snapshot_frames(self):
        self._init_tls()
        frames = self.tls.frames
        total = len(frames)
        cap = min(total, 32)
        snap = []
        for i in range(cap):
            f = frames[total - 1 - i]
            snap.append((f.get("file"), f.get("func"),
                         f.get("line", 0), f.get("col", 0)))
        return snap, total

    def trap(self, code, msg):
        self._init_tls()
        self.tls.aborting_trap = True
        snap, total = self.snapshot_frames()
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
        rc = 0
        try:
            self.run_global_initializers()
            env = self.prepare_call_env(main_fn, [])
            self.tls.frames.append({"func": main_fn.name_tok.text,
                                    "file": self.path, "line": 0, "col": 0})
            self.tls.fn_stack.append(main_fn)
            saved = self.drop_scope_depth()
            self.push_drop_scope()
            completed = False
            unwinding_throw = False
            try:
                self.run_requires(main_fn, env, 1)
                self.push_drop_scope()
                self.exec_items(main_fn.body.items, env, 1)
                self.run_ensures(main_fn, env, 1, None, False)
                completed = True
                rc = 0
            except ReturnSignal as r:
                completed = True
                v = r.value if r.value is not None else 0
                rc = v & 0xFF
            except ThrowSignal:
                unwinding_throw = True
                raise
            finally:
                if completed or unwinding_throw:
                    self.pop_drop_scope(env, 1)
                    self.pop_drop_scope(env, 1)
                else:
                    self.abort_drop_scopes(saved)
                self.tls.frames.pop()
                self.tls.fn_stack.pop()
        except ThrowSignal as sig:
            self.flush_out()
            t = Trap("R0015", "uncaught exception", sig.frames,
                     sig.total_frames)
            self.write_trap(t)
            raise t
        except Trap as t:
            self.flush_out()
            self.write_trap(t)
            raise
        self.run_global_cleanup()
        return rc

    def flush_out(self):
        with self.out_lock:
            if self.out:
                sys.stdout.buffer.write(self.out)
                self.out.clear()
            sys.stdout.buffer.flush()

    def emit_out(self, data):
        with self.out_lock:
            self.out.extend(data)

    def detached_trap(self, sig):
        self.flush_out()
        self.write_trap(Trap("R0015", "uncaught exception",
                             sig.frames, sig.total_frames))
        os._exit(101)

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
        # Traces name the source function, not one instance of it.
        self.tls.frames.append({"func": fn.name_tok.text.split("$g")[0],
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
        unwinding_throw = False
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
        except ThrowSignal:
            unwinding_throw = True
            raise
        finally:
            if completed or unwinding_throw:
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

    def eval_select(self, stmt, env, depth):
        arms = stmt.arms
        prepared = []
        nondefault = []
        for arm in arms:
            act = arm.action
            if arm.kind == "recv":
                chan = self.eval_expr(act.args[0], env, depth)
                out = self.eval_expr(act.args[1], env, depth)
                item = (arm, chan, out, None)
            elif arm.kind == "send":
                chan = self.eval_expr(act.args[0], env, depth)
                value = self.eval_expr(act.args[1], env, depth)
                item = (arm, chan, None, value)
            elif arm.kind == "closed":
                chan = self.eval_expr(act.args[0], env, depth)
                item = (arm, chan, None, None)
            else:
                item = (arm, None, None, None)
            prepared.append(item)
            if arm.kind != "default":
                nondefault.append(item)
        start = _sel_next_start(len(nondefault)) if nondefault else 0
        while True:
            with _SEL_COND:
                gen = _SEL_GEN
            for k in range(len(nondefault)):
                arm, chan, out, value = nondefault[(start + k) % len(nondefault)]
                if arm.kind == "recv":
                    ok, msg = chan.try_recv()
                    if ok:
                        if not isinstance(out, Ref):
                            raise AssertionError("select recv out not reference")
                        out.cell.value = copy_value(msg)
                        return arm
                elif arm.kind == "send":
                    if chan.try_send(value):
                        return arm
                elif arm.kind == "closed":
                    if chan.is_closed():
                        return arm
            for arm, _chan, _out, _value in prepared:
                if arm.kind == "default":
                    return arm
            with _SEL_COND:
                if _SEL_GEN == gen:
                    _cv_wait(_SEL_COND, _SEL_WAITERS)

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
        elif isinstance(stmt, ScopeStmt):
            self._init_tls()
            frame = []
            self.tls.thread_scopes.append(frame)
            try:
                self.exec_stmt(stmt.body, env, depth)
            except BaseException:
                self.tls.thread_scopes.pop()
                for h in frame:
                    h.join_if_pending(suppress=True)
                raise
            else:
                self.tls.thread_scopes.pop()
                first_exc = None
                for h in frame:
                    try:
                        h.join_if_pending()
                    except ThrowSignal as sig:
                        if first_exc is None:
                            first_exc = sig
                if first_exc is not None:
                    raise first_exc
        elif isinstance(stmt, SelectStmt):
            arm = self.eval_select(stmt, env, depth)
            self.exec_stmt(arm.body, env, depth)
        elif isinstance(stmt, DeferStmt):
            self.register_defer(stmt)
        elif isinstance(stmt, ThrowStmt):
            v = self.eval_expr(stmt.expr, env, depth)
            self.set_loc(stmt.kw_tok.line, stmt.kw_tok.col)
            snap, total = self.snapshot_frames()
            raise ThrowSignal(v, snap, total)
        elif isinstance(stmt, TryStmt):
            try:
                self.exec_stmt(stmt.body, env, depth)
            except ThrowSignal as sig:
                sym = stmt.catch_sym
                env[sym.id] = Cell(sig.value)
                self.exec_stmt(stmt.catch_body, env, depth)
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
            self.run_match(stmt, env, depth, lambda arm: self.exec_stmt(
                arm.body, env, depth))
        else:
            raise AssertionError("unknown statement in evaluator")

    def ptr_arith(self, p, n, is_sub):
        if p.is_null():
            self.trap("R0014", "null pointer dereference")
        if is_sub and n == -(1 << 63):
            self.trap("R0002", "integer overflow")
        delta = -n if is_sub else n
        idx = p.index + delta
        if idx < -(1 << 63) or idx > (1 << 63) - 1:
            self.trap("R0002", "integer overflow")
        return PtrVal(p.cell, p.data, idx, p.raw)

    def apply_compound(self, op, a, b, typ, tok):
        self.set_loc(tok.line, tok.col)
        if is_ptr_type(typ):
            return self.ptr_arith(a, b, op == "-")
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
                cell_g = self._global_obj(target.name)
                if stmt.op is not None:
                    rhs = self.apply_compound(stmt.op, cell_g.load(), rhs,
                                              target.typ, stmt.op_tok)
                if (self.type_needs_drop(target.typ) and
                        getattr(cell_g.cell, "live", True)):
                    cell_g.cell.live = False
                    self.call_drop(cell_g.cell.value, target.typ, depth)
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
            if (isinstance(target.base, Var) and
                    getattr(target.base, "is_global", False) and
                    target.base.name in self.globals):
                gcell = self._global_obj(target.base.name).cell
                root = gcell.value
                if isinstance(root, Ref):
                    root = root.cell.value
            else:
                root = self.eval_expr(target.base, env, depth)
                if isinstance(root, Ref):
                    root = root.cell.value
            if not isinstance(root, StructVal):
                raise AssertionError("field assignment on non-struct")
            rhs = self.eval_expr(stmt.rhs, env, depth)
            if stmt.op is not None:
                rhs = self.apply_compound(
                    stmt.op, root.fields[target.field_index], rhs,
                    target.typ, stmt.op_tok)
            if self.type_needs_drop(target.typ):
                gname = (target.base.name
                         if getattr(target.base, "is_global", False) else None)
                if gname is not None:
                    root = self.deref_value(self._global_obj(gname).cell.value)
                self.call_drop(root.fields[target.field_index], target.typ,
                               depth)
                if gname is not None:
                    root = self.deref_value(self._global_obj(gname).cell.value)
            root.fields[target.field_index] = rhs
        elif isinstance(target, Index):
            if getattr(target.base, "is_global", False):
                gcell = self._global_obj(target.base.name).cell
                root = gcell.value
                if isinstance(root, Ref):
                    root = root.cell.value
            else:
                root = env[target.sym.id].value
                if isinstance(root, Ref):
                    root = root.cell.value
            idx = self.eval_expr(target.idx, env, depth)
            rhs = self.eval_expr(stmt.rhs, env, depth)
            if isinstance(root, SliceVal):
                if idx < 0 or idx >= root.length:
                    self.trap("R0010", "array index out of bounds")
                pos = root.offset + idx
                if stmt.op is not None:
                    rhs = self.apply_compound(stmt.op, root.data[pos], rhs,
                                              target.typ, stmt.op_tok)
                root.data[pos] = rhs
                return
            if not isinstance(root, list):
                raise AssertionError("index assignment on non-array")
            if idx < 0 or idx >= len(root):
                self.trap("R0010", "array index out of bounds")
            if stmt.op is not None:
                rhs = self.apply_compound(stmt.op, root[idx], rhs,
                                          target.typ, stmt.op_tok)
            root[idx] = rhs
        elif isinstance(target, Unary) and target.op == "*":
            if (isinstance(target.operand, Var) and
                    getattr(target.operand, "is_global", False) and
                    target.operand.name in self.globals):
                holder = self._global_obj(target.operand.name).cell.value
            else:
                holder = self.eval_expr(target.operand, env, depth)
            rhs = self.eval_expr(stmt.rhs, env, depth)
            if isinstance(holder, Ref):
                if stmt.op is not None:
                    rhs = self.apply_compound(stmt.op, holder.cell.value, rhs,
                                              target.typ, stmt.op_tok)
                if (self.type_needs_drop(target.typ) and
                        getattr(holder.cell, "live", True)):
                    holder.cell.live = False
                    self.call_drop(holder.cell.value, target.typ, depth)
                holder.cell.value = rhs
                holder.cell.live = True
            elif isinstance(holder, PtrVal):
                if holder.is_null():
                    self.set_loc(target.tok.line, target.tok.col)
                    self.trap("R0014", "null pointer dereference")
                if holder.raw is not None:
                    if stmt.op is not None:
                        try:
                            cur = _raw_read_i64(holder.raw, holder.index)
                        except AssertionError:
                            self.trap("R0000", "internal VM error")
                        rhs = self.apply_compound(stmt.op, cur, rhs,
                                                  target.typ, stmt.op_tok)
                    try:
                        _raw_write_i64(holder.raw, holder.index, rhs)
                    except AssertionError:
                        self.trap("R0000", "internal VM error")
                elif holder.cell is not None:
                    if holder.index != 0:
                        self.trap("R0000", "internal VM error")
                    if stmt.op is not None:
                        rhs = self.apply_compound(
                            stmt.op, holder.cell.value, rhs,
                            target.typ, stmt.op_tok)
                    if (self.type_needs_drop(target.typ) and
                            getattr(holder.cell, "live", True)):
                        holder.cell.live = False
                        self.call_drop(holder.cell.value, target.typ, depth)
                    holder.cell.value = rhs
                    holder.cell.live = True
                else:
                    if holder.index < 0 or holder.index >= len(holder.data):
                        self.trap("R0000", "internal VM error")
                    if stmt.op is not None:
                        rhs = self.apply_compound(
                            stmt.op, holder.data[holder.index], rhs,
                            target.typ, stmt.op_tok)
                    holder.data[holder.index] = rhs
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

    def run_match(self, node, env, depth, use):
        v = self.eval_expr(node.scrutinee, env, depth)
        if isinstance(v, Ref):
            v = v.cell.value
        owner = node.owned_sym
        if owner is None:
            return use(self.eval_match_select(v, node.arms, env, depth))
        # The match owns its scrutinee until an arm takes the payloads.
        env[owner.id] = Cell(v)
        self.push_drop_scope()
        try:
            self.register_drop(owner.id, owner.typ)
            arm = self.eval_match_select(v, node.arms, env, depth)
            self.push_drop_scope()
            try:
                if arm.pattern.kind == "enum":
                    for sym in arm.pattern.bind_syms:
                        if self.type_needs_drop(sym.typ):
                            env[owner.id].live = False
                            self.register_drop(sym.id, sym.typ)
                return use(arm)
            finally:
                self.pop_drop_scope(env, depth)
        finally:
            self.pop_drop_scope(env, depth)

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
            if getattr(e, "cb_target", None) is not None:
                return FnVal(e.cb_target, [])
            if getattr(e, "fn_ref", None) is not None:
                return FnVal(e.fn_ref, [])
            if e.is_const:
                return e.const_value
            if getattr(e, "is_global", False):
                return self._global_obj(e.name).load()
            cell = env[e.sym.id]
            v = cell.value
            if getattr(e, "moved_out", False):
                cell.live = False
            if is_array_type(e.typ):
                return list(v)
            return v
        if isinstance(e, Lambda):
            caps = [copy_value(env[sym.id].value)
                    for sym, _tok in e.captures]
            return FnVal(e.fn_decl, caps)
        if isinstance(e, MatchExpr):
            return self.run_match(e, env, depth, lambda arm: self.eval_expr(
                arm.value, env, depth))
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
            op = e.operand
            if isinstance(op, Var) and getattr(op, "is_global", False):
                return Ref(self._global_obj(op.name).cell, e.is_mut)
            if isinstance(op, Var) and is_array_type(getattr(op, "typ", None)):
                arr = env[op.sym.id].value
                return SliceVal(arr, 0, len(arr), e.is_mut)
            if isinstance(op, SliceExpr) and op.slice_from_array:
                arr = env[op.base.sym.id].value
                lo = self.eval_expr(op.lo, env, depth)
                hi = self.eval_expr(op.hi, env, depth)
                self.set_loc(op.bracket_tok.line, op.bracket_tok.col)
                if lo < 0 or hi < lo or hi > len(arr):
                    self.trap("R0010", "array index out of bounds")
                return SliceVal(arr, lo, hi - lo, e.is_mut)
            if isinstance(op, Field):
                base = self.eval_expr(op.base, env, depth)
                if isinstance(base, Ref):
                    base = base.cell.value
                if not isinstance(base, StructVal):
                    raise AssertionError("field borrow on non-struct")
                return Ref(PartCell(base.fields, op.field_index), e.is_mut)
            return Ref(env[op.sym.id], e.is_mut)
        if isinstance(e, SliceExpr):
            base = self.eval_expr(e.base, env, depth)
            if not isinstance(base, SliceVal):
                raise AssertionError("slice range on non-slice")
            lo = self.eval_expr(e.lo, env, depth)
            hi = self.eval_expr(e.hi, env, depth)
            self.set_loc(e.bracket_tok.line, e.bracket_tok.col)
            if lo < 0 or hi < lo or hi > base.length:
                self.trap("R0010", "array index out of bounds")
            return SliceVal(base.data, base.offset + lo, hi - lo,
                            base.is_mut)
        if isinstance(e, Cast):
            if is_ptr_type(e.typ):
                if e.null_ptr:
                    return PtrVal()
                v = self.eval_expr(e.operand, env, depth)
                if isinstance(v, Ref):
                    return PtrVal(cell=v.cell)
                if isinstance(v, SliceVal):
                    if v.length == 0:
                        return PtrVal()
                    return PtrVal(data=v.data, index=v.offset)
                if isinstance(v, PtrVal):
                    return PtrVal(cell=v.cell, data=v.data, index=v.index)
                raise AssertionError("invalid pointer cast operand")
            v = self.eval_expr(e.operand, env, depth)
            return cast_value(v, e.operand.typ, e.typ)
        if isinstance(e, TryExpr):
            v = self.eval_expr(e.operand, env, depth)
            if not isinstance(v, EnumVal):
                raise AssertionError("try operand not enum")
            if v.tag == e.err_variant:
                if e.is_option:
                    out = EnumVal(e.ret_err_variant, [])
                else:
                    err_val = v.payload[0]
                    if e.conv_name is not None:
                        fn = self.funcs[e.conv_name]
                        err_val = self.invoke_function(fn, [err_val], depth)
                    out = EnumVal(e.ret_err_variant, [err_val])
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
                if isinstance(ref, Ref):
                    return ref.cell.value
                if isinstance(ref, PtrVal):
                    if ref.is_null():
                        self.set_loc(e.tok.line, e.tok.col)
                        self.trap("R0014", "null pointer dereference")
                    if ref.raw is not None:
                        try:
                            return _raw_read_i64(ref.raw, ref.index)
                        except AssertionError:
                            self.trap("R0000", "internal VM error")
                    if ref.cell is not None:
                        if ref.index != 0:
                            self.trap("R0000", "internal VM error")
                        return ref.cell.value
                    if ref.index < 0 or ref.index >= len(ref.data):
                        self.trap("R0000", "internal VM error")
                    return ref.data[ref.index]
                raise AssertionError("deref on non-reference")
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
            if is_ptr_type(T):
                if isinstance(a, PtrVal) and isinstance(b, int):
                    return self.ptr_arith(a, b, e.op == "-")
                raise AssertionError("invalid pointer arithmetic operands")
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
            if isinstance(base, SliceVal):
                if idx < 0 or idx >= base.length:
                    self.trap("R0010", "array index out of bounds")
                return base.data[base.offset + idx]
            if not isinstance(base, list):
                raise AssertionError("index on non-array")
            if idx < 0 or idx >= len(base):
                self.trap("R0010", "array index out of bounds")
            return base[idx]
        if isinstance(e, ArrayLit):
            items = [self.eval_expr(item, env, depth) for item in e.items]
            if is_slice_type(getattr(e, "array_type", None)):
                return SliceVal(items, 0, len(items),
                                is_slice_mut_type(e.array_type))
            return items
        if isinstance(e, MethodCall):
            rv = self.eval_expr(e.receiver, env, depth)
            vals = [self.eval_expr(arg, env, depth) for arg in e.args]
            self.set_loc(e.method_tok.line, e.method_tok.col)
            fn = self.funcs[e.resolved_name]
            return self.invoke_function(fn, [rv] + vals, depth)
        if isinstance(e, Call):
            if e.is_old:
                return env[e.old_sym.id].value
            if getattr(e, "is_indirect", False):
                fnv = env[e.cb_sym.id].value
                if isinstance(fnv, Ref):
                    fnv = fnv.cell.value
                vals = [self.eval_expr(arg, env, depth) for arg in e.args]
                self.set_loc(e.tok.line, e.tok.col)
                if isinstance(fnv, FnVal):
                    return self.invoke_function(fnv.fn, vals + list(fnv.env),
                                                depth)
                if not isinstance(fnv, FnPtrVal):
                    raise AssertionError("indirect call on non-function")
                return self.invoke_function(fnv.fn, vals, depth)
            vals = [self.eval_expr(arg, env, depth) for arg in e.args]
            self.set_loc(e.tok.line, e.tok.col)
            if e.indirect_sym is not None or e.indirect_global is not None:
                if e.indirect_sym is not None:
                    fv = env[e.indirect_sym.id].value
                else:
                    fv = self.globals[e.indirect_global].load()
                if isinstance(fv, Ref):
                    fv = fv.cell.value
                if isinstance(fv, FnPtrVal):
                    return self.invoke_function(fv.fn, vals, depth)
                if not isinstance(fv, FnVal):
                    raise AssertionError("indirect call target is not a function")
                return self.invoke_function(fv.fn, vals + list(fv.env), depth)
            if e.name == "slice_len":
                if not isinstance(vals[0], SliceVal):
                    raise AssertionError("slice_len on non-slice")
                return vals[0].length
            if e.name in ("slot_load", "slot_store"):
                b = vals[0]
                idx = vals[1]
                if not isinstance(b, BufVal):
                    raise AssertionError("slot op on non-buf")
                if idx < 0 or idx >= b.cap:
                    self.trap("R0010", "array index out of bounds")
                if e.name == "slot_load" and is_ref_type(e.typ):
                    return Ref(PartCell(b.slots, idx), e.typ[0] == "&mut")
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
            if e.name == "buf_free" and len(vals) == 3:
                b, lo, idx = vals
                if self.type_needs_drop(e.intrinsic_type):
                    while idx > lo:
                        idx -= 1
                        if idx < 0 or idx >= b.cap:
                            self.trap("R0010", "array index out of bounds")
                        self.call_drop(b.slots[idx], e.intrinsic_type, depth)
                return None
            cname = e.resolved_name if e.resolved_name is not None else e.name
            if cname in BUILTIN_SIGS or cname in RAW_BUILTIN_SIGS:
                return self.call_builtin(cname, vals, e)
            fn = self.funcs[cname]
            return self.invoke_function(fn, vals, depth)
        if isinstance(e, Spawn):
            fn = self.funcs[e.name_tok.text]
            vals = [self.eval_expr(arg, env, depth) for arg in e.args]
            for i, arg in enumerate(e.args):
                if not (isinstance(arg, Borrow) or is_ref_type(getattr(arg, "typ", None))):
                    vals[i] = copy_value(vals[i])

            def worker(handle=None):
                self._init_tls()
                self.tls.current_task = handle
                try:
                    self.invoke_function(fn, vals, 0)
                except Trap as t:
                    self.worker_trap(t)
                except ThrowSignal as sig:
                    if handle is not None and handle.store_exception(sig):
                        self.detached_trap(sig)
                finally:
                    self.tls.current_task = None

            if e.is_async:
                h = _TASK_SCHED.submit(worker)
            else:
                h = RtThreadHandle(worker)
            if e.is_scoped:
                self._init_tls()
                if self.tls.thread_scopes:
                    self.tls.thread_scopes[-1].append(h)
            return h
        raise AssertionError("unknown expression in evaluator")

    def _task_sleep_until(self, deadline_ms, cancel_aware):
        ctx = _ctx_current()
        handle = getattr(self.tls, "current_task", None)
        if ctx is None:
            while _clock_now_ms() < deadline_ms:
                rem = (deadline_ms - _clock_now_ms()) / 1000.0
                time.sleep(min(0.05, max(0.001, rem)))
            return True
        while True:
            if cancel_aware and handle is not None and handle.cancelled():
                return False
            now = _clock_now_ms()
            if now >= deadline_ms:
                return True
            rem = max(0.001, (deadline_ms - now) / 1000.0)
            ctx.cancelable = cancel_aware
            try:
                _task_block_timeout(ctx, rem)
            finally:
                ctx.cancelable = False
            if cancel_aware and handle is not None and handle.cancelled():
                return False

    def call_builtin(self, name, vals, e=None):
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
        if name == "chan_try_send":
            return vals[0].try_send(vals[1])
        if name == "chan_recv":
            ok, v = vals[0].recv()
            ref = vals[1]
            if ok:
                if not isinstance(ref, Ref):
                    raise AssertionError("chan_recv out not reference")
                ref.cell.value = copy_value(v)
            return ok
        if name == "chan_try_recv":
            ok, v = vals[0].try_recv()
            if ok:
                ref = vals[1]
                if not isinstance(ref, Ref):
                    raise AssertionError("chan_try_recv out not reference")
                ref.cell.value = copy_value(v)
            return ok
        if name == "chan_close":
            vals[0].close()
            return None
        if name == "chan_is_closed":
            return vals[0].is_closed()
        if name == "mutex_create":
            m = RtMutex()
            if e is not None and isinstance(e.handle_type, tuple):
                if len(vals) != 1:
                    raise AssertionError("payload mutex missing initial value")
                m.set_payload(vals[0])
            return m
        if name == "mutex_lock":
            vals[0].acquire()
            return None
        if name == "mutex_unlock":
            vals[0].release()
            return None
        if name == "mutex_get":
            ref = vals[1]
            if not isinstance(ref, Ref):
                raise AssertionError("mutex_get out not reference")
            ref.cell.value = vals[0].payload_get()
            return None
        if name == "mutex_swap":
            return vals[0].payload_swap(vals[1])
        if name == "atomic_create":
            typ = e.payload_type if e is not None and e.payload_type is not None else "i64"
            return RtAtomic(vals[0], typ)
        if name in ("atomic_load", "atomic_load_ord"):
            return vals[0].load()
        if name in ("atomic_store", "atomic_store_ord"):
            vals[0].store(vals[1])
            return None
        if name in ("atomic_add", "atomic_add_ord"):
            return vals[0].add(vals[1])
        if name in ("atomic_cas", "atomic_cas_ord"):
            return vals[0].cas(vals[1], vals[2])
        if name == "atomic_fence_ord":
            return None
        if name == "atomic_wait":
            return vals[0].wait(vals[1], vals[2])
        if name == "atomic_wake_one":
            vals[0].wake_one()
            return None
        if name == "atomic_wake_all":
            vals[0].wake_all()
            return None
        if name in ("join", "await"):
            vals[0].join()
            return None
        if name == "detach":
            sig = vals[0].detach()
            if sig is not None:
                # The child already ended with an uncaught exception.
                self.detached_trap(sig)
            return None
        if name == "task_cancel":
            ref = vals[0]
            if not isinstance(ref, Ref):
                raise AssertionError("task_cancel argument not reference")
            return ref.cell.value.cancel()
        if name == "task_cancelled":
            self._init_tls()
            t = getattr(self.tls, "current_task", None)
            return bool(t is not None and t.cancelled())
        if name == "task_sleep_ms":
            ms = vals[0]
            self._init_tls()
            t = getattr(self.tls, "current_task", None)
            if ms <= 0:
                if t is not None and t.cancelled():
                    return False
                ctx = _ctx_current()
                if ctx is not None:
                    _task_yield_current(ctx)
                else:
                    time.sleep(0)
                return not (t is not None and t.cancelled())
            deadline = _clock_now_ms() + ms
            return self._task_sleep_until(deadline, True)
        if name == "task_set_workers":
            _TASK_SCHED.set_workers(vals[0])
            return None
        if name == "thread_yield":
            ctx = _ctx_current()
            if ctx is not None:
                _task_yield_current(ctx)
            else:
                time.sleep(0)
            return None
        if name == "clock_now_ms":
            return _clock_now_ms()
        if name == "timer_after":
            now = _clock_now_ms()
            ms = vals[0]
            if ms <= 0:
                return now
            return now + ms
        if name == "timer_expired":
            return _clock_now_ms() >= vals[0]
        if name == "timer_remaining_ms":
            now = _clock_now_ms()
            return max(0, vals[0] - now)
        if name == "timer_wait":
            self._init_tls()
            deadline = vals[0]
            t = getattr(self.tls, "current_task", None)
            if t is not None and t.cancelled():
                return False
            if _clock_now_ms() >= deadline:
                return True
            ok = self._task_sleep_until(deadline, True)
            if t is not None and t.cancelled():
                return False
            return ok
        if name == "task_await_timeout":
            ref = vals[0]
            if isinstance(ref, Ref):
                handle = ref.cell.value
            elif isinstance(ref, Cell):
                handle = ref.value
            else:
                handle = ref
            if not isinstance(handle, RtTaskHandle):
                return False
            return handle.await_timeout(vals[1])
        if name == "raw_alloc":
            size = vals[0]
            if size < 0 or size > (1 << 30):
                self.trap("R0013", "allocation failed")
            blk = _raw_new_block(size)
            if getattr(_ALLOC_TLS, "active", False):
                _ALLOC_TLS.count = getattr(_ALLOC_TLS, "count", 0) + 1
                _ALLOC_TLS.bytes = (getattr(_ALLOC_TLS, "bytes", 0) +
                                    (size if size > 0 else 1))
            return PtrVal(raw=blk, index=0)
        if name == "raw_free":
            p = vals[0]
            if not isinstance(p, PtrVal):
                raise AssertionError("raw_free operand not pointer")
            if p.is_null():
                return None
            if p.raw is None or p.index != 0 or not p.raw.alive:
                self.trap("R0000", "internal VM error")
            with _RAW_MU:
                _RAW_BLOCKS.pop(p.raw.base, None)
            p.raw.alive = False
            return None
        if name == "ptr_addr":
            p = vals[0]
            if p.is_null():
                return 0
            if p.raw is not None:
                return p.raw.base + p.index * 8
            key = ("cell", id(p.cell)) if p.cell is not None else ("data", id(p.data))
            with _RAW_MU:
                global _PTR_TOKEN_NEXT
                ent = _PTR_TOKENS.get(key)
                if ent is None:
                    base = _PTR_TOKEN_NEXT
                    _PTR_TOKEN_NEXT += 1 << 20
                    ent = (base, p.cell, p.data)
                    _PTR_TOKENS[key] = ent
            return ent[0] + p.index * 8
        if name == "ptr_from_addr":
            addr = vals[0]
            if addr == 0:
                return PtrVal()
            blk = _raw_lookup_addr(addr)
            if blk is not None:
                off = addr - blk.base
                if off < 0 or off % 8 != 0:
                    self.trap("R0000", "internal VM error")
                return PtrVal(raw=blk, index=off // 8)
            with _RAW_MU:
                for base, cell, data in _PTR_TOKENS.values():
                    if base <= addr < base + (1 << 20):
                        off = addr - base
                        if off % 8 != 0:
                            break
                        return PtrVal(cell=cell, data=data, index=off // 8)
            self.trap("R0000", "internal VM error")
        if name in ("ptr_atomic_load", "ptr_atomic_store", "ptr_atomic_cas", "ptr_atomic_add"):
            p = vals[0]
            if not isinstance(p, PtrVal) or p.is_null():
                self.trap("R0014", "null pointer dereference")
            if p.raw is not None:
                try:
                    if name == "ptr_atomic_load":
                        return _raw_read_i64(p.raw, p.index)
                    if name == "ptr_atomic_store":
                        _raw_write_i64(p.raw, p.index, vals[1])
                        return None
                    if name == "ptr_atomic_cas":
                        with p.raw.lock:
                            cur = _raw_read_i64(p.raw, p.index)
                            if cur == wrap_i64(vals[1]):
                                _raw_write_i64(p.raw, p.index,
                                               wrap_i64(vals[2]))
                            return cur
                    with p.raw.lock:
                        cur = _raw_read_i64(p.raw, p.index)
                        _raw_write_i64(p.raw, p.index,
                                       wrap_i64(cur + vals[1]))
                        return cur
                except AssertionError:
                    self.trap("R0000", "internal VM error")
            if p.cell is not None and p.index == 0:
                with p.raw.lock if p.raw is not None else _RAW_MU:
                    if name == "ptr_atomic_load":
                        return p.cell.value
                    if name == "ptr_atomic_store":
                        p.cell.value = wrap_i64(vals[1])
                        return None
                    if name == "ptr_atomic_cas":
                        cur = p.cell.value
                        if cur == wrap_i64(vals[1]):
                            p.cell.value = wrap_i64(vals[2])
                        return cur
                    cur = p.cell.value
                    p.cell.value = wrap_i64(cur + vals[1])
                    return cur
            self.trap("R0000", "internal VM error")
        if name == "thread_alloc_setup":
            _ALLOC_TLS.active = True
            _ALLOC_TLS.count = 0
            _ALLOC_TLS.bytes = 0
            return None
        if name == "thread_alloc_reset":
            _ALLOC_TLS.active = False
            _ALLOC_TLS.count = 0
            _ALLOC_TLS.bytes = 0
            return None
        if name == "thread_alloc_active":
            return bool(getattr(_ALLOC_TLS, "active", False))
        if name == "thread_alloc_count":
            return int(getattr(_ALLOC_TLS, "count", 0))
        if name == "thread_alloc_bytes":
            return int(getattr(_ALLOC_TLS, "bytes", 0))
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
        f"aegir: error: {message}\n{USAGE_LINE}\n".encode("utf-8", "replace")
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
    dst.traits.extend(src.traits)
    dst.impls.extend(src.impls)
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
    entry_canon = os.path.realpath(path)
    tokens = Lexer(data).lex()
    program = Parser(tokens, entry_canon).parse_program()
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
            p2 = Parser(Lexer(d).lex(), canon).parse_program()
            _merge_program(program, p2)
            stack.append(canon)
            try:
                load_imports(p2)
            finally:
                stack.pop()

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
            pp = Parser(Lexer(pd).lex(), pcanon).parse_program()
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
        ev = Evaluator(sema.funcs, sema.structs, path, sema.globals,
                       sema=sema)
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
            f"aegir: internal error[E0000]: {e}\n".encode("utf-8", "replace")
        )
        sys.stderr.buffer.flush()
        code = 1
    sys.exit(code)
