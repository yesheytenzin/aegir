# Aegir M5 error and warning reference

This reference documents Aegir `0.6.0-m5` (M5) diagnostic, trap, and warning codes.

Every compile-time diagnostic (`E####`), runtime trap (`R####`), and lint
warning (`W####`) in M5 is
listed here with its meaning, when it fires, a trigger example, and a tested
fix. The normative registry is [`spec/diagnostics.md`](../../spec/diagnostics.md);
diagnostic rendering, streams, and exit codes are in
[`spec/08-errors.md`](../../spec/08-errors.md).

Diagnostic format:

```text
<path>:<line>:<col>: error[E####]: <message>
  <source line text>
  <prefix>^
```

- `<path>` is the file operand unchanged; `<line>` and `<col>` are 1-based and
  `<col>` is a UTF-8 **byte** column (tabs count as one column, multi-byte
  UTF-8 characters count by byte length).
- The base message shown for each code below is the exact required prefix of
  `<message>`; the compiler may append `: <detail>` where the spec allows it.
- Compile errors go to stderr and exit **1**; `aegir check` stops after
  semantic checking and never executes code.
- Traps print `runtime error[R####]: <message>` as the first stderr line,
  followed by deterministic source-located Aegir stack frames
  (`  at <file>:<line>:<col> in <func>`, innermost to outermost, capped at 32,
  then `  ... <N> more frames` if deeper); they flush stdout and exit **101**.
  The first-line message remains exact and may carry `: <detail>` only for
  `R0000`.
- CLI usage/environment errors exit **2** and print `aegir: error: <message>`
  plus a usage line to stderr.
- At most one diagnostic is reported per invocation: a lexical error anywhere
  takes precedence over parse errors, which take precedence over semantic
  errors; each phase stops at its first error.

Fences marked `expect_error=E####` are intentionally invalid trigger programs;
fences marked `expect_exit=101` trap at runtime. All other `agr` fences are
complete valid M1 programs. Expected output follows in a `text` block where
the program prints something; programs that print nothing state that
explicitly.

## Quick index

| Phase | Codes |
|---|---|
| Internal | [E0000](#E0000) |
| Lexical | [E0101](#E0101) [E0102](#E0102) [E0103](#E0103) [E0104](#E0104) [E0105](#E0105) [E0106](#E0106) [E0107](#E0107) |
| Syntax/limits | [E0201](#E0201) [E0202](#E0202) [E0203](#E0203) [E0204](#E0204) [E0205](#E0205) |
| Semantic (M0) | [E0301](#E0301) [E0302](#E0302) [E0303](#E0303) [E0304](#E0304) [E0305](#E0305) [E0306](#E0306) [E0307](#E0307) [E0308](#E0308) [E0309](#E0309) [E0310](#E0310) [E0311](#E0311) [E0312](#E0312) [E0313](#E0313) [E0314](#E0314) [E0315](#E0315) [E0316](#E0316) [E0317](#E0317) [E0318](#E0318) [E0319](#E0319) |
| Semantic (M1 types/match/casts) | [E0320](#E0320) [E0321](#E0321) [E0322](#E0322) [E0323](#E0323) [E0324](#E0324) [E0325](#E0325) [E0326](#E0326) [E0327](#E0327) [E0328](#E0328) [E0329](#E0329) |
| Semantic (ownership/borrows) | [E0401](#E0401) [E0402](#E0402) [E0403](#E0403) [E0404](#E0404) [E0405](#E0405) [E0406](#E0406) [E0407](#E0407) [E0408](#E0408) |
| Semantic (M2 FFI/spawn/Send) | [E0330](#E0330) [E0331](#E0331) [E0332](#E0332) |
| Semantic (M3 contracts) | [E0333](#E0333) |
| Semantic (constants) | [E0352](#E0352) |
| Semantic (floats) | [E0353](#E0353) |
| Semantic (labels/goto/loop forms/defer) | [E0354](#E0354) [E0355](#E0355) [E0357](#E0357) [E0361](#E0361) |
| Semantic (globals/prototypes) | [E0358](#E0358) [E0359](#E0359) |
| Semantic (interpolation format) | [E0360](#E0360) |
| Semantic (traits/constraints) | [E0362](#E0362) [E0363](#E0363) [E0364](#E0364) [E0365](#E0365) [E0366](#E0366) [E0367](#E0367) [E0419](#E0419) [E0420](#E0420) [E0421](#E0421) [E0422](#E0422) [E0423](#E0423) [E0424](#E0424) |
| Semantic (unsafe boundary) | [E0368](#E0368) |
| Semantic (error values) | [E0369](#E0369) [E0370](#E0370) [E0409](#E0409) [E0410](#E0410) [E0411](#E0411) |
| Semantic (module privacy) | [E0371](#E0371) |
| Semantic (concurrency extension) | [E0372](#E0372) [E0373](#E0373) |
| Semantic (concurrency advanced) | [E0439](#E0439) [E0440](#E0440) [E0441](#E0441) |
| Semantic (match extensions) | [E0356](#E0356) |
| Runtime traps | [R0000](#R0000) [R0001](#R0001) [R0002](#R0002) [R0003](#R0003) [R0004](#R0004) [R0005](#R0005) [R0006](#R0006) [R0007](#R0007) [R0008](#R0008) [R0009](#R0009) [R0010](#R0010) [R0011](#R0011) [R0012](#R0012) [R0013](#R0013) [R0014](#R0014) [R0015](#R0015) |

## Internal

### <a id="E0000"></a>E0000 — internal compiler error

**Base message:** `internal compiler error`

**Meaning:** the compiler detected an internal invariant failure (a compiler
bug). It is rendered as `aegir: internal error[E0000]: <detail>` without a
source line or caret and exits 1.

**When it fires:** on an internal compiler invariant failure; a conforming
compiler never reports E0000 for source input within the M1 limits. It cannot
be triggered by a valid or invalid `.agr` program. Direct verified-bytecode→
LLVM IR lowering invariant/unsupported-IR failures and verifier/optimizer
failures also report E0000. Optional backend toolchain/compiler failures
(missing clang/`$LLVM_CC`, LLVM/C compilation or LTO link failure) and
`--backend`/`--emit`/LTO/PGO flag conflicts are exit-1/exit-2 `aegir: error:`
messages, not `E####` diagnostics; no new compile diagnostic codes are needed
for direct LLVM lowering or cross-package LTO.

**Trigger:** not triggerable from source (implementation defect).

**Fix:** there is no source-level fix. Report the compiler bug with the input
and detail message; the implementation must be repaired. See
[`spec/08-errors.md` §08.5](../../spec/08-errors.md).

## Lexical

### <a id="E0101"></a>E0101 — invalid character

**Base message:** `invalid character`

**Meaning:** a byte or byte sequence is not valid in its context: an unknown
punctuation character (e.g. standalone `$`, `#`, `'`, backtick), a single `}`
in interpolated literal text (`$"..."`, where `}}` is the literal escape), a
non-ASCII byte outside a string/comment, invalid UTF-8, a raw NUL byte
anywhere, a raw C0 control byte inside a string or interpolated literal
chunk, or an invalid byte in an interpolation format specifier (outside
`0x21`–`0x7E`, or `"`, `\`, `{`, `}`). (`.`, `:`, `::`, `=>`, single `&`/`|`, `^`, `~`, the shift/
compound-assignment tokens, and `$"` starting an interpolated literal are
valid.) Reported at the offending byte.

**When it fires:** during lexing of the whole file, at the first invalid
byte/sequence in source order (a lexical error anywhere precedes parse and
semantic errors).

**Trigger:**

```agr,expect_error=E0101
i32 main() { return 0; } $
```

**Fix:** remove or replace the character; write strings with escapes (`\n`,
`\t`, `\0`) instead of raw control bytes.

```agr
i32 main() {
    print_str("valid\n");
    return 0;
}
```

Expected output:

```text
valid
```

Spec: §01.1, §01.8, §01.10, §01.12.

### <a id="E0102"></a>E0102 — unterminated string literal

**Base message:** `unterminated string literal`

**Meaning:** the closing `"` is missing before EOF or a raw line terminator,
or a backslash is followed by a line terminator or EOF. This includes an
interpolated string literal `$"..."` whose literal text, nested string, or
`{` placeholder is left unclosed. Reported at the opening `"` of the
innermost unterminated literal.

**When it fires:** during lexing when a string or interpolated string literal
reaches EOF, raw LF/CR in literal text, or backslash followed by line end/EOF
before its closing quote, or a placeholder reaches EOF before `}`.

**Trigger:**

```agr,expect_error=E0102
i32 main() { print_str("hi); return 0; }
```

**Fix:** close the string on the same line; use `\n` for a newline inside a
string literal.

```agr
i32 main() {
    print_str("hi\n");
    return 0;
}
```

Expected output:

```text
hi
```

Spec: §01.7, §01.12.

### <a id="E0103"></a>E0103 — unterminated block comment

**Base message:** `unterminated block comment`

**Meaning:** a `/*` block comment is not closed by `*/` before EOF. Block
comments are non-nested, so the first `*/` closes. Reported at the opening `/`.

**When it fires:** during lexing when EOF is reached before the first `*/`
after a `/*` (including `/*/`).

**Trigger:**

```agr,expect_error=E0103
/* unfinished comment
```

**Fix:** add `*/`; remember comments do not nest.

```agr
/* finished comment */
i32 main() {
    return 0;
}
```

Expected output: none (exit 0).

Spec: §01.4.

### <a id="E0104"></a>E0104 — invalid escape sequence

**Base message:** `invalid escape sequence`

**Meaning:** inside a string or interpolated literal chunk, `\` is followed
by a byte other than `n`, `t`, `r`, `\`, `"`, or `0`. Reported at the `\`.

**When it fires:** during lexing when a backslash in a string or
interpolated literal chunk is followed by any byte other than the six allowed
escape characters (backslash followed by EOF/line end is E0102 instead).

**Trigger:**

```agr,expect_error=E0104
i32 main() { print_str("\q"); return 0; }
```

**Fix:** use one of the six allowed escapes; leave other characters
unescaped.

```agr
i32 main() {
    print_str("tab:\tquote:\"slash:\\done\n");
    return 0;
}
```

Expected output:

```text
tab:	quote:"slash:\done
```

Spec: §01.7, §01.12.

### <a id="E0105"></a>E0105 — identifier exceeds 255 bytes

**Base message:** `identifier exceeds 255 bytes`

**Meaning:** an identifier token is 256 bytes or longer. Identifiers are ASCII
`[A-Za-z_][A-Za-z0-9_]*` with maximum length 255 bytes. Reported at the first
byte of the identifier.

**When it fires:** during lexing when an identifier token's length is greater
than 255 bytes.

**Trigger:** a program containing a 256-character identifier, for example
`i32 aaaa...a = 0;` with 256 `a` characters (tested in
`tests/conformance/diagnostics/e0105_identifier_too_long.agr`).

**Fix:** shorten the identifier to 255 bytes or fewer.

```agr
i32 main() {
    i32 counter = 1;
    print_i32(counter);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

Spec: §01.5, §01.9.

### <a id="E0106"></a>E0106 — integer literal out of range

**Base message:** `integer literal out of range`

**Meaning:** a decimal integer literal's mathematical value exceeds
18,446,744,073,709,551,615 (`2^64 - 1`). This is a lexical error independent
of the literal's eventual type. Reported at the first digit of the literal.

**When it fires:** during lexing when a decimal integer literal's value is
greater than `2^64 - 1` (contextual range errors within that limit are E0317).

**Trigger:**

```agr,expect_error=E0106
i32 main() { u64 x = 18446744073709551616; return 0; }
```

**Fix:** use a value in `0 .. 2^64-1` (underscores are allowed between
digits).

```agr
i32 main() {
    u64 x = 18446744073709551615;
    print_u64(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
18446744073709551615
```

Spec: §01.6.

### <a id="E0107"></a>E0107 — string literal exceeds 65535 bytes

**Base message:** `string literal exceeds 65535 bytes`

**Meaning:** the decoded value of a string literal is longer than 65,535
bytes (escapes decode to one byte; UTF-8 characters count by byte length).
For an interpolated literal `$"..."`, the sum of all decoded literal chunks
must also be at most 65,535 bytes. Reported at the opening `"`.

**When it fires:** during lexing when a string literal's decoded byte length,
or the total decoded literal chunks of one interpolated literal, exceeds
65,535 bytes.

**Trigger:** a string literal whose decoded length exceeds 65,535 bytes, for
example a quoted run of 65,536 `a` characters (tested in
`tests/conformance/diagnostics/e0107_string_too_long.agr`).

**Fix:** shorten the literal to at most 65,535 decoded bytes and print it in
pieces if needed.

```agr
i32 main() {
    str greeting = "hello";
    print_str(greeting);
    print_nl();
    return 0;
}
```

Expected output:

```text
hello
```

Spec: §01.7, §01.9, §01.12.

## Syntax and limits

### <a id="E0201"></a>E0201 — unexpected token

**Base message:** `unexpected token`

**Meaning:** a token appears where a syntactic category starts but cannot
begin that category: e.g. a top-level stray `;`/`}`/`return`/operator, or a
block/statement starting with `)`, `else`, `+`, `=`, `,`. Reported at the
offending token.

**When it fires:** during parsing when the next token is not in the FIRST set
of the required syntactic category (and is not one of the specific E0204
malformed-declaration forms).

**Trigger:**

```agr,expect_error=E0201
; i32 main() { return 0; }
```

**Fix:** remove the stray token; start top-level items with a type and a
function declaration.

```agr
i32 main() {
    return 0;
}
```

Expected output: none (exit 0).

Spec: §02.7.

### <a id="E0202"></a>E0202 — expected token

**Base message:** `expected token`

**Meaning:** a required token is missing: `;` at the end of a statement,
`)`/`(` in a call or condition, `{` for a function body, `}` to close a block,
an identifier after a type, `=` in a local declaration, or `,`/`)` in an
argument/parameter list. Reported at the offending token or EOF position; the
detail may name the expected token.

**When it fires:** during parsing when the parser requires a specific token,
keyword, type, or identifier and the next token is different (including EOF).

**Trigger (`return 0` lacks `;` before `}`):**

```agr,expect_error=E0202
i32 main() { return 0 }
```

**Fix:** add the missing token.

```agr
i32 main() {
    i32 x = 1;
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

Spec: §02.7.

### <a id="E0203"></a>E0203 — expected expression

**Base message:** `expected expression`

**Meaning:** an expression is required but the next token cannot start one:
after `=`, after a binary/unary operator, after `(`, in an empty call argument
slot `f(,1)`, before `)` in an empty condition, or in an empty interpolation
placeholder `{}` (reported at `}`). (`return;` is parsed as a form without a
value and is handled by E0308, not E0203.) Reported at the offending token or
EOF.

**When it fires:** during parsing when an expression is required and the next
token is not an expression start.

**Trigger:**

```agr,expect_error=E0203
i32 main() { i32 x = ; return 0; }
```

**Fix:** provide an expression.

```agr
i32 main() {
    i32 x = 1;
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

Spec: §02.7.

### <a id="E0204"></a>E0204 — declaration not allowed here

**Base message:** `declaration not allowed here`

**Meaning:** a declaration appears in a position that does not allow it:
legacy top-level global variable syntax (`i32 x = 1;` or `i32 x;`; explicit
mutable globals use `global NAME: Type = expr;`, §06.14), nested functions or
nested prototypes inside a block (`i32 f();`), a `global` declaration inside a
block or statement position, or a declaration (`i32 x = 1;`, `const X: i32 =
1;`, struct/enum, etc.) as the unbraced body of `if`/`else`/`while`/`for` or a
match arm, or `const` where only a statement is allowed. `const` as a direct
block item is accepted as a block-scope constant (§06.13); a top-level
bodyless non-extern function is a prototype (§06.15). Reported at the
identifier, or first token of the declaration per §02.7.

**When it fires:** during parsing when a declaration form appears in one of
those forbidden positions.

**Trigger (global variable at top level):**

```agr,expect_error=E0204
i32 x = 1; i32 main() { return 0; }
```

**Fix:** declare locals inside a block (for an `if`/`while` body, add braces);
every function has a body at top level.

```agr
i32 main() {
    i32 x = 1;
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

Spec: §02.7, §05.6, §06.2.

### <a id="E0205"></a>E0205 — limit exceeded

**Base message:** `limit exceeded`

**Meaning:** a normative implementation limit is exceeded: source file over
16,777,216 bytes (reported at 1:1), block nesting depth over 256, statement
nesting depth over 256, expression delimiter/unary/interpolation nesting
depth over 256, or more than 255 parameters in one function. Reported at the
token that exceeds the limit (or 1:1 for file size; nested `$` for
interpolation depth).

**When it fires:** during the driver's file-size check or during parsing when
a nesting/depth/parameter limit would be exceeded.

**Trigger:** nesting 257 blocks, or 257 open parentheses, or a function with
256 parameters, or a file larger than 16 MiB (tested in
`tests/conformance/diagnostics/e0205_limit_exceeded.agr`).

**Fix:** reduce nesting and parameter counts; split logic into separate
functions.

```agr
i32 main() {
    i32 x = 1;
    if (x == 1) {
        return 0;
    }
    return 1;
}
```

Expected output: none (exit 0).

Spec: §01.9, §01.12, §02.6.

## Semantic

### <a id="E0301"></a>E0301 — unknown identifier

**Base message:** `unknown identifier`

**Meaning:** an identifier used as a value does not resolve to any visible
local, block constant, or module constant and is not a function/builtin name
(a function name used as a value is E0316). This includes using a variable
before its declaration point or outside its scope, and referencing a later
block constant in the same block before that declaration is in scope (§06.13).
Reported at the identifier.

**When it fires:** during semantic checking of a value-position identifier
that is not found in any visible block scope.

**Trigger:**

```agr,expect_error=E0301
i32 main() { i32 x = y; return 0; }
```

**Fix:** declare and initialize the variable before use in the same or an
enclosing block.

```agr
i32 main() {
    i32 y = 7;
    i32 x = y;
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
7
```

Spec: §03.3, §03.6.

### <a id="E0302"></a>E0302 — duplicate declaration

**Base message:** `duplicate declaration`

**Meaning:** a local variable or block constant is redeclared in the same
block scope (including a parameter name at the top level of the function
body), or two top-level functions share a name, or a function has a builtin's
name, or a module constant duplicates a function/builtin/module constant name.
Reported at the second declaration's identifier. Inner-block shadowing
(including a block constant shadowing a module constant or outer local) is
**allowed** and is not E0302.

**When it fires:** during the signature pass for duplicate top-level/builtin
function names, or during the body pass when a local declaration duplicates a
name already in the same scope.

**Trigger:**

```agr,expect_error=E0302
i32 main() { i32 x = 1; i32 x = 2; return x; }
```

**Fix:** rename one declaration; use a nested block only if shadowing is
intended.

```agr
i32 main() {
    i32 x = 1;
    {
        i32 x = 2;
        print_i32(x);
        print_nl();
    }
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
2
1
```

Spec: §03.5, §03.6, §06.2.

### <a id="E0303"></a>E0303 — unknown type

**Base message:** `unknown type`

**Meaning:** a type name is an identifier that is not one of the seven
built-in type keywords (`void`, `bool`, `i32`, `i64`, `u32`, `u64`, `str`).
User-defined types are declared in the type namespace in M1. Reported at the type token.

**When it fires:** during the signature pass or body pass when a return type,
parameter type, or local declaration type is an identifier that is not a
built-in type keyword.

**Trigger:**

```agr,expect_error=E0303
int main() { return 0; }
```

**Fix:** use a built-in type.

```agr
i32 main() {
    return 0;
}
```

Expected output: none (exit 0).

Spec: §03.1, §03.5.

### <a id="E0304"></a>E0304 — type mismatch in initializer

**Base message:** `type mismatch in initializer`

**Meaning:** the initializer of a local declaration does not have the
declared type (no implicit conversions; integer literal range errors are
E0317 instead). Includes using a `void` call as an initializer. Reported at
the first token of the initializer expression.

**When it fires:** during the body pass after checking a local declaration's
initializer against the declared non-`void` type.

**Trigger:**

```agr,expect_error=E0304
i32 main() { i32 x = true; return 0; }
```

**Fix:** make the initializer exactly the declared type.

```agr
i32 main() {
    bool ok = true;
    print_bool(ok);
    print_nl();
    return 0;
}
```

Expected output:

```text
true
```

Spec: §03.4.

### <a id="E0305"></a>E0305 — wrong number of arguments

**Base message:** `wrong number of arguments`

**Meaning:** a function call passes a different number of arguments than the
callee's parameter count (user function or builtin). Reported at the callee
identifier.

**When it fires:** during expression checking when a call's argument count
differs from the callee's declared parameter count (checked before argument
types).

**Trigger:**

```agr,expect_error=E0305
i32 add(i32 a, i32 b) { return a + b; }
i32 main() { return add(1); }
```

**Fix:** pass exactly the required arguments.

```agr
i32 add(i32 a, i32 b) {
    return a + b;
}

i32 main() {
    print_i32(add(1, 2));
    print_nl();
    return 0;
}
```

Expected output:

```text
3
```

Spec: §03.2, §03.3, §06.6.

### <a id="E0306"></a>E0306 — wrong argument type

**Base message:** `wrong argument type`

**Meaning:** a call argument has a different type from the parameter's
declared type (no implicit conversion; integer literal range errors are E0317
instead), or an interpolated string placeholder expression has a type other
than `str`, `bool`, `i32`, `i64`, `u32`, `u64`, `f32`, or `f64` (void, arrays,
structs, enums, references, handles, `Thread`, `buf`; there is no implicit
conversion). Reported at the first token of the argument or placeholder
expression.

**When it fires:** during expression checking when an argument's type is not
identical to the parameter's declared type, or when checking a `$"..."` gap
expression whose type is unsupported. A format-specifier component incompatible with
an otherwise supported placeholder type is `E0360`, not `E0306`.

**Trigger:**

```agr,expect_error=E0306
i32 main() {
    print_i32(true);
    return 0;
}
```

Equivalently, `str s = $"x {print_nl()}";` reports E0306 at the placeholder
expression.

**Fix:** pass an argument of the exact parameter type (use the matching
`print_*` builtin for other types), or interpolate only a `str`, `bool`,
integer, or float value (convert explicitly with `as` or a formatting helper).

```agr
i32 main() {
    print_i32(1);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

Spec: §03.3, §03.4, §03.21.

### <a id="E0307"></a>E0307 — condition must have type bool

**Base message:** `condition must have type bool`

**Meaning:** the condition of `if` or `while` is not `bool`. There is no
truthiness; integers, `str`, and `void` are rejected. Reported at the first
token of the condition expression.

**When it fires:** during the body pass when an `if` or `while` condition
expression does not check as `bool`.

**Trigger:**

```agr,expect_error=E0307
i32 main() { if (1) { return 0; } return 0; }
```

**Fix:** write a boolean condition such as a comparison.

```agr
i32 main() {
    if (1 == 1) {
        print_str("yes\n");
    }
    return 0;
}
```

Expected output:

```text
yes
```

Spec: §03.4, §05.6, §05.7.

### <a id="E0308"></a>E0308 — invalid return

**Base message:** `invalid return`

**Meaning:** `return;` in a non-`void` function (reported at `return`);
`return expr;` in a `void` function (reported at `return`); or `return expr;`
whose type differs from the declared return type (reported at the expression
start). Literal range errors are E0317. `return;` with no value parses
correctly and is checked here, not E0203.

**When it fires:** during the body pass when checking a `return` statement's
form or returned expression against the enclosing function's return type.

**Trigger:**

```agr,expect_error=E0308
i32 main() { return true; }
```

**Fix:** return a value of the declared return type, and use bare `return;`
only in `void` functions.

```agr
i32 negate(i32 x) {
    return -x;
}

i32 main() {
    print_i32(negate(7));
    print_nl();
    return 0;
}
```

Expected output:

```text
-7
```

Spec: §03.4, §05.9.

### <a id="E0309"></a>E0309 — break or continue outside loop

**Base message:** `break or continue outside loop`

**Meaning:** an unlabeled `break` or `continue` is not lexically inside the
body of a `while`, `for`, `loop`, or `do ... while` statement. Reported at the
keyword. (A labeled jump naming an unknown/non-enclosing label is `E0354` at
the label identifier.)

**When it fires:** during the body pass when an unlabeled `break;` or
`continue;` is encountered with no lexically enclosing loop body.

**Trigger:**

```agr,expect_error=E0309
i32 main() { break; return 0; }
```

**Fix:** place `break`/`continue` inside a loop body (possibly nested in
`if`/blocks there).

```agr
i32 main() {
    i32 n = 0;
    while (true) {
        n = n + 1;
        if (n == 3) {
            break;
        }
    }
    print_i32(n);
    print_nl();
    return 0;
}
```

Expected output:

```text
3
```

Spec: §05.8.

### <a id="E0310"></a>E0310 — assignment to undeclared variable

**Base message:** `assignment to undeclared variable`

**Meaning:** the target identifier of an assignment statement does not
resolve to a visible local or parameter (if the name is a function/builtin
name, E0316 is reported instead). Reported at the target identifier.

**When it fires:** during the body pass when resolving the left-hand
identifier of an assignment statement in the value namespace.

**Trigger:**

```agr,expect_error=E0310
i32 main() { x = 1; return 0; }
```

**Fix:** declare the variable with an initializer before assigning.

```agr
i32 main() {
    i32 x = 0;
    x = 1;
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

Spec: §05.3.

### <a id="E0311"></a>E0311 — assignment type mismatch

**Base message:** `assignment type mismatch`

**Meaning:** the right-hand side of an assignment does not have the target
variable's declared type (no implicit conversion; literal range errors are
E0317). Reported at the first token of the RHS expression.

**When it fires:** during the body pass when checking an assignment's RHS
against the target variable's declared type.

**Trigger:**

```agr,expect_error=E0311
i32 main() { i32 x = 0; x = true; return 0; }
```

**Fix:** assign a value of exactly the variable's declared type.

```agr
i32 main() {
    i32 x = 0;
    x = 2;
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
2
```

Spec: §05.3.

### <a id="E0312"></a>E0312 — missing return

**Base message:** `missing return`

**Meaning:** a non-`void` function's body does not guarantee return under the
structural rule of §05.10: a block guarantees return if it contains a
guaranteeing statement; an `if` only if both branches guarantee; a `while`,
`for`, `loop`, or `do ... while` never guarantees, even `while (true)` or
`loop { return x; }`. Reported at the closing `}` of the function body.

**When it fires:** after a non-`void` function body typechecks successfully
but the structural guaranteed-return check fails.

**Trigger:**

```agr,expect_error=E0312
i32 f(i32 x) { if (x > 0) { return 1; } }
i32 main() { return f(1); }
```

**Fix:** return on every path (add the missing branch and/or a final return).

```agr
i32 f(i32 x) {
    if (x > 0) {
        return 1;
    } else {
        return 0;
    }
}

i32 main() {
    print_i32(f(5));
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

Spec: §05.10.

### <a id="E0313"></a>E0313 — duplicate parameter

**Base message:** `duplicate parameter`

**Meaning:** two parameters of the same function have the same name. Reported
at the second parameter's identifier.

**When it fires:** during the signature pass when a parameter name duplicates
an earlier parameter name in the same function.

**Trigger:**

```agr,expect_error=E0313
i32 f(i32 a, i32 a) { return a; }
i32 main() { return f(1, 2); }
```

**Fix:** rename one parameter.

```agr
i32 add(i32 a, i32 b) {
    return a + b;
}

i32 main() {
    print_i32(add(1, 2));
    print_nl();
    return 0;
}
```

Expected output:

```text
3
```

Spec: §03.5, §06.4.

### <a id="E0314"></a>E0314 — invalid operand type for operator

**Base message:** `invalid operand type for operator`

**Meaning:** an operator's operand type(s) violate the typing rules:
arithmetic or bitwise/shift (`& | ^ << >>`) on non-numeric or mixed types;
`%`, bitwise/shift, or unary `~` on floats; `*`/`/`/`+`/`-` mixing integers and
floats or `f32` and `f64`; unary `-` on `u32`/`u64`/`bool`/`str`/`void`;
`!`/`&&`/`||` on non-`bool`; `< <= > >=` on non-numeric types (including
`bool`), mixed numeric types, or a mixed `str`/non-`str` pair (two `str`
operands are valid bytewise lexicographic ordering); `== !=` on mixed types
(including integer/float and `f32`/`f64`), `str` vs non-`str`, or `bool` vs
numbers; any operator on `void`; a compound assignment whose target is not
numeric, a float target with `%=`/bitwise/shift, or a RHS that does not match
the target type. Reported at the operator token.

**When it fires:** during expression checking when operand types fail the
operator's typing rule (including mixing two distinct real integer/float types
or an integer with a float).

**Trigger:**

```agr,expect_error=E0314
i32 main() { i32 x = true + 1; return 0; }
```

**Fix:** give both operands valid types for the operator (same integer/float
type or two `str` for comparisons/equality; integers for `%`, bitwise/shift,
and `~`; `bool` for `!`/`&&`/`||`; convert explicitly with `as`).

```agr
i32 main() {
    i32 x = 1 + 2;
    bool ok = true && !false;
    print_i32(x);
    print_str(" ");
    print_bool(ok);
    print_nl();
    return 0;
}
```

Expected output:

```text
3 true
```

Spec: §03.3, §04.5–§04.8, §04.18, §04.20.

### <a id="E0315"></a>E0315 — invalid main function

**Base message:** `invalid main function`

**Meaning:** the file has no `main` function (reported at 1:1), or `main`
does not have exactly the signature `i32 main()` with no parameters (reported
at the `main` identifier). `void main()` and `i32 main(i32 x)` are E0315; a
duplicate `main` is E0302 first.

**When it fires:** after the signature pass: missing `main` is reported at
1:1; a resolved `main` signature other than `i32 main()` is reported at the
`main` identifier.

**Trigger (no `main`):**

```agr,expect_error=E0315
i32 not_main() { return 0; }
```

**Fix:** define `i32 main()` with no parameters and a guaranteed `return` of
an `i32`.

```agr
i32 main() {
    return 0;
}
```

Expected output: none (exit 0).

Spec: §06.5.

### <a id="E0316"></a>E0316 — function name cannot be used as a variable

**Base message:** `function name cannot be used as a variable`

**Meaning:** a top-level function or builtin name appears where a value or
assignment target is required and no local with that name shadows it in the
value namespace (for example `i32 x = f;` or `f = 1;`). Calls `f(...)` are not
affected. Reported at the identifier.

**When it fires:** during value lookup for an identifier expression or
assignment target when the name resolves to a function/builtin and no local
shadows it.

**Trigger:**

```agr,expect_error=E0316
i32 f() { return 0; }
i32 main() { i32 x = f; return 0; }
```

**Fix:** call the function to obtain its value; assign only to locals.

```agr
i32 f() {
    return 5;
}

i32 main() {
    i32 x = f();
    print_i32(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
5
```

Spec: §03.3, §03.6, §06.6.

### <a id="E0317"></a>E0317 — integer literal out of range for type

**Base message:** `integer literal out of range for type`

**Meaning:** an integer literal (or folded negated literal) is outside the
range of its contextual integer type, e.g. `i32 x = 2147483648;` or
`u32 x = -1;`. The literal itself was within `2^64-1` (otherwise E0106 wins at
lex time). Reported at the first token of the literal, including the `-` of a
folded negated literal.

**When it fires:** during contextual checking when an integer literal value
is outside the minimum..maximum range of the integer type it is checked
against.

**Trigger:**

```agr,expect_error=E0317
i32 main() { i32 x = 2147483648; return 0; }
```

**Fix:** use a type that can represent the value, or choose a literal in
range.

```agr
i32 main() {
    i64 x = 2147483648;
    print_i64(x);
    print_nl();
    return 0;
}
```

Expected output:

```text
2147483648
```

Spec: §03.3, §03.4.

### <a id="E0318"></a>E0318 — unknown function

**Base message:** `unknown function`

**Meaning:** the callee identifier of a call is not a declared top-level
function or one of the builtins. Locals are not callable and do not
create functions. Reported at the callee identifier.

**When it fires:** during expression checking when a call's callee is not in
the function namespace (checked before argument types; locals are ignored).

**Trigger:**

```agr,expect_error=E0318
i32 main() { missing(); return 0; }
```

**Fix:** define the function anywhere in the same file (forward references
are fine) or fix the spelling.

```agr
i32 answer() {
    return 42;
}

i32 main() {
    print_i32(answer());
    print_nl();
    return 0;
}
```

Expected output:

```text
42
```

Spec: §03.3, §03.6, §06.3.

### <a id="E0319"></a>E0319 — void is only valid as a function return type

**Base message:** `void is only valid as a function return type`

**Meaning:** `void` is used as the type of a local variable or a function
parameter. (`void` return types are valid for non-`main` functions; `void
main()` is E0315.) Reported at the `void` token.

**When it fires:** during the signature pass for a `void` parameter type, or
during the body pass for a local declaration with type `void`.

**Trigger:**

```agr,expect_error=E0319
i32 main() { void x = 1; return 0; }
```

**Fix:** give variables and parameters a value type; only function return
types may be `void`.

```agr
void greet() {
    print_str("hello\n");
}

i32 main() {
    greet();
    return 0;
}
```

Expected output:

```text
hello
```

Spec: §03.1, §03.4, §03.5.

## Runtime traps

Traps print exactly one line to stderr, flush stdout first, and exit **101**.
They do not use the three-line diagnostic format and have no source location.

### <a id="R0000"></a>R0000 — internal VM error

**Base message:** `internal VM error` (an optional `: <detail>` may follow)

**Meaning:** the VM received malformed bytecode or detected an internal
invariant failure (a compiler/VM defect). The stderr line is
`runtime error[R0000]: internal VM error` (optionally with `: <detail>`).
Verified bytecode from a conforming compiler must never trigger it.

**When it fires:** at runtime only when the VM receives malformed bytecode or
an internal invariant fails; no source program triggers it deliberately.

**Trigger:** not triggerable by a source program (implementation defect).

**Fix:** no source-level fix; repair the VM/compiler bug and add a regression
test (including bytecode verifier unit tests).

Spec: §04.11, §08.2, §08.6.

### <a id="R0001"></a>R0001 — division by zero / modulo by zero

**Base message:** `division by zero` for `/`; `modulo by zero` for `%`

**Meaning:** an evaluated integer `/` or `%` has divisor 0. Stderr is exactly
`runtime error[R0001]: division by zero` for `/` or
`runtime error[R0001]: modulo by zero` for `%`. Any integer type (`i32`,
`i64`, `u32`, `u64`) traps.

**When it fires:** at runtime when an integer division or remainder operation
is evaluated with divisor value 0.

**Trigger:**

```agr,expect_exit=101
i32 main() {
    i32 a = 1;
    i32 b = 0;
    return a / b;
}
```

Expected stderr:

```text
runtime error[R0001]: division by zero
```

**Fix:** check the divisor before dividing, or ensure it is nonzero by
construction.

```agr
i32 main() {
    i32 a = 10;
    i32 b = 2;
    if (b != 0) {
        print_i32(a / b);
        print_nl();
    }
    return 0;
}
```

Expected output:

```text
5
```

Spec: §04.6, §04.11, §08.2.

### <a id="R0002"></a>R0002 — integer overflow

**Base message:** `integer overflow`

**Meaning:** a checked signed `i32`/`i64` operation produces a result not
representable in the type: `+`, `-`, `*`, unary `-` on the minimum value, or
`min / -1` and `min % -1`. Also any integer shift (`<<`, `>>`, `<<=`, `>>=`)
whose shift count is negative or at least the type width (32 or 64).
Unsigned arithmetic wraps and bitwise ops never trigger R0002 otherwise.
Stderr is exactly `runtime error[R0002]: integer overflow`.

**When it fires:** at runtime when a signed `i32`/`i64` arithmetic operation
or unary negation overflows the type's range, or a shift count is outside
`0..width-1`.

**Trigger:**

```agr,expect_exit=101
i32 main() {
    i32 x = 2147483647;
    return x + 1;
}
```

Expected stderr:

```text
runtime error[R0002]: integer overflow
```

**Fix:** use a wider type, guard the shift count to `0..width-1`, or
restructure the arithmetic so intermediate results stay in range.

```agr
i32 main() {
    i64 x = 2147483647;
    i64 y = x + 1;
    print_i64(y);
    print_nl();
    return 0;
}
```

Expected output:

```text
2147483648
```

Spec: §04.5, §04.6, §04.11, §04.20, §08.2.

### <a id="R0003"></a>R0003 — call depth limit exceeded

**Base message:** `call depth limit exceeded`

**Meaning:** a user-function call would create a 1025th simultaneously active
activation frame. The maximum is 1024 active calls including `main` as
activation 1; builtins do not count. Stderr is exactly
`runtime error[R0003]: call depth limit exceeded`.

**When it fires:** at runtime before entering a user function when the call
would exceed 1024 simultaneously active user-function activations (arguments
have already been evaluated).

**Trigger:**

```agr,expect_exit=101
i32 down(i32 n) {
    return down(n + 1);
}

i32 main() {
    return down(0);
}
```

Expected stderr:

```text
runtime error[R0003]: call depth limit exceeded
```

**Fix:** ensure recursion has a base case and stays within 1024 active calls;
use a `while` loop for deep iteration.

```agr
i32 countdown(i32 n) {
    if (n <= 0) {
        return 0;
    }
    return countdown(n - 1);
}

i32 main() {
    print_i32(countdown(5));
    print_nl();
    return 0;
}
```

Expected output:

```text
0
```

Spec: §04.3, §04.11, §08.2.


### <a id="R0004"></a>R0004 — thread creation failed

**Base message:** `thread creation failed`

**Meaning:** a `spawn` expression could not create an OS thread (for example
`pthread_create` failed due to resource exhaustion). Stderr is exactly
`runtime error[R0004]: thread creation failed`, stdout is flushed, and the
process exits 101.

**When it fires:** at runtime in a `spawn` expression when the OS thread
cannot be created; not triggerable by a normal source program under normal
resource limits.

**Trigger:** resource exhaustion only (implementation/runtime path).

**Fix:** reduce concurrent thread creation or raise host resource limits;
propagate the failure outside the program. See `spec/concurrency.md` §10.1.

Spec: §08.2, §10.1.

### <a id="R0005"></a>R0005 — external call unavailable in VM

**Base message:** `external call unavailable in VM`

**Meaning:** execution reached a call to an `extern "C"` function while
running on the dev VM or reference interpreter, which do not link host C
symbols. Stderr is exactly
`runtime error[R0005]: external call unavailable in VM` and the process exits
101.

**When it fires:** at runtime in `aegir run` (VM) or the reference interpreter
when an `extern` function call is executed. `aegir check` accepts the program
and `aegir build`/`aegir run --release` link and call the C symbol.

**Trigger:**

```agr,expect_exit=101
extern "C" i32 abs(i32 x);
i32 main() {
    return abs(-5);
}
```

Expected stderr (VM):

```text
runtime error[R0005]: external call unavailable in VM
```

**Fix:** build/run natively with `aegir build` or `aegir run --release`, or
avoid calling `extern` functions in VM-only execution.

```agr
extern "C" i32 abs(i32 x);
i32 main() {
    print_i32(abs(-5));
    print_nl();
    // expect-exit: 101
    // expect-stderr: runtime error[R0005]: external call unavailable in VM
    return 0;
}
```

Expected native output (VM traps R0005): `5`.

Spec: §08.2, §11.1.

## M1 types, enums, match, and casts

### <a id="E0320"></a>E0320 — unknown field

**Base message:** `unknown field`

**Meaning:** a field name used in `base.field` or in a struct literal is not a
field declared by the struct type. Reported at the field identifier token.
Spec: §03.9, §06.8.

**When it fires:** during semantic checking of field access or a struct literal.

**Trigger:**

```agr,expect_error=E0320
struct Point { i32 x; }
i32 main() {
    Point p = Point { x: 1 };
    return p.z;
}
```

**Fix:** use one of the declared fields.

```agr
struct Point { i32 x; }
i32 main() {
    Point p = Point { x: 1 };
    print_i32(p.x);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

### <a id="E0321"></a>E0321 — missing field in struct literal

**Base message:** `missing field in struct literal`

**Meaning:** a struct literal omitted one or more declared fields. Fields may
be written in any order but every declared field must appear exactly once.
Reported at the struct type name token. Fields already listed are checked in
source order before missing-field validation. Spec: §03.9, §06.8.

**When it fires:** during semantic checking of a struct literal after its
present fields are validated.

**Trigger:**

```agr,expect_error=E0321
struct Point { i32 x; i32 y; }
i32 main() {
    Point p = Point { x: 1 };
    return 0;
}
```

**Fix:** initialize every declared field.

```agr
struct Point { i32 x; i32 y; }
i32 main() {
    Point p = Point { x: 1, y: 2 };
    print_i32(p.x + p.y);
    print_nl();
    return 0;
}
```

Expected output:

```text
3
```

### <a id="E0322"></a>E0322 — not a struct

**Base message:** `not a struct`

**Meaning:** field access or field assignment was applied to a base that is
not a struct or reference to a struct (after auto-deref), a struct literal
named a non-struct type, or a field chain continued through a Copy scalar
field. Reported at the field token (or type name token for a literal).
Spec: §03.9, §04.13, §06.8.

**When it fires:** during semantic checking of field access, field assignment,
or struct literal type resolution.

**Trigger:**

```agr,expect_error=E0322
i32 main() {
    i32 x = 1;
    return x.y;
}
```

**Fix:** access `.` only on struct values or references to structs.

```agr
struct Point { i32 y; }
i32 main() {
    Point p = Point { y: 3 };
    print_i32(p.y);
    print_nl();
    return 0;
}
```

Expected output:

```text
3
```

### <a id="E0323"></a>E0323 — invalid enum variant

**Base message:** `invalid enum variant`

**Meaning:** an unknown variant name was used in `Enum::Variant`, the type
before `::` is not an enum, or a match pattern names an enum different from the
scrutinee's enum. Reported at the variant token (or enum/type name token for a
wrong/non-enum type). Spec: §03.9, §04.13, §06.9.

**When it fires:** during semantic checking of an enum constructor or match
pattern.

**Trigger:**

```agr,expect_error=E0323
enum E { A, B }
i32 main() {
    E e = E::C;
    return 0;
}
```

**Fix:** use a declared variant of that enum.

```agr
enum E { A, B }
i32 main() {
    E e = E::B;
    match (e) {
        E::A => {
            print_i32(1);
            print_nl();
        }
        E::B => {
            print_i32(2);
            print_nl();
        }
    }
    return 0;
}
```

Expected output:

```text
2
```

### <a id="E0324"></a>E0324 — invalid cast

**Base message:** `invalid cast`

**Meaning:** `as` was used with a source type other than a scalar integer,
`f32`/`f64`, or `bool`, or a target type that is not an integer or `f32`/`f64`
type (targets `bool`, `str`, `void`, structs, and enums are invalid).
Reference targets report `E0327`; unknown target type names report `E0303`.
Reported at the `as` token. Spec: §03.10, §04.12.

**When it fires:** during semantic checking of a cast expression.

**Trigger:**

```agr,expect_error=E0324
i32 main() {
    str s = "x";
    i32 n = s as i32;
    return 0;
}
```

**Fix:** cast only between scalar bool/integer/float types (to an integer or
float target); use explicit operations/fields for other conversions.

```agr
i32 main() {
    i32 x = -1;
    u32 y = x as u32;
    print_u32(y);
    print_nl();
    return 0;
}
```

Expected output:

```text
4294967295
```

### <a id="E0325"></a>E0325 — non-exhaustive match

**Base message:** `non-exhaustive match`

**Meaning:** a match statement or match expression has no unguarded arm
covering at least one runtime value of its scrutinee type: an enum variant is
uncovered with no unguarded `_`, a `bool` value is uncovered with no unguarded
`_`, an integer scrutinee lacks an unguarded `_`, or there are zero arms.
Guarded arms never contribute coverage. Reported at the `match` keyword after
all arms have been validated and checked. Spec: §03.9, §04.14, §05.12.

**When it fires:** after semantic checking of all arms of a match statement or
expression.

**Trigger:**

```agr,expect_error=E0325
enum E { A, B }
i32 main() {
    E e = E::A;
    match (e) {
        E::A => { }
    }
    return 0;
}
```

**Fix:** add an arm for every variant of the enum.

```agr
enum E { A, B }
i32 main() {
    E e = E::B;
    match (e) {
        E::A => { print_i32(1); }
        E::B => { print_i32(2); }
    }
    print_nl();
    return 0;
}
```

Expected output:

```text
2
```

### <a id="E0326"></a>E0326 — invalid match

**Base message:** `invalid match`

**Meaning:** a match scrutinee does not have enum, `bool`, or integer type; an
arm duplicates an earlier unguarded pattern or is unreachable (same enum
variant, bool/integer literal, any arm after an unguarded `_`, or an arm after
all enum variants/bool values are covered); a pattern's kind is incompatible
with the scrutinee type (for example a bool pattern on an integer scrutinee);
or an enum pattern binding count differs from the variant payload count.
Reported at the scrutinee start, the duplicate/unreachable pattern token
(variant token for enum arms, pattern start token otherwise), the incompatible
pattern start token, or the arity-mismatched variant token. Spec: §03.9,
§04.14, §05.12.

**When it fires:** during semantic checking of a match statement/expression
scrutinee or pattern.

**Trigger:**

```agr,expect_error=E0326
enum E { A(i32), B }
i32 main() {
    E e = E::A(1);
    match (e) {
        E::A => { }
        E::B => { }
    }
    return 0;
}
```

**Fix:** bind exactly the payload entries of the variant.

```agr
enum E { A(i32), B }
i32 main() {
    E e = E::A(7);
    match (e) {
        E::A(v) => { print_i32(v); }
        E::B => { print_i32(0); }
    }
    print_nl();
    return 0;
}
```

Expected output:

```text
7
```

### <a id="E0327"></a>E0327 — reference type is only allowed as a parameter, local, or return type

**Base message:** `reference type is only allowed as a parameter, local, or return type`

**Meaning:** a reference type `&T`/`&mut T` appeared in a remaining
disallowed type position: a cast target, constant or global declaration type,
or explicit slot builtin type argument. References are accepted as function
parameters, lexically scoped local declarations, non-escaping returns, struct
fields, enum payloads, reference-array elements (`&T[N]`), and generic type
arguments subject to the lexical-origin rules of §07.2. Reported at the
reference type start (`&` token). Spec: §03.1, §06.4, §07.2.

**When it fires:** when resolving a type in a disallowed position.

**Trigger:**

```agr,expect_error=E0327
i32 main() {
    i32 x = 1;
    x = x as &i32;
    return 0;
}
```

**Fix:** use references in allowed binding/field/payload/array/generic
positions, and cast only between scalar numeric types.

```agr
struct Ref { &i32 r; }

i32 main() {
    i32 x = 5;
    Ref s = Ref { r: &x };
    print_i32(*s.r);
    print_nl();
    return 0;
}
```

Expected output:

```text
5
```

### <a id="E0328"></a>E0328 — invalid field or payload type

**Base message:** `invalid field or payload type`

**Meaning:** a direct or indirect by-value recursive aggregate cycle is
**uninhabited**: the struct/enum strongly connected component has no finite
construction base, so the type has infinite size/construction depth. This
occurs for struct-only cycles (`struct A { B b; } struct B { A a; }`),
enums whose every variant recursively contains the enum (`enum E { A(E) }`),
and generic instantiations of such cycles. Recursive aggregates are accepted
when the cycle includes a terminating enum variant (nullary or whose payloads
leave the cycle, such as prelude `Option[T]::None` or `List::Nil`); accepted
recursive aggregate values use pointer-sized boxed indirection (§03.1, §07.8).
Reported at the field/payload type token that closes the cycle.
Spec: §03.1, §03.9, §07.8.

**When it fires:** during type declaration validation and generic
instantiation, before layout or lowering.

**Trigger:**

```agr,expect_error=E0328
struct Bad { Bad b; }
i32 main() {
    return 0;
}
```

**Fix:** break the by-value recursion by removing the field/payload edge that
reaches the containing type, or make the cycle inhabited by adding a
terminating enum variant (for example `Option[Node]::None` or a nullary
`Nil` variant). Pure struct cycles and all-recursive enums remain invalid.

```agr
struct Good { i32 b; }
i32 main() {
    Good g = Good { b: 5 };
    print_i32(g.b);
    print_nl();
    return 0;
}
```

Expected output:

```text
5
```

A recursive aggregate with an `Option` break is accepted:

```agr
struct Node { i32 v; Option[Node] next; }
i32 main() {
    Node n = Node { v: 4, next: Option[Node]::None };
    print_i32(n.v);
    print_nl();
    return 0;
}
```

Expected output:

```text
4
```

### <a id="E0329"></a>E0329 — invalid dereference

**Base message:** `invalid dereference`

**Meaning:** unary `*` was applied to an expression that is not a reference
type, or an assignment target `*r` has a non-reference base. Reference
operands may be reference parameters/locals or calls returning a reference.
Reported at the `*` token (unresolved names use `E0301`/`E0316` at the name).
Spec: §04.5, §04.15, §07.2.

**When it fires:** during semantic checking of a dereference expression or
dereference assignment target.

**Trigger:**

```agr,expect_error=E0329
i32 main() {
    i32 x = 1;
    return *x;
}
```

**Fix:** dereference only reference parameters.

```agr
i32 read(&i32 p) {
    return *p;
}

i32 main() {
    i32 x = 9;
    print_i32(read(&x));
    print_nl();
    return 0;
}
```

Expected output:

```text
9
```

## M1 ownership and borrows

### <a id="E0401"></a>E0401 — use of moved value

**Base message:** `use of moved value`

**Meaning:** a struct/enum variable was used after being moved (value use,
field base, borrow, match, argument, return, RHS, or discard), a non-Copy
outer variable was moved inside a `while` condition/body, or an outer non-Copy
variable was moved in a cycle formed by a backward `goto` to a label at or
before its declaration. Reported at the variable/field/use token.
Spec: §07.1, §07.3, §05.18.

**When it fires:** when reading/using a moved binding, attempting an outer
move inside a loop, or moving an outer variable across a backward `goto`.

**Trigger:**

```agr,expect_error=E0401
struct Point { i32 x; }
i32 main() {
    Point p = Point { x: 1 };
    Point q = p;
    print_i32(p.x);
    return 0;
}
```

**Fix:** use the binding that now owns the value, or reinitialize a moved
variable before reuse.

```agr
struct Point { i32 x; }
i32 main() {
    Point p = Point { x: 1 };
    Point q = p;
    print_i32(q.x);
    print_nl();
    p = Point { x: 2 };
    print_i32(p.x);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
2
```

### <a id="E0402"></a>E0402 — borrow conflict

**Base message:** `borrow conflict`

**Meaning:** a borrow creation conflicts with an active borrow (`&mut` with
any active borrow; `&` with an active `&mut`), a direct read/use conflicts with
an active mutable borrow, a move conflicts with an active borrow, a reference
parameter/local/field reborrow conflicts, a `&mut T` reference variable or
place is copied instead of borrowed/reborrowed, a stored mutable-reference
capability/holder is reused or duplicated, a mutable-reference-containing
field/element is read while its holder is borrowed, or a match scrutinee has a
conflicting mutable borrow/payload binding. Active borrows include temporary
call borrows, lexical borrows created by reference locals, and lexical
borrows promoted when references are stored in aggregates. Reported at the
`&` token, variable identifier, field/element token, initializer start, or
matching binding. Spec: §07.2.

**When it fires:** when checking a borrow, variable read/move, call argument,
or match scrutinee against active temporary borrows.

**Trigger:**

```agr,expect_error=E0402
struct Point { i32 x; }
void f(&mut Point a, Point b) { }
i32 main() {
    Point p = Point { x: 1 };
    f(&mut p, p);
    return 0;
}
```

**Fix:** do not use a value directly while a conflicting borrow is active;
pass a separate value or wait until after the call.

```agr
struct Point { i32 x; }
void take(&mut Point a, Point b) {
    a.x = a.x + b.x;
}
i32 main() {
    Point p = Point { x: 1 };
    take(&mut p, Point { x: 2 });
    print_i32(p.x);
    print_nl();
    return 0;
}
```

Expected output:

```text
3
```

### <a id="E0403"></a>E0403 — assignment to borrowed value

**Base message:** `assignment to borrowed value`

**Meaning:** assignment targets a local or field whose root variable currently
has an active borrow, or assigns to the shared-borrowed scrutinee inside a
match arm. Reported at the assignment target start. Spec: §05.3, §07.2.

**When it fires:** when checking an assignment target against active borrows.

**Trigger:**

```agr,expect_error=E0403
enum E { A, B }
i32 main() {
    E e = E::A;
    match (e) {
        E::A => { e = E::B; }
        E::B => { }
    }
    return 0;
}
```

**Fix:** mutate after the borrow/match finishes, or use a separate variable.

```agr
enum E { A, B }
i32 main() {
    E e = E::A;
    e = E::B;
    match (e) {
        E::A => { print_i32(0); }
        E::B => { print_i32(1); }
    }
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

### <a id="E0404"></a>E0404 — mutation through immutable reference

**Base message:** `mutation through immutable reference`

**Meaning:** `*r = ...` or `r.field = ...` writes through a shared `&T`
reference parameter/local, or a field/element whose type contains `&mut` is
accessed through a shared `&` reference. Reported at the assignment target
start or field token. Spec: §05.3, §07.2.

**When it fires:** when checking a dereference or field assignment through a
shared reference.

**Trigger:**

```agr,expect_error=E0404
struct Point { i32 x; }
void f(&Point p) {
    p.x = 1;
}
i32 main() {
    return 0;
}
```

**Fix:** declare the parameter `&mut T` and pass `&mut x`.

```agr
struct Point { i32 x; }
void f(&mut Point p) {
    p.x = 1;
}
i32 main() {
    Point p = Point { x: 5 };
    f(&mut p);
    print_i32(p.x);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

### <a id="E0405"></a>E0405 — invalid borrow target

**Base message:** `invalid borrow target`

**Meaning:** the operand of `&`/`&mut` is not exactly a local variable
identifier, the target variable itself has a reference type, or the target is
a constant; a reference global; a global already statically aliased by a reference global; or any global in a program containing `spawn`. In single-threaded programs `&g`/`&mut g` may temporarily borrow a mutable non-reference global (§06.14).
Reported at the `&` token (unresolved names use `E0301`/`E0316`). Spec: §04.5,
§07.2, §06.14.

**When it fires:** during semantic checking of a borrow expression.

**Trigger:**

```agr,expect_error=E0405
void f(&i32 x) { }
i32 main() {
    i32 a = 1;
    f(&(a));
    return 0;
}
```

**Fix:** borrow a plain local variable identifier directly.

```agr
i32 read(&i32 x) {
    return *x;
}
i32 main() {
    i32 a = 4;
    print_i32(read(&a));
    print_nl();
    return 0;
}
```

Expected output:

```text
4
```

### <a id="E0406"></a>E0406 — cannot assign to reference

**Base message:** `cannot assign to reference`

**Meaning:** an assignment target is a reference parameter or reference local
binding (`r = ...`). Reported at the target identifier. Spec: §05.3, §07.2.

**When it fires:** when checking assignment to a reference-typed binding.

**Trigger:**

```agr,expect_error=E0406
void f(&mut i32 p) {
    p = 1;
}
i32 main() {
    return 0;
}
```

**Fix:** write through the reference (`*p = 1;`).

```agr
void f(&mut i32 p) {
    *p = 1;
}
i32 main() {
    i32 a = 0;
    f(&mut a);
    print_i32(a);
    print_nl();
    return 0;
}
```

Expected output:

```text
1
```

### <a id="E0407"></a>E0407 — cannot move out of borrowed content

**Base message:** `cannot move out of borrowed content`

**Meaning:** dereferencing a `&T`/`&mut T` reference whose inner type is
non-Copy (struct/enum) in value-reading position. Reported at the `*` token.
Spec: §04.5, §07.2.

**When it fires:** when checking `*r` value use of a non-Copy pointee.

**Trigger:**

```agr,expect_error=E0407
struct Point { i32 x; }
void f(&Point p) {
    Point q = *p;
}
i32 main() {
    return 0;
}
```

**Fix:** read or copy fields through the reference (fields are Copy scalar).

```agr
struct Point { i32 x; }
i32 read_x(&Point p) {
    return p.x;
}
i32 main() {
    Point p = Point { x: 8 };
    print_i32(read_x(&p));
    print_nl();
    return 0;
}
```

Expected output:

```text
8
```


### <a id="E0408"></a>E0408 — reference may outlive its target

**Base message:** `reference may outlive its target`

**Meaning:** a function returning a reference (`&T`/`&mut T`) returned an
expression that is not an externally-originated reference place (for example
`&x` to a callee-local, a local-origin reference local, a call result, or a
place through a returned reference); an aggregate return or assignment stored
a local-origin reference in a binding whose lifetime exceeds the borrow or
through a reference-typed base/pointee; or a reference local initializer was
neither a borrow expression nor a provable shared reference place. Reported
at the return expression start, local initializer start, or assignment RHS
start. Spec: §05.2, §05.3, §07.2.

**When it fires:** when checking a reference/aggregate return, stored
reference assignment/local initializer, or reference local initializer for a
provable lifetime.

**Trigger:**

```agr,expect_error=E0408
&i32 escape() {
    i32 x = 1;
    return &x;
}
i32 main() {
    return 0;
}
```

**Fix:** return a reference parameter (or a shared reference local copied from
one), or borrow directly for a reference local.

```agr
&i32 same(&i32 p) {
    return p;
}

i32 main() {
    i32 x = 7;
    &i32 r = &x;
    print_i32(*r);
    print_nl();
    print_i32(*same(&x));
    print_nl();
    return 0;
}
```

Expected output:

```text
7
7
```

### <a id="E0330"></a>E0330 — invalid extern declaration

**Base message:** `invalid extern declaration`

**Meaning:** an `extern` declaration has a non-`"C"` ABI string or a signature
type that is not C-compatible (handles, `Thread`, `buf`, enums, arrays, `void`
parameters, or a struct with a non-FFI field; `bool`/integers/`f32`/`f64`,
`str`, pointers, references, slices, callback function pointers, and
C-compatible structs are accepted). Reported at the ABI string or offending
type token. Spec: §03.14, §11.1, §11.2.

**When it fires:** during the signature pass over top-level functions.

**Trigger:**

```agr,expect_error=E0330
extern "Rust" i32 f(i32 x);
i32 main() { return 0; }
```

**Fix:** use `extern "C"` and C-compatible value/pointer/reference/slice/string/callback types (FFI calls with pointer/slice/string/callback types require an `unchecked` block).

```agr
extern "C" i32 abs(i32 x);
i32 main() {
    print_i32(abs(-5));
    print_nl();
    // expect-exit: 101
    // expect-stderr: runtime error[R0005]: external call unavailable in VM
    return 0;
}
```

Expected native output: `5` (the VM/reference trap R0005 for the external
call).

Spec: §03.14, §06.11, §11.

### <a id="E0331"></a>E0331 — invalid spawn or thread operation

**Base message:** `invalid spawn or thread operation`

**Meaning:** the callee of `spawn` is not a defined top-level Aegir function
returning `void` (an unknown name is `E0318`), or a `Thread` value is
discarded as an expression statement. Reported at the callee name or
expression start. Spec: §10.1, §05.4.

**When it fires:** during expression/statement checking of `spawn`.

**Trigger:**

```agr,expect_error=E0331
void worker() { }
i32 main() {
    spawn worker();
    return 0;
}
```

**Fix:** bind the `Thread` and join or detach it.

```agr
void worker() {
    print_str("done");
    print_nl();
}
i32 main() {
    Thread t = spawn worker();
    join(t);
    return 0;
}
```

Expected output:

```text
done
```

Spec: §10.1.

### <a id="E0332"></a>E0332 — value is not Send

**Base message:** `value is not Send`

**Meaning:** a `spawn` argument would transfer a non-Send type (a reference
`&T`/`&mut T`, `Thread`, `buf`, or an aggregate — including nested, generic,
or recursive aggregates — containing one) across a thread boundary. Recursive
`Send` derivation is coinductive, so an inhabited recursive aggregate whose
fields/payloads are all Send is Send. Reported at the argument start.
Spec: §03.13, §10.1.

**When it fires:** during checking of `spawn` arguments.

**Trigger:**

```agr,expect_error=E0332
void worker(&i32 x) { }
i32 main() {
    i32 x = 1;
    Thread t = spawn worker(&x);
    join(t);
    return 0;
}
```

**Fix:** pass owned Send values (or a synchronized `chan`/`mutex`/`atomic`
handle) instead of borrowing across threads.

```agr
void worker(chan c) {
    chan_send(c, 9);
}
i32 main() {
    chan c = chan_create(1);
    Thread t = spawn worker(c);
    join(t);
    i64 v = 0;
    if (chan_recv(c, &mut v)) {
        print_i64(v);
        print_nl();
    }
    return 0;
}
```

Expected output:

```text
9
```

Spec: §03.13, §10.1.

### <a id="E0333"></a>E0333 — invalid contract

**Base message:** `invalid contract`

**Meaning:** a `requires`/`ensures`/`invariant`/`decreases` clause uses an
unsupported expression fragment, wrong type, or out-of-scope name, or has a
wrong clause type (`requires`/`ensures`/`invariant` must be `bool`;
`decreases` must be an integer). Disallowed fragments include function calls
(other than `old(param)` in `ensures`), `spawn`, field/struct/enum/borrow/cast/
dereference/string expressions, non-`bool`/non-integer variables, `result`
outside `ensures` or with a non-scalar/`void` return type, `old` outside
`ensures` or of a non-parameter, and out-of-range literals/mismatched operands
inside a contract. Reported at the offending token/expression start. Spec:
§13.2, §13.3, §13.5.

**When it fires:** during semantic checking of function and loop contract
clauses, before the function body is checked.

**Trigger:**

```agr,expect_error=E0333
i32 f(i32 x) requires print_bool(true);
{
    return x;
}
i32 main() {
    return 0;
}
```

**Fix:** use a pure `bool`/integer expression over parameters/locals (and
`result`/`old(param)` where allowed).

```agr
i32 f(i32 x) requires x > 0;
{
    return x;
}
i32 main() {
    print_i32(f(3));
    print_nl();
    return 0;
}
```

Expected output:

```text
3
```

Spec: §13.5.

## Runtime traps (continued)

### <a id="R0006"></a>R0006 — precondition failed

**Base message:** `precondition failed`

**Meaning:** a function `requires` clause evaluated to `false` on entry.
Reported at the `requires` clause keyword in the frame location. Fix callers
or adjust the contract; violations exit 101 and print source-located frames.

**Trigger (`expect_exit=101`):**

```agr
i32 f(i32 x) requires x > 0;
{
    return x;
}
i32 main() {
    // expect-exit: 101
    // expect-stderr: runtime error[R0006]: precondition failed
    return f(0);
}
```

**Fix:** satisfy the precondition at every call site.

```agr
i32 f(i32 x) requires x > 0;
{
    return x;
}
i32 main() {
    print_i32(f(2));
    print_nl();
    return 0;
}
```

Expected output:

```text
2
```

Spec: §13.2, §13.4, §08.2.

### <a id="R0007"></a>R0007 — postcondition failed

**Base message:** `postcondition failed`

**Meaning:** an `ensures` clause evaluated to `false` immediately before
return. Parameters in `ensures` refer to return-time values; `old(p)` is the
entry value; `result` is the returned value. Reported at the `ensures` keyword.

**Trigger (`expect_exit=101`):**

```agr
i32 f(i32 x) ensures result > x;
{
    return x;
}
i32 main() {
    // expect-exit: 101
    // expect-stderr: runtime error[R0007]: postcondition failed
    return f(1);
}
```

**Fix:** make the return value/state satisfy the postcondition.

```agr
i32 f(i32 x) ensures result > x;
{
    return x + 1;
}
i32 main() {
    print_i32(f(1));
    print_nl();
    return 0;
}
```

Expected output:

```text
2
```

Spec: §13.2, §13.4, §08.2.

### <a id="R0008"></a>R0008 — loop invariant failed

**Base message:** `loop invariant failed`

**Meaning:** a loop `invariant` clause evaluated to `false` at loop entry or
after an iteration/`continue`, before the next condition test. Reported at the
`invariant` keyword.

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    i32 k = 2;
    // expect-exit: 101
    // expect-stderr: runtime error[R0008]: loop invariant failed
    while (k > 0) invariant k < 2;
    {
        k = k - 1;
    }
    return 0;
}
```

**Fix:** establish the invariant before entering and preserve it in the body.

```agr
i32 main() {
    i32 k = 2;
    while (k > 0) invariant k >= 0 && k <= 2;
    {
        k = k - 1;
    }
    return 0;
}
```

Spec: §13.3, §13.4, §08.2.

### <a id="R0009"></a>R0009 — decreases violation

**Base message:** `decreases violation`

**Meaning:** a loop `decreases` measure was negative, or did not strictly
decrease from the previous iteration. Reported at the `decreases` keyword.

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    i32 k = 3;
    // expect-exit: 101
    // expect-stderr: runtime error[R0009]: decreases violation
    while (k > 0) decreases k;
    {
        k = k;
    }
    return 0;
}
```

**Fix:** decrease a non-negative integer measure on every iteration.

```agr
i32 main() {
    i32 k = 3;
    while (k > 0) decreases k;
    {
        k = k - 1;
    }
    return 0;
}
```

Spec: §13.3, §13.4, §08.2.

### <a id="E0340"></a>E0340 — cyclic import

**Base message:** `cyclic import`

**Meaning:** a module imports itself directly or transitively while still
loading (or import nesting exceeds the 256-level limit). Reported at the
`import` keyword that closes the cycle (offset 0 for depth overflow).

**Fix:** remove one import edge so the module graph is acyclic (create a small
shared module for common declarations).

```agr
// no_run: illustrative split-module fix (requires a second module file)
// math_helper.agr: i32 double_it(i32 x) { return x * 2; }
import math_helper;
i32 main() {
    print_i32(double_it(21)); print_nl(); // expect: 42
    return 0;
}
```

Expected output: `42`.

Spec: §14.1.

### <a id="E0341"></a>E0341 — module not found

**Base message:** `module not found`

**Meaning:** an imported module has no matching `.agr`/`mod.agr` under the
entry directory, stdlib root, or dependency roots (or is unreadable/too
large). Reported at the `import` keyword with the module name as detail.

**Fix:** correct the import path or add the module file / package dependency.

```agr
import math;
i32 main() {
    print_u64(math_gcd_u64(48, 18)); print_nl(); // expect: 6
    return 0;
}
```

Expected output: `6`.

Spec: §14.1.

### <a id="E0342"></a>E0342 — generic argument mismatch

**Base message:** `generic argument mismatch`

**Meaning:** a generic type/function is used without type arguments or with
the wrong number, type arguments are given to a non-generic name, `Thread`/
`buf` take type arguments, or `slot_load`/`slot_store` lack exactly one type
argument. Reported at the type name or callee.

**Fix:** supply exactly the declared number of explicit type arguments to
generic declarations.

```agr
enum Box[T] { A(T) }
i32 main() {
    Box[i32] x = Box[i32]::A(7);
    match (x) {
        Box::A(v) => { print_i32(v); print_nl(); } // expect: 7
    }
    return 0;
}
```

Expected output: `7`.

Spec: §03.16, §06.12.

### <a id="E0343"></a>E0343 — invalid array or aggregate type

**Base message:** `invalid array or aggregate type`

**Meaning:** array length is 0 or > 65,536, element type is neither a Copy
scalar (`bool`/integers/`str`) nor a reference type (`&T`/`&mut T`), arrays
are nested/void, `Thread` is stored directly or nested in an aggregate
(struct field or enum payload), or generic instantiation depth exceeds 32.
Reported at the type/`[`/instantiation.

**Fix:** use a fixed array of a Copy scalar or reference with length
1..65536, do not store `Thread` in aggregates, and avoid unbounded generic
recursion.

```agr
i32 main() {
    i32[3] a = [1, 2, 3];
    print_i32(a[0] + a[1] + a[2]); print_nl(); // expect: 6
    return 0;
}
```

Expected output: `6`.

Spec: §03.15, §03.16, §07.8.

### <a id="E0344"></a>E0344 — invalid index or size

**Base message:** `invalid index or size`

**Meaning:** indexing a base that is neither an array nor `str`, an index of a
type other than `i64`, an array literal without expected array type or with
the wrong length, or an index assignment target that is not an array (string
indexing is immutable). Reported at `[` for a bad base or assignment target,
or at the index expression for a non-`i64` index.

**Fix:** index arrays or `str` values with an `i64`, match array literal
lengths to the declared array type, and assign only to array elements.

```agr
i32 main() {
    i32[2] a = [10, 20];
    i64 i = 1;
    print_i32(a[i]); print_nl(); // expect: 20
    return 0;
}
```

Expected output: `20`.

Spec: §03.15, §04.17, §04.18.

### <a id="E0345"></a>E0345 — invalid package manifest

**Base message:** `invalid package manifest`

**Meaning:** `lang.toml` (root or dependency/archive manifest) is
missing/unreadable/oversized (>1 MiB or line >1023 bytes), contains NUL bytes,
has malformed tables/keys/values, unknown fields/tables (with suggestions),
missing/invalid `name`, invalid version/compiler constraint/semver constraint,
multiple or malformed dependency sources, duplicate dependency, a forbidden
`build` script key, or an invalid feature/dependency name. Emitted by package
commands and package preparation.

**Fix:** provide a valid manifest (see `spec/packages.md` §15.1).

```toml
name = "demo"
version = "0.1.0"
entry = "main.agr"
```

Then `aegir build` in that directory succeeds when `main.agr` is valid:
`name` is required; unknown fields produce suggestions.

Spec: §15.1.

### <a id="E0346"></a>E0346 — package resolution error

**Base message:** `package resolution error`

**Meaning:** missing/unavailable path, git, or registry dependency (including
offline resolution without matching lock/vendor/cache), insecure or malformed
source URL, dependency cycle/nesting >=32, conflicting same-name
sources/versions, unsatisfiable semver constraints, failed git/curl fetch,
archive checksum or Ed25519 signature mismatch, unsafe archive path/symlink or
oversized archive, missing (`--locked`) or out-of-date `lang.lock`, audit
lock/vendor mismatch, vendored hash mismatch, unsatisfied `compiler`
constraint, undeclared requested feature, failed package artifact build, or
failed lock/vendor/copy writes. Emitted by package commands and package
preparation.

**Fix:** resolve the dependency/version/lock/signature/vendor/feature/
compiler/artifact issue and rerun; use `aegir update`/`aegir fetch`/
`aegir vendor`/`aegir audit` to repair resolution, lock, and vendor state.

```toml
# lang.toml (fixed dependency path)
name = "demo"
version = "0.1.0"
entry = "main.agr"

[dependencies]
lib = { path = "../lib" }
```

`aegir update` then `aegir build --locked --offline` verifies `lang.lock` and
path/vendor trees.

Spec: §15.2, §15.3, §15.5, §15.7.

### <a id="R0010"></a>R0010 — array index out of bounds

**Base message:** `array index out of bounds`

**Meaning:** fixed-array indexing or `slot_load`/`slot_store` with a negative
index or index >= length/capacity.

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    i32[2] a = [1, 2];
    i64 i = 2;
    // expect-exit: 101
    // expect-stderr: runtime error[R0010]: array index out of bounds
    return a[i];
}
```

**Fix:** check the index or use a bounds-checked stdlib helper.

```agr
i32 main() {
    i32[2] a = [1, 2];
    i64 i = 1;
    print_i32(a[i]); print_nl(); // expect: 2
    return 0;
}
```

Expected output: `2`.

Spec: §03.15, §04.17.

### <a id="R0011"></a>R0011 — string index out of bounds

**Base message:** `string index out of bounds`

**Meaning:** `str_byte` or string indexing `s[i]` with index < 0 or >= length,
or `str_slice` with invalid byte bounds/count (`start < 0`, `count < 0`,
`start > len`, `count > len - start`).

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    str s = "abc";
    // expect-exit: 101
    // expect-stderr: runtime error[R0011]: string index out of bounds
    return str_byte(s, 3);
}
```

**Fix:** check indices/offsets against `str_len` before indexing or slicing.

```agr
i32 main() {
    str s = "abc";
    print_i32(str_byte(s, 2)); print_nl(); // expect: 99
    return 0;
}
```

Expected output: `99`.

Spec: §03.17, §04.18.

### <a id="R0012"></a>R0012 — assertion failed

**Base message:** `assertion failed`

**Meaning:** `assert(false)` or a failing stdlib `testing_expect_*` check.

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    // expect-exit: 101
    // expect-stderr: runtime error[R0012]: assertion failed
    assert(1 == 2);
    return 0;
}
```

**Fix:** make the condition true or handle the failing case explicitly.

```agr
i32 main() {
    assert(1 == 1);
    print_str("ok"); print_nl(); // expect: ok
    return 0;
}
```

Expected output: `ok`.

Spec: §03.17, §04.18.

### <a id="R0013"></a>R0013 — allocation failed

**Base message:** `allocation failed`

**Meaning:** runtime allocation/size failure (`buf_reserve` overflow/OOM,
`str_concat` or interpolated string `$"..."` (including format-specifier
padding/formatting) exceeding 65,535 bytes or OOM, scalar formatting failure, string/format/collection growth
allocation, other `rt_alloc_checked` failure). A negative `buf_reserve`
capacity is `R0010` instead.

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    buf b = buf_new();
    // expect-exit: 101
    // expect-stderr: runtime error[R0013]: allocation failed
    unchecked "R0013 docs example" {
        buf_reserve(b, 9223372036854775807);
    }
    return 0;
}
```

**Fix:** bound the requested size and free buffers when done.

```agr
i32 main() {
    buf b = buf_new();
    unchecked "R0013 docs example" {
        buf_reserve(b, 4);
        slot_store[i64](b, 0, 9);
        print_i64(slot_load[i64](b, 0)); print_nl(); // expect: 9
        buf_free(b);
    }
    return 0;
}
```

Expected output: `9`.

Spec: §07.7, §04.18, §04.22.

### <a id="R0014"></a>R0014 — null pointer dereference

**Base message:** `null pointer dereference`

**Meaning:** dereferencing a null raw pointer (`*p` load or `*p = v` through
`*mut T`) or applying pointer arithmetic (`p + n`/`p - n`, `+=`/`-=`) to a
null raw pointer. Null pointers are produced by `0 as *T`/`0 as *mut T` or by
casting an empty slice to a pointer. The trap is reported at the dereference
or arithmetic operator. Out-of-bounds or dangling non-null pointer
dereference is the documented `unchecked` UB boundary, not a defined trap.

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    // expect-exit: 101
    // expect-stderr: runtime error[R0014]: null pointer dereference
    unchecked "proof: intentional null pointer for trap test" {
        *i32 p = 0 as *i32;
        return *p;
    }
    return 0;
}
```

**Fix:** establish a non-null valid pointer by construction or invariant
before dereferencing; never dereference or offset a null pointer.

```agr
i32 main() {
    i32 x = 7;
    unchecked "invariant: p points to live local x" {
        *i32 p = &x as *i32;
        print_i32(*p); print_nl(); // expect: 7
    }
    return 0;
}
```

Expected output: `7`.

Spec: §03.22, §04.23, §07.12, §09.3.

### <a id="R0015"></a>R0015 — uncaught exception

**Base message:** `uncaught exception`

**Meaning:** a typed `throw Error` value reached the outer boundary of `main`
or of a spawned/detached thread entry without a matching `try`/`catch`.
Scoped locals, parameters, `defer` blocks, and destructors finish unwinding
before the trap is reported. A child thread or async task stores its thrown
`Error` payload and throw-site backtrace on its handle; `join`, `await`, and
scope exit re-raise it deterministically in the parent (first child exception
in spawn order when several scope-tracked threads throw), where a parent
`try`/`catch` can handle it. If it remains uncaught at `main`, or if a detached
thread's exception is uncaught, the runtime emits `runtime error[R0015]:
uncaught exception` followed by the preserved structured frame lines
(`  at <file>:<line>:<col> in <func>`, innermost first, capped at 32, then
`  ... N more frames`) and exits 101. Traps `R0000`–`R0015` are never
catchable and `try` never catches them.

**Trigger (`expect_exit=101`):**

```agr
i32 main() {
    // expect-exit: 101
    // expect-stderr: runtime error[R0015]: uncaught exception
    throw Error::Code(1);
    return 0;
}
```

**Fix:** wrap the throwing code in `try { ... } catch (e) { ... }` (including
around `join`/`await` or a `scope` that may propagate a child exception) and
inspect the bound `Error`.

```agr
i32 main() {
    try {
        throw Error::Code(7);
    } catch (e) {
        match (e) {
            Error::Message(_m) => { }
            Error::Code(c) => { print_i64(c); print_nl(); } // expect: 7
        }
    }
    return 0;
}
```

Expected output: `7`.

Spec: §05.18, §05.20, §03.22, §08.2.

### <a id="W0101"></a>W0101 — unused local variable

**Base message:** `unused local variable`

**Meaning:** `aegir lint` found a local (not starting `_`) that is never read,
assigned, borrowed, or otherwise used after its declaration.

**Trigger:** `i32 unused = 5;` in `main`.

**Fix:** delete the unused declaration (or name it `_unused` / use it).

```agr
i32 main() {
    i32 used = 5;
    print_i32(used); print_nl(); // expect: 5
    return 0;
}
```

Expected output: `5`.

Spec: §17.2.

### <a id="W0102"></a>W0102 — unreachable statement after control transfer

**Base message:** `unreachable statement after control transfer`

**Meaning:** statements follow a `return`/`break`/`continue`/`goto`, a
terminating labeled statement, or a terminating block/if/match in the same
block. `aegir lint --fix` removes them.

**Trigger:** `return 0; i32 dead = 1;`.

**Fix:** remove the unreachable statements (or move them before the transfer).

```agr
i32 main() {
    i32 live = 1;
    return live - 1;
}
```

Spec: §17.2.

### <a id="W0103"></a>W0103 — ignored Option/Result value

**Base message:** `ignored Option/Result value`

**Meaning:** an expression statement evaluates to an `Option` or `Result`
value and discards it, hiding a fallible result.

**Trigger:** `vec_get[i32](&v, 0);` as a statement.

**Fix:** inspect the value with `match` or `option_unwrap_or`/`result_unwrap_or`.

```agr
import collections::vec;
i32 main() {
    Vec[i32] v = vec_new[i32]();
    vec_push[i32](&mut v, 4);
    Option[i32] got = vec_get[i32](&v, 0);
    print_i32(option_unwrap_or[i32](got, 0)); print_nl(); // expect: 4
    vec_free[i32](&mut v);
    return 0;
}
```

Expected output: `4`.

Spec: §17.2.

### <a id="W0104"></a>W0104 — redundant cast to the operand's own type

**Base message:** `redundant cast to the operand's own type`

**Meaning:** `x as T` where `x` already has type `T`. `aegir lint --fix`
replaces the whole cast with the operand text.

**Trigger:** `i32 y = x as i32;` where `x: i32`.

**Fix:** remove the cast.

```agr
i32 main() {
    i32 x = 3;
    i32 y = x;
    print_i32(y); print_nl(); // expect: 3
    return 0;
}
```

Expected output: `3`.

Spec: §17.2.

### <a id="W0105"></a>W0105 — local variable shadows a variable in an outer scope

**Base message:** `local variable shadows a variable in an outer scope`

**Meaning:** a local declaration or match binding reuses a name from an
enclosing scope.

**Trigger:** inner block `i32 x = 2;` when outer `i32 x = 1;` exists.

**Fix:** rename the inner binding.

```agr
i32 main() {
    i32 x = 1;
    {
        i32 inner = 2;
        print_i32(inner); print_nl(); // expect: 2
    }
    print_i32(x); print_nl(); // expect: 1
    return 0;
}
```

Expected output: `2`, then `1`.

Spec: §17.2.

### <a id="W0106"></a>W0106 — empty block

**Base message:** `empty block`

**Meaning:** an empty `{}` block used as a statement or control-flow body
(an empty function body is exempt).

**Trigger:** `if (true) { }`.

**Fix:** remove the empty block or add the intended statements.

```agr
i32 main() {
    if (true) {
        i32 n = 1;
        print_i32(n); print_nl(); // expect: 1
    }
    return 0;
}
```

Expected output: `1`.

Spec: §17.2.

### <a id="W0199"></a>W0199 — invalid lint suppression

**Base message:** `unknown or malformed lint code in suppression` (or
`suppression comment has invalid syntax` / `lint suppression requires a reason
after ':'`)

**Meaning:** a `// lint: allow(...)` comment has an unknown code, malformed
syntax, or no `: reason` text.

**Trigger:** `// lint: allow(W9999): unknown rule`.

**Fix:** use a known code and a non-empty reason.

```agr
i32 main() {
    // lint: allow(W0106): intentional empty else branch in test
    if (true) {
    }
    return 0;
}
```

The suppression is valid (the empty block is intentionally suppressed).

Spec: §17.2, §09.6.

### <a id="E0348"></a>E0348 — invalid error propagation

**Base message:** `invalid error propagation`

**Meaning:** the postfix `?` operator was applied to a value that is not a
result-like enum, or the enclosing function's return type is not a compatible
result-like enum. Supported operands are `Result[T, E]`, prelude `Option[T]`,
and custom two-variant enums whose variant 0 is the success payload and
variant 1 is the error payload (prelude `Error` is excluded). The enclosing
function must return a matching result-like enum: an `Option` operand requires
an `Option`-returning function with the same payload type; a `Result`/custom
operand requires a non-`Option` result-like return with the same success
payload type. Error-type differences are converted statically through the
prelude `From[E]` trait and report `E0409` when no conversion exists.
Reported at the `?` token.

**Trigger:**

```agr,expect_error=E0348
Result[str, i32] f(i32 x) {
    Result[i32, i32] r = Result[i32, i32]::Ok(x);
    str y = r?;
    return Result[str, i32]::Ok("x");
}
i32 main() { return 0; }
```

**Fix:** make the success payload type match the enclosing result-like return
type, and propagate `Option` only in `Option`-returning functions.

```agr
Result[i32, str] parse_pos(i32 x) {
    if (x < 0) {
        return Result[i32, str]::Err("negative");
    }
    return Result[i32, str]::Ok(x + 1);
}

Result[i32, str] twice(i32 x) {
    i32 a = parse_pos(x)?;
    i32 b = parse_pos(a)?;
    return Result[i32, str]::Ok(b);
}

Option[i32] opt_inc(Option[i32] o) {
    i32 v = o?;
    return Option[i32]::Some(v + 1);
}

i32 main() {
    Result[i32, str] r = twice(2);
    print_bool(result_is_ok[i32, str](r)); print_nl(); // expect: true
    Option[i32] o = opt_inc(Option[i32]::Some(4));
    print_i32(option_unwrap_or[i32](o, 0)); print_nl(); // expect: 5
    return 0;
}
```

Expected output:

```text
true
5
```

Spec: §03.18, §04.19.

### <a id="E0349"></a>E0349 — invalid drop declaration

**Base message:** `invalid drop declaration`

**Meaning:** a `drop Type { ... }` destructor names a type that is not a
non-generic struct, duplicates an existing destructor for that type, moves
`self` in its body, moves a field out of a drop-typed value, or a struct
field/enum payload directly or transitively (nested aggregates, generic
instantiations, or a recursive aggregate's own cycle) stores a type that has a
destructor, or a drop-managed struct contains a reference directly or
transitively (drop-typed values live in locals, parameters, and returns in
this model; references cannot be destructor fields).

**Fix:** declare one destructor per non-generic struct; in the destructor read
fields through `self.field` and call helpers with Copy fields; keep drop-typed
values out of aggregate fields/payloads and references out of drop-managed
structs.

```agr
struct Res { i32 id; }
drop Res {
    print_i32(self.id);
    print_nl();
}

i32 main() {
    Res r = Res { id: 4 };
    print_str("body"); print_nl();
    return 0;
}
```

Expected output:

```text
body
4
```

The destructor runs deterministically before the function returns.

Spec: §07.9, §07.10.

### <a id="E0350"></a>E0350 — invalid unchecked boundary

**Base message:** `invalid unchecked boundary`

**Meaning:** an `unchecked "<annotation>" { ... }` block has an empty
annotation or an annotation containing a decoded NUL byte or another
non-printable control byte, or `atomic_wait`/`atomic_wake_one`/
`atomic_wake_all` is called outside any `unchecked` boundary. Every unchecked
site requires a non-empty invariant/proof annotation; `waiver: <id>`
annotations are validated by `aegir audit` against the waiver registry.

**Fix:** write a non-empty proof/invariant or a waiver reference, e.g.
`unchecked "proof: bounds checked by caller" { ... }` or
`unchecked "waiver: stdlib-vec-free-001" { ... }`; wrap atomic wait/wake
protocols in an `unchecked` block whose annotation states the progress and
ordering invariant (§10.11).

```agr
i32 main() {
    i32 x = 0;
    unchecked "invariant: x remains 0" {
        x = 0;
    }
    print_i32(x); print_nl(); // expect: 0
    return 0;
}
```

Expected output: `0`.

Spec: §05.14, §07.11.

### <a id="E0351"></a>E0351 — invalid attribute or layout

**Base message:** `invalid attribute or layout`

**Meaning:** an `@` attribute is not exactly `@repr(c)`, does not precede a
`struct` declaration, is applied to a generic struct, or a `@repr(c)` struct
has a field that is not C-compatible (accepted: `bool`, integer, `f32`/`f64`,
`str`, pointers, references, slices, callback function pointers, and
recursively flat C structs; arrays, handles/enums, and recursive value cycles
are not accepted). `@repr(c)` layout (size, alignment, and every field offset)
is asserted by generated C `_Static_assert`s and by `--emit=header`.

**Fix:** write `@repr(c) struct Name { ... }` with C-compatible scalar/string/pointer/reference/slice/callback/struct fields.

```agr
@repr(c) struct Pair {
    i32 a;
    i64 b;
}

i32 main() {
    Pair p = Pair { a: 1, b: 2 };
    print_i32(p.a); print_nl(); // expect: 1
    return 0;
}
```

Expected output: `1`.

Spec: §11.4.

### <a id="E0352"></a>E0352 — invalid constant declaration or use

**Base message:** `invalid constant declaration or use`

**Meaning:** a module-scope or block-scope constant declaration
`const NAME: Type = expr;` is invalid or a constant is used mutably:

* the declared type is not `bool`, `i32`, `i64`, `u32`, `u64`, or `str`
  (arrays, structs, enums, and handles are rejected; `void` is `E0319` and a
  reference type is `E0327`);
* the initializer is not a compile-time constant expression: calls (including
  builtins), field access, indexing, array/struct literals, enum constructors,
  borrows, dereference, `?`, `spawn`, and local/parameter/mutable-global
  references are rejected (a global initializer has the same restriction;
  referencing a global there reports `E0358`);
* the initializer references a constant that is currently being evaluated
  (a module-constant cycle, or direct self-reference in a block constant), or
  a dependency chain exceeds 256; a later block constant in the same block is
  not in scope and reports `E0301` (or `E0316` for a function/builtin name),
  not `E0352`;
* constant arithmetic or a shift would trap at runtime (signed overflow,
  division/modulo by zero, `min / -1`, or an out-of-range/negative shift
  count) — reported at the operator token;
* a constant is used as an assignment target (`NAME = v` or compound
  assignment), reported at the target identifier.

Type mismatches (`E0304`), literal range errors (`E0317`), unknown types
(`E0303`), void/ref types (`E0319`/`E0327`), duplicates (`E0302`), and
borrowing a constant (`E0405`) use their existing codes. Where `E0352` is
reported: unsupported constant type at the type's first token; non-constant
expression at its first token (a call at its callee identifier, a dereference
at `*`, a local/parameter reference at its identifier); cyclic reference at
the referencing identifier; compile-time trap at the operator/`-` token;
constant assignment at the target identifier.

**Fix:** declare the constant with a supported scalar type and a constant
expression, break cycles, use representable arithmetic/shift operands, and
copy a constant into a local variable before mutating it.

```agr
const BASE: i32 = 20;
const DOUBLE: i32 = BASE * 2 + 2;
const LABEL: str = "answer";
const READY: bool = BASE > 0 && LABEL == "answer";

i32 main() {
    i32 total = DOUBLE;
    total += 1;
    print_i32(total); print_nl(); // expect: 43
    print_bool(READY); print_nl(); // expect: true
    return 0;
}
```

Expected output:

```text
43
true
```

Spec: §06.13, §04.21, §03.19.

### <a id="E0353"></a>E0353 — floating-point literal out of range for type

**Base message:** `floating-point literal out of range for type`

**Meaning:** a decimal floating-point literal resolved to `f32` or `f64`
(including a folded leading `-`) has a correctly rounded value that overflows
to infinity, or a nonzero mathematical value that rounds to zero (underflow)
in the contextual type. `0.0`, `-0.0`, subnormals, and intermediate rounding
within the finite/subnormal range are valid. Reported at the literal token
(including the `-` token of a folded negated literal). Spec: §01.11, §03.3,
§04.12.

**When it fires:** during contextual literal checking against a float type.

**Trigger:**

```agr,expect_error=E0353
i32 main() {
    f32 x = 1e40;
    return 0;
}
```

**Fix:** choose a magnitude representable in the target type, use `f64` when a
wider range is needed, or construct the value with an explicit cast/conversion.

```agr
i32 main() {
    f32 x = 1.5;
    print_f32(x); print_nl(); // expect: 1.5
    return 0;
}
```

Expected output: `1.5`.

Spec: §01.11, §03.3, §04.12.

### <a id="E0354"></a>E0354 — invalid label

**Base message:** `invalid label`

**Meaning:** a label or label reference is invalid: a loop label duplicates a
label on an enclosing active loop (`outer: while (...) { outer: loop { ... } }`),
a general statement label is duplicated anywhere in the function, a general
label conflicts with a loop label (or vice versa, in either order), a labeled
`break name;`/`continue name;` names a label that is not on an enclosing loop
(including outside all loops), or a `goto name;` names no label in the
function or an ambiguous name shared by sibling loop labels. Reported at the
label identifier (inner/duplicate/conflicting label, unknown or ambiguous jump
label). Labels on sibling (non-nested) loops may still be reused for
`break`/`continue`; label scope is the labeled loop's body (§05.8) and general
labels are function-scoped for `goto` (§05.18).

**When it fires:** during semantic label preparation/checking of loops,
general labels, `break`/`continue`, and `goto`.

**Trigger:**

```agr,expect_error=E0354
i32 main() {
    while (true) {
        break missing;
    }
    return 0;
}
```

**Fix:** give each general label a unique function-wide name that conflicts
with no loop label; define a unique label on the target loop and place
`break`/`continue` inside that loop's body; target a unique label with
`goto`.

```agr
i32 main() {
    i32 n = 0;
    outer: while (n < 3) {
        n = n + 1;
        while (true) {
            break outer;
        }
    }
    print_i32(n); print_nl(); // expect: 1
    return 0;
}
```

Expected output: `1`.

Spec: §02.13, §05.8, §05.15, §05.16, §05.18.

### <a id="E0355"></a>E0355 — contracts are only supported on while and for loops

**Base message:** `contracts are only supported on while and for loops`

**Meaning:** an `invariant` or `decreases` loop contract clause appears on a
`loop` or `do ... while` statement (directly after `loop`/`do`, or after
`while (condition)` for `do`). Only `while` and `for` support loop contract
clauses. Reported at the clause keyword (`invariant` or `decreases`).

**When it fires:** during parsing when a loop-clause keyword follows `loop`,
follows `do`, or follows a `do ... while (condition)` header.

**Trigger:**

```agr,expect_error=E0355
i32 main() {
    loop invariant true; {
        break;
    }
    return 0;
}
```

**Fix:** put the loop contract on a `while` or `for` statement, or remove it.

```agr
i32 main() {
    i32 i = 0;
    while (i < 3) invariant i >= 0; {
        i = i + 1;
    }
    print_i32(i); print_nl(); // expect: 3
    return 0;
}
```

Expected output: `3`.

Spec: §05.7, §05.13, §05.15, §05.16, §13.3.

### <a id="E0356"></a>E0356 — match arm type mismatch

**Base message:** `match arm type mismatch`

**Meaning:** a match-expression arm value has type `void`, conflicts with the
contextual expected result type, or differs from the result type established
by the first concrete arm; mixing untyped integer and float literal arms with
no concrete arm type is also rejected. Reported at the offending arm's value
expression start. Spec: §03.9, §04.14, §05.12.

**When it fires:** during semantic checking of a match expression arm.

**Trigger:**

```agr,expect_error=E0356
i32 main() {
    i32 n = 1;
    i32 x = match (n) {
        0 => true,
        _ => 2
    };
    return x;
}
```

**Fix:** make every arm produce the same non-void result type.

```agr
i32 main() {
    i32 n = 1;
    i32 x = match (n) {
        0 => 10,
        _ => 2
    };
    print_i32(x); print_nl(); // expect: 2
    return 0;
}
```

Expected output:

```text
2
```

Spec: §03.9, §04.14, §05.12.

### <a id="E0357"></a>E0357 — invalid defer statement

**Base message:** `invalid defer statement`

**Meaning:** a `defer` statement is invalid: it appears outside direct
block-item position (an unbraced control-flow body, match arm, `for`
initializer, or as the unbraced body of another `defer`), a deferred body
contains `return`, `?`, `goto`, or `break`/`continue` targeting a loop outside
that deferred body, or the deferred body references a non-Copy local or
parameter declared outside that deferred body. Reported at the `defer` keyword
for misplacement, at the control-transfer keyword (`return`/`break`/
`continue`/`goto`) or `?` token for control transfers, and at the referenced
identifier for a non-Copy outer reference.

**When it fires:** during parsing for misplaced `defer`, and during semantic
checking of a deferred body for control transfers or outer non-Copy
references.

**Trigger:**

```agr,expect_error=E0357
i32 main() {
    defer return 1;
    return 0;
}
```

**Fix:** place `defer` directly in a block and keep the deferred body free of
transfers that leave it (including `goto`), referencing only Copy outer
bindings (or locals declared inside the deferred block).

```agr
i32 main() {
    i32 n = 1;
    {
        defer { print_i32(n); print_nl(); }
        n = 2;
    }
    return 0;
}
```

Expected output:

```text
2
```

Spec: §02.14, §05.17.


### <a id="E0358"></a>E0358 — invalid global declaration or use

**Base message:** `invalid global declaration or use`

**Meaning:** a mutable module-scope global declaration
`global NAME: Type = expr;` (`§06.14`) violates the storage, alias,
initialization, or concurrency rules:

* the declared type must be atomic scalar `bool`/`i32`/`i64`/`u32`/`u64`/
  `f32`/`f64`, or synchronized `str`/`chan`/`mutex`/`atomic`/Copy array/Send
  struct or enum/reference storage. `void` is `E0319`, unknown names `E0303`,
  non-Send types (`buf`, `Thread`, non-Send aggregates) and references or
  drop-managed structs in programs containing `spawn` are rejected here;
* a reference global (`&T`/`&mut T`) must initialize from a direct borrow of an
  earlier-declared mutable global of the exact non-reference inner type and
  matching mutability; multiple shared aliases are allowed, `&mut` requires
  exclusivity, and direct uses of an aliased target global are `E0402`;
* a static bool/integer pure-constant initializer that traps at compile time
  (signed overflow, division/modulo by zero, invalid signed shift, `min / -1`)
  reports here at the operator; type mismatch is `E0304`, literal range
  `E0317`/`E0353`;
* runtime initializers may not contain or transitively call `spawn`; a
  self-reference or cyclic mutable-global dependency in runtime initialization
  order reports here (self-reference at the referencing identifier; cycles at
  the first remaining global).

Globals are initialized before `main` in deterministic dependency order
(pure bool/integer constants statically; all other initializers in the hidden
`__ag_init` function, ties broken by combined declaration order). On normal
`main` return, drop-managed globals are destroyed in reverse initialization
order in `__ag_fini`. Duplicate names (`E0302`), initializer type mismatches
(`E0304`), borrow conflicts (`E0402`/`E0403`), global-borrow restrictions
(`E0405`/`E0408`), and contract references (`E0333`) use their existing
codes.

**When it fires:** during semantic checking of top-level `global`
declarations, reference-alias setup, runtime initializer checking, and the
post-body dependency pass.

**Trigger:**

```agr,expect_error=E0358
global x: buf = buf_new();
i32 main() { return 0; }
```

**Fix:** use supported storage and satisfy single-thread/reference and
acyclic initialization rules.

```agr
global counter: i32 = 10;
global label: str = "count";
global step: i32 = 2;

i32 bump() {
    counter += step;
    return counter;
}

i32 main() {
    print_str(label); print_str(": "); print_i32(bump()); print_nl(); // expect: count: 12
    return 0;
}
```

Expected output:

```text
count: 12
```

Spec: §06.14, §04.21, §03.19, §10.3.


### <a id="E0359"></a>E0359 — invalid function prototype

**Base message:** `invalid function prototype`

**Meaning:** a non-extern function prototype `Type name(params);` (§06.15)
has no matching body-defined function in the program, its resolved return
type or parameter types/count differ from the definition (or for a generic
prototype its generic type-parameter count or return/parameter types are not
positionally alpha-equivalent to a generic definition template), or one of its
`requires`/`ensures` clauses does not structurally match a distinct clause of
the same kind on the definition. Reported at the prototype name identifier.
Generic and contract-bearing prototypes are supported; parameter/type-
parameter names may differ between prototype and definition. Duplicate
prototypes or duplicate definitions use `E0302`; a prototype paired with an
extern/export/drop/const/global of the same name is `E0302`.

**When it fires:** during signature checking and prototype matching before
function bodies are checked.

**Trigger:**

```agr,expect_error=E0359
i32 add(i32 a, i32 b);
i32 main() { return 0; }
```

**Fix:** provide exactly one matching definition (generic template for a
generic prototype) with the same/alpha-equivalent signature and matching
contract clauses.

```agr
i32 add(i32 a, i32 b) requires a >= 0;;
i32 add(i32 x, i32 y) requires x >= 0; ensures result == x + y; {
    return x + y;
}

i32 main() {
    print_i32(add(2, 3)); print_nl(); // expect: 5
    return 0;
}
```

Expected output:

```text
5
```

Spec: §06.15, §06.3, §02.11.


### <a id="E0360"></a>E0360 — invalid format specifier

**Base message:** `invalid format specifier`

**Meaning:** an interpolation placeholder format specifier
(`{expression:format_spec}`, §01.12, §02.16) is empty or malformed (unknown
type letter, repeated/out-of-order component, `0` without a width, `0`
combined with alignment, width outside `1..65535`, precision outside `0..64`
or missing digits), or a component is incompatible with the placeholder value
type: `str`/`bool` accept no type or `s` and reject sign/zero/precision;
integers reject precision and accept `d x X o b`; floats accept `f e E g G`;
sign/zero require numeric values and precision requires a float. Reported at
the exact offending specifier byte (for an empty specifier, the closing `}`;
width/precision range errors at the first digit; zero/alignment conflict at
the `0`; incompatible sign/zero/`.`/type at that byte). An unsupported
placeholder value type (struct, array, `void`, reference, handle, …) reports
`E0306` at the expression start before specifier validation; invalid lexical
specifier bytes (such as space) report `E0101` at that byte.

**When it fires:** during parsing for malformed/range/combination errors, or
during semantic checking for type-incompatible components after placeholder
typing.

**Trigger:**

```agr,expect_error=E0360
i32 main() {
    str s = $"x={1:65536}";
    return 0;
}
```

**Fix:** use the §02.16 grammar with a width in `1..65535` and a
type-compatible specifier (see §03.21 and §04.22).

```agr
i32 main() {
    print_str($"x={1:05d}"); print_nl(); // expect: x=00001
    print_str($"{255:X} {3.14159:.2f}"); print_nl(); // expect: FF 3.14
    return 0;
}
```

Expected output:

```text
x=00001
FF 3.14
```

Spec: §01.12, §02.16, §03.21, §04.22.

### <a id="E0361"></a>E0361 — invalid goto statement

**Base message:** `invalid goto statement`

**Meaning:** a `goto` violates structured scope/cleanup boundaries: its target
label is in a nested or sibling scope rather than the same or an enclosing
lexical scope (`goto inside; { inside: ... }`), a forward `goto` would bypass
a direct local declaration, block constant, or `defer` statement in the target
scope, or a backward `goto` would re-enter such a direct declaration. Reported
at the `goto` keyword. A `goto` inside a deferred body is `E0357`; moving an
outer non-Copy value across a backward `goto` is `E0401`; duplicate,
conflicting, unknown, or ambiguous label names are `E0354` (§05.18).

**When it fires:** while resolving and validating function-scoped labels and
`goto` edges during semantic checking.

**Trigger:**

```agr,expect_error=E0361
i32 main() {
    goto inside;
    {
        inside: print_i32(1);
    }
    return 0;
}
```

**Fix:** target a label in the same or an enclosing scope, and keep labels and
jumps from bypassing or re-entering declarations/defers in the target scope.

```agr
i32 main() {
    i32 n = 0;
    goto done;
    n = 99;
done:
    n = n + 1;
    print_i32(n); print_nl(); // expect: 1
    return 0;
}
```

Expected output: `1`.

Spec: §05.18, §05.8, §07.3.

### <a id="E0369"></a>E0369 — invalid exception operation

**Base message:** `invalid exception operation`

**Meaning:** a `throw` or `try` operation is invalid:

* `throw expr;` requires `expr` to have the prelude non-generic `Error` type
  (`Message(str)` or `Code(i64)`); another operand type is reported at the
  expression start;
* the prelude `Error` enum must have exactly variants `Message(str)` and
  `Code(i64)` (reported at the throw/try keyword when unavailable);
* `throw` is rejected in a `drop` destructor body, and `try` is rejected in a
  `drop` destructor body or a `defer` body (reported at the keyword; a direct
  `throw` inside a `defer` body is `E0357`);
* a `defer` or destructor body may not call a `may_throw` function, directly or
  transitively (reported at the callee identifier); finally, a destructor
  whose body could throw is rejected at its name.

Cleanup stays total because it cannot itself throw. Traps `R0001`–`R0015`
remain uncatchable; a `try` catches only explicit `Error` values.

**Trigger:**

```agr,expect_error=E0369
i32 main() {
    throw 7;
    return 0;
}
```

**Fix:** throw only `Error` values, keep `try`/`throw` and throwing calls out
of destructors and `defer` bodies, and catch or inspect the bound error.

```agr
i32 main() {
    try {
        throw Error::Code(7);
    } catch (e) {
        match (e) {
            Error::Message(_m) => { }
            Error::Code(c) => { print_i64(c); print_nl(); } // expect: 7
        }
    }
    return 0;
}
```

Expected output: `7`.

Spec: §03.22, §05.17, §05.18.

### <a id="E0370"></a>E0370 — invalid function type parameter

**Base message:** `invalid function type parameter`

**Meaning:** a first-class function value type `fn(T...) -> R` or a function
value's signature is invalid:

**Meaning:** a first-class function value type `fn(T...) -> R` or a function
value's signature is invalid:

* function-type parameter and return types must be valid value types: a
  parameter cannot be `void`, a reference, a slice, a raw pointer, or
  `Thread`, and a non-`void` return must satisfy the same value-type rule
  (nested function types are validated recursively);
* in an FFI callback context, `fn(...)` must be the unwrapped raw C callback
  type in an `extern "C"`/export signature, `@repr(c)` field, or local
  declaration; a reference-wrapped callback (`&fn(...)`) or any other wrapped
  use is rejected at the type token;
* a function value used in a local declaration, global initializer,
  assignment, return, or call argument must have exactly the expected function
  signature (including named functions and lambdas passed to prelude
  combinators);
* calling a function value with the wrong argument count or argument types uses
  `E0305`/`E0306`, and type arguments supplied to a non-generic function value
  use `E0342`.

Named function values and capture-free lambdas allocate nothing; closures with
captures allocate one tracked immutable environment record at creation. Aegir
function values are internal two-word `ag_fn { invoke, env }` values and are
not FFI-safe; C function-pointer callbacks are the separate raw `fn(...) ->
...` FFI surface (§11).

**Trigger:**

```agr,expect_error=E0370
i32 inc(i64 x) { return x as i32; }
i32 main() {
    fn(i32) -> i32 f = inc;
    return f(1);
}
```

**Fix:** give function types valid value parameter/return types and use a
named function or lambda whose signature matches exactly.

```agr
i32 inc(i32 x) { return x + 1; }
i32 apply(fn(i32) -> i32 f, i32 x) { return f(x); }
i32 main() {
    fn(i32) -> i32 add = inc;
    print_i32(add(3)); print_nl(); // expect: 4
    print_i32(apply(fn(i32 x) -> i32 { return x * 2; }, 4)); print_nl(); // expect: 8
    return 0;
}
```

Expected output:

```text
4
8
```

Spec: §03.22, §06.4, §06.12, §04.3.

### <a id="E0409"></a>E0409 — invalid error conversion

**Base message:** `invalid error conversion`

**Meaning:** `?` propagation needs to convert the operand's error type `S` to
the enclosing function's result-like error type `T` (`S != T`), but no usable
`From[S] for T` conversion resolves. The prelude declares
`pub trait From[E] { Self from(E value); }`; an implementation has the form
`impl[G...] From[S] for T { T from(S e) { ... } }`. The error fires when the
prelude `From` trait is unavailable or malformed, no visible implementation
matches target `T` and trait argument `S` (with all needed generic impl
parameters bound), more than one implementation matches (ambiguous), or the
instantiated `from` method does not take exactly `S` and return `T`. Reported
at the `?` token.

**Trigger:**

```agr,expect_error=E0409
Result[i32, str] f(i32 x) {
    Result[i32, i32] r = Result[i32, i32]::Ok(x);
    i32 y = r?;
    return Result[i32, str]::Ok(y);
}
i32 main() { return 0; }
```

**Fix:** implement `From[Source] for Target` for the operand error type, or
make the operand and return error types identical.

```agr
enum SmallErr { Code(i32), Flag(bool) }
enum BigErr { Info(str), Level(i32) }
impl From[SmallErr] for BigErr {
    BigErr from(SmallErr e) {
        match (e) {
            SmallErr::Code(c) => { return BigErr::Level(c + 100); }
            SmallErr::Flag(b) => {
                if (b) { return BigErr::Info("yes"); }
                return BigErr::Info("no");
            }
        }
        // lint: allow(W0102): exhaustive match fallback
        return BigErr::Level(0);
    }
}
Result[i32, BigErr] up(Result[i32, SmallErr] r) {
    i32 v = r?;
    return Result[i32, BigErr]::Ok(v + 5);
}
i32 main() {
    Result[i32, BigErr] a = up(Result[i32, SmallErr]::Ok(10));
    print_bool(result_is_ok[i32, BigErr](a)); print_nl(); // expect: true
    Result[i32, BigErr] b = up(Result[i32, SmallErr]::Err(SmallErr::Code(7)));
    print_bool(result_is_err[i32, BigErr](b)); print_nl(); // expect: true
    return 0;
}
```

Expected output:

```text
true
true
```

Spec: §03.18, §03.22, §04.19, §06.16.

### <a id="E0410"></a>E0410 — invalid function value

**Base message:** `invalid function value`

**Meaning:** a function name is used as a first-class function value, but it
does not denote a concrete defined function. `extern` declarations, exported
functions, `drop` destructors, prototypes, generic/template functions, and
other non-value function namespace entries cannot be turned into function
values. Builtin names used as values report `E0316` instead. Reported at the
function name identifier.

**Trigger:**

```agr,expect_error=E0410
extern "C" i32 ext(i32 x);
i32 main() {
    fn(i32) -> i32 f = ext;
    return f(1);
}
```

**Fix:** reference a defined non-generic, non-extern function, or wrap the
needed behavior in a lambda expression.

```agr
i32 inc(i32 x) { return x + 1; }
i32 main() {
    fn(i32) -> i32 f = inc;
    fn(i32) -> i32 g = fn(i32 x) -> i32 { return x * 2; };
    print_i32(f(3)); print_nl(); // expect: 4
    print_i32(g(4)); print_nl(); // expect: 8
    return 0;
}
```

Expected output:

```text
4
8
```

Spec: §03.22, §04.2.

### <a id="E0411"></a>E0411 — invalid lambda expression

**Base message:** `invalid lambda expression`

**Meaning:** a lambda expression (`fn(params) -> ret { block }`) has an
invalid capture. Captures must have a Copy value type: `bool`, integer,
`f32`/`f64`, `str`, a Copy handle (`chan`/`mutex`/`atomic`/`buf`), or a nested
function value. Aggregates (structs/enums), references, slices, raw pointers,
and fixed arrays cannot be captured, and a block-scoped constant cannot be
captured (module constants and globals are referenced by name at call time,
not captured). The captured value is copied when the lambda value is created,
so later writes to the outer local do not change the closure environment.
Reported at the captured identifier token.

**Trigger:**

```agr,expect_error=E0411
struct S { i32 x; }
i32 main() {
    S s = S { x: 1 };
    fn() -> i32 f = fn() -> i32 { return s.x; };
    print_i32(f()); print_nl();
    return 0;
}
```

**Fix:** capture only Copy values (copy the needed scalar out first), or pass
non-Copy values explicitly as lambda parameters.

```agr
struct S { i32 x; }
i32 main() {
    S s = S { x: 1 };
    i32 copy = s.x;
    fn() -> i32 f = fn() -> i32 { return copy; };
    fn(S) -> i32 g = fn(S v) -> i32 { return v.x + 1; };
    print_i32(f()); print_nl(); // expect: 1
    print_i32(g(s)); print_nl(); // expect: 2
    return 0;
}
```

Expected output:

```text
1
2
```

Spec: §03.22, §04.2.

### <a id="E0347"></a>E0347 — removed or changed syntax

**Base message:** `removed or changed syntax`

**Meaning:** an identifier position contains a keyword that was reserved by a
later milestone. In M5 this detects M0–M3 source using `for` or `import` as a
variable, parameter, field, or function name; those keywords were reserved in
`0.5.0-m4`. Module constants also reserve `const`, mutable module globals
reserve `global`, production safety reserves `drop`/`unchecked`, floats
reserve `f32`/`f64`, loop forms reserve `loop`/`do`, defer reserves `defer`,
`goto` statements reserve `goto`, the trait slice reserves `trait`/`impl`,
and error values reserve `fn`/`throw`/`try`/`catch`, so identifiers using
those names report `E0347` with a rename hint. The detail names the keyword
(and version/migration guide where applicable).

**Trigger:** `i32 for = 1;` (M3-valid identifier in M4+).

**Fix:** rename the identifier. Renaming is ambiguous, so `aegir fix` does not
guess; follow [`docs/guide/migration/0.5.0-m4.md`](../guide/migration/0.5.0-m4.md).

```agr
i32 main() {
    i32 for_count = 1;
    print_i32(for_count); print_nl(); // expect: 1
    return 0;
}
```

Expected output: `1`.

Spec: §20.4, §09.2.

### <a id="E0372"></a>E0372 — invalid select statement

**Base message:** `invalid select statement`

**Meaning:** a `select` statement has no arms, an arm action is not one of
`chan_recv(c, &mut v)`, `chan_send(c, value)`, `chan_closed(c)`, or the bare
`default` identifier, a second `default` arm appears, or a channel argument is
not a `chan[T]` handle (`E0306` for wrong argument types, `E0305` for wrong
arity, `E0342` for explicit type arguments). Type mismatches on recv targets
or send values and borrow conflicts report `E0306`/`E0402` at the offending
argument; `chan_recv` requires a mutable borrow `&mut v` of payload type `T`.

**When it fires:** during semantic checking of a `select` statement.

**Trigger:**

```agr,expect_error=E0372
i32 main() {
    chan[i64] c = chan_create[i64](1);
    select {
        default => { }
        default => { }
    }
    return 0;
}
```

**Fix:** use only the documented select arm forms with channel handles,
matching payload types, mutable borrow targets, and at most one `default` arm.

```agr
i32 main() {
    chan[i64] c = chan_create[i64](1);
    chan_send(c, 7);
    i64 v = 0;
    select {
        chan_recv(c, &mut v) => { print_i64(v); print_nl(); }
        default => { print_str("empty"); print_nl(); }
    }
    return 0;
}
```

Expected output:

```text
7
```

Spec: §10.8, §01.5, §02.19.

### <a id="E0373"></a>E0373 — invalid atomic memory ordering

**Base message:** `invalid atomic memory ordering`

**Meaning:** the ordering argument of `atomic_load_ord`, `atomic_store_ord`,
`atomic_add_ord`, `atomic_cas_ord`, or `atomic_fence_ord` is not a string
literal, is not one of the exact lowercase spellings `"relaxed"`,
`"acquire"`, `"release"`, `"acq_rel"`, `"seq_cst"`, or is not permitted for
that operation: loads allow relaxed/acquire/seq_cst, stores allow
relaxed/release/seq_cst, RMW add/cas allow all five, and fences allow
acquire/release/acq_rel/seq_cst (no relaxed fence).

**When it fires:** during semantic checking of an ordered atomic builtin.

**Trigger:**

```agr,expect_error=E0373
i32 main() {
    atomic a = atomic_create(1);
    i32 v = atomic_load_ord(a, "release");
    return 0;
}
```

**Fix:** pass the exact lowercase ordering string allowed for the operation
(§10.7).

```agr
i32 main() {
    atomic a = atomic_create(1);
    atomic_store_ord(a, 2, "release");
    print_i64(atomic_load_ord(a, "acquire")); print_nl();
    return 0;
}
```

Expected output:

```text
2
```

Spec: §10.7, §03.13.

### <a id="W0200"></a>W0200 — use of deprecated item

**Base message:** `use of deprecated item`

**Meaning:** a call targets a declaration documented with `// @deprecated
<since> <replacement> ...` (M5: the `os_channel_*` wrappers, superseded by the
`chan_*` builtins). The message detail names the replacement and the structured
fix replaces the callee when the replacement has an identical signature.

**Trigger:** calling `os_channel_create` from `import os;`.

**Fix:** use the named replacement (`chan_create`, `chan_send`, `chan_recv`,
`chan_close`) or run `aegir fix --rule deprecated-item`.

```agr
i32 main() {
    chan c = chan_create(1);
    chan_send(c, 42);
    i64 v = 0;
    assert(chan_recv(c, &mut v));
    print_i64(v); print_nl(); // expect: 42
    chan_close(c);
    return 0;
}
```

Expected output: `42`.

Spec: §20.2, §09.6, §17.2.


### <a id="E0362"></a>E0362 — invalid trait declaration

**Base message:** `invalid trait declaration`

**Meaning:** a trait declaration or bound is malformed: an unknown trait in a
supertrait list or generic/method bound; a duplicate supertrait or duplicate
trait bound on one parameter; a trait method with a body or contract clauses;
a trait method whose first parameter is not exactly by-value `Self`; or a
bound list over 16 entries (`E0205`). Duplicate method/parameter names use
`E0302`/`E0313`.

**Trigger:** `trait Show { str show(i32 v); }` (first parameter is not
`Self`, reported at the parameter type).

```agr,expect_error=E0362
trait Show { str show(i32 v); }
i32 main() { return 0; }
```

**Fix:** declare a signature-only method whose first parameter is `Self` by
value, list only declared traits with unique bounds, and keep at most 16
bounds.

```agr
trait Show {
    str show(Self v);
}

impl Show for i32 {
    str show(i32 v) {
        if (v == 7) { return "seven"; }
        return "other";
    }
}

i32 main() {
    i32 x = 7;
    print_str(x.show()); print_nl(); // expect: seven
    return 0;
}
```

Expected output: `seven`.

Spec: §03.22, §06.16, §02.16.

### <a id="E0363"></a>E0363 — unsatisfied trait bound

**Base message:** `unsatisfied trait bound`

**Meaning:** a concrete instantiation of a generic struct/enum/function/
implementation/method supplies a type argument that does not implement a
required trait bound (including supertraits), a generic implementation's
target requires a bound not implied by its parameter bounds, a concrete
implementation target lacks a supertrait implementation, or a method receiver
matches a structural implementation whose bounds fail. Reported at the
offending type argument start token, the method/call name, or the
implementation trait name (for missing supertraits); bound resolution depth
or cycles use `E0367`.

**Trigger:** `f[i32](1)` with `str f[T: Show](T x)` but no `impl Show for
i32`.

```agr,expect_error=E0363
trait Show { str show(Self v); }
str describe[T: Show](T x) { return x.show(); }
i32 main() { print_str(describe[i32](1)); print_nl(); return 0; }
```

**Fix:** implement every required trait (and supertrait) for the concrete
type, or strengthen implementation parameter bounds so they imply the
target's bounds.

```agr
trait Show { str show(Self v); }

impl Show for i32 {
    str show(i32 v) { return "int"; }
}

str describe[T: Show](T x) { return x.show(); }

i32 main() {
    print_str(describe[i32](1)); print_nl(); // expect: int
    return 0;
}
```

Expected output: `int`.

Spec: §03.22, §06.16, §04.23.

### <a id="E0364"></a>E0364 — conflicting trait implementation

**Base message:** `conflicting trait implementation`

**Meaning:** two implementations of the same trait have unifiable target
types (duplicate, generic-vs-concrete, overlapping generic, or otherwise
overlapping; coherence is checked by first-order unification with occurs
checks), or trait method dispatch finds more than one applicable
implementation carrying the method name for a concrete receiver. Reported at
the second implementation's trait name token for coherence, or at the method
name token for ambiguous dispatch.

**Trigger:** two `impl Show for i32` declarations.

```agr,expect_error=E0364
trait Show { str show(Self v); }
impl Show for i32 { str show(i32 v) { return "a"; } }
impl Show for i32 { str show(i32 v) { return "b"; } }
i32 main() { return 0; }
```

**Fix:** keep at most one non-overlapping implementation per trait/target and
make method names unambiguous for a receiver type.

```agr
trait Show { str show(Self v); }

impl Show for i32 { str show(i32 v) { return "i"; } }
impl Show for bool { str show(bool b) { return "b"; } }

i32 main() {
    i32 x = 1;
    print_str(x.show()); print_nl(); // expect: i
    return 0;
}
```

Expected output: `i`.

Spec: §03.22, §06.16, §04.23.

### <a id="E0365"></a>E0365 — invalid trait implementation or method

**Base message:** `invalid trait implementation or method`

**Meaning:** an implementation names an unknown trait; has an implementation
method not declared by the trait; is missing a required trait method; has a
method signature or method type-parameter bounds that do not match the trait
method after `Self` substitution; has duplicate method/parameter names
(`E0302`/`E0313`), uses a `;` prototype inside `impl`, has an implementation
type parameter unused in the target, or a method call has no applicable
implementation for the receiver or a receiver type mismatch. Reported at the
trait identifier, implementation method name, unused type-parameter
identifier, or call method identifier.

**Trigger:** an `impl Show for i32` missing `show`.

```agr,expect_error=E0365
trait Show { str show(Self v); }
impl Show for i32 { }
i32 main() { return 0; }
```

**Fix:** implement exactly the trait's methods with matching signatures and
only call methods provided by an implementation for the receiver type.

```agr
trait Show { str show(Self v); }

impl Show for i32 {
    str show(i32 v) { return "ok"; }
}

i32 main() {
    i32 x = 1;
    print_str(x.show()); print_nl(); // expect: ok
    return 0;
}
```

Expected output: `ok`.

Spec: §03.22, §06.16, §04.23.

### <a id="E0366"></a>E0366 — unsupported trait or generic constraint form

**Base message:** `unsupported trait or generic constraint form`

**Meaning:** a remaining unsupported trait/constraint form is used: a trait
name as a value type or type constructor (trait objects/dynamic dispatch), a
blanket implementation whose target is a bare type parameter, or a negative
impl (`impl !Trait for T`) for a trait other than the built-in `Send`/`Share`
markers. Reported at the offending trait/target token. (Generic trait
declarations/arguments and generic impls including the prelude conversion trait
`From[E]`, associated types/projections, higher-kinded constructor
parameters/applications, and inherent methods are accepted; their diagnostics
are E0419–E0424.)

**Trigger:** `trait Show { str show(Self v); } i32 main() { Show x = 1; return 0; }`.

```agr,expect_error=E0366
trait Show { str show(Self v); }
i32 main() { Show x = 1; return 0; }
```

**Fix:** use static traits through bounds and implementations, not trait
values, blanket impls, or negative impls for other traits; declare generic
traits with matching type parameters when trait arguments are needed.

```agr
trait Show { str show(Self v); }

impl Show for i32 { str show(i32 v) { return "i"; } }

trait Convert[T] { Self convert(Self v, T tag); }
impl Convert[i32] for i32 {
    i32 convert(i32 v, i32 tag) { return v + tag; }
}

i32 main() {
    i32 x = 1;
    print_str(x.show()); print_nl(); // expect: i
    print_i32(x.convert(2)); print_nl(); // expect: 3
    return 0;
}
```

Expected output:

```text
i
3
```

Spec: §03.22, §06.16, §02.17.

### <a id="E0367"></a>E0367 — recursive trait constraint

**Base message:** `recursive trait constraint`

**Meaning:** supertrait declarations form a cycle (reported at the supertrait
identifier closing the cycle), or trait bound resolution repeats a
`(trait, type)` constraint or exceeds the resolution depth (implementation
matching depth 64 or target-bound validation depth 32).

**Trigger:** mutually recursive supertraits `trait A: B {}` and `trait B: A
{}`.

```agr,expect_error=E0367
trait A: B { }
trait B: A { }
i32 main() { return 0; }
```

**Fix:** remove the cycle so supertraits and implementation bounds resolve
acyclically.

```agr
trait Eq { bool eq(Self a, Self b); }
trait Ord: Eq { bool less(Self a, Self b); }

impl Eq for i32 { bool eq(i32 a, i32 b) { return a == b; } }
impl Ord for i32 { bool less(i32 a, i32 b) { return a < b; } }

bool is_less[T: Ord](T a, T b) { return a.less(b); }

i32 main() {
    print_bool(is_less[i32](1, 2)); print_nl(); // expect: true
    return 0;
}
```

Expected output: `true`.

Spec: §03.22, §06.16.

### <a id="E0368"></a>E0368 — operation requires unchecked

**Base message:** `operation requires unchecked`

**Meaning:** raw pointer creation (`&x as *T`, `&mut x as *mut T`, a slice cast
to a raw pointer, or `0 as *T`/`*mut T`), raw pointer dereference (`*p`), a
write through `*mut T`, raw pointer arithmetic (`p + n`/`p - n` and compound
`+=`/`-=`), an FFI call to an `extern "C"`/exported signature carrying
pointer/reference/slice/`str`/callback types, a callback invocation, or taking
a function pointer appears outside an enclosing `unchecked "annotation" { ... }`
block. The detail names the operation. Pointer type declarations, Copy
assignment, and reading/writing pointer fields do not themselves require
`unchecked`; value-only FFI calls stay safe and slice operations stay safe and
bounds-checked. Reported at the `as`, `*`, arithmetic operator, callee, or
callback reference token.

**When it fires:** during semantic checking while no lexically enclosing
`unchecked` block is active.

**Trigger:**

```agr,expect_error=E0368
i32 main() {
    i32 x = 1;
    *i32 p = &x as *i32;
    return 0;
}
```

**Fix:** move the raw pointer operation into an `unchecked` block with a
proof/invariant or approved waiver annotation.

```agr
i32 main() {
    i32 x = 1;
    unchecked "invariant: p points to live local x" {
        *mut i32 p = &mut x as *mut i32;
        *p = 5;
        print_i32(x); print_nl(); // expect: 5
    }
    return 0;
}
```

Expected output: `5`.

Spec: §03.22, §05.14, §07.12, §09.2.

### <a id="E0371"></a>E0371 — module-private declaration

**Base message:** `module-private declaration`

**Meaning:** a declaration without `pub` in one module is referenced from a
different loaded module. The rule covers top-level functions/prototypes,
`extern`/`drop` declarations, structs, enums, constants, globals, traits,
implementations, and trait dispatch through a private implementation. Generic
instantiations inherit the visibility of their template. Same-module private
references remain valid, and `pub` declarations (including `pub const`,
`pub global`, `pub struct`, `pub enum`, `pub trait`, and `pub impl`) are
exported. Reported at the referencing identifier/type token; private package
items are excluded from interface descriptors, so making an item `pub`/private
changes the package interface hash.

**Trigger:** module `support::e0371_mod` declares `i32 private_fn()` without
`pub`; another module imports it and calls `private_fn()`.

```text
// support/e0371_mod.agr
i32 private_fn() { return 2; }

// main.agr
import support::e0371_mod;
i32 main() { return private_fn() - 2; }
```

```text
main.agr:3:12: error[E0371]: module-private declaration: module-private declaration is not visible outside its module
```

**Fix:** mark the declaration `pub` in its defining module and keep the
signature/body accessible, or move private helpers into the calling module and
call them there.

```agr
// main.agr (single-file illustration of the exported form)
pub i32 helper() { return 2; }

i32 main() {
    print_i32(helper()); print_nl(); // expect: 2
    return 0;
}
```

Expected output: `2`.

Spec: §14.1, §15.5.

### <a id="E0419"></a>E0419 — invalid associated type declaration or binding

**Base message:** `invalid associated type declaration or binding`

**Meaning:** an associated type form is invalid: a trait declaration binds a
value (`type Item = ...;`), an associated type has generic parameters, an
inherent impl declares `type`, an implementation is missing a binding for a
trait associated type, binds an associated type the trait does not declare, or
recursion in associated type bindings exceeds depth 32. Duplicate names use
`E0302`. Reported at the offending `type`/`=`/`[`/name/trait token.

**Trigger:** `trait Iter { type Item; Self::Item next(Self s); }` implemented
without `type Item = ...;`.

```agr,expect_error=E0419
trait Iter { type Item; Self::Item next(Self s); }
struct S { i32 x; }
impl Iter for S { Self::Item next(S s) { return s.x; } }
i32 main() { return 0; }
```

**Fix:** declare each trait associated type and bind it in every impl.

```agr
trait Iter { type Item; Self::Item next(Self s); }
struct S { i32 x; }
impl Iter for S {
    type Item = i32;
    Self::Item next(S s) { return s.x; }
}

i32 main() {
    S s = S { x: 3 };
    print_i32(s.next()); print_nl(); // expect: 3
    return 0;
}
```

Expected output: `3`.

Spec: §03.22, §06.16, §02.17.

### <a id="E0420"></a>E0420 — invalid associated type projection

**Base message:** `invalid associated type projection`

**Meaning:** an associated type projection `Base::Item` is invalid: `Self::Item`
outside a matching trait/impl, an unknown associated type in a generic bound,
no unique implementation binding it for the base type, multiple matching
traits/implementations (ambiguous), a trait name as projection base, or
chained projections `A::B::C`. Reported at the `::` token.

**Trigger:** a projection names an associated type that no bound trait
declares.

```agr,expect_error=E0420
trait Iter { type Item; Self::Item next(Self s); }
struct S { i32 x; }
impl Iter for S { type Item = i32; Self::Item next(S s) { return s.x; } }
U::Nope bad[U: Iter](U u) { return u.next(); }
i32 main() { S s = S { x: 1 }; bad[S](s); return 0; }
```

**Fix:** project an associated type declared by a bound trait and provided by
the concrete implementation.

```agr
trait Iter { type Item; Self::Item next(Self s); }
struct S { i32 x; }
impl Iter for S {
    type Item = i32;
    Self::Item next(S s) { return s.x; }
}

U::Item take[U: Iter](U u) { return u.next(); }

i32 main() {
    S s = S { x: 4 };
    print_i32(take[S](s)); print_nl(); // expect: 4
    return 0;
}
```

Expected output: `4`.

Spec: §03.22, §06.16, §02.17.

### <a id="E0421"></a>E0421 — invalid generic trait declaration or argument

**Base message:** `invalid generic trait declaration or argument`

**Meaning:** a generic trait argument list has the wrong arity for the trait
declaration in a generic bound, supertrait, implementation trait header, or
trait-argument resolution. Reported at the bound/trait token.

**Trigger:** `trait Show { ... }` is used as `Show[i32]` in a bound.

```agr,expect_error=E0421
trait Show { str show(Self v); }
struct Box[T: Show[i32]] { T value; }
i32 main() { return 0; }
```

**Fix:** supply exactly the trait's declared type arguments.

```agr
trait Show { str show(Self v); }
impl Show for i32 { str show(i32 v) { return "ok"; } }
struct Box[T: Show] { T value; }

i32 main() {
    Box[i32] b = Box[i32] { value: 1 };
    print_str(b.value.show()); print_nl(); // expect: ok
    return 0;
}
```

Expected output: `ok`.

Spec: §03.22, §06.16, §02.17.

### <a id="E0422"></a>E0422 — invalid higher-kinded type parameter or application

**Base message:** `invalid higher-kinded type parameter or application`

**Meaning:** a higher-kinded constructor parameter or application is
malformed: a kind hole is not `_`, bounds on a constructor parameter, a
constructor parameter used bare as a value type, a value-kind parameter
applied to type arguments, a non-constructor or wrong-arity constructor
argument, wrong application arity, chained applications, or a constructor-kind
impl parameter. Reported at the offending parameter/application token.

**Trigger:** `F[_]` is applied to the wrong number of type arguments.

```agr,expect_error=E0422
struct Box[T] { T value; }
struct W[F[_]] { i32 x; }
i32 main() { W[i32] w = W[i32] { x: 0 }; return 0; }
```

**Fix:** pass a matching-arity generic type constructor and apply `F` to the
same arity.

```agr
struct Box[T] { T value; }
struct Wrap[F[_], T] { F[T] value; }

i32 main() {
    Wrap[Box, i32] w = Wrap[Box, i32] { value: Box[i32] { value: 7 } };
    print_i32(w.value.value); print_nl(); // expect: 7
    return 0;
}
```

Expected output: `7`.

Spec: §03.22, §06.16, §02.17.

### <a id="E0423"></a>E0423 — duplicate or conflicting inherent method

**Base message:** `duplicate or conflicting inherent method`

**Meaning:** two overlapping inherent implementations declare the same method
name, or inherent method dispatch for a concrete receiver finds more than one
applicable inherent implementation/method. Reported at the later method name
or call method identifier.

**Trigger:** overlapping inherent impls both define `get`.

```agr,expect_error=E0423
struct Box[T] { T value; }
impl Box[i32] { i32 get(Self b) { return 1; } }
impl[T] Box[T] { i32 get(Box[T] b) { return 2; } }
i32 main() { return 0; }
```

**Fix:** keep distinct method names in overlapping inherent impls.

```agr
struct Box[T] { T value; }
impl Box[i32] { i32 get(Self b) { return 1; } }
impl[T] Box[T] { T value_of(Box[T] b) { return b.value; } }

i32 main() {
    Box[i32] b = Box[i32] { value: 5 };
    print_i32(b.value_of()); print_nl(); // expect: 5
    return 0;
}
```

Expected output: `5`.

Spec: §03.22, §06.16.

### <a id="E0424"></a>E0424 — invalid inherent implementation or method

**Base message:** `invalid inherent implementation or method`

**Meaning:** an inherent `impl Type { ... }` is invalid: a method prototype
has no body, a method has no receiver, its first parameter is not exactly
`Self` or the resolved target by value, or the target is a bare type parameter
or otherwise invalid target form. Reported at the target/method token.

**Trigger:** an inherent method's first parameter has an unrelated type.

```agr,expect_error=E0424
struct S { i32 x; }
struct T { i32 y; }
impl S { i32 get(T t) { return t.y; } }
i32 main() { return 0; }
```

**Fix:** make the first parameter `Self` (or the target type) by value.

```agr
struct S { i32 x; }
impl S { i32 get(Self s) { return s.x; } }

i32 main() {
    S s = S { x: 8 };
    print_i32(s.get()); print_nl(); // expect: 8
    return 0;
}
```

Expected output: `8`.

Spec: §03.22, §06.16, §02.17.

### <a id="E0439"></a>E0439 — invalid Send/Share trait implementation

**Base message:** `invalid Send/Share trait implementation`

**Meaning:** a built-in `Send`/`Share` marker implementation is malformed or
unsound: it declares methods, its target is not a declared struct/enum, or its
positive opt-in target transitively contains a reference, slice, `buf`, or
`Thread` leaf (or a nested explicit negative marker impl); a generic positive
impl type parameter lacks a required Send/Share bound. Reported at the trait
name, first method token, target type start, or type-parameter identifier.

**Trigger:**

```agr,expect_error=E0439
struct Bad {
    &i64 r;
}

impl Send for Bad {}

i32 main() {
    return 0;
}
```

**Fix:** opt in only sound struct/enum targets (raw-pointer aggregates such
as lock-free node handles are permitted), keep marker impls method-free, and
add the matching type-parameter bound for generic impls.

```agr
struct Node {
    *mut i64 p;
}

impl Send for Node {}

i32 main() {
    unchecked "invariant: null pointer placeholder node" {
        Node n = Node { p: 0 as *mut i64 };
    }
    print_bool(true); print_nl(); // expect: true
    return 0;
}
```

Expected output: `true`.

Spec: §03.13, §03.22, §10.1, §09.2.

### <a id="E0440"></a>E0440 — conflicting Send/Share trait implementation

**Base message:** `conflicting Send/Share trait implementation`

**Meaning:** two `Send`/`Share` marker implementations have overlapping targets
(duplicate positive/negative impls or a conflicting positive and negative impl
for the same type). Reported at the second impl's trait name token.

**Trigger:**

```agr,expect_error=E0440
struct S {
    i64 x;
}

impl !Send for S {}
impl Send for S {}

i32 main() {
    return 0;
}
```

**Fix:** keep at most one marker implementation per type/trait.

```agr
struct S {
    i64 x;
}

impl Send for S {}

i32 main() {
    print_bool(true); print_nl(); // expect: true
    return 0;
}
```

Expected output: `true`.

Spec: §03.13, §03.22, §10.1, §09.2.

### <a id="E0441"></a>E0441 — invalid thread-local declaration

**Base message:** `invalid thread-local declaration`

**Meaning:** `@thread_local` appears on a non-`global` declaration, the global's
type is not a bool/integer scalar, the initializer is not a compile-time
constant, or a reference global aliases a thread-local global. Reported at the
attribute, type start, initializer start, or alias target identifier.

**Trigger:**

```agr,expect_error=E0441
@thread_local global g: str = "x";

i32 main() {
    return 0;
}
```

**Fix:** apply `@thread_local` to scalar bool/integer module globals with
constant initializers.

```agr
@thread_local global counter: i64 = 1;

i32 main() {
    counter = counter + 1;
    print_i64(counter); print_nl(); // expect: 2
    return 0;
}
```

Expected output: `2`.

Spec: §06.14, §10.12, §09.2.

## See also

- [Diagnostic registry (normative)](../../spec/diagnostics.md)
- [Errors, traps, and exit codes (normative)](../../spec/08-errors.md)
- [Language reference](language.md)
- [CLI reference](cli.md)
- [Coverage map](coverage.md)
