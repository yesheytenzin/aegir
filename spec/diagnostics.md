# Aegir M0 — Diagnostic Registry

This file is the normative registry of every compile-time diagnostic code
(`E####`) and runtime trap code (`R####`) in M0. An implementation MUST NOT
emit a code that is not registered here, and every condition here MUST be
emitted with the listed code and position. Message wording rules are in
§08.3: the line `error[E####]: <message>` MUST begin with the **Base message**
below, optionally followed by `: <detail>` (non-empty detail text).

Sections of this file are numbered §09.1–§09.5.

## §09.1 Registry rules

* Codes are stable identifiers for M0 and MUST NOT be reused for a different
  condition. `E` codes are compile-time diagnostics; `R` codes are runtime
  traps.
* Every `E` code (except the internal invariant `E0000`) has a documentation
  entry with a tested fix example at `docs/reference/errors.md#<CODE>` (for
  example `docs/reference/errors.md#E0102`). Anchors are `<a id="CODE"></a>`
  in that file.
* Conformance tests for diagnostic codes live at
  `tests/conformance/diagnostics/<code lowercase>_<slug>.agr` and are named in
  `spec/features.toml`. Each such test is an invalid program with
  `// expect-error: E####` (and optionally `// expect-error-span: L:C-L:C`).
* The **Position** column gives the token/span whose first byte is reported as
  `line:col` in the three-line diagnostic format (§08.3). Byte columns are
  defined in §01.2.
* A program is rejected with at most one diagnostic per invocation; phase and
  semantic ordering are fixed in §08.1 and §03.7.

## §09.2 Compile-time diagnostics (`E####`)

### Internal (`E00xx`)

| Code | Class | Base message | Condition | Position | Fix | Spec |
|---|---|---|---|---|---|---|
| `E0000` | internal | `internal compiler error` | Compiler internal invariant failure (never validly triggered by source input). Rendered as `lang: internal error[E0000]: <detail>` without the caret block, exit 1. | no source span | report compiler bug with input; fix implementation | §08.5 |

### Lexical (`E01xx`)

| Code | Class | Base message | Condition | Position | Fix | Spec |
|---|---|---|---|---|---|---|
| `E0101` | lexical | `invalid character` | Byte/sequence not valid in context: unknown punctuation such as `:`, `.`, `@`, `$`, `#`, `[`, `]`, `'`; a single `&` or `|`; non-ASCII byte outside string/comment; invalid UTF-8; raw NUL byte anywhere; raw C0 control (`0x00`–`0x1F`, `0x7F`) inside a string literal. A BOM is allowed only at byte 0. | offending byte | remove or replace the byte; use valid ASCII punctuation, valid UTF-8, and string escapes (`\n`, `\t`, `\0`) | §01.1, §01.8, §01.10 |
| `E0102` | lexical | `unterminated string literal` | EOF, raw LF/CR, or backslash followed by line end/EOF before the closing `"`. | opening `"` | close the literal on the same line; escape newlines as `\n` | §01.7 |
| `E0103` | lexical | `unterminated block comment` | `/*` not followed by `*/` before EOF. | opening `/` of `/*` | add `*/`; block comments do not nest | §01.4 |
| `E0104` | lexical | `invalid escape sequence` | `\` in a string followed by a byte other than `n`, `t`, `\`, `"`, `0`. | the `\` | use one of `\n \t \\ \" \0`; leave other characters unescaped | §01.7 |
| `E0105` | lexical | `identifier exceeds 255 bytes` | Identifier token length > 255 bytes. | first byte of identifier | shorten the identifier to at most 255 ASCII bytes | §01.5, §01.9 |
| `E0106` | lexical | `integer literal out of range` | Decimal integer literal mathematical value > 18,446,744,073,709,551,615 (`2^64−1`). | first digit of literal | use a value within 0..2^64−1; use fewer digits/underscores | §01.6 |
| `E0107` | lexical | `string literal exceeds 65535 bytes` | Decoded string literal length > 65,535 bytes. | opening `"` | shorten the literal; note escapes decode to 1 byte each and UTF-8 characters count by their byte length | §01.7, §01.9 |

### Syntax (`E02xx`)

| Code | Class | Base message | Condition | Position | Fix | Spec |
|---|---|---|---|---|---|---|
| `E0201` | syntax | `unexpected token` | Token cannot begin the required syntactic category: at top level, anything other than a type keyword or identifier (or an `E0204` declaration form); at block-item/statement start, a token not in FIRST(statement/declaration), e.g. `)`, `else`, `+`, `=`, `,`; a stray token after a top-level declaration such as an extra `;`. | offending token | remove the token or start a valid construct | §02.7 |
| `E0202` | syntax | `expected token` | A required token/keyword/type/identifier is missing: missing `;` at end of a simple/return/break/continue/local declaration; missing `)` in a call/parameter list/condition; missing `(` after a function name; missing `{` for a function body; missing `}` at EOF or before the closing token; missing identifier after a type; missing `=` in a local declaration; missing `,`/`)` in an argument or parameter list. Detail SHOULD name the expected token. | offending token or EOF position | insert the missing token in the indicated place | §02.7 |
| `E0203` | syntax | `expected expression` | An expression is required but the next token cannot start one: after `=` in a local declaration; after a binary or unary operator; after `(`; in an `if`/`while` condition immediately before `)`; in an empty argument slot (e.g. `f(,1)`). Note `return;` parses (optional expression) and is handled by `E0308`. | offending token or EOF position | supply a valid expression (literal, identifier, call, or parenthesized expression) | §02.7 |
| `E0204` | syntax | `declaration not allowed here` | Declaration form in a forbidden position: (1) top-level global variable `type identifier = ...;` or `type identifier;`; (2) bodyless/prototype top-level function `type identifier(...);`; (3) nested function `type identifier(...)` inside a block; (4) a local declaration or function form as the unbraced body of `if`/`else`/`while`. | identifier (1,3), `;` (2), first token of declaration (4) | remove/relocate the declaration: put variables inside a block, give functions a body at top level, no nested functions | §02.7, §05.6, §06.2 |
| `E0205` | syntax/limit | `limit exceeded` | An implementation limit is exceeded: source file > 16,777,216 bytes (at 1:1); block nesting > 256; statement nesting > 256; expression delimiter/unary depth > 256; more than 255 parameters in a function. | token that exceeds the limit (1:1 for file size) | reduce nesting/parameter count/source size; split the program into simpler functions (no imports in M0) | §01.9, §02.6 |

### Semantic (`E03xx`)

| Code | Class | Base message | Condition | Position | Fix | Spec |
|---|---|---|---|---|---|---|
| `E0301` | semantic | `unknown identifier` | An identifier in value position is not a visible local/parameter and is not a function/builtin name (or the name is hidden from value lookup as a function name, which yields `E0316`). Includes reading a variable before its declaration point or from another scope. | identifier | declare the variable in the current or an enclosing scope before use, or fix the spelling | §03.3, §03.6 |
| `E0302` | semantic | `duplicate declaration` | Same-scope duplicate local variable (including redeclaring a parameter in the body's top-level block), or two top-level functions with the same name, or a function named like a builtin. | second declaration's identifier | rename one declaration, or use a nested block if shadowing is intended (shadowing inner scopes is legal) | §03.5, §03.6, §06.2 |
| `E0303` | semantic | `unknown type` | A type name is an identifier that is not a built-in type keyword. Applies to return types, parameter types, and local declaration types. | type token | use one of `void` (return only), `bool`, `i32`, `i64`, `u32`, `u64`, `str`; user types do not exist in M0 | §03.1, §03.5 |
| `E0304` | semantic | `type mismatch in initializer` | A local variable's initializer does not have the declared type after literal contextual typing; includes a `void` call as an initializer, and untyped-expression statement default mismatch where applicable. Literal out-of-range reports `E0317` instead. | first token of initializer expression | make the initializer expression have exactly the declared type; use the matching type suffix (`print_*` variants) or a variable of the needed type; no implicit conversions exist | §03.4 |
| `E0305` | semantic | `wrong number of arguments` | Call argument count differs from the callee's declared parameter count (builtin or user function). | callee identifier | pass exactly the required number of arguments; for builtins see the signature table | §03.2, §03.3, §06.6 |
| `E0306` | semantic | `wrong argument type` | A call argument's type is not identical to the parameter's declared type (no implicit conversion; literal range errors are `E0317` instead). Includes passing `bool`/`str`/`void` where an integer is required and mixed integer widths. | first token of argument expression | convert/select a value of the exact parameter type (M0 has no casts: declare a variable or choose the matching builtin) | §03.3, §03.4 |
| `E0307` | semantic | `condition must have type bool` | The condition of `if` or `while` does not have type `bool` (no truthiness; integers, `str`, `void` are rejected). | first token of condition expression | use a boolean expression such as `x != 0`, `true`, or a comparison | §03.4, §05.6, §05.7 |
| `E0308` | semantic | `invalid return` | Return form/type mismatch: `return;` in a non-`void` function (at `return`); `return expr;` in a `void` function (at `return`); `return expr;` whose expression type differs from the declared return type (at expression start). Literal range reports `E0317`. | `return` keyword for form errors; expression start for type mismatch | return a value of the declared type in non-`void` functions, or use bare `return;` only in `void` functions | §03.4, §05.9 |
| `E0309` | semantic | `break or continue outside loop` | `break` or `continue` not lexically inside the body of a `while` statement. | `break`/`continue` keyword | remove it or place it inside a `while` body (including nested `if`/blocks there) | §05.8 |
| `E0310` | semantic | `assignment to undeclared variable` | The left-hand identifier of an assignment statement does not resolve to any visible local/parameter (and is not a function/builtin name, which is `E0316`). | target identifier | declare the variable with an initializer before assigning to it in the same or an enclosing block | §05.3 |
| `E0311` | semantic | `assignment type mismatch` | The right-hand side of an assignment does not have the target variable's declared type; literal range errors are `E0317`. | first token of RHS expression | assign a value of exactly the variable's type; the variable's type never changes | §05.3 |
| `E0312` | semantic | `missing return` | A non-`void` function's body does not guarantee return under the structural rule of §05.10. Even `while (true)` does not count. | closing `}` of the function body | add a `return expr;` on every path: e.g. an `else` branch, or a final `return` after the control flow | §05.10 |
| `E0313` | semantic | `duplicate parameter` | Two parameters of the same function have the same name (reported at the second occurrence). | second parameter's identifier | rename one parameter | §03.5, §06.4 |
| `E0314` | semantic | `invalid operand type for operator` | An operator's operand type(s) violate §03.3/§04: arithmetic `+ - * / %` on non-integers or mixed integer types; unary `-` on `u32`/`u64`/`bool`/`str`/`void`; `!`/`&&`/`||` on non-`bool`; `< <= > >=` on non-integers or `str`/`bool`; `== !=` on mixed types, `str` with anything, or `bool` with integers; any operator on `void`. | operator token (`-`, `!`, `+`, `*`, `/`, `%`, `==`, `!=`, `<`, `<=`, `>`, `>=`, `&&`, `||`) | make both operands the same valid type for the operator; logical/`!` operands must be `bool`; relational/arithmetic operands must be integers of one type | §03.3, §04.5–§04.8 |
| `E0315` | semantic | `invalid main function` | The file has no `main` function (reported at 1:1), or `main` does not have the exact signature `i32 main()` with zero parameters (reported at the `main` identifier). A `void main()` or `main` with parameters is this error (not `E0319`). | 1:1 when missing; `main` identifier when wrong | define `i32 main() { ... }` with a guaranteed `return` of an `i32` value | §06.5 |
| `E0316` | semantic | `function name cannot be used as a variable` | A top-level function or builtin name is used where a value or assignment target is required, and no local of that name shadows it in the value namespace (e.g. `i32 x = add;`, `add = 1;`). Calls `add(...)` are not affected. | identifier | call the function (`add(...)`) instead of using its name as a value; assign only to locals | §03.3, §03.6, §06.6 |
| `E0317` | semantic | `integer literal out of range for type` | An integer literal (or folded negated literal) value is outside the range of its contextual integer type: e.g. `i32 x = 2147483648;`, `u32 x = -1;`, `i32 y = x + 3000000000;`. The literal value itself must already satisfy `E0106` (≤ 2^64−1). | first token of the literal, including the `-` token of a folded negated literal | choose a literal that fits the target type, or use a wider/signed type (`i64`/`u64`) | §03.3, §03.4 |
| `E0318` | semantic | `unknown function` | The callee identifier of a call is not a declared top-level function or builtin. A local variable with that name does not make it callable. | callee identifier | define the function in the file (forward definitions are fine) or fix the spelling; calls resolve only in the function namespace | §03.3, §03.6, §06.3 |
| `E0319` | semantic | `void is only valid as a function return type` | `void` is used as the type of a local variable or a function parameter. (`void` as a non-`main` function return type is valid; `void main()` is `E0315`.) | `void` token | give the variable/parameter a value type (`bool`, integer type, or `str`); only functions may return `void` | §03.1, §03.4, §03.5 |

## §09.3 Runtime traps (`R####`)

Trap rendering, exit code (101), and stdout-flush rules are in §08.2. Traps
have no source location. Every `R` code has a documentation entry at
`docs/reference/errors.md#<CODE>`.

| Code | Message (exact prefix after `runtime error[CODE]: `) | Trigger | Fix | Spec |
|---|---|---|---|---|
| `R0000` | `internal VM error` (optional `: <detail>`) | VM receives malformed bytecode or detects an internal invariant failure (compiler/VM defect; not intended for valid programs). | fix VM/compiler bug; verified bytecode must not trigger it | §04.11, §08.2, §08.6 |
| `R0001` | `division by zero` for `/`; `modulo by zero` for `%` | Integer `/` or `%` with divisor value 0, for any integer type (`i32`, `i64`, `u32`, `u64`). | check the divisor before dividing (`if (d != 0) { ... }`) or ensure it is nonzero by construction | §04.6, §04.11 |
| `R0002` | `integer overflow` | Signed `i32`/`i64`: mathematical result of `+`, `-`, `*`, unary `-`, or `min / -1`, `min % -1` is not representable. Unsigned arithmetic wraps and never triggers this. | keep results in range, use wider type (`i64`/`u64`) or restructure arithmetic; note nested operations and negated minimum values | §04.5, §04.6, §04.11 |
| `R0003` | `call depth limit exceeded` | A user-function call would create a 1025th simultaneously active activation (maximum 1024, with `main` as activation 1). Builtins do not count. | add/repair a base case so recursion terminates within 1024 active calls; convert deep recursion to a `while` loop | §04.3, §04.11, §08.2 |

## §09.4 Code count and coverage

* Compile-time codes: 1 internal (`E0000`) + 7 lexical (`E0101`–`E0107`) +
  5 syntax (`E0201`–`E0205`) + 19 semantic (`E0301`–`E0319`) = **32 codes**.
* Runtime trap codes: **4 codes** (`R0000`–`R0003`).
* Coverage: every non-internal `E` code and every `R` code has a conformance
  test path in `spec/features.toml` and a fix example in
  `docs/reference/errors.md`. `E0000` is an internal invariant not triggerable
  by a source program; it is covered by implementation unit tests.

## §09.5 Mapping to documentation

| Diagnostic docs anchor | Codes |
|---|---|
| `docs/reference/errors.md#E0000` | `E0000` |
| `docs/reference/errors.md#E0101` .. `#E0107` | lexical errors |
| `docs/reference/errors.md#E0201` .. `#E0205` | syntax/limit errors |
| `docs/reference/errors.md#E0301` .. `#E0319` | semantic errors |
| `docs/reference/errors.md#R0000` .. `#R0003` | runtime traps |

Every entry in `docs/reference/errors.md` carries an explicit
`<a id="CODE"></a>` anchor and at least one tested fix example (complete valid
M0 program with expected output, or an explanation for `E0000`/`R0000` that no
source program can fix). The documentation summary is non-normative; where it
and this registry differ, this registry and `spec/01`–`08` win.
