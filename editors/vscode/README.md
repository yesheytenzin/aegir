# Aegir for VS Code

Open this directory as an extension development workspace (or package it with
`vsce` after `npm install`; no binaries are committed). The extension starts
`lang lsp --stdio` via `vscode-languageclient` and registers the `.agr`
language plus a TextMate fallback grammar. For full tree-sitter syntax, point
a tree-sitter extension at `grammar/tree-sitter/`.

Set `aegir.serverPath` to an absolute path if `lang` is not on `PATH`.
