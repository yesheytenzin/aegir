; Aegir M4 syntax highlighting queries
(line_comment) @comment
(block_comment) @comment

(loop_label (identifier) @label)
(function_decl (identifier) @function)
(call_expr (identifier) @function.call)
(extern_decl (identifier) @function.extern)
(drop_decl (identifier) @type)
(const_decl (identifier) @constant)
(struct_decl (identifier) @type)
(enum_decl (identifier) @type)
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
(string_literal) @string
(int_literal) @number
(float_literal) @number
(bool_literal) @constant.builtin
(type_args (type (identifier) @type))
(generic_params (identifier) @type.parameter)

[
  "import" "for" "while" "loop" "do" "if" "else" "match" "struct" "enum" "extern"
  "spawn" "return" "break" "continue" "as" "mut" "requires" "ensures"
  "invariant" "decreases" "drop" "unchecked" "const"
] @keyword
