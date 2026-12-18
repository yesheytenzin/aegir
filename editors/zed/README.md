# Aegir for Zed

Use `extension.toml` and `languages/aegir/config.toml` as a minimal Zed
extension scaffold (replace the repository URL with your checkout/remote).
Zed loads the tree-sitter grammar from `grammar/tree-sitter` and launches
`lang lsp --stdio` for diagnostics, hover, definitions, completion, symbols,
formatting, and code actions. Ensure `lang` is on `PATH` or use an absolute
path in `[language_server.aegir-lsp].command`.
