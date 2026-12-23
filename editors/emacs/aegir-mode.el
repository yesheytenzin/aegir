;;; aegir-mode.el --- Major mode for Aegir source files -*- lexical-binding: t; -*-

;; Minimal source-only Emacs package for Aegir: syntax highlighting and
;; indentation for .agr files. Wire the language server from README.md with
;; Eglot (`aegir lsp --stdio`); formatting via LSP uses lang.fmt.toml.

(defconst aegir-keywords
  '("import" "const" "struct" "enum" "extern" "if" "else" "while" "for"
    "loop" "do" "match" "return" "break" "continue" "spawn" "async" "scope" "select" "as" "mut"
    "requires" "ensures" "invariant" "decreases" "drop" "unchecked"
    "goto" "trait" "impl" "fn" "throw" "try" "catch" "pub")
  "Aegir reserved keywords.")

(defconst aegir-types
  '("void" "bool" "i32" "i64" "u32" "u64" "f32" "f64" "str" "chan"
    "mutex" "atomic")
  "Aegir built-in type keywords.")

(defconst aegir-predeclared-types
  '("Thread" "buf" "Option" "Result")
  "Aegir predeclared type names.")

(defconst aegir-constants
  '("true" "false")
  "Aegir boolean literal constants.")

(defconst aegir-operators
  '("<<=" ">>=" "->" "<<" ">>" "<=" ">=" "==" "!=" "&&" "||" "+=" "-=" "*="
    "/=" "%=" "&=" "|=" "^=" "=>" "?" "@")
  "Multi-character Aegir operators.")

(defface aegir-operator-face
  '((t :inherit font-lock-builtin-face))
  "Face for Aegir operators.")

(defvar aegir-mode-syntax-table
  (let ((table (make-syntax-table)))
    (modify-syntax-entry ?_ "_" table)
    (modify-syntax-entry ?/ ". 124b" table)
    (modify-syntax-entry ?* ". 23" table)
    (modify-syntax-entry ?\n "> b" table)
    (modify-syntax-entry ?\" "\"" table)
    (modify-syntax-entry ?{ "(}" table)
    (modify-syntax-entry ?} "){" table)
    (modify-syntax-entry ?\[ "(]" table)
    (modify-syntax-entry ?\] ")[" table)
    table)
  "Syntax table for `aegir-mode'.")

(defconst aegir-font-lock-keywords
  (list
   (cons (regexp-opt aegir-keywords 'words) 'font-lock-keyword-face)
   (cons (regexp-opt aegir-types 'words) 'font-lock-type-face)
   (cons (regexp-opt aegir-predeclared-types 'words) 'font-lock-type-face)
   (cons (regexp-opt aegir-constants 'words) 'font-lock-constant-face)
   (cons "@[A-Za-z_][A-Za-z0-9_]*" 'font-lock-preprocessor-face)
   (cons
    "\\b\\(?:[0-9][0-9_]*\\.[0-9][0-9_]*\\(?:[eE][+-]?[0-9][0-9_]*\\)?\\|[0-9][0-9_]*[eE][+-]?[0-9][0-9_]*\\)\\b"
    'font-lock-constant-face)
   (cons "\\b[0-9][0-9_]*\\b" 'font-lock-constant-face)
   (cons
    (concat "\\b\\([A-Za-z_][A-Za-z0-9_]*\\)\\s-*:[ \t]*"
            "\\(?:while\\|for\\|loop\\|do\\|goto\\)\\b")
    '(1 font-lock-constant-face))
   (cons "\\b\\([A-Za-z_][A-Za-z0-9_]*\\)\\s-*("
         '(1 font-lock-function-name-face))
   (cons (regexp-opt aegir-operators t) 'aegir-operator-face)
   (cons "[+*/%&|^~!<>=:-]" 'aegir-operator-face))
  "Font-lock rules for `aegir-mode'.")

(defun aegir-indent-line ()
  "Indent the current Aegir line to its enclosing brace depth."
  (interactive)
  (let* ((pos (- (point-max) (point)))
         (indent
          (save-excursion
            (beginning-of-line)
            (let ((depth (car (syntax-ppss (line-beginning-position)))))
              (when (looking-at "[ \t]*}")
                (setq depth (max 0 (1- depth))))
              (* 4 depth)))))
    (indent-line-to indent)
    (when (> (- (point-max) (point)) pos)
      (goto-char (- (point-max) pos)))))

;;;###autoload
(define-derived-mode aegir-mode prog-mode "Aegir"
  "Major mode for editing Aegir source files."
  (setq-local comment-start "// ")
  (setq-local comment-end "")
  (setq-local comment-start-skip "//+\\s-*")
  (setq-local indent-tabs-mode nil)
  (setq-local tab-width 4)
  (setq-local standard-indent 4)
  (set-syntax-table aegir-mode-syntax-table)
  (setq-local font-lock-defaults '(aegir-font-lock-keywords))
  (setq-local indent-line-function #'aegir-indent-line))

;;;###autoload
(add-to-list 'auto-mode-alist '("\\.agr\\'" . aegir-mode))

(provide 'aegir-mode)
;;; aegir-mode.el ends here
