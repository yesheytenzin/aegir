# Aegir for VS Code

Open this directory as an extension development workspace (or package it with
`vsce` after `npm install`; no binaries are committed). The extension starts
`aegir lsp --stdio` via `vscode-languageclient` and registers the `.agr`
language plus a TextMate fallback grammar. For full tree-sitter syntax, point
a tree-sitter extension at `grammar/tree-sitter/`.

Set `aegir.serverPath` to an absolute path if `aegir` is not on `PATH`. The
TextMate grammar (`syntaxes/aegir.tmLanguage.json`) highlights the current
language surface: keywords (`const`, `loop`, `do`, `drop`, `unchecked`,
`match`, contracts, imports), built-in types (`f32`/`f64`, integer types,
concurrency handles), predeclared `Thread`/`buf`/`Option`/`Result` types,
float/integer literals, labels, attributes, and bitwise/shift/compound
operators. LSP formatting respects the nearest `lang.fmt.toml`.
