# Aegir M0 error reference

Every compile-time diagnostic (`E####`) and runtime trap (`R####`) in M0 is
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
- Compile errors go to stderr and exit **1**; `lang check` stops after
  semantic checking and never executes code.
- Traps print exactly `runtime error[R####]: <message>` to stderr (no caret
  block), flush stdout, and exit **101**.
- CLI usage/environment errors exit **2** and print `lang: error: <message>`
  plus a usage line to stderr.
- At most one diagnostic is reported per invocation: a lexical error anywhere
  takes precedence over parse errors, which take precedence over semantic
  errors; each phase stops at its first error.

Fences marked `expect_error=E####` are intentionally invalid trigger programs;
fences marked `expect_exit=101` trap at runtime. All other `agr` fences are
complete valid M0 programs. Expected output follows in a `text` block where
the program prints something; programs that print nothing state that
explicitly.

## Quick index

| Phase | Codes |
|---|---|
| Internal | [E0000](#E0000) |
| Lexical | [E0101](#E0101) [E0102](#E0102) [E0103](#E0103) [E0104](#E0104) [E0105](#E0105) [E0106](#E0106) [E0107](#E0107) |
| Syntax/limits | [E0201](#E0201) [E0202](#E0202) [E0203](#E0203) [E0204](#E0204) [E0205](#E0205) |
| Semantic | [E0301](#E0301) [E0302](#E0302) [E0303](#E0303) [E0304](#E0304) [E0305](#E0305) [E0306](#E0306) [E0307](#E0307) [E0308](#E0308) [E0309](#E0309) [E0310](#E0310) [E0311](#E0311) [E0312](#E0312) [E0313](#E0313) [E0314](#E0314) [E0315](#E0315) [E0316](#E0316) [E0317](#E0317) [E0318](#E0318) [E0319](#E0319) |
| Runtime traps | [R0000](#R0000) [R0001](#R0001) [R0002](#R0002) [R0003](#R0003) |

## Internal

### <a id="E0000"></a>E0000 — internal compiler error

**Base message:** `internal compiler error`

**Meaning:** the compiler detected an internal invariant failure (a compiler
bug). It is rendered as `lang: internal error[E0000]: <detail>` without a
source line or caret and exits 1.

**When it fires:** on an internal compiler invariant failure; a conforming
compiler never reports E0000 for source input within the M0 limits. It cannot
be triggered by a valid or invalid `.agr` program.

**Trigger:** not triggerable from source (implementation defect).

**Fix:** there is no source-level fix. Report the compiler bug with the input
and detail message; the implementation must be repaired. See
[`spec/08-errors.md` §08.5](../../spec/08-errors.md).

## Lexical

### <a id="E0101"></a>E0101 — invalid character

**Base message:** `invalid character`

**Meaning:** a byte or byte sequence is not valid in its context: an unknown
punctuation character (e.g. `@`, `:`, `.`, `[`, `]`, `'`, backtick), a single
`&` or `|`, a non-ASCII byte outside a string/comment, invalid UTF-8, a raw
NUL byte anywhere, or a raw C0 control byte inside a string literal. Reported
at the offending byte.

**When it fires:** during lexing of the whole file, at the first invalid
byte/sequence in source order (a lexical error anywhere precedes parse and
semantic errors).

**Trigger:**

```agr,expect_error=E0101
i32 main() { return 0; } @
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

Spec: §01.1, §01.8, §01.10.

### <a id="E0102"></a>E0102 — unterminated string literal

**Base message:** `unterminated string literal`

**Meaning:** the closing `"` is missing before EOF or a raw line terminator,
or a backslash is followed by a line terminator or EOF. Reported at the
opening `"`.

**When it fires:** during lexing when a string literal reaches EOF, raw LF/CR,
or backslash followed by line end/EOF before its closing quote.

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

Spec: §01.7.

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

**Meaning:** inside a string literal, `\` is followed by a byte other than
`n`, `t`, `\`, `"`, or `0`. Reported at the `\`.

**When it fires:** during lexing when a backslash in a string is followed by
any byte other than the five allowed escape characters (backslash followed by
EOF/line end is E0102 instead).

**Trigger:**

```agr,expect_error=E0104
i32 main() { print_str("\q"); return 0; }
```

**Fix:** use one of the five allowed escapes; leave other characters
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

Spec: §01.7.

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
Reported at the opening `"`.

**When it fires:** during lexing when a string literal's decoded byte length
exceeds 65,535 bytes.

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

Spec: §01.7, §01.9.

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
slot `f(,1)`, or before `)` in an empty condition. (`return;` is parsed as a
form without a value and is handled by E0308, not E0203.) Reported at the
offending token or EOF.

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
top-level global variables (`i32 x = 1;` or `i32 x;`), bodyless function
prototypes (`i32 f();`), nested functions inside a block, or a local
declaration as the unbraced body of `if`/`else`/`while`. Reported at the
identifier, `;`, or first token of the declaration per §02.7.

**When it fires:** during parsing when a declaration form appears in one of
those four forbidden positions.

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
nesting depth over 256, expression delimiter/unary depth over 256, or more
than 255 parameters in one function. Reported at the token that exceeds the
limit (or 1:1 for file size).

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

Spec: §01.9, §02.6.

## Semantic

### <a id="E0301"></a>E0301 — unknown identifier

**Base message:** `unknown identifier`

**Meaning:** an identifier used as a value does not resolve to any visible
local or parameter and is not a function/builtin name (a function name used as
a value is E0316). This includes using a variable before its declaration point
or outside its scope. Reported at the identifier.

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

**Meaning:** a local variable is redeclared in the same block scope
(including a parameter name at the top level of the function body), or two
top-level functions share a name, or a function has a builtin's name. Reported
at the second declaration's identifier. Inner-block shadowing is **allowed**
and is not E0302.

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
User-defined types do not exist in M0. Reported at the type token.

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
instead). Reported at the first token of the argument.

**When it fires:** during expression checking when an argument's type is not
identical to the parameter's declared type.

**Trigger:**

```agr,expect_error=E0306
i32 main() { print_i32(true); return 0; }
```

**Fix:** pass an argument of the exact parameter type (use the matching
`print_*` builtin for other types).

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

Spec: §03.3, §03.4.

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

**Meaning:** `break` or `continue` is not lexically inside the body of a
`while` statement. Reported at the keyword.

**When it fires:** during the body pass when a `break;` or `continue;` is
encountered with no lexically enclosing `while` body.

**Trigger:**

```agr,expect_error=E0309
i32 main() { break; return 0; }
```

**Fix:** place `break`/`continue` inside a `while` body (possibly nested in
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
guaranteeing statement; an `if` only if both branches guarantee; a `while`
never guarantees, even `while (true)`. Reported at the closing `}` of the
function body.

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
arithmetic on non-integers or mixed integer types; unary `-` on
`u32`/`u64`/`bool`/`str`/`void`; `!`/`&&`/`||` on non-`bool`; `< <= > >=` on
non-integers or `str`; `== !=` on mixed types, `str`, or `bool` vs integer;
any operator on `void`. Reported at the operator token.

**When it fires:** during expression checking when operand types fail the
operator's typing rule (including mixing two distinct real integer types).

**Trigger:**

```agr,expect_error=E0314
i32 main() { i32 x = true + 1; return 0; }
```

**Fix:** give both operands valid types for the operator (same integer type
for arithmetic/relational/equality, `bool` for `!`/`&&`/`||`).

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

Spec: §03.3, §04.5–§04.8.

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
function or one of the seven builtins. Locals are not callable and do not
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
`min / -1` and `min % -1`. Unsigned arithmetic wraps and never triggers R0002.
Stderr is exactly `runtime error[R0002]: integer overflow`.

**When it fires:** at runtime when a signed `i32`/`i64` arithmetic operation
or unary negation overflows the type's range.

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

**Fix:** use a wider type or restructure the arithmetic so intermediate
results stay in range.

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

Spec: §04.5, §04.6, §04.11, §08.2.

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

## See also

- [Diagnostic registry (normative)](../../spec/diagnostics.md)
- [Errors, traps, and exit codes (normative)](../../spec/08-errors.md)
- [Language reference](language.md)
- [CLI reference](cli.md)
- [Coverage map](coverage.md)
