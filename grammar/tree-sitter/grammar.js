// Tree-sitter grammar for Aegir M4 (agrees with grammar/grammar.ebnf).
module.exports = grammar({
  name: "aegir",

  extras: $ => [/\s/, $.line_comment, $.block_comment],

  word: $ => $.identifier,

  conflicts: $ => [
    [$.type, $.lvalue, $._primary_expr, $.call_expr, $.variant_expr,
     $.struct_lit],
    [$.lvalue, $._primary_expr, $.call_expr, $.variant_expr, $.struct_lit],
    [$.type, $._primary_expr, $.call_expr, $.variant_expr, $.struct_lit],
    [$.type, $._primary_expr],
    [$.lvalue, $._primary_expr],
    [$._primary_expr, $.call_expr, $.variant_expr, $.struct_lit],
    [$.if_stmt],
  ],

  rules: {
    source_file: $ => repeat(choice($.import_decl, $.top_decl)),

    import_decl: $ => seq("import", $.module_path, ";"),
    module_path: $ => seq($.identifier, repeat(seq("::", $.identifier))),

    top_decl: $ => choice($.function_decl, $.extern_decl,
                         $.struct_decl, $.enum_decl, $.drop_decl),

    extern_decl: $ => seq("extern", $.string_literal, $.type, $.identifier,
                          "(", optional($.param_list), ")",
                          choice(";", $.block)),
    attribute: $ => seq("@", $.identifier, "(", $.identifier, ")"),
    drop_decl: $ => seq("drop", $.identifier, $.block),

    struct_decl: $ => seq(optional($.attribute), "struct",
                          $.identifier, optional($.generic_params),
                          "{", repeat1($.field_decl), "}"),
    field_decl: $ => seq($.type, $.identifier, ";"),

    enum_decl: $ => seq("enum", $.identifier, optional($.generic_params),
                        "{", $.variant_decl,
                        repeat(seq(",", $.variant_decl)), "}"),
    variant_decl: $ => seq($.identifier,
                           optional(seq("(", $.type,
                                        repeat(seq(",", $.type)), ")"))),

    generic_params: $ => seq("[", $.identifier,
                             repeat(seq(",", $.identifier)), "]"),
    type_args: $ => seq("[", $.type, repeat(seq(",", $.type)), "]"),

    function_decl: $ => seq($.type, $.identifier, optional($.generic_params),
                            "(", optional($.param_list), ")",
                            repeat($.contract_clause), $.block),
    contract_clause: $ => seq(choice("requires", "ensures"),
                              $._expression, ";"),
    param_list: $ => seq($.param, repeat(seq(",", $.param))),
    param: $ => seq($.type, $.identifier),

    type: $ => seq(optional(seq("&", optional("mut"))),
                   choice($.builtin_type, $.identifier),
                   optional($.type_args),
                   optional(seq("[", $.int_literal, "]"))),
    builtin_type: $ => choice("void", "bool", "i32", "i64", "u32", "u64",
                              "str", "chan", "mutex", "atomic"),

    block: $ => seq("{", repeat($._block_item), "}"),
    _block_item: $ => choice($._statement, $.local_decl),

    _statement: $ => choice($.block, $.if_stmt, $.while_stmt, $.for_stmt,
                            $.match_stmt, $.unchecked_stmt, $.return_stmt,
                            $.break_stmt, $.continue_stmt, $.assign_stmt,
                            $.expr_stmt, $.empty_stmt),

    local_decl: $ => seq($.type, $.identifier, "=", $._expression, ";"),

    if_stmt: $ => seq("if", "(", $._expression, ")", $._statement,
                      optional(seq("else", $._statement))),

    while_stmt: $ => seq("while", "(", $._expression, ")",
                         repeat($.loop_clause), $._statement),
    loop_clause: $ => seq(choice("invariant", "decreases"),
                          $._expression, ";"),

    unchecked_stmt: $ => seq("unchecked", $.string_literal, $.block),

    for_stmt: $ => seq("for", "(", choice($.local_decl, ";"),
                       $._expression, ";",
                       optional(choice(seq($.lvalue, choice("=", "+=", "-=", "*=", "/=", "%="), $._expression),
                                       $._expression)),
                       ")", $._statement),

    match_stmt: $ => seq("match", "(", $._expression, ")", "{",
                         repeat($.match_arm), "}"),
    match_arm: $ => seq($.pattern, "=>", $._statement),
    pattern: $ => seq($.identifier, "::", $.identifier,
                      optional(seq("(", $.identifier,
                                   repeat(seq(",", $.identifier)), ")"))),

    return_stmt: $ => seq("return", optional($._expression), ";"),
    break_stmt: $ => seq("break", ";"),
    continue_stmt: $ => seq("continue", ";"),
    assign_stmt: $ => seq($.lvalue, choice("=", "+=", "-=", "*=", "/=", "%="), $._expression, ";"),
    lvalue: $ => choice(seq($.identifier,
                            repeat(choice(seq(".", $.identifier),
                                          seq("[", $._expression, "]")))),
                        seq("*", $.identifier)),
    expr_stmt: $ => seq($._expression, ";"),
    empty_stmt: $ => ";",

    _expression: $ => $.or_expr,
    or_expr: $ => prec.left(seq($.and_expr, repeat(seq("||", $.and_expr)))),
    and_expr: $ => prec.left(seq($.equality_expr,
                                 repeat(seq("&&", $.equality_expr)))),
    equality_expr: $ => prec.left(seq($.relational_expr,
                                      repeat(seq(choice("==", "!="),
                                                 $.relational_expr)))),
    relational_expr: $ => prec.left(seq($.additive_expr,
                                        repeat(seq(choice("<", "<=", ">", ">="),
                                                   $.additive_expr)))),
    additive_expr: $ => prec.left(seq($.multiplicative_expr,
                                      repeat(seq(choice("+", "-"),
                                                 $.multiplicative_expr)))),
    multiplicative_expr: $ => prec.left(seq($.cast_expr,
                                            repeat(seq(choice("*", "/", "%"),
                                                       $.cast_expr)))),
    cast_expr: $ => prec.left(seq($.unary_expr,
                                  repeat(seq("as", $.type)))),
    unary_expr: $ => choice(prec(3, seq(choice("-", "!", "*"),
                                        $.unary_expr)),
                            prec(3, seq("&", optional("mut"),
                                        $.unary_expr)),
                            $.postfix_expr),

    postfix_expr: $ => prec.left(seq($._primary_expr,
                                     repeat(choice(seq(".", $.identifier),
                                                   seq("[", $._expression, "]"),
                                                   "?")))),
    _primary_expr: $ => choice($.int_literal, $.bool_literal,
                               $.string_literal, $.array_literal, $.call_expr,
                               $.variant_expr, $.struct_lit, $.spawn_expr,
                               $.identifier, $.paren_expr),

    array_literal: $ => seq("[", optional(seq($._expression,
                                              repeat(seq(",", $._expression)))),
                            "]"),
    call_expr: $ => seq($.identifier, optional($.type_args), "(",
                        optional($.argument_list), ")"),
    variant_expr: $ => seq($.identifier, optional($.type_args), "::",
                           $.identifier,
                           optional(seq("(", optional($.argument_list), ")"))),
    spawn_expr: $ => seq("spawn", $.identifier, "(",
                         optional($.argument_list), ")"),
    struct_lit: $ => seq($.identifier, optional($.type_args), "{",
                         optional(seq($.field_init,
                                      repeat(seq(",", $.field_init)))), "}"),
    field_init: $ => seq($.identifier, ":", $._expression),
    argument_list: $ => seq($._expression, repeat(seq(",", $._expression))),
    paren_expr: $ => seq("(", $._expression, ")"),

    int_literal: $ => /[0-9](_?[0-9])*/,
    bool_literal: $ => choice("true", "false"),
    string_literal: $ => /"(\\.|[^"\\\n\r])*"/,
    identifier: $ => /[A-Za-z_][A-Za-z0-9_]*/,

    line_comment: $ => token(seq("//", /[^\n\r]*/)),
    block_comment: $ => token(seq("/*", /[^*]*\*+([^/*][^*]*\*+)*/, "/"))
  }
});
