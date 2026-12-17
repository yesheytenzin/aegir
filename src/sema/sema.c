#include "sema/sema.h"

#include <stdint.h>
#include <string.h>

#include "common/util.h"

const BuiltinSig SEMA_BUILTINS[BI_COUNT] = {
    {"print_i32", 9, true, TY_I32, TY_VOID},
    {"print_i64", 9, true, TY_I64, TY_VOID},
    {"print_u32", 9, true, TY_U32, TY_VOID},
    {"print_u64", 9, true, TY_U64, TY_VOID},
    {"print_str", 9, true, TY_STR, TY_VOID},
    {"print_bool", 10, true, TY_BOOL, TY_VOID},
    {"print_nl", 8, false, TY_VOID, TY_VOID},
};

#define SEMA_MAX_SCOPES 260u

typedef struct ScopeEntry {
    Ident name;
    Type type;
    uint32_t slot;
} ScopeEntry;

typedef struct Scope {
    ScopeEntry *entries;
    size_t len;
    size_t cap;
} Scope;

typedef struct TypeVec {
    Type *items;
    size_t len;
    size_t cap;
} TypeVec;

typedef struct Sema {
    Program *prog;
    const SourceFile *src;
    Arena *arena;
    Diag *diag;
    Scope scopes[SEMA_MAX_SCOPES];
    size_t scope_count;
    uint32_t loop_depth;
    FunctionDecl *cur_fn;
    Type cur_ret;
    uint32_t next_slot;
    TypeVec local_types;
} Sema;

typedef enum STypeKind {
    SK_REAL = 0,
    SK_INTLIT,
    SK_UNTYPED
} STypeKind;

typedef struct SType {
    STypeKind kind;
    Type type;       /* for SK_REAL */
    bool lit_neg;    /* for SK_INTLIT */
    uint64_t lit_mag;
    size_t lit_pos;  /* token offset of folded literal */
} SType;

static bool ident_eq(Ident a, Ident b) {
    return a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static bool ident_eq_cstr(Ident a, const char *s, size_t n) {
    return a.len == n && memcmp(a.data, s, n) == 0;
}

static void set_real(Expr *e, Type t) {
    e->resolved_type = t;
}

static void set_const_lit(Expr *e, Type t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    e->resolved_type = t;
    e->has_int_const = true;
    e->int_const_neg = neg;
    e->int_const_mag = mag;
}

static SType make_real(Type t) {
    SType s;
    memset(&s, 0, sizeof(s));
    s.kind = SK_REAL;
    s.type = t;
    return s;
}

static SType make_untyped(void) {
    SType s;
    memset(&s, 0, sizeof(s));
    s.kind = SK_UNTYPED;
    return s;
}

static SType make_intlit(bool neg, uint64_t mag, size_t pos) {
    SType s;
    memset(&s, 0, sizeof(s));
    s.kind = SK_INTLIT;
    s.lit_neg = (mag == 0) ? false : neg;
    s.lit_mag = mag;
    s.lit_pos = pos;
    return s;
}

static bool range_ok(Type t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    switch (t) {
    case TY_I32:
        return neg ? (mag <= 2147483648ULL) : (mag <= 2147483647ULL);
    case TY_I64:
        return neg ? (mag <= 9223372036854775808ULL)
                   : (mag <= 9223372036854775807ULL);
    case TY_U32:
        return !neg && mag <= 4294967295ULL;
    case TY_U64:
        return !neg;
    default:
        return false;
    }
}

static bool function_name_exists(const Sema *s, Ident name, size_t upto) {
    size_t i;
    for (i = 0; i < BI_COUNT; i++) {
        if (ident_eq_cstr(name, SEMA_BUILTINS[i].name, SEMA_BUILTINS[i].name_len)) {
            return true;
        }
    }
    for (i = 0; i < upto && i < s->prog->nfuncs; i++) {
        if (ident_eq(s->prog->funcs[i]->name, name)) {
            return true;
        }
    }
    return false;
}

static bool function_name_any(const Sema *s, Ident name) {
    return function_name_exists(s, name, s->prog->nfuncs);
}

static bool builtin_lookup(Ident name, BuiltinId *out_id) {
    size_t i;
    for (i = 0; i < BI_COUNT; i++) {
        if (ident_eq_cstr(name, SEMA_BUILTINS[i].name, SEMA_BUILTINS[i].name_len)) {
            *out_id = (BuiltinId)i;
            return true;
        }
    }
    return false;
}

static FunctionDecl *function_lookup(const Sema *s, Ident name) {
    size_t i;
    for (i = 0; i < s->prog->nfuncs; i++) {
        if (ident_eq(s->prog->funcs[i]->name, name)) {
            return s->prog->funcs[i];
        }
    }
    return NULL;
}

static void push_scope(Sema *s) {
    if (s->scope_count >= SEMA_MAX_SCOPES) {
        internal_error_fatal("scope stack overflow");
    }
    memset(&s->scopes[s->scope_count], 0, sizeof(Scope));
    s->scope_count++;
}

static void pop_scope(Sema *s) {
    if (s->scope_count == 0) {
        internal_error_fatal("scope stack underflow");
    }
    s->scope_count--;
}

static void scope_add(Sema *s, Scope *sc, Ident name, Type type, uint32_t slot) {
    if (sc->len == sc->cap) {
        size_t new_cap = sc->cap == 0 ? 8 : sc->cap * 2;
        if (new_cap < sc->cap) {
            internal_error_fatal("scope capacity overflow");
        }
        sc->entries = (ScopeEntry *)arena_grow(
            s->arena, sc->entries, sc->len, new_cap, sizeof(ScopeEntry));
        sc->cap = new_cap;
    }
    sc->entries[sc->len].name = name;
    sc->entries[sc->len].type = type;
    sc->entries[sc->len].slot = slot;
    sc->len++;
}

static ScopeEntry *scope_find_current(Sema *s, Ident name) {
    Scope *sc;
    size_t i;
    if (s->scope_count == 0) {
        return NULL;
    }
    sc = &s->scopes[s->scope_count - 1];
    for (i = sc->len; i > 0; i--) {
        if (ident_eq(sc->entries[i - 1].name, name)) {
            return &sc->entries[i - 1];
        }
    }
    return NULL;
}

static bool lookup_local(Sema *s, Ident name, Type *out_type, uint32_t *out_slot) {
    size_t si;
    for (si = s->scope_count; si > 0; si--) {
        Scope *sc = &s->scopes[si - 1];
        size_t i;
        for (i = sc->len; i > 0; i--) {
            if (ident_eq(sc->entries[i - 1].name, name)) {
                *out_type = sc->entries[i - 1].type;
                *out_slot = sc->entries[i - 1].slot;
                return true;
            }
        }
    }
    return false;
}

static void typevec_append(Sema *s, Type t) {
    TypeVec *v = &s->local_types;
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 8 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("type vector overflow");
        }
        v->items = (Type *)arena_grow(s->arena, v->items, v->len, new_cap,
                                      sizeof(Type));
        v->cap = new_cap;
    }
    v->items[v->len++] = t;
}

static bool report_mismatch(Sema *s, Expr *e, DiagCode mismatch,
                            size_t mismatch_pos) {
    size_t off = (mismatch_pos != SIZE_MAX) ? mismatch_pos : e->span.offset;
    diag_set(s->diag, mismatch, off, NULL);
    return false;
}

static bool synth(Sema *s, Expr *e, SType *out);
static bool check_expr(Sema *s, Expr *e, Type want, DiagCode mismatch,
                       size_t mismatch_pos);

static bool check_untyped(Sema *s, Expr *e, Type want, DiagCode mismatch,
                          size_t mismatch_pos) {
    switch (e->kind) {
    case EX_GROUP:
        if (!check_expr(s, e->u.group.inner, want, mismatch, mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    case EX_CHAIN: {
        size_t i;
        if (!check_expr(s, e->u.chain.first, want, mismatch, mismatch_pos)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!check_expr(s, e->u.chain.rest[i], want, mismatch, mismatch_pos)) {
                return false;
            }
        }
        set_real(e, want);
        return true;
    }
    case EX_UNARY:
        if (e->u.unary.op != UNARY_NEG) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        if (want != TY_I32 && want != TY_I64) {
            diag_set(s->diag, E0314, e->u.unary.op_offset, NULL);
            return false;
        }
        if (!check_expr(s, e->u.unary.operand, want, mismatch, mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    case EX_INT:
        if (!type_is_integer(want)) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        if (!range_ok(want, false, e->u.int_lit.value)) {
            diag_set(s->diag, E0317, e->span.offset, NULL);
            return false;
        }
        set_const_lit(e, want, false, e->u.int_lit.value);
        return true;
    default:
        return report_mismatch(s, e, mismatch, mismatch_pos);
    }
}

static bool check_expr(Sema *s, Expr *e, Type want, DiagCode mismatch,
                       size_t mismatch_pos) {
    SType st;
    if (!synth(s, e, &st)) {
        return false;
    }
    if (st.kind == SK_INTLIT) {
        if (type_is_integer(want)) {
            if (!range_ok(want, st.lit_neg, st.lit_mag)) {
                diag_set(s->diag, E0317, st.lit_pos, NULL);
                return false;
            }
            set_const_lit(e, want, st.lit_neg, st.lit_mag);
            return true;
        }
        return report_mismatch(s, e, mismatch, mismatch_pos);
    }
    if (st.kind == SK_UNTYPED) {
        if (!type_is_integer(want)) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        return check_untyped(s, e, want, mismatch, mismatch_pos);
    }
    if (st.type == want) {
        set_real(e, st.type);
        return true;
    }
    return report_mismatch(s, e, mismatch, mismatch_pos);
}

static bool stype_is_real_int(const SType *x) {
    return x->kind == SK_REAL && type_is_integer(x->type);
}

static bool stype_is_intlike(const SType *x) {
    return stype_is_real_int(x) || x->kind == SK_INTLIT || x->kind == SK_UNTYPED;
}

/* Apply unify_int to a single pair of operand expressions. */
static bool unify_int_pair(Sema *s, Expr *lexpr, const SType *a, Expr *rexpr,
                           const SType *b, size_t op_off, Type *out_ty,
                           bool *out_untyped) {
    if ((a->kind == SK_REAL && !type_is_integer(a->type)) ||
        (b->kind == SK_REAL && !type_is_integer(b->type))) {
        diag_set(s->diag, E0314, op_off, NULL);
        return false;
    }
    if (stype_is_real_int(a) && stype_is_real_int(b)) {
        if (a->type != b->type) {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_int(a)) {
        if (!check_expr(s, rexpr, a->type, E0314, op_off)) {
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_int(b)) {
        if (!check_expr(s, lexpr, b->type, E0314, op_off)) {
            return false;
        }
        *out_ty = b->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_intlike(a) && stype_is_intlike(b)) {
        *out_ty = TY_UNKNOWN;
        *out_untyped = true;
        return true;
    }
    diag_set(s->diag, E0314, op_off, NULL);
    return false;
}

static bool synth_arithmetic_chain(Sema *s, Expr *e, SType *out) {
    Expr *first = e->u.chain.first;
    SType a;
    size_t i;
    if (!synth(s, first, &a)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        Expr *rhs = e->u.chain.rest[i];
        size_t op_off = e->u.chain.ops[i].offset;
        SType b;
        if (!synth(s, rhs, &b)) {
            return false;
        }
        if ((a.kind == SK_REAL && !type_is_integer(a.type)) ||
            (b.kind == SK_REAL && !type_is_integer(b.type))) {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
        if (stype_is_real_int(&a) && stype_is_real_int(&b)) {
            if (a.type != b.type) {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
            /* a stays real with same type */
        } else if (stype_is_real_int(&a)) {
            if (!check_expr(s, rhs, a.type, E0314, op_off)) {
                return false;
            }
        } else if (stype_is_real_int(&b)) {
            Type want = b.type;
            if (a.kind == SK_INTLIT) {
                if (!check_expr(s, first, want, E0314, op_off)) {
                    return false;
                }
            } else {
                size_t j;
                if (!check_expr(s, first, want, E0314, op_off)) {
                    return false;
                }
                for (j = 0; j < i; j++) {
                    if (!check_expr(s, e->u.chain.rest[j], want, E0314, op_off)) {
                        return false;
                    }
                }
            }
            a = make_real(want);
        } else {
            /* both IntLit/Untyped */
            a = make_untyped();
        }
    }
    if (a.kind == SK_REAL) {
        set_real(e, a.type);
        *out = a;
        return true;
    }
    *out = make_untyped();
    return true;
}

static bool synth_rel_eq_chain(Sema *s, Expr *e, bool is_equality,
                               SType *out) {
    Expr *first = e->u.chain.first;
    SType left;
    Expr *left_expr = first;
    size_t i;
    if (!synth(s, first, &left)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        Expr *rhs = e->u.chain.rest[i];
        size_t op_off = e->u.chain.ops[i].offset;
        SType b;
        if (!synth(s, rhs, &b)) {
            return false;
        }
        if (is_equality) {
            if (left.kind == SK_REAL && left.type == TY_BOOL &&
                b.kind == SK_REAL && b.type == TY_BOOL) {
                /* bool == bool */
            } else if (stype_is_intlike(&left) && stype_is_intlike(&b)) {
                Type ty = TY_UNKNOWN;
                bool untyped = false;
                if (!unify_int_pair(s, left_expr, &left, rhs, &b, op_off,
                                    &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected synthetic left operand");
                    }
                    if (!check_expr(s, left_expr, TY_I32, E0314, op_off)) {
                        return false;
                    }
                    if (!check_expr(s, rhs, TY_I32, E0314, op_off)) {
                        return false;
                    }
                }
            } else {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        } else {
            if (stype_is_intlike(&left) && stype_is_intlike(&b)) {
                Type ty = TY_UNKNOWN;
                bool untyped = false;
                if (!unify_int_pair(s, left_expr, &left, rhs, &b, op_off,
                                    &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected synthetic left operand");
                    }
                    if (!check_expr(s, left_expr, TY_I32, E0314, op_off)) {
                        return false;
                    }
                    if (!check_expr(s, rhs, TY_I32, E0314, op_off)) {
                        return false;
                    }
                }
            } else {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        }
        left = make_real(TY_BOOL);
        left_expr = NULL;
    }
    set_real(e, TY_BOOL);
    *out = make_real(TY_BOOL);
    return true;
}

static bool synth_logical_chain(Sema *s, Expr *e, SType *out) {
    Expr *first = e->u.chain.first;
    size_t i;
    size_t first_off = e->u.chain.ops[0].offset;
    if (!check_expr(s, first, TY_BOOL, E0314, first_off)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        if (!check_expr(s, e->u.chain.rest[i], TY_BOOL, E0314,
                        e->u.chain.ops[i].offset)) {
            return false;
        }
    }
    set_real(e, TY_BOOL);
    *out = make_real(TY_BOOL);
    return true;
}

static bool synth_call(Sema *s, Expr *e, SType *out) {
    BuiltinId bid;
    bool is_builtin = builtin_lookup(e->u.call.callee, &bid);
    FunctionDecl *fn = NULL;
    Type ret;
    size_t nparams = 0;
    size_t i;
    if (!is_builtin) {
        fn = function_lookup(s, e->u.call.callee);
        if (fn == NULL) {
            diag_set(s->diag, E0318, e->u.call.callee.offset, NULL);
            return false;
        }
    }
    if (is_builtin) {
        nparams = SEMA_BUILTINS[bid].has_param ? 1u : 0u;
        ret = SEMA_BUILTINS[bid].return_type;
    } else {
        nparams = fn->nparams;
        ret = fn->ret_type.type;
    }
    if (e->u.call.nargs != nparams) {
        diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
        return false;
    }
    for (i = 0; i < nparams; i++) {
        Type want = is_builtin ? SEMA_BUILTINS[bid].param_type
                               : fn->params[i].type.type;
        if (!check_expr(s, e->u.call.args[i], want, E0306, SIZE_MAX)) {
            return false;
        }
    }
    e->call_is_builtin = is_builtin;
    e->call_target = is_builtin ? (uint32_t)bid : fn->index;
    set_real(e, ret);
    *out = make_real(ret);
    return true;
}

static bool synth_unary(Sema *s, Expr *e, SType *out) {
    if (e->u.unary.op == UNARY_NEG) {
        SType a;
        if (!synth(s, e->u.unary.operand, &a)) {
            return false;
        }
        if (a.kind == SK_INTLIT) {
            bool neg = (a.lit_mag == 0) ? false : !a.lit_neg;
            *out = make_intlit(neg, a.lit_mag, e->u.unary.op_offset);
            return true;
        }
        if (a.kind == SK_UNTYPED) {
            *out = make_untyped();
            return true;
        }
        if (a.kind == SK_REAL && (a.type == TY_I32 || a.type == TY_I64)) {
            set_real(e, a.type);
            *out = a;
            return true;
        }
        diag_set(s->diag, E0314, e->u.unary.op_offset, NULL);
        return false;
    }
    if (!check_expr(s, e->u.unary.operand, TY_BOOL, E0314,
                    e->u.unary.op_offset)) {
        return false;
    }
    set_real(e, TY_BOOL);
    *out = make_real(TY_BOOL);
    return true;
}

static bool synth_chain(Sema *s, Expr *e, SType *out) {
    BinOp first_op = e->u.chain.ops[0].op;
    switch (first_op) {
    case BIN_ADD:
    case BIN_SUB:
    case BIN_MUL:
    case BIN_DIV:
    case BIN_MOD:
        return synth_arithmetic_chain(s, e, out);
    case BIN_LT:
    case BIN_LE:
    case BIN_GT:
    case BIN_GE:
        return synth_rel_eq_chain(s, e, false, out);
    case BIN_EQ:
    case BIN_NE:
        return synth_rel_eq_chain(s, e, true, out);
    case BIN_AND:
    case BIN_OR:
        return synth_logical_chain(s, e, out);
    }
    internal_error_fatal("unknown binary operator");
    return false;
}

static bool synth(Sema *s, Expr *e, SType *out) {
    switch (e->kind) {
    case EX_INT:
        *out = make_intlit(false, e->u.int_lit.value, e->span.offset);
        return true;
    case EX_BOOL:
        set_real(e, TY_BOOL);
        *out = make_real(TY_BOOL);
        return true;
    case EX_STR:
        set_real(e, TY_STR);
        *out = make_real(TY_STR);
        return true;
    case EX_VAR: {
        Type ty;
        uint32_t slot;
        if (lookup_local(s, e->u.var.name, &ty, &slot)) {
            e->local_slot = slot;
            set_real(e, ty);
            *out = make_real(ty);
            return true;
        }
        if (function_name_any(s, e->u.var.name)) {
            diag_set(s->diag, E0316, e->u.var.name.offset, NULL);
            return false;
        }
        diag_set(s->diag, E0301, e->u.var.name.offset, NULL);
        return false;
    }
    case EX_CALL:
        return synth_call(s, e, out);
    case EX_UNARY:
        return synth_unary(s, e, out);
    case EX_CHAIN:
        return synth_chain(s, e, out);
    case EX_GROUP: {
        SType in;
        if (!synth(s, e->u.group.inner, &in)) {
            return false;
        }
        if (in.kind == SK_REAL) {
            set_real(e, in.type);
        }
        *out = in;
        return true;
    }
    }
    internal_error_fatal("unknown expression kind");
    return false;
}

static bool guarantees_return(const Stmt *st) {
    size_t i;
    switch (st->kind) {
    case ST_RETURN:
        return true;
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            if (guarantees_return(st->u.block.items[i])) {
                return true;
            }
        }
        return false;
    case ST_IF:
        if (st->u.if_s.then_stmt == NULL || st->u.if_s.else_stmt == NULL) {
            return false;
        }
        return guarantees_return(st->u.if_s.then_stmt) &&
               guarantees_return(st->u.if_s.else_stmt);
    default:
        return false;
    }
}

static bool check_stmt(Sema *s, Stmt *st);

static bool check_block_items(Sema *s, Stmt *block) {
    size_t i;
    for (i = 0; i < block->u.block.count; i++) {
        if (!check_stmt(s, block->u.block.items[i])) {
            return false;
        }
    }
    return true;
}

static bool check_local_decl(Sema *s, Stmt *st) {
    TypeRef tr = st->u.local.type;
    Type t;
    uint32_t slot;
    if (tr.type == TY_UNKNOWN) {
        diag_set(s->diag, E0303, tr.span.offset, NULL);
        return false;
    }
    if (tr.type == TY_VOID) {
        diag_set(s->diag, E0319, tr.span.offset, NULL);
        return false;
    }
    t = tr.type;
    if (scope_find_current(s, st->u.local.name) != NULL) {
        diag_set(s->diag, E0302, st->u.local.name.offset, NULL);
        return false;
    }
    if (!check_expr(s, st->u.local.init, t, E0304, SIZE_MAX)) {
        return false;
    }
    slot = s->next_slot;
    if (slot == UINT32_MAX) {
        internal_error_fatal("too many local variables");
    }
    s->next_slot++;
    typevec_append(s, t);
    scope_add(s, &s->scopes[s->scope_count - 1], st->u.local.name, t, slot);
    st->u.local.slot = slot;
    return true;
}

static bool check_assign(Sema *s, Stmt *st) {
    Type var_type;
    uint32_t slot;
    if (!lookup_local(s, st->u.assign.target, &var_type, &slot)) {
        if (function_name_any(s, st->u.assign.target)) {
            diag_set(s->diag, E0316, st->u.assign.target.offset, NULL);
        } else {
            diag_set(s->diag, E0310, st->u.assign.target.offset, NULL);
        }
        return false;
    }
    if (!check_expr(s, st->u.assign.value, var_type, E0311, SIZE_MAX)) {
        return false;
    }
    st->u.assign.slot = slot;
    return true;
}

static bool check_stmt(Sema *s, Stmt *st) {
    switch (st->kind) {
    case ST_BLOCK:
        push_scope(s);
        if (!check_block_items(s, st)) {
            pop_scope(s);
            return false;
        }
        pop_scope(s);
        return true;
    case ST_LOCAL:
        return check_local_decl(s, st);
    case ST_IF:
        if (!check_expr(s, st->u.if_s.cond, TY_BOOL, E0307, SIZE_MAX)) {
            return false;
        }
        if (!check_stmt(s, st->u.if_s.then_stmt)) {
            return false;
        }
        if (st->u.if_s.else_stmt != NULL) {
            if (!check_stmt(s, st->u.if_s.else_stmt)) {
                return false;
            }
        }
        return true;
    case ST_WHILE:
        if (!check_expr(s, st->u.while_s.cond, TY_BOOL, E0307, SIZE_MAX)) {
            return false;
        }
        s->loop_depth++;
        if (!check_stmt(s, st->u.while_s.body)) {
            s->loop_depth--;
            return false;
        }
        s->loop_depth--;
        return true;
    case ST_RETURN:
        if (st->u.return_s.value == NULL) {
            if (s->cur_ret != TY_VOID) {
                diag_set(s->diag, E0308, st->u.return_s.kw_offset, NULL);
                return false;
            }
            return true;
        }
        if (s->cur_ret == TY_VOID) {
            diag_set(s->diag, E0308, st->u.return_s.kw_offset, NULL);
            return false;
        }
        return check_expr(s, st->u.return_s.value, s->cur_ret, E0308, SIZE_MAX);
    case ST_BREAK:
    case ST_CONTINUE:
        if (s->loop_depth == 0) {
            diag_set(s->diag, E0309, st->u.jump.kw_offset, NULL);
            return false;
        }
        return true;
    case ST_ASSIGN:
        return check_assign(s, st);
    case ST_EXPR: {
        SType stv;
        if (!synth(s, st->u.expr_s.expr, &stv)) {
            return false;
        }
        if (stv.kind == SK_INTLIT || stv.kind == SK_UNTYPED) {
            if (!check_expr(s, st->u.expr_s.expr, TY_I32, E0304, SIZE_MAX)) {
                return false;
            }
        }
        return true;
    }
    case ST_EMPTY:
        return true;
    }
    internal_error_fatal("unknown statement kind");
    return false;
}

static bool signature_pass(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nfuncs; i++) {
        FunctionDecl *fn = s->prog->funcs[i];
        size_t pi;
        if (fn->ret_type.type == TY_UNKNOWN) {
            diag_set(s->diag, E0303, fn->ret_type.span.offset, NULL);
            return false;
        }
        if (function_name_exists(s, fn->name, i)) {
            diag_set(s->diag, E0302, fn->name.offset, NULL);
            return false;
        }
        for (pi = 0; pi < fn->nparams; pi++) {
            const Param *pm = &fn->params[pi];
            size_t pj;
            if (pm->type.type == TY_UNKNOWN) {
                diag_set(s->diag, E0303, pm->type.span.offset, NULL);
                return false;
            }
            if (pm->type.type == TY_VOID) {
                diag_set(s->diag, E0319, pm->type.span.offset, NULL);
                return false;
            }
            for (pj = 0; pj < pi; pj++) {
                if (ident_eq(fn->params[pj].name, pm->name)) {
                    diag_set(s->diag, E0313, pm->name.offset, NULL);
                    return false;
                }
            }
        }
    }
    return true;
}

static bool main_check(Sema *s) {
    size_t i;
    FunctionDecl *main_fn = NULL;
    for (i = 0; i < s->prog->nfuncs; i++) {
        if (ident_eq_cstr(s->prog->funcs[i]->name, "main", 4)) {
            main_fn = s->prog->funcs[i];
            s->prog->main_index = (uint32_t)i;
            break;
        }
    }
    if (main_fn == NULL) {
        diag_set(s->diag, E0315, source_line1_offset(s->src), "missing main");
        return false;
    }
    if (main_fn->ret_type.type != TY_I32 || main_fn->nparams != 0) {
        diag_set(s->diag, E0315, main_fn->name.offset, "main must be i32 main()");
        return false;
    }
    return true;
}

static bool body_pass(Sema *s) {
    size_t fi;
    for (fi = 0; fi < s->prog->nfuncs; fi++) {
        FunctionDecl *fn = s->prog->funcs[fi];
        size_t pi;
        bool ok;

        s->cur_fn = fn;
        s->cur_ret = fn->ret_type.type;
        s->loop_depth = 0;
        s->next_slot = 0;
        s->local_types.items = NULL;
        s->local_types.len = 0;
        s->local_types.cap = 0;
        s->scope_count = 0;

        push_scope(s);
        for (pi = 0; pi < fn->nparams; pi++) {
            uint32_t slot = s->next_slot;
            Type t = fn->params[pi].type.type;
            s->next_slot++;
            typevec_append(s, t);
            scope_add(s, &s->scopes[s->scope_count - 1],
                      fn->params[pi].name, t, slot);
        }
        ok = check_block_items(s, fn->body);
        if (ok) {
            pop_scope(s);
        } else {
            pop_scope(s);
            return false;
        }
        if (s->cur_ret != TY_VOID) {
            if (!guarantees_return(fn->body)) {
                diag_set(s->diag, E0312, fn->body->u.block.rbrace_offset, NULL);
                return false;
            }
        }
        if (s->local_types.len > UINT32_MAX) {
            internal_error_fatal("too many local variables");
        }
        fn->local_count = (uint32_t)s->local_types.len;
        fn->local_types = s->local_types.items;
    }
    return true;
}

bool sema_check(Program *prog, const SourceFile *src, Arena *arena, Diag *diag) {
    Sema s;
    memset(&s, 0, sizeof(s));
    s.prog = prog;
    s.src = src;
    s.arena = arena;
    s.diag = diag;
    if (!signature_pass(&s)) {
        return false;
    }
    if (!main_check(&s)) {
        return false;
    }
    return body_pass(&s);
}
