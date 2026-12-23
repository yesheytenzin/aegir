# Aegir M5 — Canonical Style and Formatter

M4 defines a single canonical source style implemented by `aegir fmt` and the
LSP formatter. Formatting is deterministic, idempotent, comment-preserving,
parse-only (no type checking), and never changes token meaning.

## §16.1 Lexical normalization

* Output uses LF line endings only, spaces for indentation (4 spaces per
  brace level), and exactly one trailing newline. A file containing no tokens
  formats to a single newline. Files with mixed CRLF/CR input are normalized.
* UTF-8 BOM is preserved only as accepted by the lexer; invalid UTF-8 or an
  unparseable input is rejected before any formatting, leaving the input file
  untouched and returning exit code 1 with the normal diagnostic.
* Tokens are emitted from the lexer-class token stream with canonical spacing;
  string/number/identifier spelling is preserved byte-for-byte. No encoding of
  non-ASCII text into escapes is performed.
* Comments are preserved:
  * line comments `// ...` are emitted at their position and end the line;
  * block comments `/* ... */` keep their text; single-line comments attach
    inline with one preceding space when on the same line as a token, and
    multi-line block comments occupy their own lines at the current indent;
  * blank lines between items/statements are collapsed to at most one, and
    leading/trailing blank lines are removed.
* Maximum line width defaults to **100 columns** (`--line-width=N` overrides,
    `N > 0`), and may also be set by `lang.fmt.toml` `line_width` or
    `$LANG_FMT_LINE_WIDTH` (precedence defaults < config < env < CLI; see
    `spec/tooling.md` §17.1). Lines exceeding the width wrap at token
    boundaries with a continuation indent of +4 spaces; wrapping never splits
    a string literal, identifier, comment, or multi-character token (`::`,
    `=>`, `==`, etc.). All other style rules in this section are fixed and
    cannot be configured.

## §16.2 Spacing and line-breaking rules

* No space after opening delimiters `(`, `[`, `.`, `::`, `:`, unary `&`, `!`,
  unary `-`, unary `*`, and no space before closing delimiters `)`, `]`, `,`,
  `;`, `.`, `::`.
* One space after `,` when not followed by a line break; one space around
  binary/assignment operators (`=`, `+`, `-`, `*`, `/`, `%`, `==`, `!=`, `<`,
  `<=`, `>`, `>=`, `&&`, `||`, `=>`) and between words/keywords; `as` is a
  word with single spaces.
* `{` is preceded by one space when following a header (function, `if`,
  `while`, `for`, `match`, `struct`, `enum`, `else`) and starts a new
  indented block; the matching `}` is placed at the outer indent. A `}` is
  followed by `;`, `,`, `)`, `]`, `.`, `::`, or `[` attached on the same line
  when syntactically applicable; otherwise a newline follows.
* Statements ending in `;` at paren/bracket depth 0 terminate their line.
  Local declarations and assignments each occupy their own line. `for`
  headers remain on one line unless wrapping is required by width; struct
  literals may place comma-separated fields at brace depth one per line when
  the literal spans lines.
* `else` and `catch` attach to the closing brace on the same line
  (`} else {`, `} catch (e) {`), with one space before `catch`'s `(`.
* Function contract clauses (`requires`/`ensures`) and loop clauses
  (`invariant`/`decreases` on `while`/`for`) are emitted at the statement
  indent, each clause ending with `;` on its own line before the
  body/statement. `defer` is emitted as a block item (`defer stmt;` or
  `defer { ... }`) at the current indent.
* Formatting is idempotent: `fmt(fmt(x)) == fmt(x)`, and a second pass changes
  nothing. `aegir fmt --check` reports files whose canonical form differs
  without writing them (unified diff on stdout, exit 1); parse errors write
  nothing and exit 1. `aegir fmt` writes atomically only when content changes.
