#include "parser/parser.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "common/util.h"

#define AEGIR_MAX_BLOCK_DEPTH 256u
#define AEGIR_MAX_STMT_DEPTH 256u
#define AEGIR_MAX_EXPR_DEPTH 256u
#define AEGIR_MAX_STRUCT_FIELDS 16u
#define AEGIR_MAX_ENUM_VARIANTS 64u
#define AEGIR_MAX_VARIANT_PAYLOAD 16u

typedef struct Parser {
    const SourceFile *src;
    const TokenList *tokens;
    size_t pos;
    Arena *arena;
    Diag *diag;
    size_t block_depth;
    size_t base;
    uint32_t next_loop_id;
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

typedef struct FieldVec {
    FieldInit *items;
    size_t len;
    size_t cap;
} FieldVec;

typedef struct ArmVec {
    MatchArm *items;
    size_t len;
    size_t cap;
} ArmVec;

typedef struct FieldDeclVec {
    FieldDecl *items;
    size_t len;
    size_t cap;
} FieldDeclVec;

typedef struct VariantDeclVec {
    VariantDecl *items;
    size_t len;
    size_t cap;
} VariantDeclVec;

typedef struct TypeRefVec {
    TypeRef *items;
    size_t len;
    size_t cap;
} TypeRefVec;

typedef struct InterpVec {
    InterpPart *items;
    size_t len;
    size_t cap;
} InterpVec;

typedef struct ClauseVec {
    ContractClause *items;
    size_t len;
    size_t cap;
} ClauseVec;

static bool fail(Parser *p, DiagCode code, size_t offset, const char *detail) {
    diag_set(p->diag, code, offset, detail);
    return false;
}

static bool fail_ident_expected(Parser *p, const Token *tok,
                                const char *default_detail) {
    if (tok->kind == TK_KW_CONST) {
        return fail(p, E0347, tok->span.offset,
                    "'const' is a reserved keyword; rename the identifier");
    }
    if (tok->kind == TK_KW_GLOBAL) {
        return fail(p, E0347, tok->span.offset,
                    "'global' is a reserved keyword; rename the identifier");
    }
    if (tok->kind == TK_KW_TRAIT || tok->kind == TK_KW_IMPL ||
        tok->kind == TK_KW_PUB) {
        return fail(p, E0347, tok->span.offset,
                    "keyword cannot be used as an identifier");
    }
    if (tok->kind == TK_KW_FN || tok->kind == TK_KW_THROW ||
        tok->kind == TK_KW_TRY || tok->kind == TK_KW_CATCH) {
        size_t local = tok->span.offset - p->base;
        size_t len = tok->span.len;
        char detail[160];
        if (local > p->src->len) {
            local = p->src->len;
        }
        if (len > 32u) {
            len = 32u;
        }
        snprintf(detail, sizeof(detail),
                 "'%.*s' is a reserved keyword; rename the identifier",
                 (int)len, (const char *)p->src->data + local);
        return fail(p, E0347, tok->span.offset, detail);
    }
    if (tok->kind == TK_KW_LOOP || tok->kind == TK_KW_DO ||
        tok->kind == TK_KW_DEFER || tok->kind == TK_KW_GOTO) {
        size_t local = tok->span.offset - p->base;
        size_t len = tok->span.len;
        char detail[160];
        if (local > p->src->len) {
            local = p->src->len;
        }
        if (len > 32u) {
            len = 32u;
        }
        snprintf(detail, sizeof(detail),
                 "'%.*s' is a reserved keyword; rename the identifier",
                 (int)len, (const char *)p->src->data + local);
        return fail(p, E0347, tok->span.offset, detail);
    }
    if (tok->kind == TK_KW_FOR || tok->kind == TK_KW_IMPORT) {
        size_t local = tok->span.offset - p->base;
        size_t len = tok->span.len;
        char detail[200];
        if (local > p->src->len) {
            local = p->src->len;
        }
        if (len > 32u) {
            len = 32u;
        }
        snprintf(detail, sizeof(detail),
                 "'%.*s' is a reserved keyword since 0.5.0-m4; rename the identifier (see docs/guide/migration/0.5.0-m4.md)",
                 (int)len, (const char *)p->src->data + local);
        return fail(p, E0347, tok->span.offset, detail);
    }
    return fail(p, E0202, tok->span.offset, default_detail);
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

static bool token_word_is(const Parser *p, const Token *t, const char *word) {
    size_t n = strlen(word);
    size_t local;
    if (t->kind != TK_IDENT || t->span.len != n) {
        return false;
    }
    local = t->span.offset - p->base;
    if (local > p->src->len || n > p->src->len - local) {
        return false;
    }
    return memcmp(p->src->data + local, word, n) == 0;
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

static void fieldvec_push(Parser *p, FieldVec *v, FieldInit item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (FieldInit *)arena_grow(p->arena, v->items, v->len,
                                           new_cap, sizeof(FieldInit));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static void armvec_push(Parser *p, ArmVec *v, MatchArm item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (MatchArm *)arena_grow(p->arena, v->items, v->len,
                                          new_cap, sizeof(MatchArm));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static void fielddeclvec_push(Parser *p, FieldDeclVec *v, FieldDecl item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (FieldDecl *)arena_grow(p->arena, v->items, v->len,
                                           new_cap, sizeof(FieldDecl));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static void variantdeclvec_push(Parser *p, VariantDeclVec *v,
                                VariantDecl item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (VariantDecl *)arena_grow(p->arena, v->items, v->len,
                                             new_cap, sizeof(VariantDecl));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static void typerefvec_push(Parser *p, TypeRefVec *v, TypeRef item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (TypeRef *)arena_grow(p->arena, v->items, v->len, new_cap,
                                         sizeof(TypeRef));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static void interpvec_push(Parser *p, InterpVec *v, InterpPart item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser vector overflow");
        }
        v->items = (InterpPart *)arena_grow(p->arena, v->items, v->len,
                                            new_cap, sizeof(InterpPart));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static void clausevec_push(Parser *p, ClauseVec *v, ContractClause item) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("parser clause vector overflow");
        }
        v->items = (ContractClause *)arena_grow(
            p->arena, v->items, v->len, new_cap, sizeof(ContractClause));
        v->cap = new_cap;
    }
    v->items[v->len++] = item;
}

static bool builtin_type_from_token(TokenKind kind, TypeKind *out) {
    switch (kind) {
    case TK_KW_VOID: *out = TY_VOID; return true;
    case TK_KW_BOOL: *out = TY_BOOL; return true;
    case TK_KW_I32: *out = TY_I32; return true;
    case TK_KW_I64: *out = TY_I64; return true;
    case TK_KW_U32: *out = TY_U32; return true;
    case TK_KW_U64: *out = TY_U64; return true;
    case TK_KW_F32: *out = TY_F32; return true;
    case TK_KW_F64: *out = TY_F64; return true;
    case TK_KW_STR: *out = TY_STR; return true;
    case TK_KW_CHAN: *out = TY_CHAN; return true;
    case TK_KW_MUTEX: *out = TY_MUTEX; return true;
    case TK_KW_ATOMIC: *out = TY_ATOMIC; return true;
    default: return false;
    }
}

static bool is_builtin_type_token(const Token *t) {
    TypeKind tmp;
    return builtin_type_from_token(t->kind, &tmp);
}

static bool is_type_start_token(const Token *t) {
    return is_builtin_type_token(t) || t->kind == TK_IDENT ||
           t->kind == TK_AMP || t->kind == TK_STAR || t->kind == TK_KW_FN;
}

static bool is_expr_start_token(const Token *t) {
    switch (t->kind) {
    case TK_INT:
    case TK_FLOAT:
    case TK_STRING:
    case TK_ISTRING:
    case TK_KW_TRUE:
    case TK_KW_FALSE:
    case TK_IDENT:
    case TK_LPAREN:
    case TK_MINUS:
    case TK_BANG:
    case TK_TILDE:
    case TK_STAR:
    case TK_AMP:
    case TK_KW_SPAWN:
    case TK_KW_ASYNC:
    case TK_LBRACKET:
        return true;
    default:
        return false;
    }
}

static Ident ident_from_token(const Parser *p, const Token *t) {
    Ident id;
    size_t local = t->span.offset - p->base;
    if (local > p->src->len || t->span.len > p->src->len - local) {
        local = 0;
    }
    id.data = (const char *)(p->src->data + local);
    id.len = t->span.len;
    id.offset = t->span.offset;
    return id;
}

static bool ident_eq(Ident a, Ident b) {
    return a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static TypeRef type_ref_invalid(void) {
    TypeRef tr;
    memset(&tr, 0, sizeof(tr));
    tr.resolved = TID_INVALID;
    return tr;
}

static bool parse_type_at(Parser *p, TypeRef *out, size_t depth);

static bool parse_type_args(Parser *p, TypeRef **out_args, size_t *out_n,
                            size_t depth) {
    TypeRefVec args = {NULL, 0, 0};
    const Token *lb = peek(p);
    if (depth > AEGIR_MAX_EXPR_DEPTH) {
        fail(p, E0205, lb->span.offset, "type nesting limit exceeded");
        return false;
    }
    if (lb->kind != TK_LBRACKET) {
        return fail(p, E0202, lb->span.offset, "expected '['");
    }
    advance(p);
    if (peek(p)->kind != TK_RBRACKET) {
        while (true) {
            TypeRef tr;
            if (!parse_type_at(p, &tr, depth + 1)) {
                return false;
            }
            typerefvec_push(p, &args, tr);
            if (peek(p)->kind == TK_COMMA) {
                advance(p);
                continue;
            }
            if (peek(p)->kind == TK_RBRACKET) {
                break;
            }
            return fail(p, E0202, peek(p)->span.offset, "expected ',' or ']'");
        }
    }
    if (peek(p)->kind != TK_RBRACKET) {
        return fail(p, E0202, peek(p)->span.offset, "expected ']'");
    }
    advance(p);
    *out_args = args.items;
    *out_n = args.len;
    return true;
}

static bool parse_type_at(Parser *p, TypeRef *out, size_t depth) {
    const Token *t = peek(p);
    TypeRef tr = type_ref_invalid();
    if (depth > AEGIR_MAX_EXPR_DEPTH) {
        fail(p, E0205, t->span.offset, "type nesting limit exceeded");
        return false;
    }
    tr.span = t->span;
    if (t->kind == TK_STAR) {
        tr.is_ptr = true;
        advance(p);
        if (peek(p)->kind == TK_KW_MUT) {
            tr.ptr_mut = true;
            advance(p);
        }
        t = peek(p);
    } else if (t->kind == TK_AMP) {
        tr.is_ref = true;
        advance(p);
        if (peek(p)->kind == TK_KW_MUT) {
            tr.ref_mut = true;
            advance(p);
        }
        t = peek(p);
        if (t->kind == TK_LBRACKET) {
            TypeRef elem;
            advance(p);
            if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                fail(p, E0205, t->span.offset, "type nesting limit exceeded");
                return false;
            }
            if (!parse_type_at(p, &elem, depth + 1)) {
                return false;
            }
            if (elem.is_ref || elem.is_ptr || elem.is_array ||
                elem.ntype_args > 0) {
                return fail(p, E0343, elem.span.offset,
                            "slice element type must be a Copy scalar");
            }
            if (peek(p)->kind != TK_RBRACKET) {
                return fail(p, E0202, peek(p)->span.offset, "expected ']'");
            }
            advance(p);
            if (peek(p)->kind == TK_LBRACKET) {
                return fail(p, E0343, peek(p)->span.offset,
                            "slice types cannot have array suffixes");
            }
            tr.is_slice = true;
            tr.is_named = elem.is_named;
            tr.name = elem.name;
            tr.builtin = elem.builtin;
            tr.base_span = elem.base_span;
            *out = tr;
            return true;
        }
    }
    if (t->kind == TK_KW_FN) {
        const Token *fn_tok = t;
        TypeRefVec fn_params = {NULL, 0, 0};
        TypeRef *ret = NULL;
        advance(p);
        if (peek(p)->kind != TK_LPAREN) {
            return fail(p, E0202, peek(p)->span.offset, "expected '('");
        }
        advance(p);
        if (peek(p)->kind != TK_RPAREN) {
            while (true) {
                TypeRef pt;
                if (!parse_type_at(p, &pt, depth + 1)) {
                    return false;
                }
                typerefvec_push(p, &fn_params, pt);
                if (peek(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                if (peek(p)->kind == TK_RPAREN) {
                    break;
                }
                return fail(p, E0202, peek(p)->span.offset,
                            "expected ',' or ')'");
            }
        }
        advance(p);
        if (peek(p)->kind != TK_ARROW) {
            return fail(p, E0202, peek(p)->span.offset, "expected '->'");
        }
        advance(p);
        ret = (TypeRef *)arena_alloc(p->arena, sizeof(TypeRef));
        if (ret == NULL) {
            internal_error_fatal("out of memory parsing function type");
        }
        if (!parse_type_at(p, ret, depth + 1)) {
            return false;
        }
        tr.is_fn = true;
        tr.span = fn_tok->span;
        tr.base_span = fn_tok->span;
        tr.fn_params = fn_params.items;
        tr.nfn_params = fn_params.len;
        tr.fn_ret = ret;
        *out = tr;
        return true;
    }
    if (is_builtin_type_token(t)) {
        TypeKind bk;
        (void)builtin_type_from_token(t->kind, &bk);
        tr.builtin = bk;
        tr.is_named = false;
        tr.base_span = t->span;
        advance(p);
    } else if (t->kind == TK_IDENT) {
        tr.is_named = true;
        tr.name = ident_from_token(p, t);
        tr.base_span = t->span;
        advance(p);
    } else {
        return fail(p, E0202, t->span.offset, "expected type");
    }
    if (peek(p)->kind == TK_LBRACKET) {
        if (tr.is_ptr) {
            return fail(p, E0343, peek(p)->span.offset,
                        "pointer types cannot have array or type-argument suffixes");
        }
        bool generic_kind = tr.is_named ||
                            (!tr.is_named &&
                             (tr.builtin == TY_CHAN ||
                              tr.builtin == TY_MUTEX ||
                              tr.builtin == TY_ATOMIC));
        if (generic_kind && peek_at(p, 1)->kind != TK_INT) {
            if (!parse_type_args(p, &tr.type_args, &tr.ntype_args, depth)) {
                return false;
            }
            if (peek(p)->kind == TK_LBRACKET &&
                peek_at(p, 1)->kind != TK_INT) {
                fail(p, E0422, peek(p)->span.offset,
                     "chained type applications are unsupported");
                return false;
            }
            if (peek(p)->kind == TK_LBRACKET &&
                peek_at(p, 1)->kind == TK_INT) {
                const Token *lb = advance(p);
                const Token *num = peek(p);
                if (num->kind != TK_INT) {
                    return fail(p, E0202, num->span.offset,
                                "expected array length");
                }
                advance(p);
                if (peek(p)->kind != TK_RBRACKET) {
                    return fail(p, E0202, peek(p)->span.offset,
                                "expected ']'");
                }
                advance(p);
                if (num->int_value == 0 ||
                    num->int_value > AEGIR_MAX_ARRAY_LEN) {
                    return fail(p, E0343, lb->span.offset,
                                "array length must be 1..65536");
                }
                tr.is_array = true;
                tr.array_len = (uint32_t)num->int_value;
            }
        } else {
            const Token *lb = advance(p);
            const Token *num = peek(p);
            if (num->kind != TK_INT) {
                return fail(p, E0202, num->span.offset,
                            "expected array length");
            }
            advance(p);
            if (peek(p)->kind != TK_RBRACKET) {
                return fail(p, E0202, peek(p)->span.offset, "expected ']'");
            }
            advance(p);
            if (num->int_value == 0 ||
                num->int_value > AEGIR_MAX_ARRAY_LEN) {
                return fail(p, E0343, lb->span.offset,
                            "array length must be 1..65536");
            }
            tr.is_array = true;
            tr.array_len = (uint32_t)num->int_value;
        }
    }
    if (peek(p)->kind == TK_COLONCOLON) {
        const Token *cc = peek(p);
        const Token *proj;
        advance(p);
        proj = peek(p);
        if (proj->kind != TK_IDENT) {
            fail(p, E0202, proj->span.offset,
                 "expected associated type name");
            return false;
        }
        tr.is_projection = true;
        tr.projection = ident_from_token(p, proj);
        tr.projection_offset = cc->span.offset;
        advance(p);
        if (peek(p)->kind == TK_COLONCOLON) {
            fail(p, E0420, peek(p)->span.offset,
                 "chained associated type projections are unsupported");
            return false;
        }
    }
    *out = tr;
    return true;
}

static bool parse_type(Parser *p, TypeRef *out) {
    return parse_type_at(p, out, 0);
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
static Stmt *parse_block(Parser *p, size_t block_depth, size_t item_depth);

static bool parse_argument_list(Parser *p, size_t inner_depth,
                                Expr ***out_args, size_t *out_nargs,
                                const Token **out_rparen) {
    PtrVec args = {NULL, 0, 0};
    const Token *lp = peek(p);
    const Token *rp;
    if (lp->kind != TK_LPAREN) {
        return fail(p, E0202, lp->span.offset, "expected '('");
    }
    advance(p);
    if (peek(p)->kind != TK_RPAREN) {
        while (true) {
            Expr *arg = parse_expression(p, inner_depth);
            const Token *after;
            if (arg == NULL) {
                return false;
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
            return false;
        }
    }
    rp = peek(p);
    if (rp->kind != TK_RPAREN) {
        fail(p, E0202, rp->span.offset, "expected ')'");
        return false;
    }
    advance(p);
    *out_args = (Expr **)args.items;
    *out_nargs = args.len;
    if (out_rparen != NULL) {
        *out_rparen = rp;
    }
    return true;
}

static bool looks_like_generic_suffix(const Parser *p) {
    size_t i;
    size_t depth = 0;
    size_t count = p->tokens->count;
    if (p->pos >= count || p->tokens->items[p->pos].kind != TK_LBRACKET) {
        return false;
    }
    for (i = p->pos; i < count; i++) {
        TokenKind k = p->tokens->items[i].kind;
        if (k == TK_LBRACKET) {
            depth++;
        } else if (k == TK_RBRACKET) {
            if (depth == 0) {
                return false;
            }
            depth--;
            if (depth == 0) {
                if (i + 1 >= count) {
                    return false;
                }
                k = p->tokens->items[i + 1].kind;
                return k == TK_LPAREN || k == TK_LBRACE ||
                       k == TK_COLONCOLON;
            }
        } else if (k == TK_EOF || k == TK_SEMI) {
            return false;
        }
    }
    return false;
}

static bool parse_generic_expr_args(Parser *p, TypeRef **out_args,
                                    size_t *out_n, size_t depth) {
    return parse_type_args(p, out_args, out_n, depth);
}

static bool parse_format_spec(Parser *p, const Token *tok,
                               FormatSpec *out) {
    const uint8_t *s = tok->str_data;
    size_t len = tok->str_len;
    size_t base = tok->span.offset + 1u;
    size_t i = 0;
    memset(out, 0, sizeof(*out));
    out->present = true;
    if (len == 0) {
        return fail(p, E0360, base, "expected format specifier after ':'");
    }
    if (i < len && (s[i] == '<' || s[i] == '>' || s[i] == '^')) {
        out->align = s[i] == '<' ? FMT_ALIGN_LEFT
                    : s[i] == '>' ? FMT_ALIGN_RIGHT : FMT_ALIGN_CENTER;
        out->align_offset = base + i;
        i++;
    }
    if (i < len && (s[i] == '+' || s[i] == '-')) {
        out->sign = s[i] == '+' ? FMT_SIGN_PLUS : FMT_SIGN_MINUS;
        out->sign_offset = base + i;
        i++;
    }
    if (i < len && s[i] == '0') {
        out->zero = true;
        out->zero_offset = base + i;
        i++;
    }
    if (i < len && s[i] >= '1' && s[i] <= '9') {
        uint32_t val = 0;
        out->width_offset = base + i;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            val = val * 10u + (uint32_t)(s[i] - '0');
            if (val > FMT_SPEC_MAX_WIDTH) {
                return fail(p, E0360, out->width_offset,
                            "format width out of range (1..65535)");
            }
            i++;
        }
        out->width = (uint16_t)val;
    } else if (i < len && s[i] == '0') {
        return fail(p, E0360, base + i,
                    "format width must start with 1..9");
    }
    if (out->zero && out->width == 0) {
        return fail(p, E0360, out->zero_offset,
                    "zero padding requires a width");
    }
    if (i < len && s[i] == '.') {
        uint32_t val = 0;
        out->dot_offset = base + i;
        i++;
        if (i >= len || s[i] < '0' || s[i] > '9') {
            return fail(p, E0360, base + (i < len ? i : len),
                        "expected precision digits");
        }
        out->has_precision = true;
        out->precision_offset = base + i;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            val = val * 10u + (uint32_t)(s[i] - '0');
            if (val > FMT_SPEC_MAX_PRECISION) {
                return fail(p, E0360, out->precision_offset,
                            "format precision out of range (0..64)");
            }
            i++;
        }
        out->precision = (uint8_t)val;
    }
    if (i < len) {
        bool ok = true;
        switch (s[i]) {
        case 's': out->type = FMT_TYPE_STR; break;
        case 'd': out->type = FMT_TYPE_DEC; break;
        case 'x': out->type = FMT_TYPE_HEX; break;
        case 'X': out->type = FMT_TYPE_HEX_UP; break;
        case 'o': out->type = FMT_TYPE_OCT; break;
        case 'b': out->type = FMT_TYPE_BIN; break;
        case 'f': out->type = FMT_TYPE_FIXED; break;
        case 'e': out->type = FMT_TYPE_SCI; break;
        case 'E': out->type = FMT_TYPE_SCI_UP; break;
        case 'g': out->type = FMT_TYPE_GEN; break;
        case 'G': out->type = FMT_TYPE_GEN_UP; break;
        default: ok = false; break;
        }
        if (!ok) {
            return fail(p, E0360, base + i, "unknown format type");
        }
        out->type_offset = base + i;
        i++;
    }
    if (i < len) {
        return fail(p, E0360, base + i, "invalid format specifier");
    }
    if (out->zero && out->align != FMT_ALIGN_DEFAULT) {
        return fail(p, E0360, out->zero_offset,
                    "zero padding cannot be combined with alignment");
    }
    return true;
}

static Expr *parse_match_expr(Parser *p, size_t depth);

static Expr *parse_primary(Parser *p, size_t depth) {
    const Token *t = peek(p);
    Expr *e;
    switch (t->kind) {
    case TK_LBRACKET: {
        const Token *lb = advance(p);
        PtrVec items = {NULL, 0, 0};
        const Token *rb;
        if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
            fail(p, E0205, lb->span.offset, "expression nesting limit exceeded");
            return NULL;
        }
        if (peek(p)->kind != TK_RBRACKET) {
            while (true) {
                Expr *item = parse_expression(p, depth + 1);
                if (item == NULL) {
                    return NULL;
                }
                ptrvec_push(p, &items, item);
                if (peek(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                if (peek(p)->kind == TK_RBRACKET) {
                    break;
                }
                fail(p, E0202, peek(p)->span.offset, "expected ',' or ']'");
                return NULL;
            }
        }
        rb = peek(p);
        if (rb->kind != TK_RBRACKET) {
            fail(p, E0202, rb->span.offset, "expected ']'");
            return NULL;
        }
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        memset(e, 0, sizeof(*e));
        e->kind = EX_ARRAY_LIT;
        e->span.offset = lb->span.offset;
        e->span.len = (rb->span.offset + rb->span.len) - lb->span.offset;
        e->u.array_lit.items = (Expr **)items.items;
        e->u.array_lit.count = items.len;
        e->u.array_lit.lbracket_offset = lb->span.offset;
        return e;
    }
    case TK_INT:
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_INT;
        e->span = t->span;
        e->u.int_lit.value = t->int_value;
        return e;
    case TK_FLOAT:
        advance(p);
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        memset(e, 0, sizeof(*e));
        e->kind = EX_FLOAT;
        e->span = t->span;
        e->u.float_lit.text = t->str_data;
        e->u.float_lit.len = t->str_len;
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
    case TK_ISTRING: {
        const Token *first = peek(p);
        const Token *chunk = advance(p);
        InterpVec parts = {NULL, 0, 0};
        size_t end_off = 0;
        for (;;) {
            if (chunk->str_len > 0) {
                InterpPart ip;
                memset(&ip, 0, sizeof(ip));
                ip.is_expr = false;
                ip.data = chunk->str_data;
                ip.len = chunk->str_len;
                interpvec_push(p, &parts, ip);
            }
            if (chunk->int_value != 0) {
                end_off = chunk->span.offset + chunk->span.len;
                break;
            }
            if (peek(p)->kind != TK_LBRACE) {
                fail(p, E0202, peek(p)->span.offset,
                     "expected '{' in interpolated string");
                return NULL;
            }
            advance(p);
            if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                fail(p, E0205, peek(p)->span.offset,
                     "expression nesting limit exceeded");
                return NULL;
            }
            {
                Expr *inner = parse_expression(p, depth + 1);
                InterpPart ip;
                if (inner == NULL) {
                    return NULL;
                }
                memset(&ip, 0, sizeof(ip));
                ip.is_expr = true;
                ip.expr = inner;
                if (peek(p)->kind == TK_FMT) {
                    const Token *fmt_tok = advance(p);
                    if (!parse_format_spec(p, fmt_tok, &ip.fmt)) {
                        return NULL;
                    }
                }
                if (peek(p)->kind != TK_RBRACE) {
                    fail(p, E0202, peek(p)->span.offset, "expected '}'");
                    return NULL;
                }
                advance(p);
                interpvec_push(p, &parts, ip);
            }
            if (peek(p)->kind != TK_ISTRING) {
                fail(p, E0202, peek(p)->span.offset,
                     "expected interpolated string segment");
                return NULL;
            }
            chunk = advance(p);
        }
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        memset(e, 0, sizeof(*e));
        e->kind = EX_INTERP;
        e->span.offset = first->span.offset;
        e->span.len = end_off - first->span.offset;
        e->u.interp.parts = parts.items;
        e->u.interp.nparts = parts.len;
        e->u.interp.quote_offset = first->span.offset + 1u;
        return e;
    }
    case TK_IDENT: {
        const Token *name = advance(p);
        TypeRef *targs = NULL;
        size_t ntargs = 0;
        if (looks_like_generic_suffix(p)) {
            if (!parse_generic_expr_args(p, &targs, &ntargs, depth)) {
                return NULL;
            }
        }
        if (peek(p)->kind == TK_LPAREN) {
            Expr **args = NULL;
            size_t nargs = 0;
            const Token *rp = NULL;
            if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                fail(p, E0205, peek(p)->span.offset,
                     "expression nesting limit exceeded");
                return NULL;
            }
            if (!parse_argument_list(p, depth + 1, &args, &nargs, &rp)) {
                return NULL;
            }
            e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            memset(e, 0, sizeof(*e));
            e->kind = EX_CALL;
            e->span.offset = name->span.offset;
            e->span.len = (rp->span.offset + rp->span.len) - name->span.offset;
            e->u.call.callee = ident_from_token(p, name);
            e->u.call.args = args;
            e->u.call.nargs = nargs;
            e->u.call.type_args = targs;
            e->u.call.ntype_args = ntargs;
            return e;
        }
        if (peek(p)->kind == TK_COLONCOLON) {
            const Token *cc = advance(p);
            const Token *var_tok = peek(p);
            Expr **args = NULL;
            size_t nargs = 0;
            size_t end_off;
            (void)cc;
            if (var_tok->kind != TK_IDENT) {
                fail(p, E0202, var_tok->span.offset, "expected variant name");
                return NULL;
            }
            advance(p);
            end_off = var_tok->span.offset + var_tok->span.len;
            if (peek(p)->kind == TK_LPAREN) {
                const Token *rp = NULL;
                if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                    fail(p, E0205, peek(p)->span.offset,
                         "expression nesting limit exceeded");
                    return NULL;
                }
                if (!parse_argument_list(p, depth + 1, &args, &nargs, &rp)) {
                    return NULL;
                }
                end_off = rp->span.offset + rp->span.len;
            }
            e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            memset(e, 0, sizeof(*e));
            e->kind = EX_VARIANT;
            e->span.offset = name->span.offset;
            e->span.len = end_off - name->span.offset;
            e->u.variant.type_name = ident_from_token(p, name);
            e->u.variant.name_offset = name->span.offset;
            e->u.variant.variant = ident_from_token(p, var_tok);
            e->u.variant.variant_offset = var_tok->span.offset;
            e->u.variant.args = args;
            e->u.variant.nargs = nargs;
            e->u.variant.type_args = targs;
            e->u.variant.ntype_args = ntargs;
            return e;
        }
        if (peek(p)->kind == TK_LBRACE) {
            const Token *lb = peek(p);
            FieldVec fields = {NULL, 0, 0};
            if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                fail(p, E0205, lb->span.offset,
                     "expression nesting limit exceeded");
                return NULL;
            }
            advance(p); /* { */
            if (peek(p)->kind != TK_RBRACE) {
                while (true) {
                    const Token *fname = peek(p);
                    FieldInit fi;
                    const Token *after;
                    if (fname->kind != TK_IDENT) {
                        fail(p, E0202, fname->span.offset,
                             "expected field name");
                        return NULL;
                    }
                    advance(p);
                    if (!expect_kind(p, TK_COLON, "expected ':'", NULL)) {
                        return NULL;
                    }
                    memset(&fi, 0, sizeof(fi));
                    fi.name = ident_from_token(p, fname);
                    fi.value = parse_expression(p, depth + 1);
                    if (fi.value == NULL) {
                        return NULL;
                    }
                    fieldvec_push(p, &fields, fi);
                    after = peek(p);
                    if (after->kind == TK_COMMA) {
                        advance(p);
                        continue;
                    }
                    if (after->kind == TK_RBRACE) {
                        break;
                    }
                    fail(p, E0202, after->span.offset, "expected ',' or '}'");
                    return NULL;
                }
            }
            {
                const Token *rb = peek(p);
                if (rb->kind != TK_RBRACE) {
                    fail(p, E0202, rb->span.offset, "expected '}'");
                    return NULL;
                }
                advance(p);
                e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
                memset(e, 0, sizeof(*e));
                e->kind = EX_STRUCT_LIT;
                e->span.offset = name->span.offset;
                e->span.len = (rb->span.offset + rb->span.len) - name->span.offset;
                e->u.struct_lit.type_name = ident_from_token(p, name);
                e->u.struct_lit.name_offset = name->span.offset;
                e->u.struct_lit.fields = fields.items;
                e->u.struct_lit.nfields = fields.len;
                e->u.struct_lit.type_args = targs;
                e->u.struct_lit.ntype_args = ntargs;
                e->u.struct_lit.struct_type = TID_INVALID;
                return e;
            }
        }
        if (targs != NULL) {
            fail(p, E0202, peek(p)->span.offset,
                 "expected '(', '::', or '{' after generic arguments");
            return NULL;
        }
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        memset(e, 0, sizeof(*e));
        e->kind = EX_VAR;
        e->span = t->span;
        e->u.var.name = ident_from_token(p, t);
        return e;
    }
    case TK_KW_SPAWN:
    case TK_KW_ASYNC: {
        const Token *kw = advance(p);
        const Token *name = peek(p);
        Expr **args = NULL;
        size_t nargs = 0;
        const Token *rp = NULL;
        if (name->kind != TK_IDENT) {
            fail(p, E0202, name->span.offset,
                 kw->kind == TK_KW_ASYNC
                     ? "expected function name after async"
                     : "expected function name after spawn");
            return NULL;
        }
        advance(p);
        if (peek(p)->kind != TK_LPAREN) {
            fail(p, E0202, peek(p)->span.offset, "expected '('");
            return NULL;
        }
        if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
            fail(p, E0205, kw->span.offset, "expression nesting limit exceeded");
            return NULL;
        }
        if (!parse_argument_list(p, depth + 1, &args, &nargs, &rp)) {
            return NULL;
        }
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        memset(e, 0, sizeof(*e));
        e->kind = EX_SPAWN;
        e->span.offset = kw->span.offset;
        e->span.len = (rp->span.offset + rp->span.len) - kw->span.offset;
        e->u.spawn.callee = ident_from_token(p, name);
        e->u.spawn.args = args;
        e->u.spawn.nargs = nargs;
        e->u.spawn.kw_offset = kw->span.offset;
        e->u.spawn.is_async = (kw->kind == TK_KW_ASYNC);
        return e;
    }
    case TK_KW_MATCH:
        return parse_match_expr(p, depth);
    case TK_KW_FN: {
        const Token *kw = advance(p);
        Param *params_buf = (Param *)arena_alloc(
            p->arena, AEGIR_MAX_PARAMS * sizeof(Param));
        size_t nparams = 0;
        TypeRef ret;
        Stmt *body;
        if (peek(p)->kind != TK_LPAREN) {
            fail(p, E0202, peek(p)->span.offset, "expected '('");
            return NULL;
        }
        advance(p);
        if (peek(p)->kind != TK_RPAREN) {
            while (true) {
                const Token *pt = peek(p);
                Param param;
                if (!is_type_start_token(pt)) {
                    fail(p, E0202, pt->span.offset, "expected parameter type");
                    return NULL;
                }
                if (nparams == AEGIR_MAX_PARAMS) {
                    fail(p, E0205, pt->span.offset,
                         "too many parameters (max 255)");
                    return NULL;
                }
                if (!parse_type(p, &param.type)) {
                    return NULL;
                }
                pt = peek(p);
                if (pt->kind != TK_IDENT) {
                    fail(p, E0202, pt->span.offset, "expected identifier");
                    return NULL;
                }
                advance(p);
                memset(&param.name, 0, sizeof(param.name));
                param.name = ident_from_token(p, pt);
                param.is_fn_param = false;
                param.fn_target = NULL;
                params_buf[nparams++] = param;
                if (peek(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                if (peek(p)->kind == TK_RPAREN) {
                    break;
                }
                fail(p, E0202, peek(p)->span.offset, "expected ',' or ')'");
                return NULL;
            }
        }
        if (peek(p)->kind != TK_RPAREN) {
            fail(p, E0202, peek(p)->span.offset, "expected ')'");
            return NULL;
        }
        advance(p);
        if (peek(p)->kind != TK_ARROW) {
            fail(p, E0202, peek(p)->span.offset, "expected '->'");
            return NULL;
        }
        advance(p);
        memset(&ret, 0, sizeof(ret));
        if (!parse_type(p, &ret)) {
            return NULL;
        }
        if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
            fail(p, E0205, kw->span.offset, "expression nesting limit exceeded");
            return NULL;
        }
        body = parse_block(p, 1, 1);
        if (body == NULL) {
            return NULL;
        }
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        memset(e, 0, sizeof(*e));
        e->kind = EX_LAMBDA;
        e->span.offset = kw->span.offset;
        e->span.len = (body->span.offset + body->span.len) - kw->span.offset;
        if (nparams > 0) {
            e->u.lambda.params = (Param *)arena_alloc(
                p->arena, nparams * sizeof(Param));
            memcpy(e->u.lambda.params, params_buf, nparams * sizeof(Param));
        }
        e->u.lambda.nparams = nparams;
        e->u.lambda.ret_type = ret;
        e->u.lambda.body = body;
        e->u.lambda.kw_offset = kw->span.offset;
        return e;
    }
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

static bool looks_like_method_call(const Parser *p) {
    size_t i = p->pos;
    size_t count = p->tokens->count;
    size_t depth = 0;
    if (i >= count) {
        return false;
    }
    if (p->tokens->items[i].kind == TK_LPAREN) {
        return true;
    }
    if (p->tokens->items[i].kind != TK_LBRACKET) {
        return false;
    }
    for (; i < count; i++) {
        TokenKind k = p->tokens->items[i].kind;
        if (k == TK_LBRACKET) {
            depth++;
        } else if (k == TK_RBRACKET) {
            depth--;
            if (depth == 0) {
                return i + 1 < count &&
                       p->tokens->items[i + 1].kind == TK_LPAREN;
            }
        } else if (k == TK_EOF || k == TK_SEMI) {
            return false;
        }
    }
    return false;
}

static Expr *parse_postfix(Parser *p, size_t depth) {
    Expr *e = parse_primary(p, depth);
    if (e == NULL) {
        return NULL;
    }
    while (peek(p)->kind == TK_DOT ||
           peek(p)->kind == TK_LBRACKET ||
           peek(p)->kind == TK_QUESTION) {
        if (peek(p)->kind == TK_QUESTION) {
            const Token *q = advance(p);
            Expr *tr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            memset(tr, 0, sizeof(*tr));
            tr->kind = EX_TRY;
            tr->span.offset = e->span.offset;
            tr->span.len = (q->span.offset + q->span.len) - e->span.offset;
            tr->u.try_expr.operand = e;
            tr->u.try_expr.q_offset = q->span.offset;
            e = tr;
        } else if (peek(p)->kind == TK_DOT) {
            const Token *dot = advance(p);
            const Token *ft = peek(p);
            if (ft->kind != TK_IDENT) {
                fail(p, E0202, ft->span.offset, "expected field name");
                return NULL;
            }
            advance(p);
            if (looks_like_method_call(p)) {
                TypeRef *targs = NULL;
                size_t ntargs = 0;
                Expr **args = NULL;
                size_t nargs = 0;
                const Token *rp = NULL;
                Expr *m;
                if (peek(p)->kind == TK_LBRACKET) {
                    if (!parse_type_args(p, &targs, &ntargs, depth)) {
                        return NULL;
                    }
                }
                if (peek(p)->kind != TK_LPAREN) {
                    fail(p, E0202, peek(p)->span.offset, "expected '('");
                    return NULL;
                }
                if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                    fail(p, E0205, peek(p)->span.offset,
                         "expression nesting limit exceeded");
                    return NULL;
                }
                if (!parse_argument_list(p, depth + 1, &args, &nargs, &rp)) {
                    return NULL;
                }
                m = (Expr *)arena_alloc(p->arena, sizeof(Expr));
                memset(m, 0, sizeof(*m));
                m->kind = EX_METHOD_CALL;
                m->span.offset = e->span.offset;
                m->span.len = (rp->span.offset + rp->span.len) - e->span.offset;
                m->u.method_call.receiver = e;
                m->u.method_call.method = ident_from_token(p, ft);
                m->u.method_call.method_offset = ft->span.offset;
                m->u.method_call.dot_offset = dot->span.offset;
                m->u.method_call.args = args;
                m->u.method_call.nargs = nargs;
                m->u.method_call.type_args = targs;
                m->u.method_call.ntype_args = ntargs;
                e = m;
            } else {
                Expr *f = (Expr *)arena_alloc(p->arena, sizeof(Expr));
                memset(f, 0, sizeof(*f));
                f->kind = EX_FIELD;
                f->span.offset = e->span.offset;
                f->span.len = (ft->span.offset + ft->span.len) - e->span.offset;
                f->u.field.base = e;
                f->u.field.field = ident_from_token(p, ft);
                f->u.field.dot_offset = dot->span.offset;
                e = f;
            }
        } else {
            const Token *lb = advance(p);
            Expr *idx_expr;
            const Token *rb;
            Expr *ix;
            if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                fail(p, E0205, lb->span.offset,
                     "expression nesting limit exceeded");
                return NULL;
            }
            idx_expr = parse_expression(p, depth + 1);
            if (idx_expr == NULL) {
                return NULL;
            }
            if (peek(p)->kind == TK_DOTDOT) {
                const Token *dd = advance(p);
                Expr *hi_expr;
                if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
                    fail(p, E0205, dd->span.offset,
                         "expression nesting limit exceeded");
                    return NULL;
                }
                hi_expr = parse_expression(p, depth + 1);
                if (hi_expr == NULL) {
                    return NULL;
                }
                rb = peek(p);
                if (rb->kind != TK_RBRACKET) {
                    fail(p, E0202, rb->span.offset, "expected ']'");
                    return NULL;
                }
                advance(p);
                ix = (Expr *)arena_alloc(p->arena, sizeof(Expr));
                memset(ix, 0, sizeof(*ix));
                ix->kind = EX_SLICE;
                ix->span.offset = e->span.offset;
                ix->span.len = (rb->span.offset + rb->span.len) -
                               e->span.offset;
                ix->u.slice.base = e;
                ix->u.slice.lo = idx_expr;
                ix->u.slice.hi = hi_expr;
                ix->u.slice.bracket_offset = lb->span.offset;
                ix->u.slice.dotdot_offset = dd->span.offset;
                e = ix;
                continue;
            }
            rb = peek(p);
            if (rb->kind != TK_RBRACKET) {
                fail(p, E0202, rb->span.offset, "expected ']'");
                return NULL;
            }
            advance(p);
            ix = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            memset(ix, 0, sizeof(*ix));
            ix->kind = EX_INDEX;
            ix->span.offset = e->span.offset;
            ix->span.len = (rb->span.offset + rb->span.len) - e->span.offset;
            ix->u.index.base = e;
            ix->u.index.index = idx_expr;
            ix->u.index.bracket_offset = lb->span.offset;
            e = ix;
        }
    }
    return e;
}

static Expr *parse_unary(Parser *p, size_t depth) {
    const Token *t = peek(p);
    if (t->kind == TK_MINUS || t->kind == TK_BANG || t->kind == TK_TILDE ||
        t->kind == TK_STAR || t->kind == TK_AMP) {
        Expr *operand;
        Expr *e;
        bool borrow_mut = false;
        if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
            fail(p, E0205, t->span.offset, "expression nesting limit exceeded");
            return NULL;
        }
        advance(p);
        if (t->kind == TK_AMP && peek(p)->kind == TK_KW_MUT) {
            borrow_mut = true;
            advance(p);
        }
        operand = parse_unary(p, depth + 1);
        if (operand == NULL) {
            return NULL;
        }
        e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        if (t->kind == TK_AMP) {
            e->kind = EX_BORROW;
            e->span.offset = t->span.offset;
            e->span.len = (operand->span.offset + operand->span.len) -
                          t->span.offset;
            e->u.borrow.is_mut = borrow_mut;
            e->u.borrow.amp_offset = t->span.offset;
            e->u.borrow.operand = operand;
            return e;
        }
        e->kind = EX_UNARY;
        e->span.offset = t->span.offset;
        e->span.len = (operand->span.offset + operand->span.len) - t->span.offset;
        if (t->kind == TK_MINUS) {
            e->u.unary.op = UNARY_NEG;
        } else if (t->kind == TK_BANG) {
            e->u.unary.op = UNARY_NOT;
        } else if (t->kind == TK_TILDE) {
            e->u.unary.op = UNARY_BITNOT;
        } else {
            e->u.unary.op = UNARY_DEREF;
        }
        e->u.unary.op_offset = t->span.offset;
        e->u.unary.operand = operand;
        return e;
    }
    return parse_postfix(p, depth);
}

static Expr *parse_cast(Parser *p, size_t depth) {
    Expr *e = parse_unary(p, depth);
    if (e == NULL) {
        return NULL;
    }
    while (peek(p)->kind == TK_KW_AS) {
        const Token *as_tok = advance(p);
        TypeRef tr;
        Expr *c;
        size_t end_off;
        if (!parse_type(p, &tr)) {
            return NULL;
        }
        end_off = tr.base_span.offset + tr.base_span.len;
        if (tr.is_ref) {
            end_off = tr.base_span.offset + tr.base_span.len;
        }
        c = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        c->kind = EX_CAST;
        c->span.offset = e->span.offset;
        c->span.len = end_off - e->span.offset;
        c->u.cast.operand = e;
        c->u.cast.type = tr;
        c->u.cast.as_offset = as_tok->span.offset;
        e = c;
    }
    return e;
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
static bool match_bit_or(TokenKind k) { return k == TK_PIPE; }
static bool match_bit_xor(TokenKind k) { return k == TK_CARET; }
static bool match_bit_and(TokenKind k) { return k == TK_AMP; }
static bool match_shift(TokenKind k) { return k == TK_SHL || k == TK_SHR; }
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
static BinOp map_bit_or(TokenKind k) { (void)k; return BIN_BITOR; }
static BinOp map_bit_xor(TokenKind k) { (void)k; return BIN_BITXOR; }
static BinOp map_bit_and(TokenKind k) { (void)k; return BIN_BITAND; }
static BinOp map_shift(TokenKind k) {
    return k == TK_SHL ? BIN_SHL : BIN_SHR;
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
static Expr *parse_bit_or(Parser *p, size_t depth);
static Expr *parse_bit_xor(Parser *p, size_t depth);
static Expr *parse_bit_and(Parser *p, size_t depth);
static Expr *parse_shift(Parser *p, size_t depth);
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
    return parse_chain_level(p, depth, parse_bit_or, match_rel, map_rel);
}
static Expr *parse_bit_or(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_bit_xor, match_bit_or, map_bit_or);
}
static Expr *parse_bit_xor(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_bit_and, match_bit_xor,
                             map_bit_xor);
}
static Expr *parse_bit_and(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_shift, match_bit_and, map_bit_and);
}
static Expr *parse_shift(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_additive, match_shift, map_shift);
}
static Expr *parse_additive(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_multiplicative, match_add, map_add);
}
static Expr *parse_multiplicative(Parser *p, size_t depth) {
    return parse_chain_level(p, depth, parse_cast, match_mul, map_mul);
}
static Expr *parse_expression(Parser *p, size_t depth) {
    return parse_or(p, depth);
}

static bool skip_type_tokens(const Parser *p, size_t *ip, size_t count,
                             size_t depth) {
    size_t i = *ip;
    if (depth > 64u || i >= count) {
        return false;
    }
    if (p->tokens->items[i].kind == TK_STAR) {
        i++;
        if (i < count && p->tokens->items[i].kind == TK_KW_MUT) {
            i++;
        }
    } else if (p->tokens->items[i].kind == TK_AMP) {
        i++;
        if (i < count && p->tokens->items[i].kind == TK_KW_MUT) {
            i++;
        }
        if (i >= count) {
            return false;
        }
        if (p->tokens->items[i].kind == TK_LBRACKET) {
            i++;
            if (!skip_type_tokens(p, &i, count, depth + 1u)) {
                return false;
            }
            if (i >= count || p->tokens->items[i].kind != TK_RBRACKET) {
                return false;
            }
            i++;
            *ip = i;
            return true;
        }
    }
    if (i >= count) {
        return false;
    }
    if (p->tokens->items[i].kind == TK_KW_FN) {
        size_t pdepth = 0;
        i++;
        if (i >= count || p->tokens->items[i].kind != TK_LPAREN) {
            return false;
        }
        do {
            TokenKind k = p->tokens->items[i].kind;
            if (k == TK_LPAREN) {
                pdepth++;
            } else if (k == TK_RPAREN) {
                pdepth--;
            } else if (k == TK_EOF) {
                return false;
            }
            i++;
            if (i >= count) {
                return false;
            }
        } while (pdepth > 0);
        if (p->tokens->items[i].kind != TK_ARROW) {
            return false;
        }
        i++;
        if (!skip_type_tokens(p, &i, count, depth + 1u)) {
            return false;
        }
        *ip = i;
        return true;
    }
    if (!is_builtin_type_token(&p->tokens->items[i]) &&
        p->tokens->items[i].kind != TK_IDENT) {
        return false;
    }
    i++;
    while (i < count && p->tokens->items[i].kind == TK_LBRACKET) {
        size_t bdepth = 0;
        while (i < count) {
            TokenKind k = p->tokens->items[i].kind;
            if (k == TK_LBRACKET) {
                bdepth++;
            } else if (k == TK_RBRACKET) {
                bdepth--;
                i++;
                if (bdepth == 0) {
                    break;
                }
                continue;
            } else if (k == TK_EOF) {
                return false;
            }
            i++;
        }
    }
    while (i + 1 < count &&
           p->tokens->items[i].kind == TK_COLONCOLON &&
           p->tokens->items[i + 1].kind == TK_IDENT) {
        i += 2;
    }
    *ip = i;
    return true;
}

static bool is_local_decl_start(const Parser *p) {
    size_t i = p->pos;
    size_t count = p->tokens->count;
    if (!skip_type_tokens(p, &i, count, 0)) {
        return false;
    }
    if (i + 1 >= count) {
        return false;
    }
    if (p->tokens->items[i].kind != TK_IDENT &&
        p->tokens->items[i].kind != TK_KW_FOR &&
        p->tokens->items[i].kind != TK_KW_IMPORT &&
        p->tokens->items[i].kind != TK_KW_LOOP &&
        p->tokens->items[i].kind != TK_KW_DO &&
        p->tokens->items[i].kind != TK_KW_DEFER &&
        p->tokens->items[i].kind != TK_KW_GOTO) {
        return false;
    }
    return p->tokens->items[i + 1].kind == TK_ASSIGN ||
           p->tokens->items[i + 1].kind == TK_LPAREN;
}

static Stmt *parse_block(Parser *p, size_t block_depth, size_t item_depth);
static ConstDecl *parse_const_decl(Parser *p);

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
        fail_ident_expected(p, name_tok, "expected identifier");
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
    s->u.local.drop_flag_slot = UINT32_MAX;
    return s;
}

static Stmt *parse_statement(Parser *p, size_t depth);

static Stmt *parse_throw(Parser *p) {
    const Token *kw = peek(p);
    Expr *value;
    Stmt *s;
    advance(p);
    value = parse_expression(p, 0);
    if (value == NULL) {
        return NULL;
    }
    if (!expect_kind(p, TK_SEMI, "expected ';'", NULL)) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_THROW;
    s->span.offset = kw->span.offset;
    s->span.len = (value->span.offset + value->span.len) - kw->span.offset;
    s->u.throw_s.value = value;
    s->u.throw_s.kw_offset = kw->span.offset;
    return s;
}

static Stmt *parse_try(Parser *p, size_t depth) {
    const Token *kw = peek(p);
    Stmt *body;
    Stmt *catch_body;
    const Token *name_tok;
    Stmt *s;
    advance(p);
    if (peek(p)->kind != TK_LBRACE) {
        fail(p, E0202, peek(p)->span.offset, "expected '{'");
        return NULL;
    }
    body = parse_block(p, p->block_depth + 1, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    if (peek(p)->kind != TK_KW_CATCH) {
        fail(p, E0202, peek(p)->span.offset, "expected 'catch'");
        return NULL;
    }
    advance(p);
    if (!expect_kind(p, TK_LPAREN, "expected '('", NULL)) {
        return NULL;
    }
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected catch binding name");
        return NULL;
    }
    advance(p);
    if (!expect_kind(p, TK_RPAREN, "expected ')'", NULL)) {
        return NULL;
    }
    if (peek(p)->kind != TK_LBRACE) {
        fail(p, E0202, peek(p)->span.offset, "expected '{'");
        return NULL;
    }
    catch_body = parse_block(p, p->block_depth + 1, depth + 1);
    if (catch_body == NULL) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_TRY;
    s->span.offset = kw->span.offset;
    s->span.len = (catch_body->span.offset + catch_body->span.len) -
                  kw->span.offset;
    s->u.try_s.body = body;
    s->u.try_s.catch_name = ident_from_token(p, name_tok);
    s->u.try_s.catch_body = catch_body;
    s->u.try_s.kw_offset = kw->span.offset;
    s->u.try_s.catch_name_offset = name_tok->span.offset;
    s->u.try_s.catch_slot = UINT32_MAX;
    return s;
}

static Stmt *parse_defer(Parser *p, size_t depth) {
    const Token *kw = peek(p);
    Stmt *body;
    Stmt *s;
    advance(p);
    body = parse_statement(p, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_DEFER;
    s->span.offset = kw->span.offset;
    s->span.len = (body->span.offset + body->span.len) - kw->span.offset;
    s->u.defer_s.body = body;
    return s;
}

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
        if (t->kind == TK_KW_CONST) {
            ConstDecl *cd = parse_const_decl(p);
            Stmt *s;
            if (cd == NULL) {
                p->block_depth = old_depth;
                return NULL;
            }
            s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
            memset(s, 0, sizeof(*s));
            s->kind = ST_CONST;
            s->span = cd->span;
            s->u.const_stmt.decl = cd;
            ptrvec_push(p, &items, s);
        } else if (is_local_decl_start(p)) {
            Stmt *s = parse_local_decl(p);
            if (s == NULL) {
                p->block_depth = old_depth;
                return NULL;
            }
            ptrvec_push(p, &items, s);
        } else if (t->kind == TK_KW_DEFER) {
            Stmt *s = parse_defer(p, item_depth);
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

static bool parse_loop_clauses(Parser *p, ContractClause **out,
                               size_t *out_n) {
    ClauseVec clauses = {NULL, 0, 0};
    while (peek(p)->kind == TK_KW_INVARIANT ||
           peek(p)->kind == TK_KW_DECREASES) {
        const Token *ckw = peek(p);
        ContractClause cl;
        Expr *expr;
        const Token *semi;
        memset(&cl, 0, sizeof(cl));
        cl.kind = ckw->kind == TK_KW_INVARIANT ? CONTRACT_INVARIANT
                                               : CONTRACT_DECREASES;
        cl.kw_offset = ckw->span.offset;
        advance(p);
        expr = parse_expression(p, 0);
        if (expr == NULL) {
            return false;
        }
        semi = peek(p);
        if (semi->kind != TK_SEMI) {
            fail(p, E0202, semi->span.offset, "expected ';'");
            return false;
        }
        advance(p);
        cl.expr = expr;
        cl.expr_offset = expr->span.offset;
        cl.span.offset = ckw->span.offset;
        cl.span.len = (semi->span.offset + semi->span.len) -
                      ckw->span.offset;
        clausevec_push(p, &clauses, cl);
    }
    *out = NULL;
    *out_n = 0;
    if (clauses.len > 0) {
        size_t bytes = clauses.len * sizeof(ContractClause);
        ContractClause *copy =
            (ContractClause *)arena_alloc(p->arena, bytes);
        memcpy(copy, clauses.items, bytes);
        *out = copy;
        *out_n = clauses.len;
    }
    return true;
}

static Stmt *parse_while(Parser *p, size_t depth, bool has_label,
                         Ident label) {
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
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    if (!parse_loop_clauses(p, &s->u.while_s.clauses,
                            &s->u.while_s.nclauses)) {
        return NULL;
    }
    body = parse_statement(p, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    s->kind = ST_WHILE;
    s->span.offset = kw->span.offset;
    s->span.len = (body->span.offset + body->span.len) - kw->span.offset;
    s->u.while_s.cond = cond;
    s->u.while_s.body = body;
    s->u.while_s.has_label = has_label;
    s->u.while_s.label = label;
    s->u.while_s.loop_id = p->next_loop_id++;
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
    bool has_label = false;
    Ident label;
    memset(&label, 0, sizeof(label));
    advance(p);
    if (peek(p)->kind == TK_IDENT) {
        label = ident_from_token(p, peek(p));
        has_label = true;
        advance(p);
    }
    semi = peek(p);
    if (semi->kind != TK_SEMI) {
        fail(p, E0202, semi->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->span.offset = kw->span.offset;
    s->span.len = (semi->span.offset + semi->span.len) - kw->span.offset;
    s->u.jump.kw_offset = kw->span.offset;
    s->u.jump.has_label = has_label;
    s->u.jump.label = label;
    s->u.jump.target_loop_id = 0;
    return s;
}

static Stmt *parse_goto(Parser *p) {
    const Token *kw = peek(p);
    const Token *name_tok;
    const Token *semi;
    Stmt *s;
    Ident label;
    advance(p);
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected identifier");
        return NULL;
    }
    label = ident_from_token(p, name_tok);
    advance(p);
    semi = peek(p);
    if (semi->kind != TK_SEMI) {
        fail(p, E0202, semi->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_GOTO;
    s->span.offset = kw->span.offset;
    s->span.len = (semi->span.offset + semi->span.len) - kw->span.offset;
    s->u.goto_s.label = label;
    s->u.goto_s.kw_offset = kw->span.offset;
    return s;
}

static bool expr_is_syntax_lvalue(const Expr *e) {
    switch (e->kind) {
    case EX_VAR:
        return true;
    case EX_FIELD:
        return expr_is_syntax_lvalue(e->u.field.base);
    case EX_INDEX:
        return expr_is_syntax_lvalue(e->u.index.base);
    case EX_UNARY:
        return e->u.unary.op == UNARY_DEREF && e->u.unary.operand != NULL;
    default:
        return false;
    }
}

static bool assign_compound_op(TokenKind k, BinOp *out) {
    switch (k) {
    case TK_PLUS_ASSIGN: *out = BIN_ADD; return true;
    case TK_MINUS_ASSIGN: *out = BIN_SUB; return true;
    case TK_STAR_ASSIGN: *out = BIN_MUL; return true;
    case TK_SLASH_ASSIGN: *out = BIN_DIV; return true;
    case TK_PERCENT_ASSIGN: *out = BIN_MOD; return true;
    case TK_AMP_ASSIGN: *out = BIN_BITAND; return true;
    case TK_PIPE_ASSIGN: *out = BIN_BITOR; return true;
    case TK_CARET_ASSIGN: *out = BIN_BITXOR; return true;
    case TK_SHL_ASSIGN: *out = BIN_SHL; return true;
    case TK_SHR_ASSIGN: *out = BIN_SHR; return true;
    default: return false;
    }
}

static Stmt *parse_expr_or_assign(Parser *p) {
    const Token *start = peek(p);
    Expr *e;
    const Token *t;
    Stmt *s;
    e = parse_expression(p, 0);
    if (e == NULL) {
        return NULL;
    }
    t = peek(p);
    if (t->kind == TK_ASSIGN || assign_compound_op(t->kind, &(BinOp){0})) {
        Expr *rhs;
        const Token *semi;
        const Token *eq_tok = t;
        BinOp compound = BIN_ADD;
        bool is_compound = assign_compound_op(t->kind, &compound);
        if (!expr_is_syntax_lvalue(e)) {
            fail(p, E0202, eq_tok->span.offset, "expected ';'");
            return NULL;
        }
        advance(p);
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
        s->span.offset = start->span.offset;
        s->span.len = (semi->span.offset + semi->span.len) - start->span.offset;
        s->u.assign.target = e;
        s->u.assign.value = rhs;
        s->u.assign.op = compound;
        s->u.assign.op_offset = eq_tok->span.offset;
        s->u.assign.is_compound = is_compound;
        return s;
    }
    if (t->kind != TK_SEMI) {
        fail(p, E0202, t->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_EXPR;
    s->span.offset = start->span.offset;
    s->span.len = (t->span.offset + t->span.len) - start->span.offset;
    s->u.expr_s.expr = e;
    return s;
}

static bool parse_match_pattern(Parser *p, MatchArm *arm) {
    const Token *t = peek(p);
    memset(arm, 0, sizeof(*arm));
    if (t->kind == TK_IDENT) {
        Ident id = ident_from_token(p, t);
        if (id.len == 1 && id.data[0] == '_') {
            arm->pat_kind = PAT_WILDCARD;
            arm->pattern_span = t->span;
            advance(p);
            return true;
        }
        arm->pat_kind = PAT_ENUM;
        arm->pattern_span = t->span;
        arm->enum_name = id;
        arm->enum_span = t->span;
        advance(p);
        if (!expect_kind(p, TK_COLONCOLON, "expected '::'", NULL)) {
            return false;
        }
        t = peek(p);
        if (t->kind != TK_IDENT) {
            fail(p, E0202, t->span.offset, "expected variant name");
            return false;
        }
        arm->variant = ident_from_token(p, t);
        arm->variant_span = t->span;
        advance(p);
        if (peek(p)->kind == TK_LPAREN) {
            PtrVec bind_idents = {NULL, 0, 0};
            const Token *rp;
            advance(p); /* ( */
            t = peek(p);
            if (t->kind == TK_RPAREN) {
                fail(p, E0202, t->span.offset, "expected binding name");
                return false;
            }
            while (true) {
                const Token *bt = peek(p);
                Ident *id_store;
                if (bt->kind != TK_IDENT) {
                    fail(p, E0202, bt->span.offset, "expected binding name");
                    return false;
                }
                advance(p);
                id_store = (Ident *)arena_alloc(p->arena, sizeof(Ident));
                *id_store = ident_from_token(p, bt);
                ptrvec_push(p, &bind_idents, id_store);
                if (peek(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                if (peek(p)->kind == TK_RPAREN) {
                    break;
                }
                fail(p, E0202, peek(p)->span.offset, "expected ',' or ')'");
                return false;
            }
            rp = advance(p);
            arm->rparen_offset = rp->span.offset;
            arm->nbinds = bind_idents.len;
            if (arm->nbinds > 0) {
                size_t bi;
                arm->binds = (Ident *)arena_alloc(
                    p->arena, arm->nbinds * sizeof(Ident));
                for (bi = 0; bi < arm->nbinds; bi++) {
                    arm->binds[bi] = *(Ident *)bind_idents.items[bi];
                }
            }
        }
        return true;
    }
    if (t->kind == TK_KW_TRUE || t->kind == TK_KW_FALSE) {
        arm->pat_kind = PAT_BOOL;
        arm->pattern_span = t->span;
        arm->bool_value = (t->kind == TK_KW_TRUE);
        advance(p);
        return true;
    }
    if (t->kind == TK_INT) {
        arm->pat_kind = PAT_INT;
        arm->pattern_span = t->span;
        arm->int_neg = false;
        arm->int_mag = t->int_value;
        advance(p);
        return true;
    }
    if (t->kind == TK_MINUS) {
        const Token *num;
        advance(p);
        num = peek(p);
        if (num->kind != TK_INT) {
            fail(p, E0202, num->span.offset,
                 "expected integer literal pattern");
            return false;
        }
        arm->pat_kind = PAT_INT;
        arm->pattern_span = t->span;
        arm->int_neg = true;
        arm->int_mag = num->int_value;
        advance(p);
        return true;
    }
    fail(p, E0201, t->span.offset, "expected match arm");
    return false;
}

static bool parse_match_guard(Parser *p, MatchArm *arm, size_t expr_depth) {
    if (peek(p)->kind != TK_KW_IF) {
        return true;
    }
    {
        const Token *if_tok = advance(p);
        arm->guard_if_offset = if_tok->span.offset;
    }
    arm->guard = parse_expression(p, expr_depth);
    return arm->guard != NULL;
}

static Stmt *parse_match(Parser *p, size_t depth) {
    const Token *kw = peek(p);
    Expr *scrutinee;
    ArmVec arms = {NULL, 0, 0};
    const Token *rb = NULL;
    Stmt *s;
    advance(p); /* match */
    if (!expect_kind(p, TK_LPAREN, "expected '('", NULL)) {
        return NULL;
    }
    scrutinee = parse_expression(p, 0);
    if (scrutinee == NULL) {
        return NULL;
    }
    if (!expect_kind(p, TK_RPAREN, "expected ')'", NULL)) {
        return NULL;
    }
    if (!expect_kind(p, TK_LBRACE, "expected '{'", NULL)) {
        return NULL;
    }
    while (true) {
        const Token *t = peek(p);
        MatchArm arm;
        if (t->kind == TK_RBRACE) {
            rb = t;
            advance(p);
            break;
        }
        if (t->kind == TK_EOF) {
            fail(p, E0202, t->span.offset, "expected '}'");
            return NULL;
        }
        if (!parse_match_pattern(p, &arm)) {
            return NULL;
        }
        if (!parse_match_guard(p, &arm, 0)) {
            return NULL;
        }
        if (!expect_kind(p, TK_FATARROW, "expected '=>'", NULL)) {
            return NULL;
        }
        arm.body = parse_statement(p, depth + 1);
        if (arm.body == NULL) {
            return NULL;
        }
        armvec_push(p, &arms, arm);
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = ST_MATCH;
    s->span.offset = kw->span.offset;
    s->span.len = (rb->span.offset + rb->span.len) - kw->span.offset;
    s->u.match_s.scrutinee = scrutinee;
    s->u.match_s.arms = arms.items;
    s->u.match_s.narms = arms.len;
    s->u.match_s.kw_offset = kw->span.offset;
    s->u.match_s.rbrace_offset = rb->span.offset;
    s->u.match_s.scrutinee_slot = 0;
    s->u.match_s.scrutinee_is_temp = false;
    return s;
}

static Expr *parse_match_expr(Parser *p, size_t depth) {
    const Token *kw = peek(p);
    Expr *scrutinee;
    ArmVec arms = {NULL, 0, 0};
    const Token *rb = NULL;
    Expr *e;
    if (depth + 1 > AEGIR_MAX_EXPR_DEPTH) {
        fail(p, E0205, kw->span.offset, "expression nesting limit exceeded");
        return NULL;
    }
    advance(p); /* match */
    if (!expect_kind(p, TK_LPAREN, "expected '('", NULL)) {
        return NULL;
    }
    scrutinee = parse_expression(p, depth + 1);
    if (scrutinee == NULL) {
        return NULL;
    }
    if (!expect_kind(p, TK_RPAREN, "expected ')'", NULL)) {
        return NULL;
    }
    if (!expect_kind(p, TK_LBRACE, "expected '{'", NULL)) {
        return NULL;
    }
    if (peek(p)->kind != TK_RBRACE) {
        while (true) {
            MatchArm arm;
            if (!parse_match_pattern(p, &arm)) {
                return NULL;
            }
            if (!parse_match_guard(p, &arm, depth + 1)) {
                return NULL;
            }
            if (!expect_kind(p, TK_FATARROW, "expected '=>'", NULL)) {
                return NULL;
            }
            arm.value = parse_expression(p, depth + 1);
            if (arm.value == NULL) {
                return NULL;
            }
            armvec_push(p, &arms, arm);
            if (peek(p)->kind == TK_COMMA) {
                advance(p);
                if (peek(p)->kind == TK_RBRACE) {
                    fail(p, E0202, peek(p)->span.offset,
                         "expected match arm");
                    return NULL;
                }
                continue;
            }
            if (peek(p)->kind == TK_RBRACE) {
                break;
            }
            fail(p, E0202, peek(p)->span.offset,
                 "expected ',' or '}'");
            return NULL;
        }
    }
    rb = peek(p);
    if (rb->kind != TK_RBRACE) {
        fail(p, E0202, rb->span.offset, "expected '}'");
        return NULL;
    }
    advance(p);
    e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    memset(e, 0, sizeof(*e));
    e->kind = EX_MATCH;
    e->span.offset = kw->span.offset;
    e->span.len = (rb->span.offset + rb->span.len) - kw->span.offset;
    e->u.match_e.scrutinee = scrutinee;
    e->u.match_e.arms = arms.items;
    e->u.match_e.narms = arms.len;
    e->u.match_e.kw_offset = kw->span.offset;
    e->u.match_e.rbrace_offset = rb->span.offset;
    e->u.match_e.scrutinee_slot = 0;
    e->u.match_e.scrutinee_is_temp = false;
    return e;
}

static bool parse_bound_list(Parser *p, TraitBoundRef **out_bounds,
                             size_t *out_n) {
    TraitBoundRef bounds[16];
    size_t n = 0;
    *out_bounds = NULL;
    *out_n = 0;
    while (true) {
        const Token *t = peek(p);
        if (t->kind != TK_IDENT) {
            fail(p, E0202, t->span.offset, "expected trait name");
            return false;
        }
        if (n == sizeof(bounds) / sizeof(bounds[0])) {
            fail(p, E0205, t->span.offset, "too many trait bounds (max 16)");
            return false;
        }
        memset(&bounds[n], 0, sizeof(bounds[n]));
        bounds[n].name = ident_from_token(p, t);
        bounds[n].offset = t->span.offset;
        advance(p);
        if (peek(p)->kind == TK_LBRACKET) {
            if (!parse_type_args(p, &bounds[n].type_args,
                                 &bounds[n].ntype_args, 0)) {
                return false;
            }
        }
        n++;
        if (peek(p)->kind == TK_PLUS) {
            advance(p);
            continue;
        }
        break;
    }
    if (n > 0) {
        size_t bytes = n * sizeof(TraitBoundRef);
        TraitBoundRef *copy = (TraitBoundRef *)arena_alloc(p->arena, bytes);
        memcpy(copy, bounds, bytes);
        *out_bounds = copy;
        *out_n = n;
    }
    return true;
}

static bool parse_generic_param_decl(Parser *p, GenericParamDecl **out_params,
                                     size_t *out_n) {
    GenericParamDecl params[AEGIR_MAX_GENERIC_PARAMS];
    size_t n = 0;
    *out_params = NULL;
    *out_n = 0;
    if (peek(p)->kind != TK_LBRACKET) {
        return true;
    }
    advance(p);
    if (peek(p)->kind == TK_RBRACKET) {
        fail(p, E0202, peek(p)->span.offset, "expected type parameter");
        return false;
    }
    while (true) {
        const Token *t = peek(p);
        GenericParamDecl gp;
        if (t->kind != TK_IDENT) {
            fail(p, E0202, t->span.offset, "expected type parameter name");
            return false;
        }
        if (n == AEGIR_MAX_GENERIC_PARAMS) {
            fail(p, E0205, t->span.offset, "too many type parameters (max 8)");
            return false;
        }
        {
            Ident cand = ident_from_token(p, t);
            size_t qi;
            for (qi = 0; qi < n; qi++) {
                if (params[qi].name.len == cand.len &&
                    memcmp(params[qi].name.data, cand.data, cand.len) == 0) {
                    fail(p, E0302, t->span.offset,
                         "duplicate type parameter");
                    return false;
                }
            }
        }
        memset(&gp, 0, sizeof(gp));
        gp.name = ident_from_token(p, t);
        advance(p);
        if (peek(p)->kind == TK_LBRACKET) {
            size_t arity = 0;
            advance(p);
            if (peek(p)->kind == TK_RBRACKET) {
                fail(p, E0422, peek(p)->span.offset,
                     "higher-kinded parameter requires at least one '_' hole");
                return false;
            }
            while (true) {
                const Token *hole = peek(p);
                Ident hid = ident_from_token(p, hole);
                if (hole->kind != TK_IDENT || hid.len != 1u ||
                    hid.data[0] != '_') {
                    fail(p, E0422, hole->span.offset,
                         "expected '_' kind hole");
                    return false;
                }
                if (arity == AEGIR_MAX_GENERIC_PARAMS) {
                    fail(p, E0205, hole->span.offset,
                         "too many kind holes (max 8)");
                    return false;
                }
                arity++;
                advance(p);
                if (peek(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                if (peek(p)->kind == TK_RBRACKET) {
                    break;
                }
                fail(p, E0202, peek(p)->span.offset,
                     "expected ',' or ']'");
                return false;
            }
            advance(p);
            gp.kind_arity = (uint8_t)arity;
        }
        if (peek(p)->kind == TK_COLON) {
            advance(p);
            if (!parse_bound_list(p, &gp.bounds, &gp.nbounds)) {
                return false;
            }
        }
        params[n++] = gp;
        if (peek(p)->kind == TK_COMMA) {
            advance(p);
            continue;
        }
        if (peek(p)->kind == TK_RBRACKET) {
            break;
        }
        fail(p, E0202, peek(p)->span.offset, "expected ',' or ']'");
        return false;
    }
    advance(p);
    if (n > 0) {
        size_t bytes = n * sizeof(GenericParamDecl);
        GenericParamDecl *copy =
            (GenericParamDecl *)arena_alloc(p->arena, bytes);
        memcpy(copy, params, bytes);
        *out_params = copy;
        *out_n = n;
    }
    return true;
}

static Stmt *parse_for(Parser *p, size_t depth, bool has_label,
                       Ident label) {
    const Token *kw = peek(p);
    Stmt *init = NULL;
    Expr *cond;
    Stmt *step = NULL;
    Stmt *body;
    Stmt *s;
    advance(p);
    if (!expect_kind(p, TK_LPAREN, "expected '('", NULL)) {
        return NULL;
    }
    if (peek(p)->kind != TK_SEMI) {
        if (!is_local_decl_start(p)) {
            fail(p, E0202, peek(p)->span.offset,
                 "expected local declaration in for initializer");
            return NULL;
        }
        init = parse_local_decl(p);
        if (init == NULL) {
            return NULL;
        }
    } else {
        advance(p);
    }
    cond = parse_expression(p, 0);
    if (cond == NULL) {
        return NULL;
    }
    if (!expect_kind(p, TK_SEMI, "expected ';'", NULL)) {
        return NULL;
    }
    if (peek(p)->kind != TK_RPAREN) {
        const Token *st_start = peek(p);
        Expr *e = parse_expression(p, 0);
        if (e == NULL) {
            return NULL;
        }
        if (peek(p)->kind == TK_ASSIGN ||
            assign_compound_op(peek(p)->kind, &(BinOp){0})) {
            Expr *rhs;
            size_t end_off;
            BinOp compound = BIN_ADD;
            bool is_compound = assign_compound_op(peek(p)->kind, &compound);
            size_t op_offset = peek(p)->span.offset;
            advance(p);
            rhs = parse_expression(p, 0);
            if (rhs == NULL) {
                return NULL;
            }
            if (!expr_is_syntax_lvalue(e)) {
                fail(p, E0202, st_start->span.offset,
                     "expected assignment target in for step");
                return NULL;
            }
            end_off = rhs->span.offset + rhs->span.len;
            step = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
            memset(step, 0, sizeof(*step));
            step->kind = ST_ASSIGN;
            step->span.offset = st_start->span.offset;
            step->span.len = end_off - st_start->span.offset;
            step->u.assign.target = e;
            step->u.assign.value = rhs;
            step->u.assign.op = compound;
            step->u.assign.op_offset = op_offset;
            step->u.assign.is_compound = is_compound;
        } else {
            step = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
            memset(step, 0, sizeof(*step));
            step->kind = ST_EXPR;
            step->span.offset = st_start->span.offset;
            step->span.len = (e->span.offset + e->span.len) -
                             st_start->span.offset;
            step->u.expr_s.expr = e;
        }
    }
    if (!expect_kind(p, TK_RPAREN, "expected ')'", NULL)) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    if (!parse_loop_clauses(p, &s->u.for_s.clauses,
                            &s->u.for_s.nclauses)) {
        return NULL;
    }
    body = parse_statement(p, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    s->kind = ST_FOR;
    s->span.offset = kw->span.offset;
    s->span.len = (body->span.offset + body->span.len) - kw->span.offset;
    s->u.for_s.init = init;
    s->u.for_s.cond = cond;
    s->u.for_s.step = step;
    s->u.for_s.body = body;
    s->u.for_s.kw_offset = kw->span.offset;
    s->u.for_s.has_label = has_label;
    s->u.for_s.label = label;
    s->u.for_s.loop_id = p->next_loop_id++;
    return s;
}

static Stmt *parse_loop(Parser *p, size_t depth, bool has_label,
                        Ident label) {
    const Token *kw = peek(p);
    Stmt *body;
    Stmt *s;
    advance(p);
    if (peek(p)->kind == TK_KW_INVARIANT ||
        peek(p)->kind == TK_KW_DECREASES) {
        fail(p, E0355, peek(p)->span.offset,
             "contracts are not supported on loop statements; use a while or for loop");
        return NULL;
    }
    body = parse_statement(p, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_LOOP;
    s->span.offset = kw->span.offset;
    s->span.len = (body->span.offset + body->span.len) - kw->span.offset;
    s->u.loop_s.body = body;
    s->u.loop_s.has_label = has_label;
    s->u.loop_s.label = label;
    s->u.loop_s.loop_id = p->next_loop_id++;
    return s;
}

static Stmt *parse_do(Parser *p, size_t depth, bool has_label, Ident label) {
    const Token *kw = peek(p);
    Stmt *body;
    Expr *cond;
    const Token *semi;
    Stmt *s;
    advance(p);
    if (peek(p)->kind == TK_KW_INVARIANT ||
        peek(p)->kind == TK_KW_DECREASES) {
        fail(p, E0355, peek(p)->span.offset,
             "contracts are not supported on do-while statements; use a while or for loop");
        return NULL;
    }
    body = parse_block(p, p->block_depth + 1, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    if (!expect_kind(p, TK_KW_WHILE, "expected 'while'", NULL)) {
        return NULL;
    }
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
    if (peek(p)->kind == TK_KW_INVARIANT ||
        peek(p)->kind == TK_KW_DECREASES) {
        fail(p, E0355, peek(p)->span.offset,
             "contracts are not supported on do-while statements; use a while or for loop");
        return NULL;
    }
    semi = peek(p);
    if (semi->kind != TK_SEMI) {
        fail(p, E0202, semi->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_DO_WHILE;
    s->span.offset = kw->span.offset;
    s->span.len = (semi->span.offset + semi->span.len) - kw->span.offset;
    s->u.do_s.body = body;
    s->u.do_s.cond = cond;
    s->u.do_s.has_label = has_label;
    s->u.do_s.label = label;
    s->u.do_s.loop_id = p->next_loop_id++;
    return s;
}

static Stmt *parse_unchecked(Parser *p, size_t depth) {
    const Token *kw = advance(p);
    const Token *proof = peek(p);
    Stmt *body;
    Stmt *s;
    if (proof->kind != TK_STRING) {
        fail(p, E0202, proof->span.offset,
             "expected invariant/proof string literal after unchecked");
        return NULL;
    }
    advance(p);
    body = parse_block(p, p->block_depth + 1, depth + 1);
    if (body == NULL) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_UNCHECKED;
    s->span.offset = kw->span.offset;
    s->span.len = (body->span.offset + body->span.len) - kw->span.offset;
    s->u.unchecked_s.proof = proof->str_data;
    s->u.unchecked_s.proof_len = proof->str_len;
    s->u.unchecked_s.kw_offset = kw->span.offset;
    s->u.unchecked_s.proof_offset = proof->span.offset;
    s->u.unchecked_s.body = body;
    return s;
}

static Stmt *parse_scope(Parser *p, size_t depth) {
    const Token *kw = advance(p);
    Stmt *body = parse_block(p, p->block_depth + 1, depth + 1);
    Stmt *s;
    if (body == NULL) {
        return NULL;
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_SCOPE;
    s->span.offset = kw->span.offset;
    s->span.len = (body->span.offset + body->span.len) - kw->span.offset;
    s->u.scope_s.body = body;
    return s;
}

typedef struct SelectArmVec {
    SelectArm *items;
    size_t len;
    size_t cap;
} SelectArmVec;

static void selectarmvec_push(Parser *p, SelectArmVec *v, SelectArm arm) {
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 4 : v->cap * 2;
        v->items = (SelectArm *)arena_grow(p->arena, v->items, v->len,
                                           new_cap, sizeof(SelectArm));
        v->cap = new_cap;
    }
    v->items[v->len++] = arm;
}

static Stmt *parse_select(Parser *p, size_t depth) {
    const Token *kw = advance(p);
    SelectArmVec arms = {NULL, 0, 0};
    const Token *rb = NULL;
    Stmt *s;
    if (!expect_kind(p, TK_LBRACE, "expected '{'", NULL)) {
        return NULL;
    }
    while (true) {
        const Token *t = peek(p);
        SelectArm arm;
        if (t->kind == TK_RBRACE) {
            rb = t;
            advance(p);
            break;
        }
        if (t->kind == TK_EOF) {
            fail(p, E0202, t->span.offset, "expected '}'");
            return NULL;
        }
        memset(&arm, 0, sizeof(arm));
        arm.span = t->span;
        arm.action = parse_expression(p, 0);
        if (arm.action == NULL) {
            return NULL;
        }
        if (!expect_kind(p, TK_FATARROW, "expected '=>'", NULL)) {
            return NULL;
        }
        arm.body = parse_statement(p, depth + 1);
        if (arm.body == NULL) {
            return NULL;
        }
        arm.span.len = (arm.body->span.offset + arm.body->span.len) -
                       arm.span.offset;
        selectarmvec_push(p, &arms, arm);
        if (peek(p)->kind == TK_COMMA) {
            advance(p);
        }
    }
    s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    memset(s, 0, sizeof(*s));
    s->kind = ST_SELECT;
    s->span.offset = kw->span.offset;
    s->span.len = (rb->span.offset + rb->span.len) - kw->span.offset;
    s->u.select_s.arms = arms.items;
    s->u.select_s.narms = arms.len;
    s->u.select_s.kw_offset = kw->span.offset;
    s->u.select_s.rbrace_offset = rb->span.offset;
    s->u.select_s.index_slot = 0;
    return s;
}

static Stmt *parse_statement(Parser *p, size_t depth) {
    const Token *t = peek(p);
    Stmt *s;
    if (depth > AEGIR_MAX_STMT_DEPTH) {
        fail(p, E0205, t->span.offset, "statement nesting limit exceeded");
        return NULL;
    }
    if (is_local_decl_start(p) || t->kind == TK_KW_STRUCT ||
        t->kind == TK_KW_ENUM || t->kind == TK_KW_EXTERN ||
        t->kind == TK_KW_CONST || t->kind == TK_KW_GLOBAL ||
        t->kind == TK_KW_TRAIT || t->kind == TK_KW_IMPL ||
        t->kind == TK_KW_PUB) {
        fail(p, E0204, t->span.offset, "declaration not allowed here");
        return NULL;
    }
    if (t->kind == TK_KW_DEFER) {
        fail(p, E0357, t->span.offset,
             "defer statement is only allowed directly in a block");
        return NULL;
    }
    if (t->kind == TK_IDENT && peek_at(p, 1)->kind == TK_COLON) {
        Ident label = ident_from_token(p, t);
        size_t label_off = t->span.offset;
        advance(p);
        advance(p);
        switch (peek(p)->kind) {
        case TK_KW_WHILE:
            return parse_while(p, depth, true, label);
        case TK_KW_FOR:
            return parse_for(p, depth, true, label);
        case TK_KW_LOOP:
            return parse_loop(p, depth, true, label);
        case TK_KW_DO:
            return parse_do(p, depth, true, label);
        default: {
            Stmt *body = parse_statement(p, depth + 1);
            Stmt *labeled;
            if (body == NULL) {
                return NULL;
            }
            labeled = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
            memset(labeled, 0, sizeof(*labeled));
            labeled->kind = ST_LABEL;
            labeled->span.offset = label_off;
            labeled->span.len =
                (body->span.offset + body->span.len) - label_off;
            labeled->u.label_s.label = label;
            labeled->u.label_s.body = body;
            return labeled;
        }
        }
    }
    switch (t->kind) {
    case TK_LBRACE:
        return parse_block(p, p->block_depth + 1, depth + 1);
    case TK_KW_IF:
        return parse_if(p, depth);
    case TK_KW_WHILE:
        return parse_while(p, depth, false, (Ident){0});
    case TK_KW_FOR:
        return parse_for(p, depth, false, (Ident){0});
    case TK_KW_LOOP:
        return parse_loop(p, depth, false, (Ident){0});
    case TK_KW_DO:
        return parse_do(p, depth, false, (Ident){0});
    case TK_KW_RETURN:
        return parse_return(p);
    case TK_KW_BREAK:
        return parse_jump(p, ST_BREAK);
    case TK_KW_CONTINUE:
        return parse_jump(p, ST_CONTINUE);
    case TK_KW_GOTO:
        return parse_goto(p);
    case TK_KW_MATCH:
        return parse_match(p, depth);
    case TK_KW_UNCHECKED:
        return parse_unchecked(p, depth);
    case TK_KW_THROW:
        return parse_throw(p);
    case TK_KW_TRY:
        return parse_try(p, depth);
    case TK_KW_SCOPE:
        return parse_scope(p, depth);
    case TK_KW_SELECT:
        return parse_select(p, depth);
    case TK_SEMI:
        advance(p);
        s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
        s->kind = ST_EMPTY;
        s->span = t->span;
        return s;
    default:
        if (is_expr_start_token(t)) {
            return parse_expr_or_assign(p);
        }
        fail(p, E0201, t->span.offset, "expected statement");
        return NULL;
    }
}

static bool parse_param(Parser *p, Param *out) {
    const Token *name_tok;
    memset(out, 0, sizeof(*out));
    if (!parse_type(p, &out->type)) {
        return false;
    }
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected identifier");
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
    GenericParamDecl *gparams = NULL;
    size_t ngparams = 0;

    if (!parse_type(p, &ret)) {
        return NULL;
    }
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected identifier");
        return NULL;
    }
    advance(p);
    if (!parse_generic_param_decl(p, &gparams, &ngparams)) {
        return NULL;
    }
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
    {
        ClauseVec clauses = {NULL, 0, 0};
        while (peek(p)->kind == TK_KW_REQUIRES ||
               peek(p)->kind == TK_KW_ENSURES) {
            const Token *ckw = peek(p);
            ContractClause cl;
            Expr *expr;
            const Token *semi;
            memset(&cl, 0, sizeof(cl));
            cl.kind = ckw->kind == TK_KW_REQUIRES ? CONTRACT_REQUIRES
                                                  : CONTRACT_ENSURES;
            cl.kw_offset = ckw->span.offset;
            advance(p);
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
            cl.expr = expr;
            cl.expr_offset = expr->span.offset;
            cl.span.offset = ckw->span.offset;
            cl.span.len = (semi->span.offset + semi->span.len) -
                          ckw->span.offset;
            clausevec_push(p, &clauses, cl);
        }
        t = peek(p);
        if (t->kind == TK_SEMI) {
            advance(p);
            body = NULL;
            fn = (FunctionDecl *)arena_alloc(p->arena, sizeof(FunctionDecl));
            memset(fn, 0, sizeof(*fn));
            fn->is_prototype = true;
        } else {
            if (t->kind != TK_LBRACE) {
                fail(p, E0202, t->span.offset, "expected '{' or ';'");
                return NULL;
            }
            body = parse_block(p, 1, 1);
            if (body == NULL) {
                return NULL;
            }
            fn = (FunctionDecl *)arena_alloc(p->arena, sizeof(FunctionDecl));
            memset(fn, 0, sizeof(*fn));
        }
        if (clauses.len > 0) {
            size_t bytes = clauses.len * sizeof(ContractClause);
            ContractClause *copy =
                (ContractClause *)arena_alloc(p->arena, bytes);
            memcpy(copy, clauses.items, bytes);
            fn->clauses = copy;
            fn->nclauses = clauses.len;
        }
        fn->result_slot = UINT32_MAX;
    }
    fn->ret_type = ret;
    fn->name = ident_from_token(p, name_tok);
    fn->orig_name = fn->name;
    fn->name_offset = name_tok->span.offset;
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
    fn->ret_type_id = TID_INVALID;
    fn->result_slot = UINT32_MAX;
    fn->old_slots = NULL;
    fn->uses_result = false;
    fn->type_params = gparams;
    fn->ntype_params = ngparams;
    fn->is_template = ngparams > 0;
    return fn;
}

static FunctionDecl *parse_extern(Parser *p) {
    const Token *kw = peek(p);
    const Token *abi;
    TypeRef ret;
    const Token *name_tok;
    const Token *t;
    Param params_buf[AEGIR_MAX_PARAMS];
    size_t nparams = 0;
    FunctionDecl *fn;

    advance(p); /* extern */
    abi = peek(p);
    if (abi->kind != TK_STRING) {
        fail(p, E0202, abi->span.offset, "expected C ABI string literal");
        return NULL;
    }
    advance(p);
    if (!parse_type(p, &ret)) {
        return NULL;
    }
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected identifier");
        return NULL;
    }
    advance(p);
    if (peek(p)->kind == TK_LBRACKET) {
        fail(p, E0202, peek(p)->span.offset,
             "generic extern declarations are not allowed");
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
    {
        Stmt *export_body = NULL;
        bool is_export = false;
        if (peek(p)->kind == TK_LBRACE) {
            export_body = parse_block(p, 1, 1);
            if (export_body == NULL) {
                return NULL;
            }
            is_export = true;
        } else if (!expect_kind(p, TK_SEMI, "expected ';'", NULL)) {
            return NULL;
        }
        fn = (FunctionDecl *)arena_alloc(p->arena, sizeof(FunctionDecl));
        memset(fn, 0, sizeof(*fn));
        fn->ret_type = ret;
        fn->name = ident_from_token(p, name_tok);
        fn->name_offset = name_tok->span.offset;
        fn->nparams = nparams;
        if (nparams > 0) {
            size_t bytes = nparams * sizeof(Param);
            Param *copy = (Param *)arena_alloc(p->arena, bytes);
            memcpy(copy, params_buf, bytes);
            fn->params = copy;
        }
        fn->body = export_body;
        fn->is_export = is_export;
        fn->is_extern = !is_export;
    }
    fn->abi_data = abi->str_data;
    fn->abi_len = abi->str_len;
    fn->abi_offset = abi->span.offset;
    fn->local_types = NULL;
    fn->local_count = 0;
    fn->index = 0;
    fn->ret_type_id = TID_INVALID;
    fn->result_slot = UINT32_MAX;
    fn->clauses = NULL;
    fn->nclauses = 0;
    fn->old_slots = NULL;
    fn->uses_result = false;
    (void)kw;
    return fn;
}

static FunctionDecl *parse_drop(Parser *p) {
    const Token *kw = advance(p); /* drop */
    const Token *type_tok;
    Ident tname;
    Stmt *body;
    FunctionDecl *fn;
    TypeRef ret;
    TypeRef self_ty;
    Param *params;
    Ident synth_name;
    GenericParamDecl *gparams = NULL;
    size_t ngparams = 0;
    TypeRef *targs = NULL;
    size_t ntargs = 0;
    if (!parse_generic_param_decl(p, &gparams, &ngparams)) {
        return NULL;
    }
    type_tok = peek(p);
    if (type_tok->kind != TK_IDENT) {
        fail_ident_expected(p, type_tok, "expected type name after drop");
        return NULL;
    }
    advance(p);
    tname = ident_from_token(p, type_tok);
    if (peek(p)->kind == TK_LBRACKET) {
        if (!parse_type_args(p, &targs, &ntargs, 0)) {
            return NULL;
        }
    }
    if (peek(p)->kind != TK_LBRACE) {
        fail(p, E0202, peek(p)->span.offset, "expected '{'");
        return NULL;
    }
    body = parse_block(p, 1, 1);
    if (body == NULL) {
        return NULL;
    }
    fn = (FunctionDecl *)arena_alloc(p->arena, sizeof(FunctionDecl));
    memset(fn, 0, sizeof(*fn));
    /* Synthetic internal name: drop$<Type> (cannot be spelled in source). */
    synth_name.len = tname.len + 5u;
    {
        char *nb = (char *)arena_alloc(p->arena, synth_name.len);
        memcpy(nb, "drop$", 5u);
        memcpy(nb + 5u, tname.data, tname.len);
        synth_name.data = nb;
        synth_name.offset = type_tok->span.offset;
    }
    memset(&ret, 0, sizeof(ret));
    ret.builtin = TY_VOID;
    ret.is_named = false;
    ret.span = type_tok->span;
    ret.base_span = type_tok->span;
    ret.resolved = TID_INVALID;
    memset(&self_ty, 0, sizeof(self_ty));
    self_ty.is_named = true;
    self_ty.name = tname;
    self_ty.span = type_tok->span;
    self_ty.base_span = type_tok->span;
    self_ty.type_args = targs;
    self_ty.ntype_args = ntargs;
    self_ty.resolved = TID_INVALID;
    params = (Param *)arena_alloc(p->arena, sizeof(Param));
    memset(&params[0], 0, sizeof(params[0]));
    params[0].type = self_ty;
    {
        static const char self_name[] = "self";
        params[0].name.data = self_name;
        params[0].name.len = 4u;
        params[0].name.offset = type_tok->span.offset;
    }
    fn->ret_type = ret;
    fn->name = synth_name;
    fn->name_offset = type_tok->span.offset;
    fn->params = params;
    fn->nparams = 1u;
    fn->body = body;
    fn->is_drop = true;
    fn->drop_type_name = tname;
    fn->drop_type_offset = type_tok->span.offset;
    fn->result_slot = UINT32_MAX;
    fn->ret_type_id = TID_INVALID;
    fn->index = 0;
    fn->type_params = gparams;
    fn->ntype_params = ngparams;
    fn->is_template = ngparams > 0;
    (void)kw;
    return fn;
}

static ConstDecl *parse_const_decl(Parser *p) {
    const Token *kw = advance(p); /* const */
    const Token *name_tok = peek(p);
    const Token *end;
    ConstDecl *cd;
    TypeRef tr;
    Expr *init;
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected constant name");
        return NULL;
    }
    advance(p);
    if (!expect_kind(p, TK_COLON, "expected ':'", NULL)) {
        return NULL;
    }
    if (!parse_type(p, &tr)) {
        return NULL;
    }
    if (!expect_kind(p, TK_ASSIGN, "expected '='", NULL)) {
        return NULL;
    }
    init = parse_expression(p, 0);
    if (init == NULL) {
        return NULL;
    }
    end = peek(p);
    if (end->kind != TK_SEMI) {
        fail(p, E0202, end->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    cd = (ConstDecl *)arena_alloc(p->arena, sizeof(ConstDecl));
    memset(cd, 0, sizeof(*cd));
    cd->name = ident_from_token(p, name_tok);
    cd->name_offset = name_tok->span.offset;
    cd->kw_offset = kw->span.offset;
    cd->span.offset = kw->span.offset;
    cd->span.len = (end->span.offset + end->span.len) - kw->span.offset;
    cd->type = tr;
    cd->init = init;
    cd->type_id = TID_INVALID;
    cd->eval_state = 0;
    return cd;
}

static GlobalDecl *parse_global_decl(Parser *p) {
    const Token *kw = advance(p); /* global */
    const Token *name_tok = peek(p);
    const Token *end;
    GlobalDecl *gd;
    TypeRef tr;
    Expr *init;
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected global variable name");
        return NULL;
    }
    advance(p);
    if (!expect_kind(p, TK_COLON, "expected ':'", NULL)) {
        return NULL;
    }
    if (!parse_type(p, &tr)) {
        return NULL;
    }
    if (!expect_kind(p, TK_ASSIGN, "expected '='", NULL)) {
        return NULL;
    }
    init = parse_expression(p, 0);
    if (init == NULL) {
        return NULL;
    }
    end = peek(p);
    if (end->kind != TK_SEMI) {
        fail(p, E0202, end->span.offset, "expected ';'");
        return NULL;
    }
    advance(p);
    gd = (GlobalDecl *)arena_alloc(p->arena, sizeof(GlobalDecl));
    memset(gd, 0, sizeof(*gd));
    gd->name = ident_from_token(p, name_tok);
    gd->name_offset = name_tok->span.offset;
    gd->kw_offset = kw->span.offset;
    gd->span.offset = kw->span.offset;
    gd->span.len = (end->span.offset + end->span.len) - kw->span.offset;
    gd->type = tr;
    gd->init = init;
    gd->type_id = TID_INVALID;
    return gd;
}

static StructDecl *parse_struct(Parser *p) {
    const Token *kw = peek(p);
    const Token *name_tok;
    const Token *lb;
    const Token *rb;
    FieldDeclVec fields = {NULL, 0, 0};
    StructDecl *sd;
    GenericParamDecl *gparams = NULL;
    size_t ngparams = 0;
    (void)kw;
    advance(p); /* struct */
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected type name");
        return NULL;
    }
    advance(p);
    if (!parse_generic_param_decl(p, &gparams, &ngparams)) {
        return NULL;
    }
    lb = peek(p);
    if (!expect_kind(p, TK_LBRACE, "expected '{'", NULL)) {
        return NULL;
    }
    (void)lb;
    while (peek(p)->kind != TK_RBRACE) {
        const Token *t = peek(p);
        FieldDecl fd;
        if (t->kind == TK_EOF) {
            fail(p, E0202, t->span.offset, "expected '}'");
            return NULL;
        }
        if (fields.len == AEGIR_MAX_STRUCT_FIELDS) {
            fail(p, E0205, t->span.offset, "too many struct fields (max 16)");
            return NULL;
        }
        if (!parse_type(p, &fd.type)) {
            return NULL;
        }
        t = peek(p);
        if (t->kind != TK_IDENT) {
            fail_ident_expected(p, t, "expected field name");
            return NULL;
        }
        advance(p);
        fd.name = ident_from_token(p, t);
        if (!expect_kind(p, TK_SEMI, "expected ';'", NULL)) {
            return NULL;
        }
        fielddeclvec_push(p, &fields, fd);
    }
    if (fields.len == 0) {
        fail(p, E0202, peek(p)->span.offset, "expected field declaration");
        return NULL;
    }
    rb = advance(p); /* } */
    (void)rb;
    sd = (StructDecl *)arena_alloc(p->arena, sizeof(StructDecl));
    memset(sd, 0, sizeof(*sd));
    sd->name = ident_from_token(p, name_tok);
    sd->name_offset = name_tok->span.offset;
    sd->nfields = fields.len;
    if (fields.len > 0) {
        size_t bytes = fields.len * sizeof(FieldDecl);
        FieldDecl *copy = (FieldDecl *)arena_alloc(p->arena, bytes);
        memcpy(copy, fields.items, bytes);
        sd->fields = copy;
    }
    sd->type_id = TID_INVALID;
    sd->type_params = gparams;
    sd->ntype_params = ngparams;
    return sd;
}

static EnumDecl *parse_enum(Parser *p) {
    const Token *name_tok;
    VariantDeclVec variants = {NULL, 0, 0};
    EnumDecl *ed;
    GenericParamDecl *gparams = NULL;
    size_t ngparams = 0;
    advance(p); /* enum */
    name_tok = peek(p);
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected type name");
        return NULL;
    }
    advance(p);
    if (!parse_generic_param_decl(p, &gparams, &ngparams)) {
        return NULL;
    }
    if (!expect_kind(p, TK_LBRACE, "expected '{'", NULL)) {
        return NULL;
    }
    while (peek(p)->kind != TK_RBRACE) {
        const Token *t = peek(p);
        VariantDecl vd;
        if (t->kind == TK_EOF) {
            fail(p, E0202, t->span.offset, "expected '}'");
            return NULL;
        }
        if (t->kind != TK_IDENT) {
            fail(p, E0201, t->span.offset, "expected variant name");
            return NULL;
        }
        if (variants.len == AEGIR_MAX_ENUM_VARIANTS) {
            fail(p, E0205, t->span.offset, "too many enum variants (max 64)");
            return NULL;
        }
        memset(&vd, 0, sizeof(vd));
        advance(p);
        vd.name = ident_from_token(p, t);
        if (peek(p)->kind == TK_LPAREN) {
            TypeRefVec payload = {NULL, 0, 0};
            advance(p); /* ( */
            if (peek(p)->kind == TK_RPAREN) {
                fail(p, E0202, peek(p)->span.offset,
                     "expected payload type");
                return NULL;
            }
            while (true) {
                TypeRef tr;
                const Token *pt = peek(p);
                if (payload.len == AEGIR_MAX_VARIANT_PAYLOAD) {
                    fail(p, E0205, pt->span.offset,
                         "too many payload types (max 16)");
                    return NULL;
                }
                if (!parse_type(p, &tr)) {
                    return NULL;
                }
                typerefvec_push(p, &payload, tr);
                if (peek(p)->kind == TK_COMMA) {
                    advance(p);
                    continue;
                }
                if (peek(p)->kind == TK_RPAREN) {
                    break;
                }
                fail(p, E0202, peek(p)->span.offset, "expected ',' or ')'");
                return NULL;
            }
            advance(p); /* ) */
            vd.npayload = payload.len;
            if (payload.len > 0) {
                size_t bytes = payload.len * sizeof(TypeRef);
                TypeRef *copy = (TypeRef *)arena_alloc(p->arena, bytes);
                memcpy(copy, payload.items, bytes);
                vd.payload = copy;
            }
        }
        variantdeclvec_push(p, &variants, vd);
        if (peek(p)->kind == TK_COMMA) {
            advance(p);
            if (peek(p)->kind == TK_RBRACE) {
                fail(p, E0202, peek(p)->span.offset,
                     "expected variant name");
                return NULL;
            }
            continue;
        }
        if (peek(p)->kind == TK_RBRACE) {
            break;
        }
        fail(p, E0202, peek(p)->span.offset, "expected ',' or '}'");
        return NULL;
    }
    if (variants.len == 0) {
        fail(p, E0202, peek(p)->span.offset, "expected variant declaration");
        return NULL;
    }
    advance(p); /* } */
    ed = (EnumDecl *)arena_alloc(p->arena, sizeof(EnumDecl));
    memset(ed, 0, sizeof(*ed));
    ed->name = ident_from_token(p, name_tok);
    ed->name_offset = name_tok->span.offset;
    ed->nvariants = variants.len;
    if (variants.len > 0) {
        size_t bytes = variants.len * sizeof(VariantDecl);
        VariantDecl *copy = (VariantDecl *)arena_alloc(p->arena, bytes);
        memcpy(copy, variants.items, bytes);
        ed->variants = copy;
    }
    ed->type_id = TID_INVALID;
    ed->type_params = gparams;
    ed->ntype_params = ngparams;
    return ed;
}

static TypeId program_add_type(Parser *p, Program *prog, TypeKind kind,
                               StructDecl *sd, EnumDecl *ed) {
    if (prog->ntypes == prog->types_cap) {
        size_t new_cap = prog->types_cap == 0 ? 16 : prog->types_cap * 2;
        if (new_cap < prog->types_cap) {
            internal_error_fatal("type table vector overflow");
        }
        prog->types = (TypeDef *)arena_grow(p->arena, prog->types,
                                            prog->ntypes, new_cap,
                                            sizeof(TypeDef));
        prog->types_cap = new_cap;
    }
    {
        TypeDef *td = &prog->types[prog->ntypes];
        memset(td, 0, sizeof(*td));
        td->kind = kind;
        td->base = 0;
        td->st = sd;
        td->en = ed;
        return (TypeId)prog->ntypes++;
    }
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

static void program_push_struct(Parser *p, Program *prog, StructDecl *sd) {
    if (prog->nstructs == prog->structs_cap) {
        size_t new_cap = prog->structs_cap == 0 ? 8 : prog->structs_cap * 2;
        if (new_cap < prog->structs_cap) {
            internal_error_fatal("program vector overflow");
        }
        prog->structs = (StructDecl **)arena_grow(
            p->arena, prog->structs, prog->nstructs, new_cap,
            sizeof(StructDecl *));
        prog->structs_cap = new_cap;
    }
    prog->structs[prog->nstructs++] = sd;
}

static void program_push_enum(Parser *p, Program *prog, EnumDecl *ed) {
    if (prog->nenums == prog->enums_cap) {
        size_t new_cap = prog->enums_cap == 0 ? 8 : prog->enums_cap * 2;
        if (new_cap < prog->enums_cap) {
            internal_error_fatal("program vector overflow");
        }
        prog->enums = (EnumDecl **)arena_grow(
            p->arena, prog->enums, prog->nenums, new_cap, sizeof(EnumDecl *));
        prog->enums_cap = new_cap;
    }
    prog->enums[prog->nenums++] = ed;
}

static void program_push_const(Parser *p, Program *prog, ConstDecl *cd) {
    if (prog->nconsts == prog->consts_cap) {
        size_t new_cap = prog->consts_cap == 0 ? 8 : prog->consts_cap * 2;
        if (new_cap < prog->consts_cap) {
            internal_error_fatal("program vector overflow");
        }
        prog->consts = (ConstDecl **)arena_grow(
            p->arena, prog->consts, prog->nconsts, new_cap,
            sizeof(ConstDecl *));
        prog->consts_cap = new_cap;
    }
    cd->index = (uint32_t)prog->nconsts;
    prog->consts[prog->nconsts++] = cd;
}

static void program_push_global(Parser *p, Program *prog, GlobalDecl *gd) {
    if (prog->nglobals == prog->globals_cap) {
        size_t new_cap = prog->globals_cap == 0 ? 8 : prog->globals_cap * 2;
        if (new_cap < prog->globals_cap) {
            internal_error_fatal("program vector overflow");
        }
        prog->globals = (GlobalDecl **)arena_grow(
            p->arena, prog->globals, prog->nglobals, new_cap,
            sizeof(GlobalDecl *));
        prog->globals_cap = new_cap;
    }
    gd->index = (uint32_t)prog->nglobals;
    prog->globals[prog->nglobals++] = gd;
}

static void program_push_proto(Parser *p, Program *prog, FunctionDecl *fn) {
    if (prog->nprotos == prog->protos_cap) {
        size_t new_cap = prog->protos_cap == 0 ? 8 : prog->protos_cap * 2;
        if (new_cap < prog->protos_cap) {
            internal_error_fatal("program vector overflow");
        }
        prog->protos = (FunctionDecl **)arena_grow(
            p->arena, prog->protos, prog->nprotos, new_cap,
            sizeof(FunctionDecl *));
        prog->protos_cap = new_cap;
    }
    prog->protos[prog->nprotos++] = fn;
}

static void program_push_item(Parser *p, Program *prog, TopItemKind kind,
                              void *ptr) {
    if (prog->nitems == prog->items_cap) {
        size_t new_cap = prog->items_cap == 0 ? 8 : prog->items_cap * 2;
        if (new_cap < prog->items_cap) {
            internal_error_fatal("program item vector overflow");
        }
        prog->items = (TopItem *)arena_grow(p->arena, prog->items,
                                            prog->nitems, new_cap,
                                            sizeof(TopItem));
        prog->items_cap = new_cap;
    }
    prog->items[prog->nitems].kind = kind;
    prog->items[prog->nitems].ptr = ptr;
    prog->nitems++;
}

static void init_builtin_types(Parser *p, Program *prog) {
    TypeKind k;
    for (k = TY_VOID; k <= TY_BUF; k = (TypeKind)(k + 1)) {
        TypeId id = program_add_type(p, prog, k, NULL, NULL);
        if (id != (TypeId)k) {
            internal_error_fatal("builtin type table misordered");
        }
    }
}

static void program_push_import(Parser *p, Program *prog, ImportDecl imp) {
    if (prog->nimports == prog->imports_cap) {
        size_t new_cap = prog->imports_cap == 0 ? 8 : prog->imports_cap * 2;
        if (new_cap < prog->imports_cap) {
            internal_error_fatal("program import vector overflow");
        }
        prog->imports = (ImportDecl *)arena_grow(
            p->arena, prog->imports, prog->nimports, new_cap,
            sizeof(ImportDecl));
        prog->imports_cap = new_cap;
    }
    prog->imports[prog->nimports++] = imp;
}

static bool parse_import(Parser *p, Program *prog) {
    const Token *kw = peek(p);
    ImportDecl imp;
    const Token *t;
    memset(&imp, 0, sizeof(imp));
    advance(p); /* import */
    t = peek(p);
    if (t->kind != TK_IDENT) {
        fail(p, E0202, t->span.offset, "expected module name");
        return false;
    }
    while (true) {
        if (imp.nparts == AEGIR_MAX_GENERIC_PARAMS) {
            fail(p, E0205, t->span.offset, "import path too deep");
            return false;
        }
        imp.parts[imp.nparts++] = ident_from_token(p, t);
        advance(p);
        if (peek(p)->kind == TK_COLONCOLON) {
            advance(p);
            t = peek(p);
            if (t->kind != TK_IDENT) {
                fail(p, E0202, t->span.offset, "expected module name");
                return false;
            }
            continue;
        }
        break;
    }
    t = peek(p);
    if (t->kind != TK_SEMI) {
        fail(p, E0202, t->span.offset, "expected ';'");
        return false;
    }
    advance(p);
    imp.kw_offset = kw->span.offset;
    imp.end_offset = t->span.offset + t->span.len;
    program_push_import(p, prog, imp);
    return true;
}

static void program_push_trait(Parser *p, Program *prog, TraitDecl *td) {
    if (prog->ntraits == prog->traits_cap) {
        size_t new_cap = prog->traits_cap == 0 ? 4 : prog->traits_cap * 2;
        if (new_cap < prog->traits_cap) {
            internal_error_fatal("program trait vector overflow");
        }
        prog->traits = (TraitDecl **)arena_grow(
            p->arena, prog->traits, prog->ntraits, new_cap,
            sizeof(TraitDecl *));
        prog->traits_cap = new_cap;
    }
    td->index = (uint32_t)prog->ntraits;
    prog->traits[prog->ntraits++] = td;
}

static void program_push_impl(Parser *p, Program *prog, ImplDecl *id) {
    if (prog->nimpls == prog->impls_cap) {
        size_t new_cap = prog->impls_cap == 0 ? 4 : prog->impls_cap * 2;
        if (new_cap < prog->impls_cap) {
            internal_error_fatal("program impl vector overflow");
        }
        prog->impls = (ImplDecl **)arena_grow(
            p->arena, prog->impls, prog->nimpls, new_cap,
            sizeof(ImplDecl *));
        prog->impls_cap = new_cap;
    }
    id->index = (uint32_t)prog->nimpls;
    prog->impls[prog->nimpls++] = id;
}

static TraitDecl *parse_trait(Parser *p) {
    const Token *kw = advance(p); /* trait */
    const Token *name_tok = peek(p);
    GenericParamDecl *tparams = NULL;
    size_t ntparams = 0;
    TraitBoundRef *supertraits = NULL;
    size_t nsupertraits = 0;
    AssocTypeDecl assoc[AEGIR_MAX_GENERIC_PARAMS * 2u];
    size_t nassoc = 0;
    PtrVec methods = {NULL, 0, 0};
    const Token *rb;
    TraitDecl *td;
    if (name_tok->kind != TK_IDENT) {
        fail_ident_expected(p, name_tok, "expected trait name");
        return NULL;
    }
    advance(p);
    if (!parse_generic_param_decl(p, &tparams, &ntparams)) {
        return NULL;
    }
    if (peek(p)->kind == TK_COLON) {
        advance(p);
        if (!parse_bound_list(p, &supertraits, &nsupertraits)) {
            return NULL;
        }
    }
    if (!expect_kind(p, TK_LBRACE, "expected '{'", NULL)) {
        return NULL;
    }
    while (peek(p)->kind != TK_RBRACE) {
        const Token *t = peek(p);
        FunctionDecl *m;
        if (t->kind == TK_EOF) {
            fail(p, E0202, t->span.offset, "expected '}'");
            return NULL;
        }
        if (token_word_is(p, t, "type") &&
            peek_at(p, 1)->kind == TK_IDENT) {
            AssocTypeDecl at;
            size_t ai;
            advance(p);
            at.name = ident_from_token(p, peek(p));
            at.name_offset = peek(p)->span.offset;
            advance(p);
            if (peek(p)->kind == TK_LBRACKET) {
                fail(p, E0419, peek(p)->span.offset,
                     "generic associated types are unsupported");
                return NULL;
            }
            if (peek(p)->kind == TK_ASSIGN) {
                fail(p, E0419, peek(p)->span.offset,
                     "trait associated type declarations cannot have a binding");
                return NULL;
            }
            if (!expect_kind(p, TK_SEMI, "expected ';'", NULL)) {
                return NULL;
            }
            if (nassoc == sizeof(assoc) / sizeof(assoc[0])) {
                fail(p, E0205, t->span.offset,
                     "too many associated types (max 16)");
                return NULL;
            }
            for (ai = 0; ai < nassoc; ai++) {
                if (ident_eq(assoc[ai].name, at.name)) {
                    fail(p, E0302, at.name_offset, NULL);
                    return NULL;
                }
            }
            assoc[nassoc++] = at;
            continue;
        }
        m = parse_function(p);
        if (m == NULL) {
            return NULL;
        }
        if (m->body != NULL) {
            fail(p, E0362, m->name_offset,
                 "trait methods cannot have bodies");
            return NULL;
        }
        if (m->nclauses > 0) {
            fail(p, E0362, m->name_offset,
                 "trait methods cannot have contract clauses");
            return NULL;
        }
        ptrvec_push(p, &methods, m);
    }
    rb = advance(p); /* } */
    td = (TraitDecl *)arena_alloc(p->arena, sizeof(TraitDecl));
    memset(td, 0, sizeof(*td));
    td->name = ident_from_token(p, name_tok);
    td->name_offset = name_tok->span.offset;
    td->kw_offset = kw->span.offset;
    td->span.offset = kw->span.offset;
    td->span.len = (rb->span.offset + rb->span.len) - kw->span.offset;
    td->type_params = tparams;
    td->ntype_params = ntparams;
    td->supertraits = supertraits;
    td->nsupertraits = nsupertraits;
    if (nassoc > 0) {
        size_t bytes = nassoc * sizeof(AssocTypeDecl);
        AssocTypeDecl *copy = (AssocTypeDecl *)arena_alloc(p->arena, bytes);
        memcpy(copy, assoc, bytes);
        td->assoc_types = copy;
        td->nassoc_types = nassoc;
    }
    td->nmethods = methods.len;
    if (methods.len > 0) {
        size_t bytes = methods.len * sizeof(FunctionDecl *);
        FunctionDecl **copy =
            (FunctionDecl **)arena_alloc(p->arena, bytes);
        memcpy(copy, methods.items, bytes);
        td->methods = copy;
    }
    return td;
}

static bool impl_has_trait_head(const Parser *p) {
    size_t i = p->pos;
    size_t depth = 0;
    if (i >= p->tokens->count) {
        return false;
    }
    if (p->tokens->items[i].kind != TK_IDENT) {
        return false;
    }
    i++;
    if (i < p->tokens->count &&
        p->tokens->items[i].kind == TK_LBRACKET) {
        depth = 1;
        i++;
        while (i < p->tokens->count && depth > 0) {
            TokenKind k = p->tokens->items[i].kind;
            if (k == TK_LBRACKET) {
                depth++;
            } else if (k == TK_RBRACKET) {
                depth--;
            } else if (k == TK_EOF) {
                return false;
            }
            i++;
        }
        if (depth != 0) {
            return false;
        }
    }
    return i < p->tokens->count &&
           p->tokens->items[i].kind == TK_KW_FOR;
}

static ImplDecl *parse_impl(Parser *p) {
    const Token *kw = advance(p); /* impl */
    GenericParamDecl *gparams = NULL;
    size_t ngparams = 0;
    const Token *trait_tok = NULL;
    TypeRef *trait_args = NULL;
    size_t ntrait_args = 0;
    bool is_inherent = false;
    const Token *bang_tok = NULL;
    TypeRef target;
    AssocTypeBinding bindings[16];
    size_t nbindings = 0;
    PtrVec methods = {NULL, 0, 0};
    const Token *rb;
    ImplDecl *id;
    if (!parse_generic_param_decl(p, &gparams, &ngparams)) {
        return NULL;
    }
    if (peek(p)->kind == TK_BANG) {
        bang_tok = advance(p);
    }
    if (impl_has_trait_head(p)) {
        trait_tok = peek(p);
        advance(p);
        if (peek(p)->kind == TK_LBRACKET) {
            if (!parse_type_args(p, &trait_args, &ntrait_args, 0)) {
                return NULL;
            }
        }
        if (!expect_kind(p, TK_KW_FOR, "expected 'for'", NULL)) {
            return NULL;
        }
    } else {
        is_inherent = true;
    }
    if (!parse_type(p, &target)) {
        return NULL;
    }
    if (!expect_kind(p, TK_LBRACE, "expected '{'", NULL)) {
        return NULL;
    }
    while (peek(p)->kind != TK_RBRACE) {
        const Token *t = peek(p);
        FunctionDecl *m;
        if (t->kind == TK_EOF) {
            fail(p, E0202, t->span.offset, "expected '}'");
            return NULL;
        }
        if (token_word_is(p, t, "type") &&
            peek_at(p, 1)->kind == TK_IDENT) {
            AssocTypeBinding ab;
            size_t bi;
            if (is_inherent) {
                fail(p, E0419, t->span.offset,
                     "inherent impls cannot declare associated types");
                return NULL;
            }
            advance(p);
            memset(&ab, 0, sizeof(ab));
            ab.name = ident_from_token(p, peek(p));
            ab.name_offset = peek(p)->span.offset;
            advance(p);
            if (peek(p)->kind != TK_ASSIGN) {
                fail(p, E0419, peek(p)->span.offset,
                     "associated type binding requires '='");
                return NULL;
            }
            advance(p);
            if (!parse_type(p, &ab.type)) {
                return NULL;
            }
            if (!expect_kind(p, TK_SEMI, "expected ';'", NULL)) {
                return NULL;
            }
            if (nbindings == sizeof(bindings) / sizeof(bindings[0])) {
                fail(p, E0205, t->span.offset,
                     "too many associated type bindings (max 16)");
                return NULL;
            }
            for (bi = 0; bi < nbindings; bi++) {
                if (ident_eq(bindings[bi].name, ab.name)) {
                    fail(p, E0302, ab.name_offset, NULL);
                    return NULL;
                }
            }
            bindings[nbindings++] = ab;
            continue;
        }
        m = parse_function(p);
        if (m == NULL) {
            return NULL;
        }
        if (m->body == NULL || m->is_prototype) {
            fail(p, is_inherent ? E0424 : E0365, m->name_offset,
                 "impl methods must have a body");
            return NULL;
        }
        ptrvec_push(p, &methods, m);
    }
    rb = advance(p); /* } */
    id = (ImplDecl *)arena_alloc(p->arena, sizeof(ImplDecl));
    memset(id, 0, sizeof(*id));
    if (trait_tok != NULL) {
        id->trait_name = ident_from_token(p, trait_tok);
        id->trait_offset = trait_tok->span.offset;
    }
    id->trait_args = trait_args;
    id->ntrait_args = ntrait_args;
    id->is_inherent = is_inherent;
    id->is_negative = bang_tok != NULL;
    id->bang_offset = bang_tok != NULL
                          ? bang_tok->span.offset
                          : (trait_tok != NULL ? trait_tok->span.offset
                                               : kw->span.offset);
    id->kw_offset = kw->span.offset;
    id->kw_len = kw->span.len;
    id->span.offset = kw->span.offset;
    id->span.len = (rb->span.offset + rb->span.len) - kw->span.offset;
    id->type_params = gparams;
    id->ntype_params = ngparams;
    id->trait_args = trait_args;
    id->ntrait_args = ntrait_args;
    id->target = target;
    if (nbindings > 0) {
        size_t bytes = nbindings * sizeof(AssocTypeBinding);
        AssocTypeBinding *copy = (AssocTypeBinding *)arena_alloc(p->arena,
                                                                 bytes);
        memcpy(copy, bindings, bytes);
        id->assoc_bindings = copy;
        id->nassoc_bindings = nbindings;
    }
    id->nmethods = methods.len;
    if (methods.len > 0) {
        size_t bytes = methods.len * sizeof(FunctionDecl *);
        FunctionDecl **copy =
            (FunctionDecl **)arena_alloc(p->arena, bytes);
        memcpy(copy, methods.items, bytes);
        id->methods = copy;
    }
    id->self_type_id = TID_INVALID;
    return id;
}

bool parse_program_into(const SourceFile *src, const TokenList *tokens,
                        size_t base_offset, Arena *arena, Diag *diag,
                        Program *prog) {
    Parser p;

    p.src = src;
    p.tokens = tokens;
    p.pos = 0;
    p.arena = arena;
    p.diag = diag;
    p.block_depth = 0;
    p.base = base_offset;
    p.next_loop_id = 1;

    while (peek(&p)->kind != TK_EOF) {
        const Token *t;
        bool is_pub = false;
        if (peek(&p)->kind == TK_KW_PUB) {
            const Token *pub_tok = advance(&p);
            is_pub = true;
            t = peek(&p);
            if (t->kind == TK_EOF || t->kind == TK_KW_IMPORT ||
                t->kind == TK_KW_PUB) {
                fail(&p, E0201, pub_tok->span.offset,
                     "expected declaration after 'pub'");
                return false;
            }
        }
        t = peek(&p);
        if (t->kind == TK_KW_IMPORT) {
            if (!parse_import(&p, prog)) {
                return false;
            }
            continue;
        }
        if (t->kind == TK_AT) {
            const Token *at = advance(&p);
            const Token *an;
            StructDecl *sd;
            if (peek(&p)->kind != TK_IDENT) {
                fail(&p, E0351, at->span.offset, "expected attribute name");
                return false;
            }
            an = advance(&p);
            if (an->span.len == 12u &&
                memcmp(p.src->data + (an->span.offset - p.base),
                       "thread_local", 12) == 0) {
                GlobalDecl *gd;
                if (peek(&p)->kind != TK_KW_GLOBAL) {
                    fail(&p, E0441, at->span.offset,
                         "@thread_local applies only to global declarations");
                    return false;
                }
                gd = parse_global_decl(&p);
                if (gd == NULL) {
                    return false;
                }
                gd->thread_local = true;
                gd->is_pub = is_pub;
                program_push_global(&p, prog, gd);
                program_push_item(&p, prog, TOP_GLOBAL, gd);
                continue;
            }
            if (!(an->span.len == 4u &&
                  memcmp(p.src->data + (an->span.offset - p.base),
                         "repr", 4) == 0)) {
                fail(&p, E0351, an->span.offset, "unknown attribute");
                return false;
            }
            if (!expect_kind(&p, TK_LPAREN, "expected '('", NULL)) {
                return false;
            }
            {
                const Token *ct = peek(&p);
                if (ct->kind != TK_IDENT || ct->span.len != 1u ||
                    p.src->data[ct->span.offset - p.base] != (uint8_t)'c') {
                    fail(&p, E0351, ct->span.offset,
                         "expected @repr(c)");
                    return false;
                }
                advance(&p);
            }
            if (!expect_kind(&p, TK_RPAREN, "expected ')'", NULL)) {
                return false;
            }
            if (peek(&p)->kind != TK_KW_STRUCT) {
                fail(&p, E0351, at->span.offset,
                     "attribute only applies to struct declarations");
                return false;
            }
            sd = parse_struct(&p);
            if (sd == NULL) {
                return false;
            }
            sd->repr_c = true;
            sd->is_pub = is_pub;
            if (sd->ntype_params > 0) {
                fail(&p, E0351, at->span.offset,
                     "@repr(c) structs cannot be generic");
                return false;
            }
            sd->type_id = program_add_type(&p, prog, TY_STRUCT, sd, NULL);
            program_push_struct(&p, prog, sd);
            program_push_item(&p, prog, TOP_STRUCT, sd);
            continue;
        }
        if (t->kind == TK_KW_DROP) {
            FunctionDecl *fn = parse_drop(&p);
            if (fn == NULL) {
                return false;
            }
            fn->is_pub = is_pub;
            program_push(&p, prog, fn);
            program_push_item(&p, prog, TOP_FUNCTION, fn);
            continue;
        }
        if (t->kind == TK_KW_CONST) {
            ConstDecl *cd = parse_const_decl(&p);
            if (cd == NULL) {
                return false;
            }
            cd->is_pub = is_pub;
            program_push_const(&p, prog, cd);
            program_push_item(&p, prog, TOP_CONST, cd);
            continue;
        }
        if (t->kind == TK_KW_GLOBAL) {
            GlobalDecl *gd = parse_global_decl(&p);
            if (gd == NULL) {
                return false;
            }
            gd->is_pub = is_pub;
            program_push_global(&p, prog, gd);
            program_push_item(&p, prog, TOP_GLOBAL, gd);
            continue;
        }
        if (t->kind == TK_KW_STRUCT) {
            StructDecl *sd = parse_struct(&p);
            if (sd == NULL) {
                return false;
            }
            sd->is_pub = is_pub;
            if (sd->ntype_params > 0) {
                sd->type_id = TID_INVALID;
            } else {
                sd->type_id = program_add_type(&p, prog, TY_STRUCT, sd, NULL);
            }
            program_push_struct(&p, prog, sd);
            program_push_item(&p, prog, TOP_STRUCT, sd);
            continue;
        }
        if (t->kind == TK_KW_ENUM) {
            EnumDecl *ed = parse_enum(&p);
            if (ed == NULL) {
                return false;
            }
            ed->is_pub = is_pub;
            if (ed->ntype_params > 0) {
                ed->type_id = TID_INVALID;
            } else {
                ed->type_id = program_add_type(&p, prog, TY_ENUM, NULL, ed);
            }
            program_push_enum(&p, prog, ed);
            program_push_item(&p, prog, TOP_ENUM, ed);
            continue;
        }
        if (t->kind == TK_KW_EXTERN) {
            FunctionDecl *fn = parse_extern(&p);
            if (fn == NULL) {
                return false;
            }
            fn->is_pub = is_pub;
            program_push(&p, prog, fn);
            program_push_item(&p, prog, TOP_FUNCTION, fn);
            continue;
        }
        if (t->kind == TK_KW_TRAIT) {
            TraitDecl *td = parse_trait(&p);
            if (td == NULL) {
                return false;
            }
            td->is_pub = is_pub;
            program_push_trait(&p, prog, td);
            continue;
        }
        if (t->kind == TK_KW_IMPL) {
            ImplDecl *id = parse_impl(&p);
            if (id == NULL) {
                return false;
            }
            id->is_pub = is_pub;
            program_push_impl(&p, prog, id);
            continue;
        }
        if (!is_type_start_token(t)) {
            fail(&p, E0201, t->span.offset, "expected declaration");
            return false;
        }
        {
            FunctionDecl *fn = parse_function(&p);
            if (fn == NULL) {
                return false;
            }
            fn->is_pub = is_pub;
            if (fn->is_prototype) {
                program_push_proto(&p, prog, fn);
                program_push_item(&p, prog, TOP_PROTOTYPE, fn);
            } else {
                program_push(&p, prog, fn);
                program_push_item(&p, prog, TOP_FUNCTION, fn);
            }
        }
    }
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
    p.base = 0;
    p.next_loop_id = 1;

    *out = NULL;
    prog = (Program *)arena_alloc(arena, sizeof(Program));
    memset(prog, 0, sizeof(*prog));
    init_builtin_types(&p, prog);
    if (!parse_program_into(src, tokens, 0, arena, diag, prog)) {
        return false;
    }
    *out = prog;
    return true;
}
