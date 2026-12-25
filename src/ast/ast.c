#include "ast/ast.h"

#define EXPR_SIZE(member) (offsetof(Expr, u) + sizeof(((Expr *)0)->u.member))
#define STMT_SIZE(member) (offsetof(Stmt, u) + sizeof(((Stmt *)0)->u.member))

static size_t expr_size(ExprKind kind) {
    switch (kind) {
    case EX_INT: return EXPR_SIZE(int_lit);
    case EX_FLOAT: return EXPR_SIZE(float_lit);
    case EX_BOOL: return EXPR_SIZE(bool_lit);
    case EX_STR: return EXPR_SIZE(str_lit);
    case EX_VAR: return EXPR_SIZE(var);
    case EX_CALL: return EXPR_SIZE(call);
    case EX_UNARY: return EXPR_SIZE(unary);
    case EX_CHAIN: return EXPR_SIZE(chain);
    case EX_GROUP: return EXPR_SIZE(group);
    case EX_FIELD: return EXPR_SIZE(field);
    case EX_BORROW: return EXPR_SIZE(borrow);
    case EX_CAST: return EXPR_SIZE(cast);
    case EX_STRUCT_LIT: return EXPR_SIZE(struct_lit);
    case EX_VARIANT: return EXPR_SIZE(variant);
    case EX_SPAWN: return EXPR_SIZE(spawn);
    case EX_INDEX: return EXPR_SIZE(index);
    case EX_ARRAY_LIT: return EXPR_SIZE(array_lit);
    case EX_TRY: return EXPR_SIZE(try_expr);
    case EX_MATCH: return EXPR_SIZE(match_e);
    case EX_METHOD_CALL: return EXPR_SIZE(method_call);
    case EX_INTERP: return EXPR_SIZE(interp);
    case EX_SLICE: return EXPR_SIZE(slice);
    case EX_LAMBDA: return EXPR_SIZE(lambda);
    }
    return sizeof(Expr);
}

static size_t stmt_size(StmtKind kind) {
    switch (kind) {
    case ST_BLOCK: return STMT_SIZE(block);
    case ST_LOCAL: return STMT_SIZE(local);
    case ST_IF: return STMT_SIZE(if_s);
    case ST_WHILE: return STMT_SIZE(while_s);
    case ST_RETURN: return STMT_SIZE(return_s);
    case ST_BREAK:
    case ST_CONTINUE: return STMT_SIZE(jump);
    case ST_ASSIGN: return STMT_SIZE(assign);
    case ST_EXPR: return STMT_SIZE(expr_s);
    case ST_EMPTY: return offsetof(Stmt, u);
    case ST_MATCH: return STMT_SIZE(match_s);
    case ST_FOR: return STMT_SIZE(for_s);
    case ST_UNCHECKED: return STMT_SIZE(unchecked_s);
    case ST_CONST: return STMT_SIZE(const_stmt);
    case ST_LOOP: return STMT_SIZE(loop_s);
    case ST_DO_WHILE: return STMT_SIZE(do_s);
    case ST_DEFER: return STMT_SIZE(defer_s);
    case ST_LABEL: return STMT_SIZE(label_s);
    case ST_GOTO: return STMT_SIZE(goto_s);
    case ST_THROW: return STMT_SIZE(throw_s);
    case ST_TRY: return STMT_SIZE(try_s);
    case ST_SCOPE: return STMT_SIZE(scope_s);
    case ST_SELECT: return STMT_SIZE(select_s);
    }
    return sizeof(Stmt);
}

Expr *ast_expr_new(Arena *arena, ExprKind kind) {
    Expr *e = (Expr *)arena_alloc(arena, expr_size(kind));
    e->kind = kind;
    return e;
}

Stmt *ast_stmt_new(Arena *arena, StmtKind kind) {
    Stmt *s = (Stmt *)arena_alloc(arena, stmt_size(kind));
    s->kind = kind;
    return s;
}
