# Aegir for Zed

Use `extension.toml` and `languages/aegir/config.toml` as a minimal Zed
extension scaffold (replace the repository URL with your checkout/remote).
Zed loads the tree-sitter grammar from `grammar/tree-sitter` (including the
current highlights/locals/folds/outline queries) and launches
`aegir lsp --stdio` for diagnostics, hover, definitions, completion, symbols,
formatting (respecting `lang.fmt.toml`), and code actions. Ensure `aegir` is
on `PATH` or use an absolute path in `[language_server.aegir-lsp].command`.
