#include "parser/parser.h"

#include <stdint.h>
#include <string.h>

#include "common/util.h"

#define AEGIR_MAX_BLOCK_DEPTH 256u
#define AEGIR_MAX_STMT_DEPTH 256u
#define AEGIR_MAX_EXPR_DEPTH 256u
#define AEGIR_MAX_PARAMS 255u

typedef struct Parser {
    const SourceFile *src;
    const TokenList *tokens;
    size_t pos;
    Arena *arena;
    Diag *diag;
    size_t block_depth;
} Parser;

typedef struct PtrVec {
    void **items;
    size_t len;
    size_t cap;
} PtrVec;

typedef struct OpVec {
    ChainOp *items;
    size_t len;
    size_t cap;
} OpVec;

static bool fail(Parser *p, DiagCode code, size_t offset, const char *detail) {
    diag_set(p->diag, code, offset, detail);
    return false;
}

static const Token *peek(const Parser *p) {
    if (p->pos >= p->tokens->count) {
        return &p->tokens->items[p->tokens->count - 1];
    }
    return &p->tokens->items[p->pos];
}

static const Token *peek_at(const Parser *p, size_t ahead) {
    size_t idx = p->pos;
    size_t count = p->tokens->count;
    if (ahead >= count) {
        return &p->tokens->items[count - 1];
    }
    if (idx > count - 1 - ahead) {
        return &p->tokens->items[count - 1];
    }
    idx += ahead;
    return &p->tokens->items[idx];
}

static const Token *advance(Parser *p) {
    const Token *t = peek(p);
    if (p->pos + 1 < p->tokens->count) {
        p->pos++;
    }
    return t;
}

static void ptrvec_push(Parser *p, PtrVec *v, void *item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 8 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (void **)arena_grow(p->arena, v->items, v->len, new_cap,
                                       sizeof(void *));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static void opvec_push(Parser *p, OpVec *v, ChainOp op) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 8 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (ChainOp *)arena_grow(p->arena, v->items, v->len, new_cap,
                                         sizeof(ChainOp));
        v->cap = new_cap;
    }
    v->items[v->len++] = op;
}

static bool builtin_type_from_token(TokenKind kind, Type *out) {
    switch (kind) {
    case TK_KW_VOID: *out = TY_VOID; return true;
    case TK_KW_BOOL: *out = TY_BOOL; return true;
    case TK_KW_I32: *out = TY_I32; return true;
    case TK_KW_I64: *out = TY_I64; return true;
    case TK_KW_U32: *out = TY_U32; return true;
    case TK_KW_U64: *out = TY_U64; return true;
    case TK_KW_STR: *out = TY_STR; return true;
    default: return false;
    }
}

static bool is_builtin_type_token(const Token *t) {
    Type tmp;
    return builtin_type_from_token(t->kind, &tmp);
}

static bool is_type_start_token(const Token *t) {
    return is_builtin_type_token(t) || t->kind == TK_IDENT;
}

static bool is_expr_start_token(const Token *t) {
    switch (t->kind) {
    case TK_INT:
    case TK_STRING:
    case TK_KW_TRUE:
    case TK_KW_FALSE:
    case TK_IDENT:
    case TK_LPAREN:
    case TK_MINUS:
    case TK_BANG:
        return true;
    default:
        return false;
    }
}

static Ident ident_from_token(const Parser *p, const Token *t) {
    Ident id;
    id.data = (const char *)(p->src->data + t->span.offset);
    id.len = t->span.len;
    id.offset = t->span.offset;
    return id;
}

static bool parse_type(Parser *p, TypeRef *out) {
    const Token *t = peek(p);
    Type builtin;
    if (builtin_type_from_token(t->kind, &builtin)) {
        out->type = builtin;
        out->span = t->span;
        advance(p);
        return true;
    }
    if (t->kind == TK_IDENT) {
        out->type = TY_UNKNOWN;
        out->span = t->span;
        advance(p);
        return true;
    }
    return fail(p, E0202, t->span.offset, "expected type");
}

static bool expect_kind(Parser *p, TokenKind kind, const char *detail,
                        const Token **out_tok) {
    const Token *t = peek(p);
    if (t->kind != kind) {
        return fail(p, E0202, t->span.offset, detail);
    }
    advance(p);
    if (out_tok != NULL) {
        *out_tok = t;
    }
    return true;
}

static Expr *parse_expression(Parser *p, size_t depth);

static Expr *parse_primary(Parser *p, size_t depth) {
    const Token *t = peek(p);
    Expr *e;
    switch (t->kind) {
    case TK_INT:
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_INT;
        e->span = t->span;
        e->u.int_lit.value = t->int_value;
        return e;
    case TK_KW_TRUE:
    case TK_KW_FALSE:
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_BOOL;
        e->span = t->span;
        e->u.bool_lit.value = (t->kind == TK_KW_TRUE);
        return e;
    case TK_STRING:
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_STR;
        e->span = t->span;
        e->u.str_lit.data = t->str_data;
        e->u.str_lit.len = t->str_len;
        return e;
    case TK_IDENT:
        if (peek_at(p, 1)->kind == TK_LPAREN) {
            PtrVec args = {NULL, 0, 0};
            size_t inner_depth;
            const Token *name = advance(p);
            const Token *lp = peek(p);
            if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                fail(p, E0205, lp->span.offset, "expression nesting limit exceeded");
                return NULL;
            }
            inner_depth = depth + 1;
            advance(p); /* ( */
            if (peek(p)->kind != TK_RPAREN) {
                while (true) {
                    Expr *arg = parse_expression(p, inner_depth);
                    const Token *after;
                    if (arg == NULL) {
                        return NULL;
                    }
                    ptrvec_push(p, &args, arg);
                    after = peek(p);
                    if (after->kind == TK_COMMA) {
                        advance(p);
                        continue;
                    }
                    if (after->kind == TK_RPAREN) {
                        break;
                    }
                    fail(p, E0202, after->span.offset, "expected ',' or ')'");
                    return NULL;
                }
            }
            {
                const Token *rp = peek(p);
                if (rp->kind != TK_RPAREN) {
                    fail(p, E0202, rp->span.offset, "expected ')'");
                    return NULL;
                }
                advance(p);
                e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
                e->kind = EX_CALL;
                e->span.offset = name->span.offset;
                e->span.len = (rp->span.offset + rp->span.len) - name->span.offset;
                e->u.call.callee = ident_from_token(p, name);
                e->u.call.args = (Expr **)args.items;
                e->u.call.nargs = args.len;
                return e;
            }
        }
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_VAR;
        e->span = t->span;
        e->u.var.name = ident_from_token(p, t);
        return e;
    case TK_LPAREN: {
        Expr *inner;
        const Token *rp;
        if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
            fail(p, E0205, t->span.offset, "expression nesting limit exceeded");
            return NULL;
        }
        advance(p);
        inner = parse_expression(p, depth + 1);
        if (inner == NULL) {
            return NULL;
        }
        rp = peek(p);
        if (rp->kind != TK_RPAREN) {
            fail(p, E0202, rp->span.offset, "expected ')'");
            return NULL;
        }
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_GROUP;
        e->span.offset = t->span.offset;
        e->span.len = (rp->span.offset + rp->span.len) - t->span.offset;
        e->u.group.inner = inner;
        return e;
    }
    default:
        fail(p, E0203, t->span.offset, "expected expression");
        return NULL;
    }
}

static Expr *parse_unary(Parser *p, size_t depth) {
    const Token *t = peek(p);
    if (t->kind == TK_MINUS || t->kind == TK_BANG) {
        Expr *operand;
        Expr *e;
        if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
            fail(p, E0205, t->span.offset, "expression nesting limit exceeded");
            return NULL;
        }
        advance(p);
        operand = parse_unary(p, depth + 1);
        if (operand == NULL) {
            return NULL;
        }
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_UNARY;
        e->span.offset = t->span.offset;
        e->span.len = (operand->span.offset + operand->span.len) - t->span.offset;
        e->u.unary.op = (t->kind == TK_MINUS) ? UNARY_NEG : UNARY_NOT;
        e->u.unary.op_offset = t->span.offset;
        e->u.unary.operand = operand;
        return e;
    }
    return parse_primary(p, depth);
}

typedef bool (*OpMatcher)(TokenKind);
typedef BinOp (*OpMap)(TokenKind);
typedef Expr *(*SubParser)(Parser *, size_t);

static Expr *parse_chain_level(Parser *p, size_t depth, SubParser sub,
                               OpMatcher match, OpMap map) {
    Expr *first = sub(p, depth);
    PtrVec rest = {NULL, 0, 0};
    OpVec ops = {NULL, 0, 0};
    if (first == NULL) {
        return NULL;
    }
    while (match(peek(p)->kind)) {
        const Token *op = advance(p);
        Expr *rhs = sub(p, depth);
        if (rhs == NULL) {
            return NULL;
        }
        ptrvec_push(p, &rest, rhs);
        {
            ChainOp co;
            co.op = map(op->kind);
            co.offset = op->span.offset;
            opvec_push(p, &ops, co);
        }
    }
    if (rest.len == 0) {
        return first;
    }
    {
        Expr *last = (Expr *)rest.items[rest.len - 1];
        Expr *e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_CHAIN;
        e->span.offset = first->span.offset;
        e->span.len = (last->span.offset + last->span.len) - first->span.offset;
        e->u.chain.first = first;
        e->u.chain.rest = (Expr **)rest.items;
        e->u.chain.ops = ops.items;
        e->u.chain.count = rest.len;
        return e;
    }
}

static bool match_or(TokenKind k) { return k == TK_OROR; }
static bool match_and(TokenKind k) { return k == TK_ANDAND; }
static bool match_eq(TokenKind k) { return k == TK_EQ || k == TK_NE; }
static bool match_rel(TokenKind k) {
    return k == TK_LT || k == TK_LE || k == TK_GT || k == TK_GE;
}
static bool match_add(TokenKind k) { return k == TK_PLUS || k == TK_MINUS; }
static bool match_mul(TokenKind k) {
    return k == TK_STAR || k == TK_SLASH || k == TK_PERCENT;
}

static BinOp map_or(TokenKind k) { (void)k; return BIN_OR; }
static BinOp map_and(TokenKind k) { (void)k; return BIN_AND; }
static BinOp map_eq(TokenKind k) { return k == TK_EQ ? BIN_EQ : BIN_NE; }
static BinOp map_rel(TokenKind k) {
    switch (k) {
    case TK_LT: return BIN_LT;
    case TK_LE: return BIN_LE;
    case TK_GT: return BIN_GT;
    default: return BIN_GE;
    }
}
static BinOp map_add(TokenKind k) { return k == TK_PLUS ? BIN_ADD : BIN_SUB; }
static BinOp map_mul(TokenKind k) {
    switch (k) {
    case TK_STAR: return BIN_MUL;
    case TK_SLASH: return BIN_DIV;
    default: return BIN_MOD;
    }
}

static Expr *parse_or(Parser *p, size_t depth);
static Expr *parse_and(Parser *p, size_t depth);
static Expr *parse_equality(Parser *p, size_t depth);
static Expr *parse_relational(Parser *p, size_t depth);
static Expr *parse_additive(Parser *p, size_t depth);
static Expr *parse_multiplicative(Parser *p, size_t depth);

static Expr *parse_or(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_and, match_or, map_or);
}
static Expr *parse_and(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_equality, match_and, map_and);
}
static Expr *parse_equality(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_relational, match_eq, map_eq);
}
static Expr *parse_relational(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_additive, match_rel, map_rel);
}
static Expr *parse_additive(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_multiplicative, match_add, map_add);
}
static Expr *parse_multiplicative(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_unary, match_mul, map_mul);
}
static Expr *parse_expression(Parser *p, size_t depth) {
    return parse_or(p, depth);
}

static bool is_local_decl_start(const Parser *p) {
    const Token *t = peek(p);
    if (is_builtin_type_token(t)) {
        return true;
    }
    return t->kind == TK_IDENT && peek_at(p, 1)->kind == TK_IDENT;
}

static Stmt *parse_block(Parser *p, size_t block_depth, size_t item_depth);

static Stmt *parse_local_decl(Parser *p) {
    const Token *start = peek(p);
    const Token *name_tok;
    const Token *t;
    TypeRef type;
    Ident name;
    Expr *init;
    Stmt *s;
    if (!parse_type(p, &type)) {
        return NULL;
    }
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail(p, E0202, name_tok->span.offset, "expected identifier");
        return NULL;
    }
    advance(p);
    name = ident_from_token(p, name_tok);
    t = peek(p);
    if (t->kind == TK_LPAREN) {
        fail(p, E0204, name.offset, "nested functions are not allowed");
        return NULL;
    }
    if (t->kind != TK_ASSIGN) {
        fail(p, E0202, t->span.offset, "expected '='");
        return NULL;
    }
    advance(p);
    init = parse_expression(p, 0);
    if (init == NULL) {
        return NULL;
    }
    t = peek(p);
    if (t->kind != TK_SEMI) {
        fail(p, E0202, t->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_LOCAL;
    s->span.offset = start->span.offset;
    s->span.len = (t->span.offset + t->span.len) - start->span.offset;
    s->u.local.type = type;
    s->u.local.name = name;
    s->u.local.init = init;
    s->u.local.slot = 0;
    return s;
}

static Stmt *parse_statement(Parser *p, size_t depth);

static Stmt *parse_block(Parser *p, size_t block_depth, size_t item_depth) {
    const Token *open = peek(p);
    PtrVec items = {NULL, 0, 0};
    const Token *close = NULL;
    size_t old_depth;
    Stmt *b;
    if (open->kind != TK_LBRACE) {
        fail(p, E0202, open->span.offset, "expected '{'");
        return NULL;
    }
    if (block_depth > AEGIR_MAX_BLOCK_DEPTH) {
        fail(p, E0205, open->span.offset, "block nesting limit exceeded");
        return NULL;
    }
    old_depth = p->block_depth;
    p->block_depth = block_depth;
    advance(p);
    while (true) {
        const Token *t = peek(p);
        if (t->kind == TK_RBRACE) {
            close = t;
            advance(p);
            break;
        }
        if (t->kind == TK_EOF) {
            fail(p, E0202, t->span.offset, "expected '}'");
            p->block_depth = old_depth;
            return NULL;
        }
        if (is_local_decl_start(p)) {
            Stmt *s = parse_local_decl(p);
            if (s == NULL) {
                p->block_depth = old_depth;
                return NULL;
            }
            ptrvec_push(p, &items, s);
        } else {
            Stmt *s = parse_statement(p, item_depth);
            if (s == NULL) {
                p->block_depth = old_depth;
                return NULL;
            }
            ptrvec_push(p, &items, s);
        }
    }
    p->block_depth = old_depth;
    b = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    b->kind = ST_BLOCK;
    b->span.offset = open->span.offset;
    b->span.len = (close->span.offset + close->span.len) - open->span.offset;
    b->u.block.items = (Stmt **)items.items;
    b->u.block.count = items.len;
    b->u.block.rbrace_offset = close->span.offset;
    return b;
}

static Stmt *parse_if(Parser *p, size_t depth) {
    const Token *kw = peek(p);
    Expr *cond;
    Stmt *then_s;
    Stmt *else_s = NULL;
    Stmt *s;
    advance(p);
    if (!expect_kind(p, TK_LPAREN, "expected '('", NULL)) {
        return NULL;
    }
    cond = parse_expression(p, 0);
    if (cond == NULL) {
        return NULL;
    }
    if (!expect_kind(p, TK_RPAREN, "expected ')'", NULL)) {
        return NULL;
    }
    then_s = parse_statement(p, depth + 1);
    if (then_s == NULL) {
        return NULL;
    }
    if (peek(p)->kind == TK_KW_ELSE) {
        advance(p);
        else_s = parse_statement(p, depth + 1);
        if (else_s == NULL) {
            return NULL;
        }
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_IF;
    s->span.offset = kw->span.offset;
    {
        const Stmt *last = else_s != NULL ? else_s : then_s;
        s->span.len = (last->span.offset + last->span.len) - kw->span.offset;
    }
    s->u.if_s.cond = cond;
    s->u.if_s.then_stmt = then_s;
    s->u.if_s.else_stmt = else_s;
    return s;
}

static Stmt *parse_while(Parser *p, size_t depth) {
    const Token *kw = peek(p);
    Expr *cond;
    Stmt *body;
    Stmt *s;
    advance(p);
    if (!expect_kind(p, TK_LPAREN, "expected '('", NULL)) {
        return NULL;
    }
    cond = parse_expression(p, 0);
    if (cond == NULL) {
        return NULL;
    }
    if (!expect_kind(p, TK_RPAREN, "expected ')'", NULL)) {
        return NULL;
    }
    body = parse_statement(p, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_WHILE;
    s->span.offset = kw->span.offset;
    s->span.len = (body->span.offset + body->span.len) - kw->span.offset;
    s->u.while_s.cond = cond;
    s->u.while_s.body = body;
    return s;
}

static Stmt *parse_return(Parser *p) {
    const Token *kw = peek(p);
    Expr *value = NULL;
    const Token *semi;
    Stmt *s;
    advance(p);
    if (peek(p)->kind != TK_SEMI) {
        value = parse_expression(p, 0);
        if (value == NULL) {
            return NULL;
        }
    }
    semi = peek(p);
    if (semi->kind != TK_SEMI) {
        fail(p, E0202, semi->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_RETURN;
    s->span.offset = kw->span.offset;
    s->span.len = (semi->span.offset + semi->span.len) - kw->span.offset;
    s->u.return_s.value = value;
    s->u.return_s.kw_offset = kw->span.offset;
    return s;
}

static Stmt *parse_jump(Parser *p, StmtKind kind) {
    const Token *kw = peek(p);
    const Token *semi;
    Stmt *s;
    advance(p);
    semi = peek(p);
    if (semi->kind != TK_SEMI) {
        fail(p, E0202, semi->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = kind;
    s->span.offset = kw->span.offset;
    s->span.len = (semi->span.offset + semi->span.len) - kw->span.offset;
    s->u.jump.kw_offset = kw->span.offset;
    return s;
}

static Stmt *parse_assign(Parser *p) {
    const Token *target = peek(p);
    Ident name;
    Expr *rhs;
    const Token *semi;
    Stmt *s;
    advance(p); /* identifier */
    name = ident_from_token(p, target);
    if (!expect_kind(p, TK_ASSIGN, "expected '='", NULL)) {
        return NULL;
    }
    rhs = parse_expression(p, 0);
    if (rhs == NULL) {
        return NULL;
    }
    semi = peek(p);
    if (semi->kind != TK_SEMI) {
        fail(p, E0202, semi->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_ASSIGN;
    s->span.offset = target->span.offset;
    s->span.len = (semi->span.offset + semi->span.len) - target->span.offset;
    s->u.assign.target = name;
    s->u.assign.value = rhs;
    s->u.assign.slot = 0;
    return s;
}

static Stmt *parse_expr_stmt(Parser *p) {
    const Token *start = peek(p);
    Expr *expr;
    const Token *semi;
    Stmt *s;
    expr = parse_expression(p, 0);
    if (expr == NULL) {
        return NULL;
    }
    semi = peek(p);
    if (semi->kind != TK_SEMI) {
        fail(p, E0202, semi->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_EXPR;
    s->span.offset = start->span.offset;
    s->span.len = (semi->span.offset + semi->span.len) - start->span.offset;
    s->u.expr_s.expr = expr;
    return s;
}

static Stmt *parse_statement(Parser *p, size_t depth) {
    const Token *t = peek(p);
    Stmt *s;
    if (depth > AEGIR_MAX_STMT_DEPTH) {
        fail(p, E0205, t->span.offset, "statement nesting limit exceeded");
        return NULL;
    }
    if (is_builtin_type_token(t) ||
        (t->kind == TK_IDENT && peek_at(p, 1)->kind == TK_IDENT)) {
        fail(p, E0204, t->span.offset, "declaration not allowed here");
        return NULL;
    }
    switch (t->kind) {
    case TK_LBRACE:
        return parse_block(p, p->block_depth + 1, depth + 1);
    case TK_KW_IF:
        return parse_if(p, depth);
    case TK_KW_WHILE:
        return parse_while(p, depth);
    case TK_KW_RETURN:
        return parse_return(p);
    case TK_KW_BREAK:
        return parse_jump(p, ST_BREAK);
    case TK_KW_CONTINUE:
        return parse_jump(p, ST_CONTINUE);
    case TK_IDENT:
        if (peek_at(p, 1)->kind == TK_ASSIGN) {
            return parse_assign(p);
        }
        return parse_expr_stmt(p);
    case TK_SEMI:
        advance(p);
        s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
        s->kind = ST_EMPTY;
        s->span = t->span;
        return s;
    default:
        if (is_expr_start_token(t)) {
            return parse_expr_stmt(p);
        }
        fail(p, E0201, t->span.offset, "expected statement");
        return NULL;
    }
}

static bool parse_param(Parser *p, Param *out) {
    const Token *name_tok;
    if (!parse_type(p, &out->type)) {
        return false;
    }
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail(p, E0202, name_tok->span.offset, "expected identifier");
        return false;
    }
    advance(p);
    out->name = ident_from_token(p, name_tok);
    return true;
}

static FunctionDecl *parse_function(Parser *p) {
    TypeRef ret;
    const Token *name_tok;
    const Token *t;
    Param params_buf[AEGIR_MAX_PARAMS];
    size_t nparams = 0;
    FunctionDecl *fn;
    Stmt *body;

    if (!parse_type(p, &ret)) {
        return NULL;
    }
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail(p, E0202, name_tok->span.offset, "expected identifier");
        return NULL;
    }
    advance(p);
    t = peek(p);
    if (t->kind == TK_ASSIGN || t->kind == TK_SEMI) {
        fail(p, E0204, name_tok->span.offset,
             "global variables are not allowed");
        return NULL;
    }
    if (!expect_kind(p, TK_LPAREN, "expected '('", NULL)) {
        return NULL;
    }
    if (peek(p)->kind != TK_RPAREN) {
        while (true) {
            const Token *pt = peek(p);
            Param param;
            if (!is_type_start_token(pt)) {
                fail(p, E0202, pt->span.offset, "expected parameter type");
                return NULL;
            }
            if (nparams == AEGIR_MAX_PARAMS) {
                fail(p, E0205, pt->span.offset, "too many parameters (max 255)");
                return NULL;
            }
            if (!parse_param(p, &param)) {
                return NULL;
            }
            params_buf[nparams++] = param;
            t = peek(p);
            if (t->kind == TK_COMMA) {
                advance(p);
                continue;
            }
            if (t->kind == TK_RPAREN) {
                break;
            }
            fail(p, E0202, t->span.offset, "expected ',' or ')'");
            return NULL;
        }
    }
    if (!expect_kind(p, TK_RPAREN, "expected ')'", NULL)) {
        return NULL;
    }
    t = peek(p);
    if (t->kind == TK_SEMI) {
        fail(p, E0204, t->span.offset, "function prototype not allowed");
        return NULL;
    }
    if (t->kind != TK_LBRACE) {
        fail(p, E0202, t->span.offset, "expected '{'");
        return NULL;
    }
    body = parse_block(p, 1, 1);
    if (body == NULL) {
        return NULL;
    }
    fn = (FunctionDecl *)arena_alloc(p->arena, sizeof(FunctionDecl));
    fn->ret_type = ret;
    fn->name = ident_from_token(p, name_tok);
    fn->nparams = nparams;
    if (nparams > 0) {
        size_t bytes = nparams * sizeof(Param);
        Param *copy = (Param *)arena_alloc(p->arena, bytes);
        memcpy(copy, params_buf, bytes);
        fn->params = copy;
    } else {
        fn->params = NULL;
    }
    fn->body = body;
    fn->local_types = NULL;
    fn->local_count = 0;
    fn->index = 0;
    return fn;
}

static bool program_push(Parser *p, Program *prog, FunctionDecl *fn) {
    if (prog->nfuncs == prog->funcs_cap) {
        size_t new_cap = prog->funcs_cap == 0 ? 8 : prog->funcs_cap * 2;
        if (new_cap < prog->funcs_cap) {
            internal_error_fatal("program vector overflow");
        }
        prog->funcs = (FunctionDecl **)arena_grow(
            p->arena, prog->funcs, prog->nfuncs, new_cap, sizeof(FunctionDecl *));
        prog->funcs_cap = new_cap;
    }
    fn->index = (uint32_t)prog->nfuncs;
    prog->funcs[prog->nfuncs++] = fn;
    return true;
}

bool parse_source(const SourceFile *src, const TokenList *tokens, Arena *arena,
                  Diag *diag, Program **out) {
    Parser p;
    Program *prog;

    p.src = src;
    p.tokens = tokens;
    p.pos = 0;
    p.arena = arena;
    p.diag = diag;
    p.block_depth = 0;

    *out = NULL;
    prog = (Program *)arena_alloc(arena, sizeof(Program));
    prog->funcs = NULL;
    prog->nfuncs = 0;
    prog->funcs_cap = 0;
    prog->main_index = 0;

    while (peek(&p)->kind != TK_EOF) {
        const Token *t = peek(&p);
        FunctionDecl *fn;
        if (!is_type_start_token(t)) {
            fail(&p, E0201, t->span.offset, "expected function declaration");
            return false;
        }
        fn = parse_function(&p);
        if (fn == NULL) {
            return false;
        }
        program_push(&p, prog, fn);
    }
    *out = prog;
    return true;
}
