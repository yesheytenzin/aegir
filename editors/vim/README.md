# Aegir for Vim / Neovim

1. Add `editors/vim` to your runtime path (it provides `ftdetect/aegir.vim`,
   `ftplugin/aegir.vim`, and `syntax/aegir.vim`), or copy `aegir.vim` into
   `ftplugin/` and `syntax/aegir.vim` into `syntax/`:

   ```vim
   set runtimepath+=/path/to/aegir/editors/vim
   filetype plugin indent on
   syntax on
   ```

2. Ensure `aegir` is on `PATH`; `aegir.vim` registers `aegir lsp --stdio` for
   Neovim's `vim.lsp.start` and for vim-lsp.
3. Optional tree-sitter highlighting: point `nvim-treesitter` at
   `grammar/tree-sitter/` (the `queries/` directory provides
   `highlights.scm`, `locals.scm`, `folds.scm`, and `outline.scm`).

`syntax/aegir.vim` highlights the current keywords (`const`, `loop`, `do`,
`drop`, `unchecked`, `match`, ...), built-in types (`f32`/`f64`, integer types,
concurrency handles), predeclared `Thread`/`buf`/`Option`/`Result` types,
attributes, labels, floating-point/integer literals, and bitwise/shift/
compound operators.

`aegir lsp` delivers diagnostics, hover, definition/declaration, completion,
document/workspace symbols, formatting (respecting `lang.fmt.toml`), and
quick-fix code actions.
