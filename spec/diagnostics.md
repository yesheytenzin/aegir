# Aegir M5 — Diagnostic Registry

This file is the normative registry of every compile-time diagnostic code
(`E####`), runtime trap code (`R####`), and lint warning code (`W####`) in
M4. An implementation MUST NOT emit a code that is not registered here, and
every condition here MUST be emitted with the listed code and position.
Message wording rules are in §08.3: the line `error[E####]: <message>` MUST
begin with the **Base message** below, optionally followed by `: <detail>`
(non-empty detail text). Lint warnings use the same base message rule with
`warning[W####]:` (or `error[W####]:` under `lang lint --deny`).

Sections of this file are numbered §09.1–§09.6.

## §09.1 Registry rules

* Codes are stable identifiers within M3 and MUST NOT be reused for a different
  condition. `E` codes are compile-time diagnostics; `R` codes are runtime
  traps.
* Every `E` code (except the internal invariant `E0000`) has a documentation
  entry with a tested fix example at `docs/reference/errors.md#<CODE>` (for
  example `docs/reference/errors.md#E0102`). Anchors are `<a id="CODE"></a>`
  in that file.
* Conformance tests for diagnostic codes live at
  `tests/conformance/diagnostics/<code lowercase>_<slug>.agr` (traps under
  `tests/conformance/runtime/`, lint rules under `tests/conformance/lint/`)
  and are named in `spec/features.toml`. Each error test is an invalid program
  with `// expect-error: E####` (and optionally
  `// expect-error-span: L:C-L:C`); trap tests include the exact
  `// expect-stderr: runtime error[R####]: ...` line and
  `// expect-exit: 101`; lint tests carry `// expect-lint: W####`.
* Package manifest/resolution codes (`E0345`, `E0346`) are emitted by package
  commands rather than `.agr` compilation and are covered by package CLI tests
  (`tests/tools/`) rather than conformance fixtures; `E0000`, `R0004`, and
  `R0005` similarly name implementation/environment/backend paths.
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
| `E0101` | lexical | `invalid character` | Byte/sequence not valid in context: unknown punctuation such as `$`, `#`, `'`, or backtick; non-ASCII byte outside string/comment; invalid UTF-8; raw NUL byte anywhere; raw C0 control (`0x00`–`0x1F`, `0x7F`) inside a string literal. A BOM is allowed only at byte 0. | offending byte | remove or replace the byte; use valid ASCII punctuation, valid UTF-8, and string escapes (`\n`, `\t`, `\0`) | §01.1, §01.8, §01.10 |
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
| `E0204` | syntax | `declaration not allowed here` | Declaration form in a forbidden position: (1) top-level global variable `type identifier = ...;` or `type identifier;`; (2) bodyless/prototype top-level function `type identifier(...);`; (3) nested function `type identifier(...)` inside a block; (4) a local or constant declaration or function/type declaration form as the unbraced body of `if`/`else`/`while`/`for` or a match arm, or a block constant where only a statement is allowed (`for` initializer/standalone statement); `const` in a block item position is accepted (§06.13). | identifier (1,3), `;` (2), first token of declaration (4) | remove/relocate the declaration: put variables inside a block, give functions a body at top level, no nested functions | §02.7, §05.6, §06.2 |
| `E0205` | syntax/limit | `limit exceeded` | An implementation limit is exceeded: source file > 16,777,216 bytes (at 1:1); block nesting > 256; statement nesting > 256; expression delimiter/unary depth > 256; more than 255 parameters in a function. | token that exceeds the limit (1:1 for file size) | reduce nesting/parameter count/source size; split the program into simpler functions (no imports in M1) | §01.9, §02.6 |

### Semantic (`E03xx`)

| Code | Class | Base message | Condition | Position | Fix | Spec |
|---|---|---|---|---|---|---|
| `E0301` | semantic | `unknown identifier` | An identifier in value position is not a visible local/parameter and is not a function/builtin name (or the name is hidden from value lookup as a function name, which yields `E0316`). Includes reading a variable before its declaration point or from another scope. | identifier | declare the variable in the current or an enclosing scope before use, or fix the spelling | §03.3, §03.6 |
| `E0302` | semantic | `duplicate declaration` | Same-scope duplicate local variable or block constant (including redeclaring a parameter in the body's top-level block), two top-level functions with the same name, a function named like a builtin, duplicate top-level user type names (struct/enum), duplicate struct field, duplicate enum variant, duplicate struct-literal field, or duplicate match pattern binding. | second declaration's identifier/name | rename one declaration, or use a nested block if shadowing is intended (shadowing inner scopes is legal) | §03.5, §03.6, §03.9, §06.2, §06.8, §06.9 |
| `E0303` | semantic | `unknown type` | A type name in any type position (return, parameter, local, struct field, enum payload, cast target, struct literal/variant constructor type name, match pattern enum name when type resolution is attempted) is not a built-in type keyword or declared user struct/enum name. | type token | use `void` (return only), `bool`, `i32`, `i64`, `u32`, `u64`, `str`, or a declared struct/enum name | §03.1, §03.5, §03.9, §06 |
| `E0304` | semantic | `type mismatch in initializer` | A local variable's initializer does not have the declared type after literal contextual typing; includes a `void` call as an initializer, and untyped-expression statement default mismatch where applicable. Literal out-of-range reports `E0317` instead. | first token of initializer expression | make the initializer expression have exactly the declared type; use the matching type suffix (`print_*` variants) or a variable of the needed type; no implicit conversions exist | §03.4 |
| `E0305` | semantic | `wrong number of arguments` | Call argument count differs from the callee's declared parameter count (builtin or user function). | callee identifier | pass exactly the required number of arguments; for builtins see the signature table | §03.2, §03.3, §06.6 |
| `E0306` | semantic | `wrong argument type` | A call argument's type is not identical to the parameter's declared type (no implicit conversion; literal range errors are `E0317` instead). Includes passing `bool`/`str`/`void` where an integer is required and mixed integer widths. | first token of argument expression | convert/select a value of the exact parameter type (use an explicit `as` cast for integer types in M1, or declare a variable of the exact type) | §03.3, §03.4 |
| `E0307` | semantic | `condition must have type bool` | The condition of `if` or `while` or a match arm guard (`pattern if expr`) does not have type `bool` (no truthiness; integers, `str`, `void` are rejected). | first token of condition/guard expression | use a boolean expression such as `x != 0`, `true`, or a comparison | §03.4, §05.6, §05.7, §03.9 |
| `E0308` | semantic | `invalid return` | Return form/type mismatch: `return;` in a non-`void` function (at `return`); `return expr;` in a `void` function (at `return`); `return expr;` whose expression type differs from the declared return type (at expression start). Literal range reports `E0317`. | `return` keyword for form errors; expression start for type mismatch | return a value of the declared type in non-`void` functions, or use bare `return;` only in `void` functions | §03.4, §05.9 |
| `E0309` | semantic | `break or continue outside loop` | An unlabeled `break` or `continue` not lexically inside the body of a `while`, `for`, `loop`, or `do ... while` statement. | `break`/`continue` keyword | remove it or place it inside a loop body (including nested `if`/blocks there) | §05.8 |
| `E0310` | semantic | `assignment to undeclared variable` | The left-hand identifier of an assignment statement does not resolve to any visible local/parameter (and is not a function/builtin name, which is `E0316`). | target identifier | declare the variable with an initializer before assigning to it in the same or an enclosing block | §05.3 |
| `E0311` | semantic | `assignment type mismatch` | The right-hand side of an assignment does not have the target variable's declared type; literal range errors are `E0317`. | first token of RHS expression | assign a value of exactly the variable's type; the variable's type never changes | §05.3 |
| `E0312` | semantic | `missing return` | A non-`void` function's body does not guarantee return under the structural rule of §05.10. Even `while (true)` does not count. | closing `}` of the function body | add a `return expr;` on every path: e.g. an `else` branch, or a final `return` after the control flow | §05.10 |
| `E0313` | semantic | `duplicate parameter` | Two parameters of the same function have the same name (reported at the second occurrence). | second parameter's identifier | rename one parameter | §03.5, §06.4 |
| `E0314` | semantic | `invalid operand type for operator` | An operator's operand type(s) violate §03.3/§04: arithmetic `+ - * / %` or bitwise `& \| ^ << >>` on non-numeric/mixed types; `%`, bitwise `& \| ^ << >>`, and unary `~` on any float operand; `*`/`/`/`+`/`-` on mixed integers and floats or mixed `f32`/`f64`; bitwise/shift on non-integers or mixed integer types; unary `-` on `u32`/`u64`/`bool`/`str`/`void`; `!`/`&&`/`||` on non-`bool`; `< <= > >=` on non-numeric types (including `bool`), mixed numeric types, or mixed `str`/non-`str` (two `str` operands are valid bytewise ordering); `== !=` on mixed types (including integer vs float and `f32` vs `f64`), `str` with a non-`str`, or `bool` with numbers; any operator on `void`; a compound-assignment target whose type is not numeric, a float target with `%=`/bitwise/shift, or a RHS that does not match the target type. | operator token (`-`, `!`, `~`, `+`, `*`, `/`, `%`, `&`, `\|`, `^`, `<<`, `>>`, `==`, `!=`, `<`, `<=`, `>`, `>=`, `&&`, `\|\|`, or the compound operator token) | make both operands the same valid type for the operator; logical/`!` operands must be `bool`; float operands allow only `+ - * /`, unary `-`, and comparisons; `str` comparisons require two `str` operands; bitwise/shift and `%` require integers of one type | §03.3, §04.5–§04.8, §04.18, §04.20 |
| `E0317` | semantic | `integer literal out of range for type` | An integer literal (or folded negated literal) value is outside the range of its contextual integer type: e.g. `i32 x = 2147483648;`, `u32 x = -1;`, `i32 y = x + 3000000000;`, or a match pattern literal outside the integer scrutinee type (`u32 u = 1; match (u) { -1 => ... }`). The literal value itself must already satisfy `E0106` (≤ 2^64−1). Floating-point literals use `E0353`. | first token of the literal, including the `-` token of a folded negated literal or negated match pattern | choose a literal that fits the target type, or use a wider/signed type (`i64`/`u64`) or an explicit `as` cast | §03.3, §03.4, §03.9 |
| `E0315` | semantic | `invalid main function` | The file has no `main` function (reported at 1:1), or `main` does not have the exact signature `i32 main()` with zero parameters (reported at the `main` identifier). A `void main()` or `main` with parameters is this error (not `E0319`). | 1:1 when missing; `main` identifier when wrong | define `i32 main() { ... }` with a guaranteed `return` of an `i32` value | §06.5 |
| `E0316` | semantic | `function name cannot be used as a variable` | A top-level function or builtin name is used where a value or assignment target is required, and no local of that name shadows it in the value namespace (e.g. `i32 x = add;`, `add = 1;`). Calls `add(...)` are not affected. | identifier | call the function (`add(...)`) instead of using its name as a value; assign only to locals | §03.3, §03.6, §06.6 |
| `E0317` | semantic | `integer literal out of range for type` | An integer literal (or folded negated literal) value is outside the range of its contextual integer type: e.g. `i32 x = 2147483648;`, `u32 x = -1;`, `i32 y = x + 3000000000;`. The literal value itself must already satisfy `E0106` (≤ 2^64−1). | first token of the literal, including the `-` token of a folded negated literal | choose a literal that fits the target type, or use a wider/signed type (`i64`/`u64`) | §03.3, §03.4 |
| `E0318` | semantic | `unknown function` | The callee identifier of a call is not a declared top-level function or builtin. A local variable with that name does not make it callable. | callee identifier | define the function in the file (forward definitions are fine) or fix the spelling; calls resolve only in the function namespace | §03.3, §03.6, §06.3 |
| `E0319` | semantic | `void is only valid as a function return type` | `void` is used as the type of a local variable, function parameter, struct field, enum payload, or as the base of a reference type, or a non-`main` function return type is valid (`void main()` is `E0315`). | `void`/type token | give the declaration a value type (`bool`, integer, `str`, struct, or enum); only functions may return `void` | §03.1, §03.4, §03.5, §03.9 |
| `E0320` | semantic | `unknown field` | A field name in struct field access `base.field` or in a struct literal is not a field declared by the struct type. | field identifier token | use a declared field name from the struct declaration | §03.9, §06.8 |
| `E0321` | semantic | `missing field in struct literal` | A struct literal does not initialize every declared field (at least one declared field is absent after processing all initializers). | struct type name token of the literal | supply all declared fields exactly once in `Name { field: value, ... }` | §03.9, §06.8 |
| `E0322` | semantic | `not a struct` | Field access (`base.field`), a field assignment base, or a struct literal type name refers to a type that is not a struct/ref-to-struct (e.g. an integer, enum, or enum used as struct literal), or a field chain continues through a non-struct field. | field token (or type name token for struct literal) | apply `.` only to a struct value or reference to a struct; construct enums with `Enum::Variant` | §03.9, §04.13, §06.8 |
| `E0323` | semantic | `invalid enum variant` | An enum constructor or match pattern names an unknown variant of the enum, uses a non-enum type name with `::`, or a match pattern's enum name does not equal the scrutinee's enum type. | variant token (or enum/type name token for wrong enum) | use a declared variant of the matching enum | §03.9, §04.13, §06.9 |
| `E0324` | semantic | `invalid cast` | The operand of `as` is not a scalar integer, `f32`/`f64`, or `bool`, or the target type is not an integer or `f32`/`f64` type (`bool`/`str`/`void`/struct/enum/ref targets are invalid). Reported at the `as` token. | `as` keyword token | cast only between scalar bool/integer/float types (to an integer or float target); use explicit fields/operations for other conversions | §03.10, §04.12 |
| `E0325` | semantic | `non-exhaustive match` | A match statement or match expression has no unguarded arm covering at least one runtime value of its scrutinee type after all arms are checked: an enum variant is uncovered (with no unguarded `_`), a bool literal value is uncovered (with no unguarded `_`), an integer scrutinee has no unguarded `_`, or there are zero arms. Guarded arms never contribute coverage. | `match` keyword token | cover every enum variant/bool value with unguarded arms, or add an unguarded `_` arm (for integers an unguarded `_` is required); ensure at least one arm is unguarded | §03.9, §04.14, §05.12 |
| `E0326` | semantic | `invalid match` | A match scrutinee does not have enum, bool, or integer type; a match arm duplicates an earlier unguarded pattern or is unreachable (same enum variant, bool literal, or integer literal; any arm after an unguarded `_`; or an arm after all enum variants/bool values are covered); a pattern's kind is incompatible with the scrutinee type (for example a bool pattern on an integer scrutinee); or an enum pattern's binding count differs from the variant payload count. Reported at the scrutinee start, duplicate/unreachable pattern token (variant token for enum duplicate/unreachable arms, pattern start token otherwise), incompatible pattern start token, or arity-mismatch variant token respectively. | scrutinee start, pattern token, or variant token | match an enum/bool/integer scrutinee with compatible patterns; cover each case at most once and add an unguarded arm to make the match exhaustive; bind exactly the payload entries of each enum variant | §03.9, §04.14, §05.12 |
| `E0327` | semantic | `reference type is only allowed as a parameter, local, or return type` | A reference type `&T`/`&mut T` appears in a disallowed type position: struct field, enum payload, cast target, or generic type argument (reference parameters, local declarations, and function return types are accepted subject to §07.2 lifetime rules). | `&`/type start token | declare references only as parameters, locals, or returns; store values in aggregates instead of reference fields/payloads | §03.1, §06.4, §07.2 |
| `E0328` | semantic | `invalid field or payload type` | A direct or indirect by-value recursive aggregate cycle is formed (a struct/enum field or payload reaches its containing type through by-value fields/payloads, including generic instantiations), producing an infinite-size aggregate. | field/payload type token that closes the cycle | break the cycle with a `&`/`&mut` reference parameter or remove the by-value recursion | §03.1, §03.9, §07.8 |
| `E0329` | semantic | `invalid dereference` | Unary `*` is applied to an expression that is not a reference type, or an assignment target `*r` has a non-reference base. | `*` token (or operand token for unresolved names) | dereference a `&T`/`&mut T` expression (reference variable or reference-returning call) | §04.5, §04.15, §07.2 |
| `E0401` | semantic | `use of moved value` | A local struct/enum variable is used after it was moved (value read, field base, borrow, match, argument, return, assignment RHS, or discarded expression), or a non-Copy outer variable is moved inside a `while` condition/body. | variable/field/use token | reinitialize the variable with an assignment before use, avoid moving struct/enum values twice, and do not move values declared outside a loop inside the loop | §07.1, §07.3 |
| `E0402` | semantic | `borrow conflict` | A borrow creation conflicts with an active borrow (`&mut` with any active borrow; `&` with an active `&mut`), a direct read/use conflicts with an active mutable borrow, a move conflicts with any active borrow, a reference parameter/local reborrow conflicts, a `&mut T` reference variable is copied into a local declaration, or a match scrutinee has a conflicting mutable borrow. | `&` token, variable identifier, initializer start, or match scrutinee identifier | end/shorten the conflicting borrow or access through the reference; shared borrows may coexist, mutable borrows are exclusive; pass `&mut` references as reborrows instead of copying them into locals | §07.2 |
| `E0403` | semantic | `assignment to borrowed value` | Assignment targets a local or field whose root variable currently has an active borrow (shared or mutable), or assigns to the scrutinee inside a match arm. | assignment target start | finish the borrow before mutating the variable; match scrutinees are borrowed shared for the match | §05.3, §07.2 |
| `E0404` | semantic | `mutation through immutable reference` | `*r = ...` or `r.field = ...` writes through a shared `&T` reference parameter or local reference. | assignment target start (`*` or base identifier) | declare the binding `&mut T` and borrow with `&mut x` | §05.3, §07.2 |
| `E0405` | semantic | `invalid borrow target` | The operand of `&`/`&mut` is not exactly a local variable identifier, or the target variable itself has a reference type (reference-to-reference). | `&` token | borrow a non-reference local variable identifier directly (`&x`/`&mut x`) | §04.5, §07.2 |
| `E0406` | semantic | `cannot assign to reference` | An assignment target is a reference parameter or reference local binding (`r = ...`). | target identifier | do not assign reference bindings; write through `*r` or use `&mut` for a fresh borrow | §05.3, §07.2 |
| `E0407` | semantic | `cannot move out of borrowed content` | Dereferencing a `&T`/`&mut T` reference whose inner type is non-Copy (struct/enum) in value-reading position (e.g. `P q = *p;` or `*p` expression). | `*` token | copy a Copy scalar or read/mutate fields through the reference (`p.x`), or pass by value instead of borrowing | §04.5, §07.2 |
| `E0408` | semantic | `reference may outlive its target` | A reference return expression is not an externally-originated reference variable (e.g. returning `&x`, a local-origin reference local, or a call result), or a reference local initializer is neither a borrow expression `&x`/`&mut x` nor a shared reference variable, so its target lifetime cannot be proven. | return expression start or local initializer start | return a reference parameter or a shared copy of one; initialize reference locals from a borrow of a local or a shared reference variable | §05.2, §07.2 |
| `E0330` | semantic | `invalid extern declaration` | An `extern` declaration has a non-`"C"` ABI string, a reference return/parameter, or a signature type that is not FFI-safe (`str`, handle, `Thread`, enum, `void` parameter; struct containing non-FFI field). | ABI string token, or offending type token | use `extern "C"` with only `bool`/`i32`/`i64`/`u32`/`u64`, flat structs of those fields, and optional `void` return | §03.14, §11.1, §11.2 |
| `E0331` | semantic | `invalid spawn or thread operation` | A `spawn` target is unknown/non-void/extern/builtin (`E0318` if unknown), or a `Thread` value is discarded as an expression statement. | callee name token or expression start | spawn a defined top-level `void` function and bind/join/detach the `Thread` result | §10.1, §05.4 |
| `E0332` | semantic | `value is not Send` | A `spawn` argument would transfer a non-Send value (`&T`/`&mut T` reference, `Thread`, `buf`, or an aggregate containing one) to another thread. | argument expression start | pass owned Send values: scalars, `str`, Send aggregates, or `chan`/`mutex`/`atomic` handles | §03.13, §10.1 |
| `E0333` | semantic | `invalid contract` | A contract clause (`requires`/`ensures`/`invariant`/`decreases`) uses an unsupported expression fragment (calls other than `old(param)` in `ensures`, `spawn`, field/struct/enum/borrow/cast/deref/string, non-scalar variable types, unknown names), is in the wrong contract scope (`result` outside `ensures` or with non-scalar/`void` return; `old` outside `ensures` or not a parameter), has wrong clause type (non-`bool` `requires`/`ensures`/`invariant`, non-integer `decreases`), or has an out-of-range literal/mismatched operand inside a contract. | offending token/expression start | use only `bool`/integer parameters, locals in scope, `result`/`old(param)` where allowed, and pure linear boolean/integer operators; simplify the clause | §13.2, §13.3, §13.5 |
| `E0340` | semantic/module | `cyclic import` | A module imports itself directly or transitively while still loading, or import nesting exceeds depth 256 (reported at offset 0 for depth). | `import` keyword that closes the cycle | remove one import edge so the module graph is acyclic | §14.1 |
| `E0341` | semantic/module | `module not found` | An imported module cannot be found or read under any search root (entry directory, stdlib, dependency roots), or the module file is unreadable/too large. | `import` keyword (detail: module name) | fix the import path/spelling, add the module file, or declare the providing package dependency | §14.1 |
| `E0342` | semantic/generic | `generic argument mismatch` | A generic struct/enum/function is used without type arguments or with the wrong count, type arguments are supplied to a non-generic type/function, `Thread`/`buf` are given type arguments, or `slot_load`/`slot_store` lack exactly one type argument. | type name or callee identifier | supply exactly the declared number of type arguments to generic declarations only; omit them on non-generic names | §03.16, §06.12 |
| `E0343` | semantic/type | `invalid array or aggregate type` | An array element type is not a Copy scalar (`bool`/integers/`str`) or arrays are nested/reference/void, array length exceeds 65,536 or is zero, `Thread` is stored directly or nested in an aggregate (struct field or enum payload), or generic instantiation depth exceeds 32. | type token, `[` token, or generic instantiation site | use a fixed array of a Copy scalar type with length 1..65536; do not store `Thread` in aggregates; avoid unbounded generic recursion | §03.15, §03.16, §07.8 |
| `E0344` | semantic/index | `invalid index or size` | An index expression's base is not an array or `str`, an index is not `i64`, an array literal has no expected array type or its length differs from the expected array length, or an index assignment target is not an array (string indexing is immutable). | `[` token or index expression | index only arrays or `str` values with an `i64` (cast if needed), match array literal length to the declared array type, and assign only to array elements | §03.15, §04.17, §04.18 |
| `E0345` | package | `invalid package manifest` | `lang.toml` (root or dependency/archive) is missing, unreadable, >1 MiB, contains NUL bytes, has a line >1023 bytes, malformed table/key/value, unknown key/table (with suggestion), missing/invalid name, invalid version/compiler constraint/feature/dependency source, multiple dependency sources, duplicate dependency, `build` script key, unsupported array/string form, or invalid package name. | manifest path (package error line; not an `.agr` span) | fix `lang.toml` syntax/fields or the named package/dependency; see `spec/packages.md` §15.1 | §15.1 |
| `E0346` | package | `package resolution error` | A path/git/registry dependency does not exist, is unavailable offline without lock/vendor/cache, uses an insecure/malformed URL scheme, fails fetch (git/curl exit), has a semver/version conflict, cycle, nesting >32, or source/name conflict, fails archive checksum/signature verification or contains an unsafe archive path/symlink, `lang.lock` is missing (`--locked`)/out of date/audit mismatch, vendored dependency hash verification fails, compiler constraint is unsatisfied, requested feature is undeclared, file copy/vendor fails (including symlink refusal), package artifact build fails, or cache/lock/report/audit writes fail. | package command error output (not an `.agr` span) | resolve the dependency/version/lock/signature/vendor/feature/compiler constraint issue and rerun the package command; use `lang update`/`lang fetch`/`lang vendor`/`lang audit` to repair state | §15.2, §15.3, §15.5, §15.7 |
| `E0347` | semantic/syntax | `removed or changed syntax` | An identifier position contains a keyword reserved by a later milestone (`for`/`import` reserved in `0.5.0-m4`, `drop`/`unchecked` reserved in the production Phase 1 safety track, `const` reserved for module constants), e.g. an M0–M3 program declaring `i32 for = 1;`, an M5 identifier named `drop`, or an identifier named `const`. Detail names the reserved keyword and tells the user to rename it (and links the matching migration guide where applicable). | keyword token | rename the identifier; no automatic rename is safe (`lang fix` refuses ambiguous renames) | §20.4 |
| `E0348` | semantic/error | `invalid error propagation` | A `?` expression's operand does not have type `Result[T, E]`, or the enclosing function does not return `Result[T, E]` with the exact same `T` and `E`. | `?` token | use `?` only on `Result[T, E]` values inside a function returning the same `Result[T, E]`, or match/inspect the Result explicitly | §03.18, §04.19 |
| `E0349` | semantic/memory | `invalid drop declaration` | A `drop Type` declaration names a non-struct/unknown/generic type, duplicates an existing `drop` for the type, moves `self` in the destructor body, moves a field out of a type with a destructor, or stores a drop-typed value directly or transitively (nested struct/enum/array or generic instantiation) in a struct field/enum payload. | target type token, `self` use token, field use token, or field/payload type token | declare `drop` only once for a non-generic struct; treat `self` by field reads; keep drop-typed values in locals/parameters/returns rather than aggregate fields | §07.9, §07.10 |
| `E0350` | semantic/safety | `invalid unchecked boundary` | An `unchecked` block annotation string is empty, contains a NUL byte, or contains a non-printable control byte. | annotation string literal | provide a non-empty printable invariant/proof annotation (or `waiver: <id>` matching `spec/unchecked-waivers.toml`) | §05.14, §07.11 |
| `E0351` | semantic/attribute | `invalid attribute or layout` | An `@` attribute is not exactly `@repr(c)`, does not precede a `struct`, annotates a generic struct, or a `@repr(c)` struct has a non-C-compatible field type (only `bool`, integer/`f32`/`f64` scalars, and recursively C-compatible flat structs are accepted; array fields are not accepted). | attribute or offending field type token | write `@repr(c) struct Name { ... }` with only `bool`, integer/float, or flat C struct fields | §11.4 |
| `E0352` | semantic/constant | `invalid constant declaration or use` | A module or block-scope constant (`const NAME: Type = expr;`) has an unsupported type (not `bool`, `i32`, `i64`, `u32`, `u64`, or `str`; arrays/structs/enums/handles), a non-constant initializer (call, field access, indexing, array/struct literal, enum constructor, borrow, dereference, `?`, `spawn`, or a local/parameter reference), a cyclic constant dependency (self reference in module or block constants, or mutual module-constant reference), a compile-time arithmetic/shift trap (signed overflow, division/modulo by zero, out-of-range shift count), a dependency chain deeper than 256, or is used as an assignment target (`NAME = v` / compound assignment). A reference to a later block constant in the same block is not in scope and reports `E0301` (or `E0316` if it names a function/builtin), not `E0352`. | type's first token, offending expression/callee/`*`/operator token, referencing constant identifier, or assignment target identifier | use a supported scalar constant type and a constant expression (§04.21); break cycles; choose representable arithmetic/shift operands; treat constants as immutable values (copy them into a local before mutating) | §06.13, §04.21, §03.19 |
| `E0353` | semantic/type | `floating-point literal out of range for type` | A decimal floating-point literal (including a folded leading `-`) resolved to `f32` or `f64` has a correctly rounded value that overflows to infinity, or has a nonzero mathematical value that rounds to zero (underflow) in the contextual type. Intermediate rounding within the finite/subnormal range is valid; `-0.0` and `0.0` are valid. | first token of the literal, including the `-` token of a folded negated literal | use a magnitude representable in the target type, a wider type (`f64`), or an explicit `as` cast/`f64` intermediate; avoid nonzero literals below the smallest subnormal | §01.11, §03.3, §04.12 |
| `E0354` | semantic/syntax | `invalid loop label` | A loop label is duplicated on an enclosing labeled loop, a labeled `break`/`continue` names a label that is not on an enclosing loop, or a statement label is not followed by `while`, `for`, `loop`, or `do`. | label identifier (inner duplicate, unknown jump label, or misplaced label) | use a unique active label on the target loop (`label: while/for/loop/do ...`); place `break`/`continue` inside that loop's body | §02.1, §05.8, §05.15, §05.16 |
| `E0355` | semantic/syntax | `contracts are only supported on while loops` | A loop contract clause (`invariant` or `decreases`) appears on a `loop` or `do ... while` statement; only `while` supports loop clauses (`for` contracts remain deferred). | `invariant`/`decreases` keyword | move the contract to a `while` loop or remove it | §05.7, §05.15, §05.16, §13.3 |
| `E0356` | semantic/match | `match arm type mismatch` | A match-expression arm value has type `void`, conflicts with the contextual expected result type, or differs from the result type established by the first concrete arm; mixed untyped integer/float arm expressions with no concrete arm type are also rejected. Reported at the offending arm's value expression start. | arm value expression start | make every match-expression arm produce a non-void value of the same type as the match result (or the expected contextual type); use a statement match if arms perform statements | §03.9, §04.14, §05.12 |

## §09.3 Runtime traps (`R####`)

Trap rendering, exit code (101), and stdout-flush rules are in §08.2. Traps
have no source location. Every `R` code has a documentation entry at
`docs/reference/errors.md#<CODE>`.

| Code | Message (exact prefix after `runtime error[CODE]: `) | Trigger | Fix | Spec |
|---|---|---|---|---|
| `R0000` | `internal VM error` (optional `: <detail>`) | VM receives malformed bytecode or detects an internal invariant failure (compiler/VM defect; not intended for valid programs). | fix VM/compiler bug; verified bytecode must not trigger it | §04.11, §08.2, §08.6 |
| `R0001` | `division by zero` for `/`; `modulo by zero` for `%` | Integer `/` or `%` with divisor value 0, for any integer type (`i32`, `i64`, `u32`, `u64`). | check the divisor before dividing (`if (d != 0) { ... }`) or ensure it is nonzero by construction | §04.6, §04.11 |
| `R0002` | `integer overflow` | Signed `i32`/`i64`: mathematical result of `+`, `-`, `*`, unary `-`, or `min / -1`, `min % -1` is not representable. Also any integer shift (`<<`/`>>`/compound shift) whose shift amount is negative or `>= 32` (`i32`/`u32`) or `>= 64` (`i64`/`u64`). Unsigned arithmetic wraps and bitwise ops never trigger this otherwise. | keep arithmetic results in range and shift counts in `0..width-1`; use a wider type (`i64`/`u64`) or guard the shift count (`if (k < 32) { ... }`) | §04.5, §04.6, §04.11, §04.20 |
| `R0003` | `call depth limit exceeded` | A user-function call would create a 1025th simultaneously active activation (maximum 1024, with `main` as activation 1). Builtins do not count. | add/repair a base case so recursion terminates within 1024 active calls; convert deep recursion to a `while` loop | §04.3, §04.11, §08.2 |
| `R0004` | `thread creation failed` | Spawning a thread fails (`pthread_create` failure or resource exhaustion). | reduce thread concurrency or system resource usage | §10.1, §08.2 |
| `R0005` | `external call unavailable in VM` | Execution reaches a call to an `extern "C"` function in the dev VM or reference interpreter; use `lang build` or `lang run --release` (native links the C symbol). | build/run natively or avoid calling `extern` functions in VM-only programs | §11.1, §08.2 |
| `R0006` | `precondition failed` | A function `requires` clause evaluated `false` on entry. | ensure callers satisfy the precondition (or strengthen caller invariants/guards); fix the call arguments/contract | §13.2, §13.4, §08.2 |
| `R0007` | `postcondition failed` | A function `ensures` clause evaluated `false` immediately before return (including implicit `void` fall-through). | fix the returned value/parameter state; remember parameters in `ensures` are their return-time values and `old(p)` is the entry value | §13.2, §13.4, §08.2 |
| `R0008` | `loop invariant failed` | A loop `invariant` clause evaluated `false` on entry or after an iteration. | establish the invariant before the loop and preserve it on every body/continue path; fix the invariant if too strong | §13.3, §13.4, §08.2 |
| `R0009` | `decreases violation` | A loop `decreases` measure was negative (`< 0`) or did not strictly decrease from the previous iteration. | use an integer measure that stays non-negative and strictly decreases each iteration (e.g. `n - i`) | §13.3, §13.4, §08.2 |
| `R0010` | `array index out of bounds` | Fixed-array indexing (`a[i]`) or slot-buffer load/store (`slot_load`/`slot_store`) with index `< 0` or `>= length/capacity`, or `buf_reserve` with a negative capacity (including `buf_reserve`-declared capacity of `vec`/`map`/`set`). | check the index against the array/slot length before indexing; use `Option`/bounds-checked stdlib APIs (`vec_get`, `map_get`) when failure is possible | §03.15, §04.17, §07.7 |
| `R0011` | `string index out of bounds` | `str_byte(s, i)` or string indexing `s[i]` with `i < 0` or `i >= str_len(s)`, or `str_slice(s, start, count)` with `start < 0`, `count < 0`, `start > str_len(s)`, or `count > str_len(s) - start`. | check byte offsets/counts against `str_len(s)` before indexing/slicing | §03.17, §04.18 |
| `R0012` | `assertion failed` | The `assert(condition)` builtin or a stdlib `testing_expect_*` check is called with `false`. | fix the failing condition or expected test value; use `assert` only for invariants that must hold | §03.17, §04.18 |
| `R0013` | `allocation failed` | Runtime allocation/size failure: `buf_reserve` with overflowing/OOM size, `str_concat` exceeding 65,535 bytes or OOM, `str_repeat`/formatting/collection growth allocation failure, or other `rt_alloc_checked` failure. | bound sizes and check counts before growing/concatenating; free buffers and avoid unbounded string building | §03.17, §04.18, §07.7 |

## §09.4 Code count and coverage

* Compile-time codes: 1 internal (`E0000`) + 7 lexical (`E0101`–`E0107`) +
  5 syntax (`E0201`–`E0205`) + 41 semantic (`E0301`–`E0319`,
  `E0320`–`E0329`, `E0330`–`E0333`, `E0401`–`E0408`) + 7 M4 module/generic/
  array/package codes (`E0340`–`E0346`) + 1 M5 migration code (`E0347`) +
  4 Phase 1 safety codes (`E0348`–`E0351`) + 1 constant-declaration/use code
  (`E0352`) + 1 float literal range code (`E0353`) + 2 loop-form codes
  (`E0354` invalid loop label, `E0355` contracts only on while loops) + 1 match
  arm type code (`E0356`) = **71 codes**.
* Runtime trap codes: **14 codes** (`R0000`–`R0013`).
* Lint warning codes: **8 codes** (`W0101`–`W0106`, `W0199`, `W0200`).
* Runtime traps report source-located Aegir stack frames after the exact
  first line when frame tracking is active (VM/reference and native `-O0` or
  `--trap-frames`) (`runtime error[R####]: <message>`); see §08.2. `R0006`–`R0009`
  are source-triggerable contract traps and `R0010`–`R0013` are M4 array/
  string/assert/allocation traps, all covered by conformance tests.
* Coverage: every non-internal `E` code and every source-triggerable `R` code
  has a conformance test path in `spec/features.toml` and a fix example in
  `docs/reference/errors.md`; every `W` code has a conformance lint test and a
  docs anchor/explanation. `E0000`, `E0345`, `E0346`, `R0004`, and `R0005`
  are implementation/environment/package/backend paths: `E0000` is covered by
  unit tests, `E0345`/`E0346` by `tests/tools/` package tests, `R0004` is a
  runtime failure path covered by runtime tests/review, and `R0005` is covered
  by the FFI interop test script `tests/ffi/run-ffi-tests.sh` (VM vs native).
* Bootstrap subset coverage (`spec/bootstrap.md` §19): the self-hosted subset
  compiler emits host code/span/base-message diagnostics for all lexical and
  syntax codes, `E0301`–`E0333`, `E0340`–`E0344`, `E0347`–`E0351`, and
  `E0401`–`E0408` (with `E0348` limited to rejecting type-checked non-`Result`
  `?` operands because generic `Result` is outside the subset, and valid
  `@repr(c)` attributes rejected subset-only with `E0351`). `E0345`/`E0346`
  are package-command diagnostics and do not apply to the `langc` CLI, which
  has no manifest or package resolver; `E0352`–`E0356` and float/M4-string
  checks remain host-only where their language features are outside the
  subset.

## §09.5 Mapping to documentation

| Diagnostic docs anchor | Codes |
|---|---|
| `docs/reference/errors.md#E0000` | `E0000` |
| `docs/reference/errors.md#E0101` .. `#E0107` | lexical errors |
| `docs/reference/errors.md#E0201` .. `#E0205` | syntax/limit errors |
| `docs/reference/errors.md#E0301` .. `#E0319` | semantic errors (M0) |
| `docs/reference/errors.md#E0320` .. `#E0329` | user-type, cast, match, reference-type errors (M1) |
| `docs/reference/errors.md#E0330` .. `#E0332` | FFI/spawn/Send errors (M2) |
| `docs/reference/errors.md#E0333` | invalid contract expression/scope/type (M3) |
| `docs/reference/errors.md#E0340` .. `#E0344` | module/generic/array errors (M4) |
| `docs/reference/errors.md#E0345` .. `#E0346` | package manifest/resolution errors (M4) |
| `docs/reference/errors.md#E0401` .. `#E0408` | move/borrow/reference-lifetime errors |
| `docs/reference/errors.md#R0000` .. `#R0009` | runtime traps (R0004/R0005 M2; R0006–R0009 contracts M3) |
| `docs/reference/errors.md#R0010` .. `#R0013` | M4 array/string/assert/allocation traps |
| `docs/reference/errors.md#E0347` | M5 removed/changed syntax |
| `docs/reference/errors.md#E0352` | module and block-scope constant declaration/use errors |
| `docs/reference/errors.md#E0353` | float literal range/precision error |
| `docs/reference/errors.md#E0354` | invalid loop label |
| `docs/reference/errors.md#E0355` | loop contract placement (while only) |
| `docs/reference/errors.md#E0356` | match expression arm type mismatch |
| `docs/reference/errors.md#W0101` .. `#W0106`, `#W0199` | M4 lint warnings |
| `docs/reference/errors.md#W0200` | M5 deprecation warning |

## §09.6 Lint warnings (`W####`)

Warning codes are emitted by `lang lint` (and by the LSP code-action/
diagnostic integration where applicable). They are not compile errors: the
compiler still produces code, and `lang build`/`run`/`check` never emit them.
`lang lint` exits 1 when any unsuppressed warning remains (or any error is
reported); `--allow W####` omits a code, `--deny W####` changes its reported
severity to error. Suppressions are `// lint: allow(W####): <reason>` comments
on the finding's line or the preceding line.

| Code | Base message | Condition | Fix | Spec |
|---|---|---|---|---|
| `W0101` | `unused local variable` | A local variable (not starting with `_`) is declared and never read, assigned, borrowed, or used after its declaration. | delete the unused declaration or use it | §17.2 |
| `W0102` | `unreachable statement after control transfer` | Statements follow a statement that always transfers control (`return`, `break`, `continue`, a block/if/match that always terminates) in the same block. | remove the unreachable statements (structured fix) | §17.2 |
| `W0103` | `ignored Option/Result value` | An expression statement evaluates to an `Option` or `Result` enum value whose result is discarded. | inspect the value with `match` or a helper such as `option_unwrap_or` | §17.2 |
| `W0104` | `redundant cast to the operand's own type` | A cast `x as T` has an operand whose resolved type is already `T`. | remove the cast (structured fix replaces the whole cast with the operand text) | §17.2 |
| `W0105` | `local variable shadows a variable in an outer scope` | A local declaration or match binding reuses a name declared in an enclosing scope (including match bindings). | rename the inner binding | §17.2 |
| `W0106` | `empty block` | A block statement or control-flow body (`if`/`while`/`for`/match-arm/while/if non-function body) is empty `{}`. | remove the empty block or add the intended statements | §17.2 |
| `W0199` | `unknown or malformed lint code in suppression` / `suppression comment has invalid syntax` / `lint suppression requires a reason after ':'` | A `// lint: allow(...)` comment names an unknown code, is syntactically malformed, or omits the required `: reason` text. | use a known code and `// lint: allow(W####): reason` | §17.2 |
| `W0200` | `use of deprecated item` | A call targets a declaration documented with `/// @deprecated <since> <replacement> ...` (M5: the `os_channel_*` wrappers, replaced by `chan_*` builtins). Detail names the replacement; structured fix replaces the callee when the replacement has an identical signature. | replace the call with the named replacement (or apply `lang fix --rule deprecated-item`) | §20.2, §17.2 |

Every lint code has a docs anchor/explanation at `docs/reference/errors.md`
and a conformance lint test under `tests/conformance/lint/`.

Every entry in `docs/reference/errors.md` carries an explicit
`<a id="CODE"></a>` anchor and at least one tested fix example (complete valid
program with expected output, or an explanation for `E0000`/`R0000` that no
source program can fix). Lint warning anchors include the triggering and fixed
example; trap anchors include the exact first-line trigger and fix; package
code anchors include the manifest/command failure and corrected manifest. The documentation summary is non-normative; where it
and this registry differ, this registry and `spec/01`–`08` win.
