# Aegir for Vim / Neovim

1. Copy or symlink `aegir.vim` into your Vim runtime `ftplugin/` (and add it
   to `~/.vimrc` or `init.lua` so the filetype autocmd runs).
2. Ensure `lang` is on `PATH` and start the server with `lang lsp --stdio`
   (the file ships a Neovim `vim.lsp.start` call and a vim-lsp registration).
3. Optional tree-sitter highlighting: point `nvim-treesitter` at
   `grammar/tree-sitter/` (the `queries/` directory provides
   `highlights.scm`, `locals.scm`, `folds.scm`, and `outline.scm`).

`lang lsp` delivers diagnostics, hover, definition/declaration, completion,
document/workspace symbols, formatting, and quick-fix code actions.
