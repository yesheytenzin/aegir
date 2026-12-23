# Aegir for Helix

Merge `languages.toml` into your Helix `languages.toml`, update the
`source.path` to your checkout's `grammar/tree-sitter`, and ensure `aegir` is
on `PATH`. Helix builds the tree-sitter grammar from source and launches
`aegir lsp --stdio` for diagnostics, completion, hover, navigation, symbols,
and formatting. The grammar's `queries/` supply highlights, locals, folds, and
outline for the current language surface (`const`, `f32`/`f64`, `loop`/`do`,
match expressions/guards, `unchecked`, `drop`, bitwise/shift/compound
operators, and attributes). Formatting honors the nearest `lang.fmt.toml`.
