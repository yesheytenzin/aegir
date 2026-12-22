; Aegir syntax highlighting queries (current M5 + production surface)
(line_comment) @comment
(block_comment) @comment

(loop_label (identifier) @label)
(function_decl (identifier) @function)
(call_expr (identifier) @function.call)
(extern_decl (identifier) @function.extern)
(drop_decl (identifier) @type)
(const_decl (identifier) @constant)
(global_decl (identifier) @variable)
(struct_decl (identifier) @type)
(enum_decl (identifier) @type)
(trait_decl (identifier) @type)
(impl_decl (identifier) @type)
(method_call (identifier) @function.call)
(bound_list (identifier) @type)
(assoc_type_decl (identifier) @type)
(assoc_type_binding (identifier) @type)
(variant_decl (identifier) @constant)
(variant_expr (identifier) @constant)
(field_decl (identifier) @field)
(field_init (identifier) @field)
(param (identifier) @variable.parameter)
(local_decl (identifier) @variable)
(pattern (identifier) @variable)
(wildcard_pattern) @constant
(identifier) @variable

(builtin_type) @type.builtin
(type (identifier) @type)
(string_literal) @string
(interpolated_string) @string
(interp_text) @string
(format_spec) @attribute
(int_literal) @number
(float_literal) @number
(bool_literal) @constant.builtin
(type_args (type (identifier) @type))
(generic_params (identifier) @type.parameter)
(attribute (identifier) @attribute)
(break_stmt (identifier) @label)
(continue_stmt (identifier) @label)
(goto_stmt (identifier) @label)

[
  "import" "for" "while" "loop" "do" "defer" "if" "else" "match" "struct" "enum" "extern"
  "spawn" "async" "scope" "select" "return" "break" "continue" "goto" "as" "mut"
  "requires" "ensures" "invariant" "decreases" "drop" "unchecked" "const" "global"
  "trait" "impl" "fn" "throw" "try" "catch" "pub"
] @keyword

[
  "+" "-" "*" "/" "%" "==" "!=" "<" "<=" ">" ">=" "&&" "||" "!"
  "~" "&" "|" "^" "<<" ">>" "=" "+=" "-=" "*=" "/=" "%=" "&=" "|=" "^="
  "<<=" ">>=" "=>" "->" "?" ".."
] @operator
