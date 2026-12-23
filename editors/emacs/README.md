# Aegir for Emacs

Add the mode to your load path and register the language server with Eglot
(built into Emacs 29+):

```elisp
(add-to-list 'load-path "/path/to/aegir/editors/emacs")
(require 'aegir-mode)
(add-to-list 'eglot-server-programs '(aegir-mode . ("aegir" "lsp" "--stdio")))
(add-hook 'aegir-mode-hook #'eglot-ensure)
```

`aegir-mode.el` enables `.agr` files, C-style `//` and `/* ... */` comments,
4-space brace indentation, and font-lock highlighting for the current keywords
(`const`, `loop`, `do`, `drop`, `unchecked`, `match`, ...), types
(`f32`/`f64`, integer types, concurrency handles, predeclared `Thread`/`buf`/
`Option`/`Result`), literals, labels, attributes, and bitwise/shift/compound
operators.

`aegir lsp --stdio` via Eglot supplies diagnostics, hover, definition,
completion, symbols, formatting (respecting `lang.fmt.toml`), and code
actions. Ensure `aegir` is on `PATH` or use an absolute path in the Eglot
server command.
