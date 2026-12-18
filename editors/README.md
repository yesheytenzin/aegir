# Aegir editor integrations

These are minimal, source-only configurations wiring the Aegir tree-sitter
grammar (`grammar/tree-sitter/`) for syntax highlighting/folding/outline and
the built-in language server (`lang lsp --stdio`) for diagnostics, hover,
definition, completion, symbols, formatting, and code actions. No editor
binaries or extension binaries are committed.

| Editor | Directory | Wiring |
|---|---|---|
| Vim / Neovim | `vim/` | `aegir.vim` filetype detection + `lang lsp` via Neovim `vim.lsp.start` / vim-lsp; tree-sitter highlight queries can be registered by nvim-treesitter |
| Helix | `helix/` | `languages.toml` language + `aegir-lsp` server + local tree-sitter grammar source |
| VS Code | `vscode/` | extension manifest, language configuration, TextMate fallback grammar, `lang lsp` client |
| Zed | `zed/` | extension manifest + `languages/aegir/config.toml` grammar and `lang lsp` server |

## Common requirements

* `lang` must be on `PATH` (or change `command` to the absolute path of your
  `build/release/lang` binary).
* The server speaks JSON-RPC 2.0 over stdio with `Content-Length` framing and
  uses UTF-16 positions. Set `LANG_LSP_LOG=/tmp/aegir-lsp.log` for debugging;
  the server never writes logs to stdout.
* For tree-sitter development, run the validator/smoke checker:
  `python3 tests/tools/check_corpus.py`. It uses the `tree-sitter` CLI when
  installed (generate + parse corpus in a temporary directory) and otherwise
  falls back to Node syntax/structural checks.
