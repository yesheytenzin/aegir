#!/usr/bin/env python3
"""Reference interpreter for Aegir M0 (spec version 0.1.0-m0).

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

import sys

sys.setrecursionlimit(60000)

VERSION = "aegir 0.1.0-m0"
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

HELP_TEXT = """lang - Aegir compiler and VM (M0)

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
}

BUILTIN_SIGS = {
    "print_i32": (["i32"], "void"),
    "print_i64": (["i64"], "void"),
    "print_u32": (["u32"], "void"),
    "print_u64": (["u64"], "void"),
    "print_str": (["str"], "void"),
    "print_bool": (["bool"], "void"),
    "print_nl": ([], "void"),
}

BUILTIN_NAMES = set(BUILTIN_SIGS)

INT_TYPES = ("i32", "i64", "u32", "u64")
SIGNED_TYPES = ("i32", "i64")
UNSIGNED_TYPES = ("u32", "u64")
TYPE_NAMES = {"void", "bool", "i32", "i64", "u32", "u64", "str"}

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
    "str": "TYPE",
    "true": "BOOL",
    "false": "BOOL",
    "if": "KW",
    "else": "KW",
    "while": "KW",
    "return": "KW",
    "break": "KW",
    "continue": "KW",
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
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code
        self.message = message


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
                self.i += 1
                self.col += 1
                tokens.append(Token("PUNCT", "/", None, line, col, off))
                continue
            if b == 0x22:  # '"'
                tokens.append(self.scan_string())
                continue
            if is_digit(b):
                tokens.append(self.scan_int())
                continue
            if is_letter(b):
                tokens.append(self.scan_ident())
                continue
            # punctuation / operators
            two = data[self.i:self.i + 2]
            if two in (b"==", b"!=", b"<=", b">=", b"&&", b"||"):
                self.i += 2
                self.col += 2
                tokens.append(Token("PUNCT", two.decode(), None, line, col, off))
                continue
            if b == 0x26:  # '&' not followed by '&'
                self.error("E0101")
            if b == 0x7C:  # '|' not followed by '|'
                self.error("E0101")
            if b in b"(){};,+*-%=!<>%":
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

    def scan_int(self):
        data = self.data
        n = self.n
        start = self.i
        line, col = self.line, self.col
        val = 0
        overflow = False
        while self.i < n:
            b = data[self.i]
            if is_digit(b):
                d = b - 48
                if not overflow:
                    if val > (MAX_INT - d) // 10:
                        overflow = True
                    else:
                        val = val * 10 + d
                self.i += 1
                self.col += 1
            elif b == 0x5F and self.i + 1 < n and is_digit(data[self.i + 1]):
                self.i += 1
                self.col += 1
            else:
                break
        if overflow:
            self.error("E0106", line, col)
        text = data[start:self.i].decode("ascii")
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


# ---------------------------------------------------------------------------
# AST
# ---------------------------------------------------------------------------


class TypeRef:
    __slots__ = ("name", "token", "is_builtin")

    def __init__(self, name, token, is_builtin):
        self.name = name
        self.token = token
        self.is_builtin = is_builtin


class Param:
    __slots__ = ("type_ref", "name_tok", "resolved_type", "sym")

    def __init__(self, type_ref, name_tok):
        self.type_ref = type_ref
        self.name_tok = name_tok
        self.resolved_type = None
        self.sym = None


class FunctionDecl:
    __slots__ = ("ret_type", "name_tok", "params", "body", "resolved_ret")

    def __init__(self, ret_type, name_tok, params, body):
        self.ret_type = ret_type
        self.name_tok = name_tok
        self.params = params
        self.body = body
        self.resolved_ret = None


class Program:
    __slots__ = ("funcs",)

    def __init__(self, funcs):
        self.funcs = funcs


class Block:
    __slots__ = ("items", "open_tok", "close_tok")

    def __init__(self, items, open_tok, close_tok):
        self.items = items
        self.open_tok = open_tok
        self.close_tok = close_tok


class LocalDecl:
    __slots__ = ("type_ref", "name_tok", "init", "sym")

    def __init__(self, type_ref, name_tok, init):
        self.type_ref = type_ref
        self.name_tok = name_tok
        self.init = init
        self.sym = None


class AssignStmt:
    __slots__ = ("target_tok", "rhs", "sym")

    def __init__(self, target_tok, rhs):
        self.target_tok = target_tok
        self.rhs = rhs
        self.sym = None


class ExprStmt:
    __slots__ = ("expr",)

    def __init__(self, expr):
        self.expr = expr


class EmptyStmt:
    __slots__ = ("tok",)

    def __init__(self, tok):
        self.tok = tok


class IfStmt:
    __slots__ = ("cond", "then_stmt", "else_stmt")

    def __init__(self, cond, then_stmt, else_stmt):
        self.cond = cond
        self.then_stmt = then_stmt
        self.else_stmt = else_stmt


class WhileStmt:
    __slots__ = ("cond", "body")

    def __init__(self, cond, body):
        self.cond = cond
        self.body = body


class ReturnStmt:
    __slots__ = ("tok", "expr")

    def __init__(self, tok, expr):
        self.tok = tok
        self.expr = expr


class BreakStmt:
    __slots__ = ("tok",)

    def __init__(self, tok):
        self.tok = tok


class ContinueStmt:
    __slots__ = ("tok",)

    def __init__(self, tok):
        self.tok = tok


class Expr:
    __slots__ = ("pos", "_synth", "typ")

    def __init__(self, pos):
        self.pos = pos
        self._synth = None
        self.typ = None


class IntLit(Expr):
    __slots__ = ("value", "tok")

    def __init__(self, value, tok):
        super().__init__((tok.line, tok.col))
        self.value = value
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
    __slots__ = ("name", "tok", "sym")

    def __init__(self, name, tok):
        super().__init__((tok.line, tok.col))
        self.name = name
        self.tok = tok
        self.sym = None


class Call(Expr):
    __slots__ = ("name", "tok", "args")

    def __init__(self, name, tok, args):
        super().__init__((tok.line, tok.col))
        self.name = name
        self.tok = tok
        self.args = args


class Unary(Expr):
    __slots__ = ("op", "tok", "operand", "folded_int")

    def __init__(self, op, tok, operand):
        super().__init__((tok.line, tok.col))
        self.op = op
        self.tok = tok
        self.operand = operand
        self.folded_int = None


class Binary(Expr):
    __slots__ = ("op", "tok", "left", "right")

    def __init__(self, op, tok, left, right):
        super().__init__(left.pos)
        self.op = op
        self.tok = tok
        self.left = left
        self.right = right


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
            self.error("E0202", detail="expected identifier")
        return self.advance()

    def parse_type(self):
        tok = self.cur
        if tok.kind == "TYPE":
            self.advance()
            return TypeRef(tok.text, tok, True)
        if tok.kind == "IDENT":
            self.advance()
            return TypeRef(tok.text, tok, False)
        self.error("E0202", detail="expected type")

    def can_start_expr(self, tok):
        if tok.kind in ("INT", "STR", "BOOL", "IDENT"):
            return True
        if tok.kind == "PUNCT" and tok.text in ("(", "-", "!"):
            return True
        return False

    def parse_program(self):
        funcs = []
        while self.cur.kind != "EOF":
            if self.cur.kind in ("TYPE", "IDENT"):
                funcs.append(self.parse_function_decl())
            else:
                self.error("E0201")
        return Program(funcs)

    def parse_function_decl(self):
        ret_type = self.parse_type()
        name_tok = self.expect_ident()
        if self.cur.is_punct("=") or self.cur.is_punct(";"):
            self.error("E0204", name_tok)
        if not self.cur.is_punct("("):
            self.error("E0202", detail="expected '('")
        self.advance()
        params = self.parse_params()
        if self.cur.is_punct(";"):
            self.error("E0204", self.cur)
        if not self.cur.is_punct("{"):
            self.error("E0202", detail="expected '{'")
        body = self.parse_block(1, 1)
        return FunctionDecl(ret_type, name_tok, params, body)

    def parse_params(self):
        params = []
        if self.cur.is_punct(")"):
            self.advance()
            return params
        while True:
            if self.cur.kind not in ("TYPE", "IDENT"):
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

    def parse_block_item(self, stmt_depth, block_depth):
        if stmt_depth > MAX_STMT_DEPTH:
            self.error("E0205", detail="statement nesting depth exceeded")
        if self.cur.is_punct("{"):
            return self.parse_statement(stmt_depth, block_depth)
        if self.cur.kind == "TYPE" or (
            self.cur.kind == "IDENT" and self.peek(1).kind == "IDENT"
        ):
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

    def parse_statement(self, stmt_depth, block_depth):
        if stmt_depth > MAX_STMT_DEPTH:
            self.error("E0205", detail="statement nesting depth exceeded")
        tok = self.cur
        if tok.kind == "TYPE" or (
            tok.kind == "IDENT" and self.peek(1).kind == "IDENT"
        ):
            self.error("E0204", tok)
        if tok.is_punct("{"):
            return self.parse_block(block_depth + 1, stmt_depth + 1)
        if tok.kind == "KW":
            if tok.text == "if":
                return self.parse_if(stmt_depth, block_depth)
            if tok.text == "while":
                return self.parse_while(stmt_depth, block_depth)
            if tok.text == "return":
                return self.parse_return()
            if tok.text == "break":
                self.advance()
                self.expect_punct(";")
                return BreakStmt(tok)
            if tok.text == "continue":
                self.advance()
                self.expect_punct(";")
                return ContinueStmt(tok)
            self.error("E0201")
        if tok.is_punct(";"):
            self.advance()
            return EmptyStmt(tok)
        if tok.kind == "IDENT" and self.peek(1).is_punct("="):
            self.advance()
            self.advance()
            rhs = self.parse_expression(0)
            self.expect_punct(";")
            return AssignStmt(tok, rhs)
        if self.can_start_expr(tok):
            expr = self.parse_expression(0)
            self.expect_punct(";")
            return ExprStmt(expr)
        self.error("E0201")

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

    def parse_while(self, stmt_depth, block_depth):
        self.advance()  # while
        self.expect_punct("(")
        cond = self.parse_expression(0)
        self.expect_punct(")")
        body = self.parse_statement(stmt_depth + 1, block_depth)
        return WhileStmt(cond, body)

    def parse_return(self):
        tok = self.advance()  # return
        if self.cur.is_punct(";"):
            self.advance()
            return ReturnStmt(tok, None)
        expr = self.parse_expression(0)
        self.expect_punct(";")
        return ReturnStmt(tok, expr)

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
        left = self.parse_additive(depth)
        while self.cur.kind == "PUNCT" and self.cur.text in ("<", "<=", ">", ">="):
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
        left = self.parse_unary(depth)
        while self.cur.kind == "PUNCT" and self.cur.text in ("*", "/", "%"):
            op_tok = self.advance()
            right = self.parse_unary(depth)
            left = Binary(op_tok.text, op_tok, left, right)
        return left

    def parse_unary(self, depth):
        tok = self.cur
        if tok.kind == "PUNCT" and tok.text in ("-", "!"):
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok, detail="expression nesting depth exceeded")
            self.advance()
            operand = self.parse_unary(depth + 1)
            return Unary(tok.text, tok, operand)
        return self.parse_primary(depth)

    def parse_primary(self, depth):
        tok = self.cur
        if tok.kind == "INT":
            self.advance()
            return IntLit(tok.value, tok)
        if tok.kind == "BOOL":
            self.advance()
            return BoolLit(tok.value, tok)
        if tok.kind == "STR":
            self.advance()
            return StrLit(tok.value, tok)
        if tok.kind == "IDENT":
            self.advance()
            if self.cur.is_punct("("):
                if depth + 1 > MAX_EXPR_DEPTH:
                    self.error("E0205", self.cur, detail="expression nesting depth exceeded")
                self.advance()
                args = []
                if self.cur.is_punct(")"):
                    self.advance()
                    return Call(tok.text, tok, args)
                while True:
                    args.append(self.parse_expression(depth + 1))
                    if self.cur.is_punct(","):
                        self.advance()
                        continue
                    if self.cur.is_punct(")"):
                        self.advance()
                        return Call(tok.text, tok, args)
                    self.error("E0202", detail="expected ',' or ')'")
            return Var(tok.text, tok)
        if tok.is_punct("("):
            if depth + 1 > MAX_EXPR_DEPTH:
                self.error("E0205", tok, detail="expression nesting depth exceeded")
            self.advance()
            inner = self.parse_expression(depth + 1)
            self.expect_punct(")")
            # Parentheses group only; they have no AST node of their own.
            return inner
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


class Sema:
    def __init__(self):
        self.funcs = {}
        self.scopes = []
        self.current_fn = None
        self.loop_depth = 0

    def fail(self, code, line, col, detail=None):
        fail(code, line, col, detail)

    def fail_tok(self, code, tok, detail=None):
        fail(code, tok.line, tok.col, detail)

    def fail_pos(self, code, pos, detail=None):
        fail(code, pos[0], pos[1], detail)

    def in_function_namespace(self, name):
        return name in BUILTIN_SIGS or name in self.funcs

    def lookup_value(self, name):
        for scope in reversed(self.scopes):
            if name in scope:
                return scope[name]
        return None

    def check_program(self, program):
        # Signature pass
        for fn in program.funcs:
            if not fn.ret_type.is_builtin:
                self.fail_tok("E0303", fn.ret_type.token)
            ret = fn.ret_type.name
            if fn.name_tok.text in BUILTIN_NAMES or fn.name_tok.text in self.funcs:
                self.fail_tok("E0302", fn.name_tok)
            seen = set()
            for p in fn.params:
                if not p.type_ref.is_builtin:
                    self.fail_tok("E0303", p.type_ref.token)
                ptyp = p.type_ref.name
                if ptyp == "void":
                    self.fail_tok("E0319", p.type_ref.token)
                if p.name_tok.text in seen:
                    self.fail_tok("E0313", p.name_tok)
                seen.add(p.name_tok.text)
                p.resolved_type = ptyp
                p.sym = Symbol(p.name_tok.text, ptyp)
            fn.resolved_ret = ret
            self.funcs[fn.name_tok.text] = fn

        # Main check
        main_fn = self.funcs.get("main")
        if main_fn is None:
            self.fail("E0315", 1, 1)
        if main_fn.resolved_ret != "i32" or len(main_fn.params) != 0:
            self.fail_tok("E0315", main_fn.name_tok)

        # Body pass
        for fn in program.funcs:
            self.check_function(fn)

    def check_function(self, fn):
        self.current_fn = fn
        self.loop_depth = 0
        self.scopes = [{}]
        for p in fn.params:
            self.scopes[0][p.name_tok.text] = p.sym
        for item in fn.body.items:
            self.check_block_item(item)
        if fn.resolved_ret != "void":
            if not guarantees_return(fn.body):
                self.fail_tok("E0312", fn.body.close_tok)

    def check_block(self, block):
        self.scopes.append({})
        for item in block.items:
            self.check_block_item(item)
        self.scopes.pop()

    def check_block_item(self, item):
        if isinstance(item, LocalDecl):
            self.check_local_decl(item)
        elif isinstance(item, Block):
            self.check_block(item)
        elif isinstance(item, IfStmt):
            self.check(item.cond, "bool", "E0307")
            self.check_stmt(item.then_stmt)
            if item.else_stmt is not None:
                self.check_stmt(item.else_stmt)
        elif isinstance(item, WhileStmt):
            self.check(item.cond, "bool", "E0307")
            self.loop_depth += 1
            self.check_stmt(item.body)
            self.loop_depth -= 1
        elif isinstance(item, ReturnStmt):
            ret = self.current_fn.resolved_ret
            if item.expr is None:
                if ret != "void":
                    self.fail_tok("E0308", item.tok)
            else:
                if ret == "void":
                    self.fail_tok("E0308", item.tok)
                else:
                    self.check(item.expr, ret, "E0308")
        elif isinstance(item, BreakStmt):
            if self.loop_depth == 0:
                self.fail_tok("E0309", item.tok)
        elif isinstance(item, ContinueStmt):
            if self.loop_depth == 0:
                self.fail_tok("E0309", item.tok)
        elif isinstance(item, AssignStmt):
            name = item.target_tok.text
            sym = self.lookup_value(name)
            if sym is None:
                if self.in_function_namespace(name):
                    self.fail_tok("E0316", item.target_tok)
                self.fail_tok("E0310", item.target_tok)
            item.sym = sym
            self.check(item.rhs, sym.typ, "E0311")
        elif isinstance(item, ExprStmt):
            r = self.synth(item.expr)
            if r[0] in ("lit", "untyped"):
                self.check(item.expr, "i32", "E0304")
        elif isinstance(item, EmptyStmt):
            pass
        else:
            raise AssertionError("unknown statement node")

    def check_stmt(self, stmt):
        if isinstance(stmt, Block):
            self.check_block(stmt)
        elif isinstance(stmt, LocalDecl):
            # Parser prevents declarations here; defensive.
            self.fail_tok("E0204", stmt.type_ref.token)
        else:
            self.check_block_item(stmt)

    def check_local_decl(self, decl):
        if not decl.type_ref.is_builtin:
            self.fail_tok("E0303", decl.type_ref.token)
        T = decl.type_ref.name
        if T == "void":
            self.fail_tok("E0319", decl.type_ref.token)
        scope = self.scopes[-1]
        name = decl.name_tok.text
        if name in scope:
            self.fail_tok("E0302", decl.name_tok)
        # Variable is not in scope in its own initializer.
        self.check(decl.init, T, "E0304")
        sym = Symbol(name, T)
        decl.sym = sym
        scope[name] = sym

    # -- expression typing -------------------------------------------------

    def synth(self, e):
        if e._synth is not None:
            return e._synth
        r = self._synth(e)
        e._synth = r
        return r

    def _synth(self, e):
        if isinstance(e, IntLit):
            return ("lit", e.value)
        if isinstance(e, BoolLit):
            e.typ = "bool"
            return ("real", "bool")
        if isinstance(e, StrLit):
            e.typ = "str"
            return ("real", "str")
        if isinstance(e, Var):
            sym = self.lookup_value(e.name)
            if sym is not None:
                e.sym = sym
                e.typ = sym.typ
                return ("real", sym.typ)
            if self.in_function_namespace(e.name):
                self.fail_tok("E0316", e.tok)
            self.fail_tok("E0301", e.tok)
        if isinstance(e, Call):
            if e.name in BUILTIN_SIGS:
                param_types, ret_type = BUILTIN_SIGS[e.name]
            elif e.name in self.funcs:
                fn = self.funcs[e.name]
                param_types = [p.resolved_type for p in fn.params]
                ret_type = fn.resolved_ret
            else:
                self.fail_tok("E0318", e.tok)
            if len(e.args) != len(param_types):
                self.fail_tok("E0305", e.tok)
            for arg, ptype in zip(e.args, param_types):
                self.check(arg, ptype, "E0306")
            e.typ = ret_type
            return ("real", ret_type)
        if isinstance(e, Unary):
            if e.op == "!":
                r = self.synth(e.operand)
                if r != ("real", "bool"):
                    self.fail_tok("E0314", e.tok)
                e.typ = "bool"
                return ("real", "bool")
            # unary '-'
            r = self.synth(e.operand)
            if r[0] == "lit":
                e.folded_int = -r[1]
                return ("lit", e.folded_int)
            if r[0] == "untyped":
                return ("untyped",)
            T = r[1]
            if T in SIGNED_TYPES:
                e.typ = T
                return ("real", T)
            self.fail_tok("E0314", e.tok)
        if isinstance(e, Binary):
            if e.op in ("&&", "||"):
                lr = self.synth(e.left)
                if lr != ("real", "bool"):
                    self.fail_tok("E0314", e.tok)
                rr = self.synth(e.right)
                if rr != ("real", "bool"):
                    self.fail_tok("E0314", e.tok)
                e.typ = "bool"
                return ("real", "bool")
            if e.op in ("+", "-", "*", "/", "%"):
                lr = self.synth(e.left)
                rr = self.synth(e.right)
                res = self.unify_int(e.left, lr, e.right, rr, e.tok)
                if res[0] == "real":
                    e.typ = res[1]
                    return res
                return ("untyped",)
            if e.op in ("<", "<=", ">", ">="):
                lr = self.synth(e.left)
                rr = self.synth(e.right)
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
                res = self.unify_int(e.left, lr, e.right, rr, e.tok)
                if res[0] == "untyped":
                    self.check(e.left, "i32", "E0314")
                    self.check(e.right, "i32", "E0314")
                e.typ = "bool"
                return ("real", "bool")
        raise AssertionError("unknown expression node")

    def unify_int(self, lhs, lr, rhs, rr, op_tok):
        def cat(r):
            if r[0] == "real":
                return "int" if is_int_type(r[1]) else "other"
            return r[0]  # 'lit' or 'untyped'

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
        # lit/untyped combinations
        return ("untyped",)

    def check(self, e, T, C):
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
        if r[0] == "untyped":
            if is_int_type(T):
                self.check_untyped(e, T, C)
                e.typ = T
            else:
                self.fail_pos(C, e.pos)
            return
        S = r[1]
        if S != T:
            self.fail_pos(C, e.pos)
        e.typ = T

    def check_untyped(self, e, T, C):
        if isinstance(e, Binary) and e.op in ("+", "-", "*", "/", "%"):
            self.check(e.left, T, C)
            self.check(e.right, T, C)
            e.typ = T
            return
        if isinstance(e, Unary) and e.op == "-":
            if T not in SIGNED_TYPES:
                self.fail_tok("E0314", e.tok)
            self.check(e.operand, T, C)
            e.typ = T
            return
        raise AssertionError("unexpected untyped expression")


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
    pass


class ContinueSignal(Exception):
    pass


def trunc_div(a, b):
    q = abs(a) // abs(b)
    if (a < 0) != (b < 0):
        q = -q
    return q


class Evaluator:
    def __init__(self, funcs):
        self.funcs = funcs
        self.out = bytearray()

    def run(self, main_fn):
        env = {}
        try:
            self.exec_block(main_fn.body.items, env, 1)
            return 0
        except ReturnSignal as r:
            v = r.value if r.value is not None else 0
            return v & 0xFF
        except Trap as t:
            self.flush_out()
            sys.stderr.buffer.write(
                f"runtime error[{t.code}]: {t.message}\n".encode("utf-8")
            )
            sys.stderr.buffer.flush()
            raise

    def flush_out(self):
        if self.out:
            sys.stdout.buffer.write(self.out)
            self.out.clear()
        sys.stdout.buffer.flush()

    def trap(self, code, msg):
        raise Trap(code, msg)

    def exec_block(self, items, env, depth):
        for item in items:
            self.exec_stmt(item, env, depth)

    def exec_stmt(self, stmt, env, depth):
        if isinstance(stmt, Block):
            self.exec_block(stmt.items, env, depth)
        elif isinstance(stmt, LocalDecl):
            v = self.eval_expr(stmt.init, env, depth)
            env[stmt.sym.id] = v
        elif isinstance(stmt, AssignStmt):
            v = self.eval_expr(stmt.rhs, env, depth)
            env[stmt.sym.id] = v
        elif isinstance(stmt, ExprStmt):
            self.eval_expr(stmt.expr, env, depth)
        elif isinstance(stmt, EmptyStmt):
            pass
        elif isinstance(stmt, IfStmt):
            cond = self.eval_expr(stmt.cond, env, depth)
            if cond:
                self.exec_stmt(stmt.then_stmt, env, depth)
            elif stmt.else_stmt is not None:
                self.exec_stmt(stmt.else_stmt, env, depth)
        elif isinstance(stmt, WhileStmt):
            while True:
                cond = self.eval_expr(stmt.cond, env, depth)
                if not cond:
                    break
                try:
                    self.exec_stmt(stmt.body, env, depth)
                except ContinueSignal:
                    continue
                except BreakSignal:
                    break
        elif isinstance(stmt, ReturnStmt):
            v = None
            if stmt.expr is not None:
                v = self.eval_expr(stmt.expr, env, depth)
            raise ReturnSignal(v)
        elif isinstance(stmt, BreakStmt):
            raise BreakSignal()
        elif isinstance(stmt, ContinueStmt):
            raise ContinueSignal()
        else:
            raise AssertionError("unknown statement in evaluator")

    def eval_expr(self, e, env, depth):
        if isinstance(e, IntLit):
            return e.value
        if isinstance(e, BoolLit):
            return e.value
        if isinstance(e, StrLit):
            return e.value
        if isinstance(e, Var):
            return env[e.sym.id]
        if isinstance(e, Unary):
            if e.op == "!":
                return not self.eval_expr(e.operand, env, depth)
            # unary '-'
            if e.folded_int is not None:
                return e.folded_int
            v = self.eval_expr(e.operand, env, depth)
            T = e.typ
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
                mask = (1 << 32) - 1 if T == "u32" else (1 << 64) - 1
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
        if isinstance(e, Call):
            vals = [self.eval_expr(arg, env, depth) for arg in e.args]
            if e.name in BUILTIN_SIGS:
                self.call_builtin(e.name, vals)
                return None
            fn = self.funcs[e.name]
            if depth >= MAX_CALL_DEPTH:
                self.trap("R0003", "call depth limit exceeded")
            new_env = {}
            for p, v in zip(fn.params, vals):
                new_env[p.sym.id] = v
            try:
                self.exec_block(fn.body.items, new_env, depth + 1)
            except ReturnSignal as r:
                return r.value
            return None
        raise AssertionError("unknown expression in evaluator")

    def call_builtin(self, name, vals):
        if name == "print_i32" or name == "print_i64":
            self.out.extend(str(vals[0]).encode("ascii"))
        elif name == "print_u32" or name == "print_u64":
            self.out.extend(str(vals[0]).encode("ascii"))
        elif name == "print_bool":
            self.out.extend(b"true" if vals[0] else b"false")
        elif name == "print_str":
            self.out.extend(vals[0])
        elif name == "print_nl":
            self.out.extend(b"\n")
        else:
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


def compile_source(path, data):
    if len(data) > MAX_FILE_SIZE:
        fail("E0205", 1, 1, "source file exceeds 16777216 bytes")
    tokens = Lexer(data).lex()
    program = Parser(tokens).parse_program()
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
        if len(rest) > 1:
            if rest[1] == "--":
                pass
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
        ev = Evaluator(sema.funcs)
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
