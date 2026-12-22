(function_decl) @local.scope
(lambda_expr) @local.scope
(block) @local.scope
(for_stmt) @local.scope
(while_stmt) @local.scope
(loop_stmt) @local.scope
(do_stmt) @local.scope
(defer_stmt) @local.scope
(labeled_stmt) @local.scope
(try_stmt) @local.scope
(scope_stmt) @local.scope
(match_arm) @local.scope
(match_expr_arm) @local.scope
(trait_decl) @local.scope
(impl_decl) @local.scope

(param (identifier) @local.definition)
(const_decl (identifier) @local.definition)
(global_decl (identifier) @local.definition)
(local_decl (identifier) @local.definition)
(try_stmt (identifier) @local.definition)
(pattern (identifier) @local.definition)
(loop_label (identifier) @local.definition)
(identifier) @local.reference
