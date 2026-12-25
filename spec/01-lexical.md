# Aegir M3 — Lexical Structure

This section is normative. Tokens, positions, limits, and lexical error
conditions are defined here. `grammar/grammar.ebnf` reproduces the token
grammar.

## §01.1 Source files and encoding

1. An Aegir source file has extension `.agr` and is a finite sequence of bytes.
   `aegir run`, `aegir build`, and `aegir check` MUST require the `.agr` extension
   (CLI usage error otherwise, §08 and `docs/reference/cli.md`).
2. The byte sequence MUST be valid UTF-8, with one exception: a single UTF-8
   byte order mark `EF BB BF` at byte offset 0 MAY be present and MUST be
   ignored (it is not a token, not whitespace for column counting, and does not
   affect line 1 column 1). A BOM at any later offset is U+FEFF; outside a
   string literal or comment it is an invalid character (`E0101`).
3. A raw NUL byte (`0x00`) MUST NOT appear anywhere in the source file,
   including inside comments and string literals; it is `E0101` at that byte.
   The bytes `\` and `0` inside a string literal denote a decoded NUL value;
   that decoded NUL is data, not source text.
4. Invalid UTF-8 sequences are `E0101` at the first offending byte. UTF-8
   validation is lexical: every comment and string literal content MUST also
   be valid UTF-8.
5. The maximum source file size is **16,777,216 bytes (16 MiB)**. A larger
   file MUST be rejected with `E0205` at line 1, column 1 before lexing.
6. Source text is case-sensitive. There is no Unicode normalization.

## §01.2 Lines and columns

1. A line terminator is a single LF byte (`0x0A`). A CR byte (`0x0D`) is
   whitespace (and is allowed in comments); CRLF is therefore CR whitespace
   followed by an LF line terminator. A lone CR does not start a new line.
2. Lines are numbered from **1**. Columns are numbered from **1**.
3. A column is a **byte column**: the column of a byte is one plus the number
   of bytes since the start of its line (the first byte after the preceding LF,
   or the first byte after a stripped BOM for line 1). A tab is one byte and
   therefore advances the column by 1. A multi-byte UTF-8 scalar advances the
   column by its byte length.
4. A token's position is the line and column of its first byte. An error
   reported "at byte X" uses the line and column of byte X. The reported column
   is always 1-based.
5. The **EOF position** is the position immediately after the last byte:
   * if the file ends with LF, EOF is on the next line at column 1;
   * otherwise EOF is on the current line at column `line_length_in_bytes + 1`.
   The EOF position is used when a diagnostic points at end of input.
6. The display rendering of a diagnostic and caret alignment is specified in
   §08.3. Trailing CR and LF are not part of the displayed source line.

## §01.3 Whitespace and newlines

Whitespace separates tokens and is otherwise semantically irrelevant. A
newline carries **no** statement-termination semantics; there is **no
automatic semicolon insertion (ASI)** and no newline-sensitive syntax.

The only whitespace characters are:

| Byte | Name |
|---|---|
| `0x20` | space |
| `0x09` | horizontal tab |
| `0x0A` | line feed (line terminator) |
| `0x0D` | carriage return |

Any other byte that is not part of a token, comment, or string literal is
`E0101`. In particular, `\v` (`0x0B`), `\f` (`0x0C`), and non-ASCII whitespace
are not whitespace in M1.

Comments are whitespace for token separation: `i32/*c*/x = 1;` is three tokens
plus punctuation and is valid.

## §01.4 Comments

Two comment forms exist, both non-nesting:

* **Line comment:** `//` followed by zero or more bytes up to (not including)
  the next LF or EOF. The LF is not consumed by the comment; it is whitespace.
* **Block comment:** `/*` followed by zero or more bytes up to the first
  occurrence of `*/`, which is consumed. If EOF is reached before `*/`, the
  lexer reports `E0103` at the column of the opening `/`. A `/*` inside a block
  comment is ordinary content; the comment ends at the first `*/` (non-nested
  per this specification). `/*/` is unterminated (`E0103`); `/**/` is a closed
  empty comment.

The lexer MUST check UTF-8 validity and reject raw NUL bytes inside comments
(`E0101`) before/while scanning them. A line comment ends before LF; a CR
before LF belongs to the comment content (and is valid). A block comment may
contain LF bytes; they still advance line numbers and reset byte columns.

## §01.5 Identifiers and keywords

An identifier is:

```ebnf
identifier = letter , { letter | digit } ;
letter     = "A".."Z" | "a".."z" | "_" ;
digit      = "0".."9" ;
```

* Identifiers are ASCII-only, are case-sensitive, and have a maximum length of
  **255 bytes**. An identifier token of 256 or more bytes is `E0105` at its
  first byte.
* `_` alone is a valid identifier; in match pattern position a bare `_` is the wildcard pattern (§03.9).
* A non-ASCII byte outside a string literal or comment is `E0101`.

The following **51 keywords** are reserved and MUST NOT be used as identifiers:

| Keywords |
|---|
| `void` `bool` `i32` `i64` `u32` `u64` `f32` `f64` `str` `chan` `mutex` `atomic` |
| `true` `false` |
| `if` `else` `while` `for` `loop` `do` `defer` `goto` `return` `break` `continue` |
| `struct` `enum` `match` `mut` `as` `fn` |
| `extern` `spawn` |
| `requires` `ensures` `invariant` `decreases` |
| `import` `const` `global` |
| `drop` `unchecked` `throw` `try` `catch` |
| `trait` `impl` |
| `pub` |
| `select` `scope` `async` |

Notes:

* `void`, `bool`, `i32`, `i64`, `u32`, `u64`, `f32`, `f64`, `str`, `chan`,
  `mutex`, and `atomic` are lexed as **built-in type keywords** (they are the
  `builtin_type` production). They cannot appear as variable, parameter, or
  function identifiers. `chan` (Copy handle of `i64` messages), `mutex`, and
  `atomic` are the M2 concurrency handle types (§03.13, §10).
* `true` and `false` are boolean literal keywords.
* `struct` and `enum` begin type declarations. `match` begins a match
  statement, `as` is the explicit cast operator, and `mut` is used only inside
  reference types and borrow expressions (`&mut T`, `&mut x`); it is not a
  declaration modifier (ordinary locals and parameters are mutable bindings).
* `extern` begins a top-level `extern "C"` FFI declaration (§11). `spawn`
  begins a spawn expression `spawn name(args...)` (§10.1).
* `requires` and `ensures` introduce function contract clauses after a
  function's parameter list; `invariant` and `decreases` introduce loop
  contract clauses after a `while` condition or a `for` header (§13). They
  are reserved keywords in all positions. `result` and `old` are *contextual* names inside
  `ensures` clauses, not keywords: `result` remains an ordinary identifier
  outside `ensures`, and `old` is recognized only as `old(param)`.
* `for` introduces a C-style `for` statement `for (init; cond; step) body`
  (§05.13); `loop` introduces an infinite `loop statement` (§05.15); `do`
  introduces a post-test `do block while (condition);` loop (§05.16); `defer`
  introduces a deferred statement `defer statement` executed at lexical block
  exit (§02.14, §05.17); `goto` introduces a function-scoped jump
  `goto label;` to a statement label (§05.18); `import` begins a top-level
  module import `import a::b;` (§14.1). All are reserved in all positions;
  identifiers named `defer` or `goto` report `E0347`. Labels are contextual
  `IDENT ":"` prefixes, not keywords: before `while`/`for`/`loop`/`do` they
  are loop labels (`break`/`continue` targets), and before any other statement
  they are general statement labels (`goto` targets); `break`/`continue`
  accept an optional loop label identifier (§05.8, §05.18).
* `drop` begins a top-level destructor declaration `drop Type { ... }`
  (§07.9); `unchecked` begins a proof/invariant-annotated safety-boundary
  block `unchecked "annotation" { ... }` (§05.14, §07.11). Both are reserved
  in all positions; identifiers named `drop` or `unchecked` from earlier
  milestones are renamed (see `docs/guide/migration/0.6.0-m6.md`).
* `const` begins a compile-time constant declaration
  `const NAME: Type = expr;` at top level or as a block item (§02.11,
  §06.13), and `global` begins a mutable module-scope global declaration
  `global NAME: Type = expr;` at top level only (§06.14). Both are reserved
  in all positions; `const`/`global` in a statement position (unbraced body,
  `for` initializer, or standalone statement) is `E0204`, and an identifier
  named `const` or `global` is `E0347`.
* `trait` and `impl` begin top-level trait and implementation declarations
  (`trait Name [: Super+...] { ... }`, `impl[P: Bound+...] Trait for Type
  { ... }`, §06.16, §03.22). They are reserved in all positions; identifiers
  named `trait` or `impl` report `E0347`, and each used in a block/statement
  position is `E0204`.
* `fn` introduces a static function parameter type `fn(T1, ...) -> R`
  (§03.22); `throw` begins a typed-exception statement
  `throw Error(...);`, and `try`/`catch` begin
  `try { ... } catch (name) { ... }` (§05.18). All four are reserved in all
  positions; identifiers named `fn`, `throw`, `try`, or `catch` report
  `E0347` at the identifier position.
* `pub` is a top-level visibility modifier: `pub` may prefix a top-level
  `struct`, `enum`, `function` (or `function` prototype), `extern`, `drop`,
  `const`, `global`, `trait`, or `impl` declaration and exports that item from
  its module (§14.1). It is reserved in all positions; an identifier named
  `pub` reports `E0347`, and `pub` not followed by a top-level declaration
  (`pub import`, `pub` at EOF, or `pub` in a block/statement position) reports
  `E0201`/`E0204`. `pub` is never allowed on trait/impl methods or inside
  expressions.
* `select`, `scope`, and `async` are reserved keywords for channel select
  statements, scoped thread blocks, and asynchronous task spawn expressions
  (§10.8–§10.10). They are reserved in all positions; earlier identifiers
  with those names must be renamed.
* `Thread` and `buf` are **predeclared type names** (identifiers resolved in
  the type namespace, not keywords, §03.13, §03.17). A user `struct`/`enum`
  named `Thread` or `buf` is `E0302`. They remain usable as value/function/
  field identifier names in positions other than type and declaration names
  where keywords are not involved, although using them as a type name refers
  to the predeclared type.
* The sixty-three builtin function names listed in §03.2 are ordinary
  identifiers, not keywords. They are predeclared function names (§06.6).
  `Option` and `Result` are generic enums provided in source form by the
  auto-imported `prelude` module (§14.2, §18.1).
* No other words are reserved. Word-like tokens such as `func`, `let`,
  `int`, or `null` lex as identifiers and are rejected only by the grammar or
  type checker where they appear (for example `int x = 1;` parses with type
  identifier `int` and reports `E0303`; `let x = 1;` reports a syntax error).

## §01.6 Integer literals

```ebnf
int_literal = digit , { [ "_" ] , digit } ;
digit       = "0".."9" ;
```

* Integer literals are **decimal only**. There are no hexadecimal (`0x`),
  octal (`0o` or leading-zero), binary (`0b`), or character literals. Leading
  zeros are decimal zeros: `007` has value 7. Decimal scalars containing a
  fractional part or exponent are floating-point literals (§01.11), not
  integer literals.
* An underscore `_` MAY separate two digits; `_` is not permitted before the
  first digit, after the last digit, or doubled. The regex is exactly
  `[0-9](_?[0-9])*`. Because tokenization is maximal-munch, malformed forms
  such as `1_` or `1__2` do not produce an integer-literal lexical error: they
  lex as `1` followed by an identifier (`_`, `__2`), which is then rejected by
  the parser with the applicable `E02xx` diagnostic. In particular `1_000`
  has value 1000, and `0x10` lexes as `0` followed by identifier `x10`.
* The mathematical value is the base-10 value of the digit sequence ignoring
  underscores. It MUST be an integer in the range
  **0 .. 18,446,744,073,709,551,615** (`2^64 - 1`). Any larger value is
  `E0106` at the first digit of the literal. The lexer MUST detect overflow
  without relying on wrapping host arithmetic, and MUST handle leading zeros
  of arbitrary length within the file-size limit without overflow (e.g. a
  literal with many leading zeros and value 1 is valid).
* An integer literal has no inherent signedness or width. Its type is
  determined contextually (§03.3). Unary `-` directly applied to an untyped
  integer literal folds into a negated literal before range checking
  (§03.3, §04.5), so `-9223372036854775808` is a valid `i64` literal while
  `9223372036854775808` is not a valid `i64` literal.
* Examples: `0`, `42`, `1_000_000`, `007` (= 7), `18446744073709551615`
  (valid lexically; only fits `u64`).

## §01.7 String literals

```ebnf
string_literal = '"' , { string_char | escape } , '"' ;
escape         = "\\" , ( "n" | "t" | "r" | "\\" | '"' | "0" ) ;
```

* A string literal begins and ends with `"` (`0x22`). Single quotes are not
  string delimiters (`'` is `E0101`). There is no raw-string form or
  multi-line string form. String interpolation uses the distinct interpolated
  string literal `$"..."` defined in §01.12; ordinary `"..."` literals never
  interpolate and `{`/`}` are ordinary characters in them.
* Inside a string literal, an unescaped `"` closes the literal. An unescaped
  LF or CR ends the literal as **unterminated** (`E0102` at the opening quote).
  An unescaped control byte `0x00`–`0x1F` or `0x7F` (including raw tab) is
  `E0101` at that byte. Bytes `>= 0x80` are permitted only as part of valid
  UTF-8 scalar values; invalid UTF-8 is `E0101` at the first invalid byte.
* The only escape sequences are:

  | Escape | Decoded byte(s) |
  |---|---|
  | `\n` | `0x0A` (LF) |
  | `\t` | `0x09` (tab) |
  | `\r` | `0x0D` (carriage return) |
  | `\\` | `0x5C` (backslash) |
  | `\"` | `0x22` (double quote) |
  | `\0` | `0x00` (NUL) |

  Any other character after `\` is `E0104` at the column of the backslash.
  If `\` is followed by EOF, LF, or CR, the literal is unterminated: `E0102`
  at the opening quote. A trailing `\` at end of file is `E0102`, not `E0104`.
* The decoded value of a string literal is the byte sequence obtained by
  replacing each escape with its decoded byte and copying every other UTF-8
  scalar as its UTF-8 bytes. It is length-delimited and MAY contain embedded
  `0x00` bytes (via `\0`). No implicit terminating NUL is part of the value.
* The decoded byte length MUST be at most **65,535 bytes**. A longer literal is
  `E0107` at the opening quote.
* If EOF occurs before the closing `"` (and no earlier raw line terminator or
  invalid byte occurred), the literal is unterminated: `E0102` at the opening
  quote.
* Type: `str` (§03.2). String literals are immutable values. String
  operations include the builtins `str_len`, `str_byte`, `str_slice`,
  `str_concat`, and `str_eq` (§04.18), byte indexing `s[i]`, and bytewise
  lexicographic ordering `< <= > >=` on `str` (§03.17, §04.18).

Examples of valid literals: `""`, `"hello"`, `"a\nb\tc"`, `"\\\""`, `"h\0i"`,
`"héllo"` (decoded length 6 bytes for `héllo`).

## §01.8 Punctuation and operators

Tokens are recognized by **maximal munch**. The complete set of punctuation
and operator tokens is:

| Token | Token | Token | Token | Token | Token |
|---|---|---|---|---|---|
| `(` | `)` | `{` | `}` | `;` | `,` |
| `.` | `:` | `::` | `=` | `=>` | `+` |
| `-` | `*` | `/` | `%` | `!` | `~` |
| `==` | `!=` | `<` | `<=` | `>` | `>=` |
| `&&` | `\|\|` | `&` | `\|` | `^` | `<<` |
| `>>` | `+=` | `-=` | `*=` | `/=` | `%=` |
| `&=` | `\|=` | `^=` | `<<=` | `>>=` | `[` |
| `]` | `?` | `@` | `..` | `->` | |

`..` is a single two-character punctuation token used only in slice-range
expressions `base[lo..hi]` (§02.4, §04.23); maximal munch recognizes it before
`.` (a float literal still requires a digit after `.`, so `1..2` lexes as the
integer `1`, `..`, and the integer `2`). Slice and raw pointer types reuse
`&`, `mut`, `[`, `]`, and `*`; no additional keywords are reserved. `->` is
a single token used only by `function_type` (§02.18).

Recognition rules:

* `/` begins a line comment if followed by `/`, or a block comment if followed
  by `*`; otherwise it is the division token `/`.
* `==` is one token; `=` is one token; `=>` is one token (maximal munch before
  `=` and `>`). `!=` is one token before `!`. `->` is one token (maximal munch
  before `-` and `>`) and is only used by `function_type` (§02.18).
* `<` is scanned as `<=`, `<<`, or `<<=` by maximal munch before the single
  `<` token; `>` is scanned as `>=`, `>>`, or `>>=` before the single `>`
  token. Thus `a <<= b` is one `<<=` token, `a >> b` is one `>>` token, and
  `a <= b` is one `<=` token.
* `:` is one token; `::` is one token (maximal munch before `:`). `:` is used
  in struct literal fields; `::` separates an enum type from a variant.
* `.` is one token used for field access (`p.x`). When a `.` immediately
  follows the integer part of a decimal literal and is immediately followed by
  a digit, it is scanned as part of a single floating-point literal token
  (§01.11); a standalone or trailing `.` is always the field-access token.
* `&&` is one token (logical AND); `||` is one token (logical OR). A single
  `&` is a token used as the prefix borrow/reference token (`&x`, `&mut x`)
  and as the infix bitwise AND operator; its role is determined by expression
  position (§02.4, §04.20). A single `|` is the infix bitwise OR token, `^` is
  bitwise XOR, and `~` is prefix bitwise NOT.
* `&=` `|=` `^=` `<<=` `>>=` are single compound-assignment tokens; `+=`
  `-=` `*=` `/=` `%=` are the arithmetic compound-assignment tokens.
* Aegir generic arguments use `[` and `]` (for example `Vec[Vec[i32]]`), so
  shift tokens never conflict with nested generic type arguments: `>>` and
  `>>=` are always shift/shift-assign tokens and require no angle-bracket
  splitting.
* `?` is the postfix error-propagation operator token (§04.19); `@` begins a
  declaration attribute `@repr(c)` (§11.4).
* There are no tokens for `++`, `--`, `:=`, `&&=`, `||=`, `>>>`, `'`,
  `#`, or backtick. A `$` byte is not a standalone token: `$"` begins an
  interpolated string literal (§01.12), and any other `$` is `E0101` at the
  byte. Such bytes (other than the constituent tokens listed above) are
  `E0101` at the byte. For example `'` is `E0101`, and `~=` lexes as `~` then
  `=` and is rejected by the parser (`E0202`). `[` and `]` are punctuation
  tokens used for array types, array literals, indexing, and generic type
  arguments/parameters.
* Maximal munch never merges across a comment: `a/*x*/b` is two identifier
  tokens `a`, `b`.

## §01.9 Tokens and implementation limits

The token stream ends with an implicit EOF token whose position is defined in
§01.2. Token kinds are: keyword/type keyword/bool literal; identifier; integer
literal; floating-point literal; string literal; interpolated string literal
chunks, raw format-specifier bytes, and ordinary placeholder tokens (§01.12);
punctuation/operator; EOF.

Implementation limits (all normative):

| Item | Limit | Violation |
|---|---|---|
| source file size | 16,777,216 bytes | `E0205` at 1:1 |
| identifier length | 255 bytes | `E0105` at identifier start |
| integer literal value | `0 .. 2^64-1` | `E0106` at literal start |
| floating-point literal | finite, nonzero when mathematically nonzero, representable in contextual type | `E0353` at literal start (§01.11) |
| string literal decoded length | 65,535 bytes | `E0107` at opening quote |
| interpolated literal total decoded chunks | 65,535 bytes | `E0107` at opening quote |
| interpolated literal nesting depth | 256 (§02.7) | `E0205` at nested `$` |
| interpolation format width | `1 .. 65535` | `E0360` at width first digit |
| interpolation format precision | `0 .. 64` | `E0360` at precision first digit |
| block nesting depth | 256 (§02.7) | `E0205` |
| statement nesting depth | 256 (§02.7) | `E0205` |
| expression delimiter/unary depth | 256 (§02.7) | `E0205` |
| parameters per function | 255 (§02.6) | `E0205` |
| struct fields per struct | 16 (§02.6) | `E0205` |
| variants per enum | 64 (§02.6) | `E0205` |
| payload types per variant | 16 (§02.6) | `E0205` |
| generic type parameters per declaration | 8 (§02.6) | `E0205` |
| array length (element count) | 1 .. 65,536 (§02.6) | `E0343`/`E0205` |
| active runtime call depth | 1024 (§08) | `R0003` trap |

## §01.10 Lexical error order

Lexing is done for the whole file before parsing. The lexer MUST report the
lexical error with the smallest byte offset (the first error in source order)
and stop. A lexical error anywhere in the file therefore takes precedence over
any syntax or semantic error, even if an earlier parse error would exist.
Floating-point literal range/precision checking is contextual and therefore
semantic (`E0353`), not a lexical error.

| Code | Name | Condition | Position |
|---|---|---|---|
| `E0101` | invalid character | byte/sequence not valid in context; raw NUL; unknown punctuation such as standalone `$`, `#`, backtick, or `'`; non-ASCII outside string/comment; raw control in string; invalid UTF-8; single `}` in interpolated literal text (use `}}`); invalid byte in a format specifier (outside 0x21..0x7E or one of `"` `\` `{` `}`) | the offending byte |
| `E0102` | unterminated string literal | EOF, raw LF/CR, or backslash+line-end/EOF before closing `"`, including an interpolated literal or placeholder left unclosed | opening `"` |
| `E0103` | unterminated block comment | EOF before `*/` | opening `/` of `/*` |
| `E0104` | invalid escape sequence | `\` in an ordinary or interpolated literal followed by a byte other than `n t r \ " 0` | the `\` |
| `E0105` | identifier too long | identifier length > 255 bytes | first byte |
| `E0106` | integer literal out of range | decimal value > 2^64-1 | first digit |
| `E0107` | string literal too long | decoded length > 65,535 bytes (for `$"..."`, total of all decoded literal chunks) | opening `"` |

M2 added `extern`, `spawn`, `chan`, `mutex`, and `atomic`; M3 added
`requires`, `ensures`, `invariant`, and `decreases`; M4 adds `for` and
`import` and the `[`/`]` punctuation tokens; the float feature adds the
`f32`/`f64` type keywords and the `TK_FLOAT` literal token (§01.11). No lexical
error codes were added after M0; all new reserved words and tokens are listed
in §01.5/§01.8.

## §01.11 Floating-point literals

Floating-point literals are decimal tokens for the IEEE-754 `f32` (binary32)
and `f64` (binary64) types (§03.20). The grammar is:

```ebnf
float_literal = digit , { [ "_" ] , digit } ,
                ( "." , digit , { [ "_" ] , digit }
                  , [ ( "e" | "E" ) , [ "+" | "-" ] , digit ,
                      { [ "_" ] , digit } ]
                | ( "e" | "E" ) , [ "+" | "-" ] , digit ,
                  { [ "_" ] , digit } ) ;
```

* A floating-point literal MUST contain either a decimal point followed by at
  least one digit, or an exponent (`e`/`E`, optional sign, at least one digit),
  or both. A digit followed by `.` and a non-digit is **not** a float token:
  `1.x` lexes as `1`, `.`, `x`; `1.` lexes as `1`, `.`; `1e` lexes as `1`, `e`
  (so field access and identifiers are never captured by a float literal).
* Underscores MAY separate two digits in the integer, fractional, and exponent
  digit groups; underscores are not permitted at the start/end of a group or
  doubled (the integer rule of §01.6 applies to each group). The token's
  normalized decimal text removes underscores.
* There is **no** literal suffix, no hexadecimal float literal, and no literal
  spelling for infinity, NaN, or negative zero. A leading `-` is the unary
  operator `-` (§04.5), which folds into a negated literal as specified in
  §03.3; `-0.0` therefore denotes negative zero.
* Floating-point literals have no intrinsic width: during type checking a
  literal is resolved contextually to `f32` or `f64` (§03.3). Conversion from
  the decimal mathematical value to the contextual IEEE type uses
  round-to-nearest, ties-to-even. A literal whose correctly rounded result is
  infinite (overflow) or whose nonzero mathematical value rounds to zero
  (underflow) is rejected with `E0353` at the literal token (including a folded
  leading `-`). Subnormal results, intermediate rounding, and negative zero are
  valid; precision loss within the representable range is not a diagnostic.
* A floating-point literal defaults to `f64` only when it appears in an
  expression statement or as an untyped operand of a relational/equality
  operator (§03.3, §03.4); in all other positions an expected `f32`/`f64` type
  is supplied by the declaration, assignment, argument, field, or operator
  context. There are no implicit conversions between floats and integers or
  between `f32` and `f64` (explicit `as` casts are defined in §04.12).
* Examples: `0.0`, `1.5`, `1_000.25`, `1e10`, `1.5E-3`, `6.022_140_76e23`
  (normalized `6.02214076e23`). Non-examples: `1.` (not a float token),
  `.5` (`.` is field access; `5` is an integer), `1e` (integer `1` then
  identifier `e`), `0x1.0p0` (`0` then identifier `x1` then `.` then `0p0`),
  `1.5f32` (`1.5` then identifier `f32`, rejected by the parser).


## §01.12 Interpolated string literals

An **interpolated string literal** is written `$"` immediately followed by
literal text and closing `"` (no intervening whitespace): `$"text"`. It
evaluates to a `str` value (§04.22) and is lexed/parsed as one primary
expression (grammar additions in §02.14, typing in §03.21). `$` elsewhere is
still `E0101`; no keyword or identifier character is added.

* **Literal text and escapes.** Literal text chunks outside placeholders use
  the ordinary string decoding rules of §01.7: `\n`, `\t`, `\r`, `\\`,
  `\"`, `\0` decode to LF, tab, carriage return, backslash, quote, and NUL; raw LF or CR in literal text
  ends the literal as `E0102` at the opening `"`; raw bytes `0x00`–`0x1F` or
  `0x7F` are `E0101` at that byte; bytes `>= 0x80` MUST form valid UTF-8
  (`E0101` at the first invalid byte). Any other backslash escape is
  `E0104` at the `\`.
* **Braces and escaping.** In literal text, `{{` denotes one literal `{` byte
  and `}}` denotes one literal `}` byte (they are not escapes for §01.7 and
  may appear in any combination, e.g. `$"{{a}}"` produces `{a}`). A single
  `{` begins an interpolation placeholder; it is not part of the literal
  bytes. A single `}` in literal text is `E0101` at that byte (use `}}` for a
  literal brace). Each placeholder has the form `{ expression }` with optional
  ordinary whitespace/comments around the expression.
* **Placeholder expressions.** A placeholder contains exactly one Aegir
  expression (§02.4), parsed recursively at expression nesting depth + 1.
  The expression's tokens are ordinary expression tokens: nested `{ ... }`
  braces (struct literals, match expressions) are balanced by the lexer, and
  ordinary string literals and further interpolated string literals may
  appear inside. Whitespace and comments inside a placeholder obey ordinary
  lexical rules (§01.3–§01.4), so a placeholder expression MAY contain LF/CR
  and comments; raw LF/CR in literal text outside a placeholder remains
  `E0102`. An empty placeholder `{}` reports `E0203` at its `}`. A malformed
  expression inside a placeholder reports the ordinary syntax diagnostic
  (`E0201`–`E0205`) at the offending token; a token that cannot follow the
  expression before `}` (such as a trailing comma or extra literal token)
  reports `E0202` at that token.
* **Format specifiers.** After the placeholder expression, a single top-level
  `:` at placeholder brace depth 0 introduces an optional format specifier
  (`{ expression : format_spec }`); `::` remains an expression token and a
  colon inside nested braces (for example a struct-literal field) is part of
  the expression. The specifier bytes run from the byte after that `:` to the
  closing `}`; they are ASCII bytes `0x21`–`0x7E` excluding `"`, `\`, `{`, and
  `}`. Any other byte in the specifier (including space, LF/CR, control,
  NUL, or non-ASCII) is `E0101` at that byte; EOF before the closing `}` is
  `E0102` at the opening `"`. Format specifiers have no escapes. The syntax
  and semantic rules are in §02.14, §03.21, and §04.22; malformed specifiers
  and incompatible value types are `E0360` at the exact offending byte.
* **Nesting.** Nested `$"..."` literals inside placeholder expressions are
  permitted; nested interpolation increments expression nesting depth and a
  depth greater than 256 is `E0205` at the nested `$`. Unterminated literal
  text or EOF before the closing `"` (including an unterminated placeholder)
  is `E0102` at the opening `"` of the innermost unterminated literal.
* **Size bound.** The total decoded byte length of all literal chunks of one
  interpolated literal (excluding placeholder source and runtime values) MUST
  be at most **65,535 bytes**; exceeding it is `E0107` at the opening `"`.
  Runtime result length is bounded by §04.22 (`R0013`).
* **Lexical error order and spans.** All §01.10 rules apply; errors are
  reported at the smallest source byte: `E0101` at the offending byte
  (including stray `}`), `E0102`/`E0107` at the opening `"`, and `E0104` at
  the backslash. The lexical token stream contains a sequence of decoded
  literal-chunk tokens and ordinary tokens for each placeholder expression;
  the construct has no new reserved keyword.

Examples: `$""` (empty `str`), `$"hello"`, `$"n={n + 1}"`, `$"{{{x}}}"`
(a literal `{`, the value of `x`, then a literal `}`), `$"a {f(1)} b"`,
`$"value={x:04d} {d:.3f} {s:>8}"`, `$"outer {$"inner {x}"}"`, and
multiline placeholders such as `$"value: {\n  x + 1\n}"` (newlines are inside
the placeholder expression).
Non-examples: `$ "x"` and `$x` (`$` not followed by `"` is `E0101`);
`$"a } b"` (`E0101` at `}`); `$"a {} b"` (`E0203` at `}`); `$"a{x, y}"`
(`E0202` at `,`); `$"a{x:}"` or `$"a{x:q}"` (`E0360`); `$"a{x: 2}"`
(`E0101` at the space); `"a{x}"` (ordinary literal text, no interpolation).
