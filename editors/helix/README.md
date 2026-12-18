# Aegir for Helix

Merge `languages.toml` into your Helix `languages.toml`, update the
`source.path` to your checkout's `grammar/tree-sitter`, and ensure `lang` is
on `PATH`. Helix builds the tree-sitter grammar from source and launches
`lang lsp --stdio` for diagnostics, completion, hover, navigation, symbols,
and formatting. The grammar's `queries/` supply highlights, locals, folds, and
outline.
