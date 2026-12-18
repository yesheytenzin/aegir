#include "sema/sema.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"

const BuiltinSig SEMA_BUILTINS[BI_COUNT] = {
    {"print_i32", 9, 1, {{TID_I32, false, false}}, TID_VOID},
    {"print_i64", 9, 1, {{TID_I64, false, false}}, TID_VOID},
    {"print_u32", 9, 1, {{TID_U32, false, false}}, TID_VOID},
    {"print_u64", 9, 1, {{TID_U64, false, false}}, TID_VOID},
    {"print_str", 9, 1, {{TID_STR, false, false}}, TID_VOID},
    {"print_bool", 10, 1, {{TID_BOOL, false, false}}, TID_VOID},
    {"print_nl", 8, 0, {{0, false, false}}, TID_VOID},
    {"chan_create", 11, 1, {{TID_I32, false, false}}, TID_CHAN},
    {"chan_send", 9, 2, {{TID_CHAN, false, false},
                         {TID_I64, false, false}}, TID_BOOL},
    {"chan_recv", 9, 2, {{TID_CHAN, false, false},
                         {TID_I64, true, true}}, TID_BOOL},
    {"chan_close", 10, 1, {{TID_CHAN, false, false}}, TID_VOID},
    {"mutex_create", 12, 0, {{0, false, false}}, TID_MUTEX},
    {"mutex_lock", 10, 1, {{TID_MUTEX, false, false}}, TID_VOID},
    {"mutex_unlock", 12, 1, {{TID_MUTEX, false, false}}, TID_VOID},
    {"atomic_create", 13, 1, {{TID_I64, false, false}}, TID_ATOMIC},
    {"atomic_load", 11, 1, {{TID_ATOMIC, false, false}}, TID_I64},
    {"atomic_store", 12, 2, {{TID_ATOMIC, false, false},
                             {TID_I64, false, false}}, TID_VOID},
    {"atomic_add", 10, 2, {{TID_ATOMIC, false, false},
                           {TID_I64, false, false}}, TID_I64},
    {"atomic_cas", 10, 3, {{TID_ATOMIC, false, false},
                           {TID_I64, false, false},
                           {TID_I64, false, false}}, TID_I64},
    {"join", 4, 1, {{TID_THREAD, false, false}}, TID_VOID},
    {"detach", 6, 1, {{TID_THREAD, false, false}}, TID_VOID}
};

#define SEMA_MAX_SCOPES 260u
#define SEMA_MAX_LOOPS 260u
#define SEMA_MAX_AGG 16u
#define SEMA_MAX_VARIANTS 64u

typedef struct ScopeEntry {
    Ident name;
    TypeId type;
    uint32_t slot;
} ScopeEntry;

typedef struct Scope {
    ScopeEntry *entries;
    size_t len;
    size_t cap;
} Scope;

typedef struct TypeVec {
    TypeId *items;
    size_t len;
    size_t cap;
} TypeVec;

typedef struct U8Vec {
    uint8_t *items;
    size_t len;
    size_t cap;
} U8Vec;

typedef struct BorrowRec {
    uint32_t id;
    uint32_t target_slot;
    bool is_mut;
    bool is_match;
} BorrowRec;

typedef struct Sema {
    Program *prog;
    const SourceFile *src;
    Arena *arena;
    Diag *diag;
    Scope scopes[SEMA_MAX_SCOPES];
    size_t scope_count;
    TypeVec local_types;
    U8Vec moved;
    BorrowRec *borrows;
    size_t nborrows;
    size_t borrows_cap;
    uint32_t next_borrow_id;
    size_t loop_limits[SEMA_MAX_LOOPS];
    size_t loop_top;
    uint32_t loop_depth;
    FunctionDecl *cur_fn;
    TypeId cur_ret;
    bool contract_mode;
    bool contract_ensures;
    uint32_t contract_counts[4];
} Sema;

typedef enum STypeKind {
    SK_REAL = 0,
    SK_INTLIT,
    SK_UNTYPED
} STypeKind;

typedef struct SType {
    STypeKind kind;
    TypeId type;
    bool lit_neg;
    uint64_t lit_mag;
    size_t lit_pos;
} SType;

static bool ident_eq(Ident a, Ident b) {
    return a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static bool ident_eq_cstr(Ident a, const char *s, size_t n) {
    return a.len == n && memcmp(a.data, s, n) == 0;
}

static const TypeDef *type_def(const Sema *s, TypeId id) {
    if ((size_t)id >= s->prog->ntypes) {
        internal_error_fatal("type id out of range");
    }
    return &s->prog->types[id];
}

static TypeKind type_kind(const Sema *s, TypeId id) {
    return type_def(s, id)->kind;
}

static bool type_is_integer_id(const Sema *s, TypeId id) {
    return typekind_is_integer(type_kind(s, id));
}

static bool type_is_ref_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    return k == TY_REF_SHARED || k == TY_REF_MUT;
}

static bool type_is_ref_mut_id(const Sema *s, TypeId id) {
    return type_kind(s, id) == TY_REF_MUT;
}

static bool type_is_copy_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    if (typekind_is_copy_value(k)) {
        return true;
    }
    return k == TY_REF_SHARED || k == TY_REF_MUT;
}

static bool type_is_send_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    if (k == TY_THREAD || k == TY_REF_SHARED || k == TY_REF_MUT ||
        k == TY_VOID) {
        return false;
    }
    return typekind_is_copy_value(k) || k == TY_STRUCT || k == TY_ENUM;
}

static TypeId intern_ref(Sema *s, TypeId inner, bool is_mut) {
    TypeKind want = is_mut ? TY_REF_MUT : TY_REF_SHARED;
    size_t i;
    TypeDef td;
    for (i = TY_THREAD + 1u; i < s->prog->ntypes; i++) {
        if (s->prog->types[i].kind == want &&
            s->prog->types[i].base == inner) {
            return (TypeId)i;
        }
    }
    if (s->prog->ntypes == s->prog->types_cap) {
        size_t new_cap = s->prog->types_cap == 0 ? 16 : s->prog->types_cap * 2;
        if (new_cap < s->prog->types_cap) {
            internal_error_fatal("type table vector overflow");
        }
        s->prog->types = (TypeDef *)arena_grow(
            s->arena, s->prog->types, s->prog->ntypes, new_cap,
            sizeof(TypeDef));
        s->prog->types_cap = new_cap;
    }
    memset(&td, 0, sizeof(td));
    td.kind = want;
    td.base = inner;
    s->prog->types[s->prog->ntypes] = td;
    return (TypeId)s->prog->ntypes++;
}

static bool lookup_named_type(const Sema *s, Ident name, TypeId *out,
                              TypeKind *out_kind) {
    size_t i;
    if (ident_eq_cstr(name, SEMA_THREAD_TYPE_NAME,
                      sizeof(SEMA_THREAD_TYPE_NAME) - 1u)) {
        *out = TID_THREAD;
        if (out_kind != NULL) {
            *out_kind = TY_THREAD;
        }
        return true;
    }
    for (i = 0; i < s->prog->nstructs; i++) {
        StructDecl *sd = s->prog->structs[i];
        if (ident_eq(sd->name, name)) {
            *out = sd->type_id;
            if (out_kind != NULL) {
                *out_kind = TY_STRUCT;
            }
            return true;
        }
    }
    for (i = 0; i < s->prog->nenums; i++) {
        EnumDecl *ed = s->prog->enums[i];
        if (ident_eq(ed->name, name)) {
            *out = ed->type_id;
            if (out_kind != NULL) {
                *out_kind = TY_ENUM;
            }
            return true;
        }
    }
    return false;
}

static const StructDecl *struct_of_type(const Sema *s, TypeId id) {
    const TypeDef *td = type_def(s, id);
    if (td->kind != TY_STRUCT || td->st == NULL) {
        return NULL;
    }
    return td->st;
}

static bool type_is_ffi_safe(Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    if (k == TY_BOOL || typekind_is_integer(k)) {
        return true;
    }
    if (k == TY_STRUCT) {
        const StructDecl *sd = struct_of_type(s, id);
        size_t i;
        if (sd == NULL) {
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (!type_is_ffi_safe(s, sd->fields[i].type.resolved)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

static bool type_is_scalar_copy_kind(TypeKind k) {
    return typekind_is_copy_scalar(k);
}

static const EnumDecl *enum_of_type(const Sema *s, TypeId id) {
    const TypeDef *td = type_def(s, id);
    if (td->kind != TY_ENUM || td->en == NULL) {
        return NULL;
    }
    return td->en;
}

static void set_real(Expr *e, TypeId t) {
    e->resolved_type = t;
}

static void set_const_lit(Expr *e, TypeId t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    e->resolved_type = t;
    e->has_int_const = true;
    e->int_const_neg = neg;
    e->int_const_mag = mag;
}

static SType make_real(TypeId t) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_REAL;
    out.type = t;
    return out;
}

static SType make_untyped(void) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_UNTYPED;
    return out;
}

static SType make_intlit(bool neg, uint64_t mag, size_t pos) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_INTLIT;
    out.lit_neg = (mag == 0) ? false : neg;
    out.lit_mag = mag;
    out.lit_pos = pos;
    return out;
}

static bool range_ok(TypeId t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    switch ((TypeKind)t) {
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
        if (ident_eq_cstr(name, SEMA_BUILTINS[i].name,
                          SEMA_BUILTINS[i].name_len)) {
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
        if (ident_eq_cstr(name, SEMA_BUILTINS[i].name,
                          SEMA_BUILTINS[i].name_len)) {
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

static void scope_add(Sema *s, Scope *sc, Ident name, TypeId type,
                      uint32_t slot) {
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

static bool lookup_local(Sema *s, Ident name, TypeId *out_type,
                         uint32_t *out_slot) {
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

static void typevec_append(Sema *s, TypeId t) {
    TypeVec *v = &s->local_types;
    U8Vec *m = &s->moved;
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 8 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("type vector overflow");
        }
        v->items = (TypeId *)arena_grow(s->arena, v->items, v->len, new_cap,
                                        sizeof(TypeId));
        v->cap = new_cap;
    }
    if (m->len == m->cap) {
        size_t new_cap = m->cap == 0 ? 8 : m->cap * 2;
        if (new_cap < m->cap) {
            internal_error_fatal("moved vector overflow");
        }
        m->items = (uint8_t *)arena_grow(s->arena, m->items, m->len, new_cap,
                                         sizeof(uint8_t));
        m->cap = new_cap;
    }
    v->items[v->len++] = t;
    m->items[m->len++] = 0;
}

static uint32_t alloc_slot(Sema *s, TypeId t) {
    uint32_t slot;
    if (s->local_types.len >= (size_t)UINT32_MAX) {
        internal_error_fatal("too many local variables");
    }
    slot = (uint32_t)s->local_types.len;
    typevec_append(s, t);
    return slot;
}

static bool has_borrow_any(const Sema *s, uint32_t slot) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].target_slot == slot) {
            return true;
        }
    }
    return false;
}

static bool has_mut_borrow(const Sema *s, uint32_t slot) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].target_slot == slot && s->borrows[i].is_mut) {
            return true;
        }
    }
    return false;
}

static uint32_t add_borrow(Sema *s, uint32_t slot, bool is_mut, bool is_match) {
    BorrowRec *br;
    if (s->nborrows == s->borrows_cap) {
        size_t new_cap = s->borrows_cap == 0 ? 8 : s->borrows_cap * 2;
        if (new_cap < s->borrows_cap) {
            internal_error_fatal("borrow vector overflow");
        }
        s->borrows = (BorrowRec *)arena_grow(s->arena, s->borrows,
                                             s->nborrows, new_cap,
                                             sizeof(BorrowRec));
        s->borrows_cap = new_cap;
    }
    br = &s->borrows[s->nborrows++];
    br->id = s->next_borrow_id++;
    br->target_slot = slot;
    br->is_mut = is_mut;
    br->is_match = is_match;
    return br->id;
}

static void remove_borrow_id(Sema *s, uint32_t id) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].id == id) {
            s->borrows[i] = s->borrows[s->nborrows - 1];
            s->nborrows--;
            return;
        }
    }
}

static void clear_temp_borrows(Sema *s) {
    size_t i;
    size_t w = 0;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].is_match) {
            if (w != i) {
                s->borrows[w] = s->borrows[i];
            }
            w++;
        }
    }
    s->nborrows = w;
}

static uint8_t *moved_snapshot(const Sema *s, size_t n) {
    uint8_t *snap = (uint8_t *)xmalloc_or_fatal(n == 0 ? 1 : n);
    if (n > 0) {
        memcpy(snap, s->moved.items, n);
    }
    return snap;
}

static void moved_restore(Sema *s, size_t n, const uint8_t *snap) {
    if (n > 0) {
        memcpy(s->moved.items, snap, n);
    }
}

static bool report_mismatch(Sema *s, Expr *e, DiagCode mismatch,
                            size_t mismatch_pos) {
    size_t off = (mismatch_pos != SIZE_MAX) ? mismatch_pos : e->span.offset;
    diag_set(s->diag, mismatch, off, NULL);
    return false;
}

static bool resolve_base_type(Sema *s, const TypeRef *tr, TypeId *out) {
    if (!tr->is_named) {
        TypeId id = (TypeId)tr->builtin;
        if ((size_t)id > (size_t)TID_THREAD) {
            internal_error_fatal("invalid builtin type kind");
        }
        *out = id;
        return true;
    }
    {
        TypeId found = TID_INVALID;
        TypeKind kind = TY_VOID;
        if (!lookup_named_type(s, tr->name, &found, &kind)) {
            diag_set(s->diag, E0303, tr->base_span.offset, NULL);
            return false;
        }
        *out = found;
        return true;
    }
}

static bool resolve_type(Sema *s, TypeRef *tr, bool allow_ref) {
    if (tr->is_ref) {
        TypeId inner;
        if (!allow_ref) {
            diag_set(s->diag, E0327, tr->span.offset, NULL);
            return false;
        }
        if (!resolve_base_type(s, tr, &inner)) {
            return false;
        }
        if (type_kind(s, inner) == TY_VOID) {
            diag_set(s->diag, E0319, tr->base_span.offset, NULL);
            return false;
        }
        tr->resolved = intern_ref(s, inner, tr->ref_mut);
        return true;
    }
    if (!resolve_base_type(s, tr, &tr->resolved)) {
        return false;
    }
    return true;
}

static bool synth(Sema *s, Expr *e, SType *out);
static bool check_expr(Sema *s, Expr *e, TypeId want, DiagCode mismatch,
                       size_t mismatch_pos);

static bool consume_value(Sema *s, Expr *e) {
    switch (e->kind) {
    case EX_GROUP:
        return consume_value(s, e->u.group.inner);
    case EX_VAR: {
        TypeId t = e->resolved_type;
        uint32_t slot = e->local_slot;
        if (type_is_copy_id(s, t)) {
            return true;
        }
        if ((size_t)slot >= s->moved.len) {
            internal_error_fatal("bad local slot in move check");
        }
        if (s->moved.items[slot]) {
            diag_set(s->diag, E0401, e->span.offset, NULL);
            return false;
        }
        if (s->loop_top > 0 &&
            (size_t)slot < s->loop_limits[s->loop_top - 1]) {
            diag_set(s->diag, E0401, e->span.offset,
                     "cannot move outer value inside loop");
            return false;
        }
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0402, e->span.offset, NULL);
            return false;
        }
        s->moved.items[slot] = 1;
        return true;
    }
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF) {
            if (!type_is_copy_id(s, e->resolved_type)) {
                diag_set(s->diag, E0407, e->u.unary.op_offset, NULL);
                return false;
            }
        }
        return true;
    case EX_FIELD:
        return true;
    default:
        return true;
    }
}

static bool check_untyped(Sema *s, Expr *e, TypeId want, DiagCode mismatch,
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
            if (!check_expr(s, e->u.chain.rest[i], want, mismatch,
                            mismatch_pos)) {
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
        if (want != TID_I32 && want != TID_I64) {
            diag_set(s->diag, E0314, e->u.unary.op_offset, NULL);
            return false;
        }
        if (!check_expr(s, e->u.unary.operand, want, mismatch, mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    case EX_INT:
        if (!type_is_integer_id(s, want)) {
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

static bool check_expr(Sema *s, Expr *e, TypeId want, DiagCode mismatch,
                       size_t mismatch_pos) {
    SType st;
    if (!synth(s, e, &st)) {
        return false;
    }
    if (st.kind == SK_INTLIT) {
        if (type_is_integer_id(s, want)) {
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
        if (!type_is_integer_id(s, want)) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        return check_untyped(s, e, want, mismatch, mismatch_pos);
    }
    if (st.type == want) {
        set_real(e, st.type);
        return consume_value(s, e);
    }
    return report_mismatch(s, e, mismatch, mismatch_pos);
}

static bool stype_is_real_int(const Sema *s, const SType *x) {
    return x->kind == SK_REAL && type_is_integer_id(s, x->type);
}

static bool stype_is_intlike(const Sema *s, const SType *x) {
    return stype_is_real_int(s, x) || x->kind == SK_INTLIT ||
           x->kind == SK_UNTYPED;
}

static bool unify_int_pair(Sema *s, Expr *lexpr, const SType *a, Expr *rexpr,
                           const SType *b, size_t op_off, TypeId *out_ty,
                           bool *out_untyped) {
    if ((a->kind == SK_REAL && !type_is_integer_id(s, a->type)) ||
        (b->kind == SK_REAL && !type_is_integer_id(s, b->type))) {
        diag_set(s->diag, E0314, op_off, NULL);
        return false;
    }
    if (stype_is_real_int(s, a) && stype_is_real_int(s, b)) {
        if (a->type != b->type) {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_int(s, a)) {
        if (!check_expr(s, rexpr, a->type, E0314, op_off)) {
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_int(s, b)) {
        if (!check_expr(s, lexpr, b->type, E0314, op_off)) {
            return false;
        }
        *out_ty = b->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_intlike(s, a) && stype_is_intlike(s, b)) {
        *out_ty = TID_INVALID;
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
        if ((a.kind == SK_REAL && !type_is_integer_id(s, a.type)) ||
            (b.kind == SK_REAL && !type_is_integer_id(s, b.type))) {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
        if (stype_is_real_int(s, &a) && stype_is_real_int(s, &b)) {
            if (a.type != b.type) {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        } else if (stype_is_real_int(s, &a)) {
            if (!check_expr(s, rhs, a.type, E0314, op_off)) {
                return false;
            }
        } else if (stype_is_real_int(s, &b)) {
            TypeId want = b.type;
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
                    if (!check_expr(s, e->u.chain.rest[j], want, E0314,
                                    op_off)) {
                        return false;
                    }
                }
            }
            a = make_real(want);
        } else {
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
            if (left.kind == SK_REAL && left.type == TID_BOOL &&
                b.kind == SK_REAL && b.type == TID_BOOL) {
                /* bool == bool */
            } else if (stype_is_intlike(s, &left) &&
                       stype_is_intlike(s, &b)) {
                TypeId ty = TID_INVALID;
                bool untyped = false;
                if (!unify_int_pair(s, left_expr, &left, rhs, &b, op_off,
                                    &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected left operand");
                    }
                    if (!check_expr(s, left_expr, TID_I32, E0314, op_off) ||
                        !check_expr(s, rhs, TID_I32, E0314, op_off)) {
                        return false;
                    }
                }
            } else {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        } else {
            if (stype_is_intlike(s, &left) && stype_is_intlike(s, &b)) {
                TypeId ty = TID_INVALID;
                bool untyped = false;
                if (!unify_int_pair(s, left_expr, &left, rhs, &b, op_off,
                                    &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected left operand");
                    }
                    if (!check_expr(s, left_expr, TID_I32, E0314, op_off) ||
                        !check_expr(s, rhs, TID_I32, E0314, op_off)) {
                        return false;
                    }
                }
            } else {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        }
        left = make_real(TID_BOOL);
        left_expr = NULL;
    }
    set_real(e, TID_BOOL);
    *out = make_real(TID_BOOL);
    return true;
}

static bool synth_logical_chain(Sema *s, Expr *e, SType *out) {
    Expr *first = e->u.chain.first;
    size_t i;
    size_t first_off = e->u.chain.ops[0].offset;
    if (!check_expr(s, first, TID_BOOL, E0314, first_off)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        if (!check_expr(s, e->u.chain.rest[i], TID_BOOL, E0314,
                        e->u.chain.ops[i].offset)) {
            return false;
        }
    }
    set_real(e, TID_BOOL);
    *out = make_real(TID_BOOL);
    return true;
}

static bool synth_call(Sema *s, Expr *e, SType *out) {
    BuiltinId bid;
    bool is_builtin;
    FunctionDecl *fn = NULL;
    TypeId ret;
    size_t nparams = 0;
    size_t i;
    if (s->contract_mode) {
        diag_set(s->diag, E0333, e->u.call.callee.offset,
                 "contract expressions are pure and cannot call functions");
        return false;
    }
    is_builtin = builtin_lookup(e->u.call.callee, &bid);
    if (!is_builtin) {
        fn = function_lookup(s, e->u.call.callee);
        if (fn == NULL) {
            diag_set(s->diag, E0318, e->u.call.callee.offset, NULL);
            return false;
        }
    }
    if (is_builtin) {
        nparams = SEMA_BUILTINS[bid].nparams;
        ret = SEMA_BUILTINS[bid].return_type;
    } else {
        nparams = fn->nparams;
        ret = fn->ret_type_id;
    }
    if (e->u.call.nargs != nparams) {
        diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
        return false;
    }
    {
        size_t borrow_mark = s->nborrows;
        for (i = 0; i < nparams; i++) {
            Expr *arg = e->u.call.args[i];
            TypeId want;
            if (is_builtin) {
                const BuiltinParam *bp = &SEMA_BUILTINS[bid].params[i];
                if (bp->is_ref) {
                    want = intern_ref(s, bp->type, bp->is_mut);
                } else {
                    want = bp->type;
                }
            } else {
                want = fn->params[i].type.resolved;
            }
            bool handled_ref = false;
            if (type_is_ref_id(s, want) && arg->kind == EX_VAR) {
                TypeId local_ty;
                uint32_t slot;
                if (lookup_local(s, arg->u.var.name, &local_ty, &slot) &&
                    local_ty == want && type_is_ref_id(s, local_ty)) {
                    bool arg_mut = type_is_ref_mut_id(s, local_ty);
                    if (arg_mut ? has_borrow_any(s, slot)
                                : has_mut_borrow(s, slot)) {
                        diag_set(s->diag, E0402, arg->span.offset, NULL);
                        return false;
                    }
                    arg->local_slot = slot;
                    set_real(arg, want);
                    (void)add_borrow(s, slot, arg_mut, false);
                    handled_ref = true;
                }
            }
            if (handled_ref) {
                continue;
            }
            if (!check_expr(s, arg, want, E0306, SIZE_MAX)) {
                return false;
            }
        }
        if (s->nborrows > borrow_mark) {
            s->nborrows = borrow_mark;
        }
    }
    e->call_is_builtin = is_builtin;
    e->call_target = is_builtin ? (uint32_t)bid : fn->index;
    set_real(e, ret);
    *out = make_real(ret);
    return true;
}

static bool synth_field(Sema *s, Expr *e, SType *out) {
    SType base_st;
    TypeId bty;
    TypeId struct_id;
    const StructDecl *sd;
    size_t i;
    if (!synth(s, e->u.field.base, &base_st)) {
        return false;
    }
    if (base_st.kind != SK_REAL) {
        return report_mismatch(s, e, E0322, e->u.field.field.offset);
    }
    bty = base_st.type;
    if (type_is_ref_id(s, bty)) {
        TypeId inner = type_def(s, bty)->base;
        if (type_kind(s, inner) != TY_STRUCT) {
            diag_set(s->diag, E0322, e->u.field.field.offset, NULL);
            return false;
        }
        struct_id = inner;
    } else if (type_kind(s, bty) == TY_STRUCT) {
        struct_id = bty;
    } else {
        diag_set(s->diag, E0322, e->u.field.field.offset, NULL);
        return false;
    }
    sd = struct_of_type(s, struct_id);
    if (sd == NULL) {
        internal_error_fatal("missing struct declaration for field access");
    }
    for (i = 0; i < sd->nfields; i++) {
        if (ident_eq(sd->fields[i].name, e->u.field.field)) {
            TypeId fty = sd->fields[i].type.resolved;
            e->field_index = (uint32_t)i;
            set_real(e, fty);
            *out = make_real(fty);
            return true;
        }
    }
    diag_set(s->diag, E0320, e->u.field.field.offset, NULL);
    return false;
}

static bool synth_borrow(Sema *s, Expr *e, SType *out) {
    Expr *op = e->u.borrow.operand;
    TypeId ty;
    uint32_t slot;
    TypeId ref_ty;
    if (op == NULL || op->kind != EX_VAR) {
        diag_set(s->diag, E0405, e->u.borrow.amp_offset, NULL);
        return false;
    }
    if (!lookup_local(s, op->u.var.name, &ty, &slot)) {
        if (function_name_any(s, op->u.var.name)) {
            diag_set(s->diag, E0316, op->u.var.name.offset, NULL);
        } else {
            diag_set(s->diag, E0301, op->u.var.name.offset, NULL);
        }
        return false;
    }
    op->local_slot = slot;
    set_real(op, ty);
    if (type_is_ref_id(s, ty)) {
        diag_set(s->diag, E0405, e->u.borrow.amp_offset, NULL);
        return false;
    }
    if (s->moved.items[slot]) {
        diag_set(s->diag, E0401, op->u.var.name.offset, NULL);
        return false;
    }
    if (e->u.borrow.is_mut) {
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0402, e->u.borrow.amp_offset, NULL);
            return false;
        }
    } else if (has_mut_borrow(s, slot)) {
        diag_set(s->diag, E0402, e->u.borrow.amp_offset, NULL);
        return false;
    }
    (void)add_borrow(s, slot, e->u.borrow.is_mut, false);
    ref_ty = intern_ref(s, ty, e->u.borrow.is_mut);
    set_real(e, ref_ty);
    *out = make_real(ref_ty);
    return true;
}

static bool synth_variant(Sema *s, Expr *e, SType *out) {
    TypeId tid = TID_INVALID;
    TypeKind kind = TY_VOID;
    const EnumDecl *ed;
    size_t vi;
    const VariantDecl *vd = NULL;
    size_t j;
    if (!lookup_named_type(s, e->u.variant.type_name, &tid, &kind)) {
        diag_set(s->diag, E0303, e->u.variant.name_offset, NULL);
        return false;
    }
    if (kind != TY_ENUM) {
        diag_set(s->diag, E0323, e->u.variant.name_offset, NULL);
        return false;
    }
    ed = enum_of_type(s, tid);
    if (ed == NULL) {
        internal_error_fatal("missing enum declaration");
    }
    for (vi = 0; vi < ed->nvariants; vi++) {
        if (ident_eq(ed->variants[vi].name, e->u.variant.variant)) {
            vd = &ed->variants[vi];
            break;
        }
    }
    if (vd == NULL) {
        diag_set(s->diag, E0323, e->u.variant.variant_offset, NULL);
        return false;
    }
    if (e->u.variant.nargs != vd->npayload) {
        diag_set(s->diag, E0305, e->u.variant.variant_offset, NULL);
        return false;
    }
    for (j = 0; j < vd->npayload; j++) {
        TypeId pty = vd->payload[j].resolved;
        if (!check_expr(s, e->u.variant.args[j], pty, E0306, SIZE_MAX)) {
            return false;
        }
    }
    e->variant_index = (uint32_t)vi;
    set_real(e, tid);
    *out = make_real(tid);
    return true;
}

static bool synth_struct_lit(Sema *s, Expr *e, SType *out) {
    TypeId tid = TID_INVALID;
    TypeKind kind = TY_VOID;
    const StructDecl *sd;
    bool seen[SEMA_MAX_AGG];
    size_t i;
    memset(seen, 0, sizeof(seen));
    if (!lookup_named_type(s, e->u.struct_lit.type_name, &tid, &kind)) {
        diag_set(s->diag, E0303, e->u.struct_lit.name_offset, NULL);
        return false;
    }
    if (kind != TY_STRUCT) {
        diag_set(s->diag, E0322, e->u.struct_lit.name_offset, NULL);
        return false;
    }
    sd = struct_of_type(s, tid);
    if (sd == NULL) {
        internal_error_fatal("missing struct declaration");
    }
    if (e->u.struct_lit.nfields > SEMA_MAX_AGG) {
        internal_error_fatal("too many struct literal fields");
    }
    for (i = 0; i < e->u.struct_lit.nfields; i++) {
        FieldInit *fi = &e->u.struct_lit.fields[i];
        size_t idx;
        bool found = false;
        TypeId fty;
        uint32_t slot;
        for (idx = 0; idx < sd->nfields; idx++) {
            if (ident_eq(sd->fields[idx].name, fi->name)) {
                found = true;
                break;
            }
        }
        if (!found || idx >= sd->nfields) {
            diag_set(s->diag, E0320, fi->name.offset, NULL);
            return false;
        }
        if (seen[idx]) {
            diag_set(s->diag, E0302, fi->name.offset, NULL);
            return false;
        }
        seen[idx] = true;
        fi->field_index = (uint32_t)idx;
        fty = sd->fields[idx].type.resolved;
        if (!check_expr(s, fi->value, fty, E0304, SIZE_MAX)) {
            return false;
        }
        slot = alloc_slot(s, fty);
        fi->temp_slot = slot;
    }
    for (i = 0; i < sd->nfields; i++) {
        if (!seen[i]) {
            diag_set(s->diag, E0321, e->u.struct_lit.name_offset, NULL);
            return false;
        }
    }
    e->u.struct_lit.struct_type = tid;
    set_real(e, tid);
    *out = make_real(tid);
    return true;
}

static bool synth_cast(Sema *s, Expr *e, SType *out) {
    SType st;
    TypeId src;
    TypeId dst;
    TypeKind sk;
    TypeKind dk;
    if (!synth(s, e->u.cast.operand, &st)) {
        return false;
    }
    if (st.kind == SK_INTLIT || st.kind == SK_UNTYPED) {
        if (!check_expr(s, e->u.cast.operand, TID_I32, E0324,
                        e->u.cast.as_offset)) {
            return false;
        }
        src = TID_I32;
    } else if (st.kind == SK_REAL) {
        src = st.type;
        set_real(e->u.cast.operand, src);
        sk = type_kind(s, src);
        if (!typekind_is_integer(sk) && sk != TY_BOOL) {
            diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
            return false;
        }
    } else {
        diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
        return false;
    }
    if (!resolve_type(s, &e->u.cast.type, false)) {
        return false;
    }
    dst = e->u.cast.type.resolved;
    sk = type_kind(s, src);
    dk = type_kind(s, dst);
    if (!typekind_is_integer(dk)) {
        diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
        return false;
    }
    if (!typekind_is_integer(sk) && sk != TY_BOOL) {
        diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
        return false;
    }
    e->cast_target = (uint32_t)dst;
    set_real(e, dst);
    *out = make_real(dst);
    return true;
}

static bool synth_unary(Sema *s, Expr *e, SType *out) {
    if (e->u.unary.op == UNARY_DEREF) {
        Expr *op = e->u.unary.operand;
        TypeId ty;
        TypeId inner;
        uint32_t slot;
        if (op == NULL || op->kind != EX_VAR) {
            diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
            return false;
        }
        if (!lookup_local(s, op->u.var.name, &ty, &slot)) {
            if (function_name_any(s, op->u.var.name)) {
                diag_set(s->diag, E0316, op->u.var.name.offset, NULL);
            } else {
                diag_set(s->diag, E0301, op->u.var.name.offset, NULL);
            }
            return false;
        }
        op->local_slot = slot;
        set_real(op, ty);
        if (!type_is_ref_id(s, ty)) {
            diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
            return false;
        }
        if (has_mut_borrow(s, slot)) {
            diag_set(s->diag, E0402, e->u.unary.op_offset, NULL);
            return false;
        }
        inner = type_def(s, ty)->base;
        if (!type_is_copy_id(s, inner)) {
            diag_set(s->diag, E0407, e->u.unary.op_offset, NULL);
            return false;
        }
        set_real(e, inner);
        *out = make_real(inner);
        return true;
    }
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
        if (a.kind == SK_REAL &&
            (a.type == TID_I32 || a.type == TID_I64)) {
            set_real(e, a.type);
            *out = a;
            return true;
        }
        diag_set(s->diag, E0314, e->u.unary.op_offset, NULL);
        return false;
    }
    if (!check_expr(s, e->u.unary.operand, TID_BOOL, E0314,
                    e->u.unary.op_offset)) {
        return false;
    }
    set_real(e, TID_BOOL);
    *out = make_real(TID_BOOL);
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

static bool synth_spawn(Sema *s, Expr *e, SType *out) {
    BuiltinId bid;
    FunctionDecl *fn;
    size_t i;
    if (builtin_lookup(e->u.spawn.callee, &bid)) {
        (void)bid;
        diag_set(s->diag, E0331, e->u.spawn.callee.offset, NULL);
        return false;
    }
    fn = function_lookup(s, e->u.spawn.callee);
    if (fn == NULL) {
        diag_set(s->diag, E0318, e->u.spawn.callee.offset, NULL);
        return false;
    }
    if (fn->is_extern || fn->body == NULL || fn->ret_type_id != TID_VOID) {
        diag_set(s->diag, E0331, e->u.spawn.callee.offset, NULL);
        return false;
    }
    if (e->u.spawn.nargs != fn->nparams) {
        diag_set(s->diag, E0305, e->u.spawn.callee.offset, NULL);
        return false;
    }
    for (i = 0; i < fn->nparams; i++) {
        TypeId want = fn->params[i].type.resolved;
        Expr *arg = e->u.spawn.args[i];
        if (!type_is_send_id(s, want)) {
            diag_set(s->diag, E0332, arg->span.offset, NULL);
            return false;
        }
        if (!check_expr(s, arg, want, E0306, SIZE_MAX)) {
            return false;
        }
    }
    e->call_target = fn->index;
    set_real(e, TID_THREAD);
    *out = make_real(TID_THREAD);
    return true;
}

static bool synth(Sema *s, Expr *e, SType *out) {
    switch (e->kind) {
    case EX_INT:
        *out = make_intlit(false, e->u.int_lit.value, e->span.offset);
        return true;
    case EX_BOOL:
        set_real(e, TID_BOOL);
        *out = make_real(TID_BOOL);
        return true;
    case EX_STR:
        set_real(e, TID_STR);
        *out = make_real(TID_STR);
        return true;
    case EX_VAR: {
        TypeId ty;
        uint32_t slot;
        if (lookup_local(s, e->u.var.name, &ty, &slot)) {
            e->local_slot = slot;
            if ((size_t)slot >= s->moved.len) {
                internal_error_fatal("bad local slot");
            }
            if (s->moved.items[slot]) {
                diag_set(s->diag, E0401, e->u.var.name.offset, NULL);
                return false;
            }
            if (has_mut_borrow(s, slot)) {
                diag_set(s->diag, E0402, e->u.var.name.offset, NULL);
                return false;
            }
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
    case EX_FIELD:
        return synth_field(s, e, out);
    case EX_BORROW:
        return synth_borrow(s, e, out);
    case EX_VARIANT:
        return synth_variant(s, e, out);
    case EX_STRUCT_LIT:
        return synth_struct_lit(s, e, out);
    case EX_CAST:
        return synth_cast(s, e, out);
    case EX_UNARY:
        return synth_unary(s, e, out);
    case EX_CHAIN:
        return synth_chain(s, e, out);
    case EX_SPAWN:
        return synth_spawn(s, e, out);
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
        if (st->u.if_s.then_stmt == NULL ||
            st->u.if_s.else_stmt == NULL) {
            return false;
        }
        return guarantees_return(st->u.if_s.then_stmt) &&
               guarantees_return(st->u.if_s.else_stmt);
    case ST_MATCH:
        if (st->u.match_s.narms == 0) {
            return false;
        }
        for (i = 0; i < st->u.match_s.narms; i++) {
            if (!guarantees_return(st->u.match_s.arms[i].body)) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

static bool check_stmt(Sema *s, Stmt *st);

static Ident synth_ident(Sema *s, const char *prefix, size_t index) {
    size_t plen = strlen(prefix);
    char buf[64];
    size_t n;
    Ident id;
    int w;
    w = snprintf(buf, sizeof(buf), "$%s%zu", prefix, index);
    if (w < 0 || (size_t)w >= sizeof(buf)) {
        internal_error_fatal("contract synthetic name overflow");
    }
    n = (size_t)w;
    {
        char *data = (char *)arena_alloc(s->arena, n + 1u);
        memcpy(data, buf, n + 1u);
        id.data = data;
        id.len = n;
        id.offset = 0;
    }
    (void)plen;
    return id;
}

static bool contract_type_ok(Sema *s, TypeId t) {
    return t == TID_BOOL || type_is_integer_id(s, t);
}

static bool contract_prewalk(Sema *s, FunctionDecl *fn, Expr *e,
                             bool function_clause, bool is_ensures) {
    size_t pi;
    switch (e->kind) {
    case EX_INT:
    case EX_BOOL:
        return true;
    case EX_GROUP:
        return contract_prewalk(s, fn, e->u.group.inner, function_clause,
                                is_ensures);
    case EX_VAR: {
        TypeId ty;
        uint32_t slot;
        if (function_clause && ident_eq_cstr(e->u.var.name, "result", 6)) {
            if (!is_ensures) {
                diag_set(s->diag, E0333, e->span.offset,
                         "result is only available in ensures");
                return false;
            }
            if (fn->ret_type_id == TID_VOID ||
                !contract_type_ok(s, fn->ret_type_id)) {
                diag_set(s->diag, E0333, e->span.offset,
                         "result requires a bool or integer return type");
                return false;
            }
            if (fn->result_slot == UINT32_MAX) {
                fn->result_slot = alloc_slot(s, fn->ret_type_id);
                fn->uses_result = true;
                scope_add(s, &s->scopes[s->scope_count - 1],
                          synth_ident(s, "result", 0), fn->ret_type_id,
                          fn->result_slot);
            }
            e->u.var.name = synth_ident(s, "result", 0);
            return true;
        }
        if (lookup_local(s, e->u.var.name, &ty, &slot)) {
            if (!contract_type_ok(s, ty)) {
                diag_set(s->diag, E0333, e->span.offset,
                         "contract expressions support only bool and integer values");
                return false;
            }
            return true;
        }
        if (function_clause && fn != NULL) {
            for (pi = 0; pi < fn->nparams; pi++) {
                if (ident_eq(fn->params[pi].name, e->u.var.name)) {
                    diag_set(s->diag, E0333, e->span.offset,
                             "contract expression is outside contract scope");
                    return false;
                }
            }
        }
        diag_set(s->diag, E0333, e->span.offset,
                 "contract expression references an unknown name");
        return false;
    }
    case EX_CALL: {
        if (!function_clause || !is_ensures || fn == NULL ||
            !ident_eq_cstr(e->u.call.callee, "old", 3) ||
            e->u.call.nargs != 1 ||
            e->u.call.args[0]->kind != EX_VAR) {
            diag_set(s->diag, E0333, e->u.call.callee.offset,
                     "contract expressions support only old(param) in ensures");
            return false;
        }
        {
            Ident pname = e->u.call.args[0]->u.var.name;
            size_t idx;
            bool found = false;
            for (idx = 0; idx < fn->nparams; idx++) {
                if (ident_eq(fn->params[idx].name, pname)) {
                    TypeId pty = fn->params[idx].type.resolved;
                    uint32_t oslot;
                    Ident sid;
                    if (!contract_type_ok(s, pty)) {
                        diag_set(s->diag, E0333,
                                 e->u.call.args[0]->span.offset,
                                 "old() requires a bool or integer parameter");
                        return false;
                    }
                    if (fn->old_slots == NULL) {
                        diag_set(s->diag, E0333, e->span.offset,
                                 "old() is unavailable");
                        return false;
                    }
                    if (fn->old_slots[idx] == UINT32_MAX) {
                        oslot = alloc_slot(s, pty);
                        fn->old_slots[idx] = oslot;
                        scope_add(s, &s->scopes[s->scope_count - 1],
                                  synth_ident(s, "old", idx), pty, oslot);
                    }
                    sid = synth_ident(s, "old", idx);
                    e->kind = EX_VAR;
                    memset(&e->u, 0, sizeof(e->u));
                    e->u.var.name = sid;
                    found = true;
                    break;
                }
            }
            if (!found) {
                diag_set(s->diag, E0333,
                         e->u.call.args[0]->span.offset,
                         "old() requires a parameter name");
                return false;
            }
            return true;
        }
    }
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF) {
            diag_set(s->diag, E0333, e->u.unary.op_offset,
                     "dereference is not supported in contract expressions");
            return false;
        }
        return contract_prewalk(s, fn, e->u.unary.operand, function_clause,
                                is_ensures);
    case EX_CHAIN: {
        size_t i;
        if (!contract_prewalk(s, fn, e->u.chain.first, function_clause,
                              is_ensures)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!contract_prewalk(s, fn, e->u.chain.rest[i],
                                  function_clause, is_ensures)) {
                return false;
            }
        }
        return true;
    }
    default:
        diag_set(s->diag, E0333, e->span.offset,
                 "expression is not supported in contract clauses");
        return false;
    }
}

static bool contract_postwalk(Sema *s, const Expr *e) {
    switch (e->kind) {
    case EX_INT:
    case EX_BOOL:
    case EX_VAR:
    case EX_CALL:
        break;
    case EX_GROUP:
        if (!contract_postwalk(s, e->u.group.inner)) {
            return false;
        }
        break;
    case EX_UNARY:
        if (!contract_postwalk(s, e->u.unary.operand)) {
            return false;
        }
        break;
    case EX_CHAIN: {
        size_t i;
        if (!contract_postwalk(s, e->u.chain.first)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!contract_postwalk(s, e->u.chain.rest[i])) {
                return false;
            }
        }
        break;
    }
    default:
        return false;
    }
    if (e->resolved_type != TID_INVALID &&
        !contract_type_ok(s, e->resolved_type)) {
        diag_set(s->diag, E0333, e->span.offset,
                 "contract expressions support only bool and integer values");
        return false;
    }
    return true;
}

static bool check_contract_clause(Sema *s, ContractClause *cl,
                                  bool function_clause, bool is_ensures) {
    FunctionDecl *fn = function_clause ? s->cur_fn : NULL;
    bool ok;
    if (function_clause) {
        push_scope(s);
    }
    s->contract_mode = true;
    s->contract_ensures = is_ensures;
    ok = contract_prewalk(s, fn, cl->expr, function_clause, is_ensures);
    if (ok) {
        if (cl->kind == CONTRACT_DECREASES) {
            SType st;
            if (!synth(s, cl->expr, &st)) {
                ok = false;
            } else if (st.kind == SK_INTLIT || st.kind == SK_UNTYPED) {
                ok = check_expr(s, cl->expr, TID_I32, E0333, SIZE_MAX);
            } else if (st.kind == SK_REAL &&
                       type_is_integer_id(s, st.type)) {
                set_real(cl->expr, st.type);
                ok = true;
            } else {
                diag_set(s->diag, E0333, cl->expr->span.offset,
                         "decreases requires an integer expression");
                ok = false;
            }
        } else {
            ok = check_expr(s, cl->expr, TID_BOOL, E0333, SIZE_MAX);
        }
    }
    if (ok) {
        ok = contract_postwalk(s, cl->expr);
    }
    if (!ok && s->diag->code != DIAG_NONE && s->diag->code != E0333) {
        s->diag->code = E0333;
        s->diag->detail = "invalid contract expression";
    }
    s->contract_mode = false;
    if (function_clause) {
        pop_scope(s);
    }
    return ok;
}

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
    TypeRef *tr = &st->u.local.type;
    TypeId t;
    uint32_t slot;
    if (!resolve_type(s, tr, false)) {
        return false;
    }
    t = tr->resolved;
    if (type_kind(s, t) == TY_VOID) {
        diag_set(s->diag, E0319, tr->span.offset, NULL);
        return false;
    }
    if (scope_find_current(s, st->u.local.name) != NULL) {
        diag_set(s->diag, E0302, st->u.local.name.offset, NULL);
        return false;
    }
    if (!check_expr(s, st->u.local.init, t, E0304, SIZE_MAX)) {
        return false;
    }
    slot = alloc_slot(s, t);
    scope_add(s, &s->scopes[s->scope_count - 1], st->u.local.name, t, slot);
    st->u.local.slot = slot;
    return true;
}

static bool check_var_for_target(Sema *s, Expr *var, TypeId *out_type,
                                 uint32_t *out_slot) {
    TypeId ty;
    uint32_t slot;
    if (var->kind != EX_VAR) {
        internal_error_fatal("bad lvalue base expression");
    }
    if (!lookup_local(s, var->u.var.name, &ty, &slot)) {
        if (function_name_any(s, var->u.var.name)) {
            diag_set(s->diag, E0316, var->u.var.name.offset, NULL);
        } else {
            diag_set(s->diag, E0310, var->u.var.name.offset, NULL);
        }
        return false;
    }
    var->local_slot = slot;
    set_real(var, ty);
    *out_type = ty;
    *out_slot = slot;
    return true;
}

static bool check_lvalue(Sema *s, Expr *target, TypeId *out_type) {
    switch (target->kind) {
    case EX_VAR: {
        TypeId ty;
        uint32_t slot;
        if (!check_var_for_target(s, target, &ty, &slot)) {
            return false;
        }
        if (type_is_ref_id(s, ty)) {
            diag_set(s->diag, E0406, target->span.offset, NULL);
            return false;
        }
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0403, target->span.offset, NULL);
            return false;
        }
        *out_type = ty;
        return true;
    }
    case EX_FIELD: {
        Expr *base = target->u.field.base;
        TypeId bty;
        uint32_t root_slot;
        TypeId struct_id;
        const StructDecl *sd;
        size_t i;
        bool found = false;
        if (base->kind != EX_VAR) {
            SType tmp;
            if (!synth(s, base, &tmp)) {
                return false;
            }
            if (tmp.kind != SK_REAL || type_kind(s, tmp.type) != TY_STRUCT) {
                diag_set(s->diag, E0322,
                         target->u.field.field.offset, NULL);
                return false;
            }
            diag_set(s->diag, E0322, target->u.field.field.offset, NULL);
            return false;
        }
        if (!check_var_for_target(s, base, &bty, &root_slot)) {
            return false;
        }
        if (type_is_ref_id(s, bty)) {
            if (!type_is_ref_mut_id(s, bty)) {
                diag_set(s->diag, E0404, target->span.offset, NULL);
                return false;
            }
            struct_id = type_def(s, bty)->base;
            if (type_kind(s, struct_id) != TY_STRUCT) {
                diag_set(s->diag, E0322,
                         target->u.field.field.offset, NULL);
                return false;
            }
        } else {
            if (s->moved.items[root_slot]) {
                diag_set(s->diag, E0401, base->u.var.name.offset, NULL);
                return false;
            }
            if (has_borrow_any(s, root_slot)) {
                diag_set(s->diag, E0403, target->span.offset, NULL);
                return false;
            }
            if (type_kind(s, bty) != TY_STRUCT) {
                diag_set(s->diag, E0322,
                         target->u.field.field.offset, NULL);
                return false;
            }
            struct_id = bty;
        }
        sd = struct_of_type(s, struct_id);
        if (sd == NULL) {
            internal_error_fatal("missing struct declaration");
        }
        for (i = 0; i < sd->nfields; i++) {
            if (ident_eq(sd->fields[i].name, target->u.field.field)) {
                found = true;
                target->field_index = (uint32_t)i;
                *out_type = sd->fields[i].type.resolved;
                set_real(target, *out_type);
                break;
            }
        }
        if (!found) {
            diag_set(s->diag, E0320, target->u.field.field.offset, NULL);
            return false;
        }
        return true;
    }
    case EX_UNARY: {
        Expr *operand;
        TypeId oty;
        uint32_t oslot;
        if (target->u.unary.op != UNARY_DEREF ||
            target->u.unary.operand == NULL ||
            target->u.unary.operand->kind != EX_VAR) {
            internal_error_fatal("bad deref lvalue");
        }
        operand = target->u.unary.operand;
        if (!check_var_for_target(s, operand, &oty, &oslot)) {
            return false;
        }
        if (!type_is_ref_id(s, oty)) {
            diag_set(s->diag, E0329, target->u.unary.op_offset, NULL);
            return false;
        }
        if (!type_is_ref_mut_id(s, oty)) {
            diag_set(s->diag, E0404, target->span.offset, NULL);
            return false;
        }
        if (s->moved.items[oslot]) {
            diag_set(s->diag, E0401, operand->u.var.name.offset, NULL);
            return false;
        }
        *out_type = type_def(s, oty)->base;
        set_real(target, *out_type);
        return true;
    }
    default:
        internal_error_fatal("invalid assignment target");
        return false;
    }
}

static bool check_assign(Sema *s, Stmt *st) {
    TypeId target_type;
    if (!check_lvalue(s, st->u.assign.target, &target_type)) {
        return false;
    }
    if (!check_expr(s, st->u.assign.value, target_type, E0311, SIZE_MAX)) {
        return false;
    }
    if (st->u.assign.target->kind == EX_VAR) {
        uint32_t slot = st->u.assign.target->local_slot;
        if ((size_t)slot < s->moved.len) {
            s->moved.items[slot] = 0;
        }
    }
    return true;
}

static bool check_match(Sema *s, Stmt *st) {
    Expr *scr = st->u.match_s.scrutinee;
    TypeId sty;
    uint32_t sslot;
    const EnumDecl *ed;
    bool covered[SEMA_MAX_VARIANTS];
    size_t pre_len;
    uint8_t *pre_snap;
    uint8_t *accum;
    uint32_t match_borrow_id;
    size_t ai;

    if (scr == NULL || scr->kind != EX_VAR) {
        diag_set(s->diag, E0326, scr != NULL ? scr->span.offset
                                             : st->u.match_s.kw_offset, NULL);
        return false;
    }
    if (!lookup_local(s, scr->u.var.name, &sty, &sslot)) {
        if (function_name_any(s, scr->u.var.name)) {
            diag_set(s->diag, E0316, scr->u.var.name.offset, NULL);
        } else {
            diag_set(s->diag, E0301, scr->u.var.name.offset, NULL);
        }
        return false;
    }
    scr->local_slot = sslot;
    set_real(scr, sty);
    if (s->moved.items[sslot]) {
        diag_set(s->diag, E0401, scr->u.var.name.offset, NULL);
        return false;
    }
    if (type_kind(s, sty) != TY_ENUM) {
        diag_set(s->diag, E0326, scr->span.offset, NULL);
        return false;
    }
    ed = enum_of_type(s, sty);
    if (ed == NULL || ed->nvariants > SEMA_MAX_VARIANTS) {
        internal_error_fatal("invalid enum declaration");
    }
    if (has_mut_borrow(s, sslot)) {
        diag_set(s->diag, E0402, scr->u.var.name.offset, NULL);
        return false;
    }
    memset(covered, 0, sizeof(covered));
    st->u.match_s.scrutinee_slot = sslot;
    match_borrow_id = add_borrow(s, sslot, false, true);
    pre_len = s->local_types.len;
    pre_snap = moved_snapshot(s, pre_len);
    accum = (uint8_t *)xcalloc_or_fatal(pre_len == 0 ? 1 : pre_len, 1);

    for (ai = 0; ai < st->u.match_s.narms; ai++) {
        MatchArm *arm = &st->u.match_s.arms[ai];
        size_t vi;
        const VariantDecl *vd = NULL;
        size_t bi;
        size_t arm_depth;

        moved_restore(s, pre_len, pre_snap);

        if (ident_eq(arm->enum_name, ed->name) == false) {
            free(pre_snap);
            free(accum);
            remove_borrow_id(s, match_borrow_id);
            diag_set(s->diag, E0323, arm->enum_span.offset, NULL);
            return false;
        }
        for (vi = 0; vi < ed->nvariants; vi++) {
            if (ident_eq(ed->variants[vi].name, arm->variant)) {
                vd = &ed->variants[vi];
                break;
            }
        }
        if (vd == NULL) {
            free(pre_snap);
            free(accum);
            remove_borrow_id(s, match_borrow_id);
            diag_set(s->diag, E0323, arm->variant_span.offset, NULL);
            return false;
        }
        if (covered[vi]) {
            free(pre_snap);
            free(accum);
            remove_borrow_id(s, match_borrow_id);
            diag_set(s->diag, E0326, arm->variant_span.offset, NULL);
            return false;
        }
        if (arm->nbinds != vd->npayload) {
            free(pre_snap);
            free(accum);
            remove_borrow_id(s, match_borrow_id);
            diag_set(s->diag, E0326, arm->variant_span.offset, NULL);
            return false;
        }
        for (bi = 0; bi < arm->nbinds; bi++) {
            size_t bj;
            for (bj = 0; bj < bi; bj++) {
                if (ident_eq(arm->binds[bj], arm->binds[bi])) {
                    free(pre_snap);
                    free(accum);
                    remove_borrow_id(s, match_borrow_id);
                    diag_set(s->diag, E0302, arm->binds[bi].offset, NULL);
                    return false;
                }
            }
        }
        covered[vi] = true;
        arm->variant_index = (uint32_t)vi;
        if (arm->nbinds > 0) {
            arm->bind_slots = (uint32_t *)arena_alloc(
                s->arena, arm->nbinds * sizeof(uint32_t));
        } else {
            arm->bind_slots = NULL;
        }
        push_scope(s);
        arm_depth = s->scope_count;
        for (bi = 0; bi < arm->nbinds; bi++) {
            TypeId bty = vd->payload[bi].resolved;
            uint32_t bslot = alloc_slot(s, bty);
            arm->bind_slots[bi] = bslot;
            scope_add(s, &s->scopes[arm_depth - 1], arm->binds[bi], bty,
                      bslot);
        }
        if (!check_stmt(s, arm->body)) {
            pop_scope(s);
            free(pre_snap);
            free(accum);
            remove_borrow_id(s, match_borrow_id);
            return false;
        }
        pop_scope(s);
        for (bi = 0; bi < pre_len; bi++) {
            if (s->moved.items[bi]) {
                accum[bi] = 1;
            }
        }
    }
    for (ai = 0; ai < pre_len; ai++) {
        if (accum[ai]) {
            s->moved.items[ai] = 1;
        }
    }
    free(pre_snap);
    free(accum);
    remove_borrow_id(s, match_borrow_id);
    for (ai = 0; ai < ed->nvariants; ai++) {
        if (!covered[ai]) {
            diag_set(s->diag, E0325, st->u.match_s.kw_offset, NULL);
            return false;
        }
    }
    return true;
}

static bool check_stmt_inner(Sema *s, Stmt *st) {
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
    case ST_IF: {
        size_t pre_len;
        uint8_t *pre_snap;
        uint8_t *then_moved;
        size_t i;
        if (!check_expr(s, st->u.if_s.cond, TID_BOOL, E0307, SIZE_MAX)) {
            return false;
        }
        clear_temp_borrows(s);
        pre_len = s->local_types.len;
        pre_snap = moved_snapshot(s, pre_len);
        if (!check_stmt(s, st->u.if_s.then_stmt)) {
            free(pre_snap);
            return false;
        }
        then_moved = moved_snapshot(s, pre_len);
        moved_restore(s, pre_len, pre_snap);
        if (st->u.if_s.else_stmt != NULL) {
            if (!check_stmt(s, st->u.if_s.else_stmt)) {
                free(pre_snap);
                free(then_moved);
                return false;
            }
        }
        for (i = 0; i < pre_len; i++) {
            if (then_moved[i]) {
                s->moved.items[i] = 1;
            }
        }
        free(pre_snap);
        free(then_moved);
        return true;
    }
    case ST_WHILE: {
        size_t pre_len;
        uint8_t *pre_snap;
        size_t ci;
        if (s->loop_top >= SEMA_MAX_LOOPS) {
            internal_error_fatal("loop stack overflow");
        }
        for (ci = 0; ci < st->u.while_s.nclauses; ci++) {
            ContractClause *cl = &st->u.while_s.clauses[ci];
            if (!check_contract_clause(s, cl, false, false)) {
                return false;
            }
            cl->index = s->contract_counts[cl->kind]++;
            if (cl->kind == CONTRACT_DECREASES) {
                TypeId mt = cl->expr->resolved_type;
                cl->slot = alloc_slot(s, mt);
                cl->temp_slot = alloc_slot(s, mt);
            }
        }
        pre_len = s->local_types.len;
        pre_snap = moved_snapshot(s, pre_len);
        s->loop_limits[s->loop_top++] = pre_len;
        s->loop_depth++;
        if (!check_expr(s, st->u.while_s.cond, TID_BOOL, E0307, SIZE_MAX)) {
            s->loop_top--;
            s->loop_depth--;
            free(pre_snap);
            return false;
        }
        clear_temp_borrows(s);
        if (!check_stmt(s, st->u.while_s.body)) {
            s->loop_top--;
            s->loop_depth--;
            free(pre_snap);
            return false;
        }
        s->loop_top--;
        s->loop_depth--;
        moved_restore(s, pre_len, pre_snap);
        free(pre_snap);
        return true;
    }
    case ST_RETURN:
        if (st->u.return_s.value == NULL) {
            if (s->cur_ret != TID_VOID) {
                diag_set(s->diag, E0308, st->u.return_s.kw_offset, NULL);
                return false;
            }
            return true;
        }
        if (s->cur_ret == TID_VOID) {
            diag_set(s->diag, E0308, st->u.return_s.kw_offset, NULL);
            return false;
        }
        return check_expr(s, st->u.return_s.value, s->cur_ret, E0308,
                          SIZE_MAX);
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
            if (!check_expr(s, st->u.expr_s.expr, TID_I32, E0304,
                            SIZE_MAX)) {
                return false;
            }
            return true;
        }
        if (!consume_value(s, st->u.expr_s.expr)) {
            return false;
        }
        if (type_kind(s, st->u.expr_s.expr->resolved_type) == TY_THREAD) {
            diag_set(s->diag, E0331, st->u.expr_s.expr->span.offset, NULL);
            return false;
        }
        return true;
    }
    case ST_MATCH:
        return check_match(s, st);
    case ST_EMPTY:
        return true;
    }
    internal_error_fatal("unknown statement kind");
    return false;
}

static bool check_stmt(Sema *s, Stmt *st) {
    if (!check_stmt_inner(s, st)) {
        return false;
    }
    clear_temp_borrows(s);
    return true;
}

static bool check_type_decls(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nitems; i++) {
        TopItem *it = &s->prog->items[i];
        Ident name;
        size_t off;
        size_t j;
        if (it->kind == TOP_STRUCT) {
            StructDecl *sd = (StructDecl *)it->ptr;
            name = sd->name;
            off = sd->name_offset;
        } else if (it->kind == TOP_ENUM) {
            EnumDecl *ed = (EnumDecl *)it->ptr;
            name = ed->name;
            off = ed->name_offset;
        } else {
            continue;
        }
        if (ident_eq_cstr(name, SEMA_THREAD_TYPE_NAME,
                          sizeof(SEMA_THREAD_TYPE_NAME) - 1u)) {
            diag_set(s->diag, E0302, off, NULL);
            return false;
        }
        for (j = 0; j < i; j++) {
            TopItem *prev = &s->prog->items[j];
            Ident pname;
            if (prev->kind == TOP_STRUCT) {
                pname = ((StructDecl *)prev->ptr)->name;
            } else if (prev->kind == TOP_ENUM) {
                pname = ((EnumDecl *)prev->ptr)->name;
            } else {
                continue;
            }
            if (ident_eq(name, pname)) {
                diag_set(s->diag, E0302, off, NULL);
                return false;
            }
        }
    }
    for (i = 0; i < s->prog->nitems; i++) {
        TopItem *it = &s->prog->items[i];
        if (it->kind == TOP_STRUCT) {
            StructDecl *sd = (StructDecl *)it->ptr;
            size_t fi;
            for (fi = 0; fi < sd->nfields; fi++) {
                FieldDecl *fd = &sd->fields[fi];
                size_t fj;
                if (!resolve_type(s, &fd->type, false)) {
                    return false;
                }
                if (type_kind(s, fd->type.resolved) == TY_VOID) {
                    diag_set(s->diag, E0319, fd->type.span.offset, NULL);
                    return false;
                }
                if (!type_is_scalar_copy_kind(type_kind(s, fd->type.resolved))) {
                    diag_set(s->diag, E0328, fd->type.span.offset, NULL);
                    return false;
                }
                for (fj = 0; fj < fi; fj++) {
                    if (ident_eq(sd->fields[fj].name, fd->name)) {
                        diag_set(s->diag, E0302, fd->name.offset, NULL);
                        return false;
                    }
                }
            }
        } else if (it->kind == TOP_ENUM) {
            EnumDecl *ed = (EnumDecl *)it->ptr;
            size_t vi;
            for (vi = 0; vi < ed->nvariants; vi++) {
                VariantDecl *vd = &ed->variants[vi];
                size_t vj;
                size_t pi;
                for (vj = 0; vj < vi; vj++) {
                    if (ident_eq(ed->variants[vj].name, vd->name)) {
                        diag_set(s->diag, E0302, vd->name.offset, NULL);
                        return false;
                    }
                }
                for (pi = 0; pi < vd->npayload; pi++) {
                    TypeRef *pr = &vd->payload[pi];
                    if (!resolve_type(s, pr, false)) {
                        return false;
                    }
                    if (type_kind(s, pr->resolved) == TY_VOID) {
                        diag_set(s->diag, E0319, pr->span.offset, NULL);
                        return false;
                    }
                    if (!type_is_scalar_copy_kind(type_kind(s, pr->resolved))) {
                        diag_set(s->diag, E0328, pr->span.offset, NULL);
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

static bool signature_pass(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nfuncs; i++) {
        FunctionDecl *fn = s->prog->funcs[i];
        size_t pi;
        if (fn->is_extern) {
            if (fn->abi_len != 1u || fn->abi_data == NULL ||
                fn->abi_data[0] != (uint8_t)'C') {
                diag_set(s->diag, E0330, fn->abi_offset, NULL);
                return false;
            }
            if (fn->ret_type.is_ref) {
                diag_set(s->diag, E0330, fn->ret_type.span.offset, NULL);
                return false;
            }
            if (!resolve_type(s, &fn->ret_type, false)) {
                return false;
            }
            fn->ret_type_id = fn->ret_type.resolved;
            if (type_kind(s, fn->ret_type_id) != TY_VOID &&
                !type_is_ffi_safe(s, fn->ret_type_id)) {
                diag_set(s->diag, E0330, fn->ret_type.base_span.offset,
                         NULL);
                return false;
            }
            if (function_name_exists(s, fn->name, i)) {
                diag_set(s->diag, E0302, fn->name_offset, NULL);
                return false;
            }
            for (pi = 0; pi < fn->nparams; pi++) {
                Param *pm = &fn->params[pi];
                size_t pj;
                if (pm->type.is_ref) {
                    diag_set(s->diag, E0330, pm->type.span.offset, NULL);
                    return false;
                }
                if (!resolve_type(s, &pm->type, false)) {
                    return false;
                }
                if (type_kind(s, pm->type.resolved) == TY_VOID ||
                    !type_is_ffi_safe(s, pm->type.resolved)) {
                    diag_set(s->diag, E0330, pm->type.base_span.offset,
                             NULL);
                    return false;
                }
                for (pj = 0; pj < pi; pj++) {
                    if (ident_eq(fn->params[pj].name, pm->name)) {
                        diag_set(s->diag, E0313, pm->name.offset, NULL);
                        return false;
                    }
                }
            }
            fn->local_count = (uint32_t)fn->nparams;
            continue;
        }
        if (!resolve_type(s, &fn->ret_type, false)) {
            return false;
        }
        fn->ret_type_id = fn->ret_type.resolved;
        if (function_name_exists(s, fn->name, i)) {
            diag_set(s->diag, E0302, fn->name_offset, NULL);
            return false;
        }
        for (pi = 0; pi < fn->nparams; pi++) {
            Param *pm = &fn->params[pi];
            size_t pj;
            if (!resolve_type(s, &pm->type, true)) {
                return false;
            }
            if (!pm->type.is_ref &&
                type_kind(s, pm->type.resolved) == TY_VOID) {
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
    if (main_fn->is_extern || main_fn->ret_type_id != TID_I32 ||
        main_fn->nparams != 0) {
        diag_set(s->diag, E0315, main_fn->name_offset,
                 "main must be i32 main()");
        return false;
    }
    return true;
}

static bool body_pass(Sema *s) {
    size_t fi;
    for (fi = 0; fi < s->prog->nfuncs; fi++) {
        FunctionDecl *fn = s->prog->funcs[fi];
        size_t pi;
        size_t ci;
        bool ok;
        if (fn->is_extern) {
            continue;
        }
        s->cur_fn = fn;
        s->cur_ret = fn->ret_type_id;
        s->loop_depth = 0;
        s->loop_top = 0;
        s->scope_count = 0;
        s->contract_mode = false;
        s->contract_ensures = false;
        memset(s->contract_counts, 0, sizeof(s->contract_counts));
        s->local_types.items = NULL;
        s->local_types.len = 0;
        s->local_types.cap = 0;
        s->moved.items = NULL;
        s->moved.len = 0;
        s->moved.cap = 0;
        s->borrows = NULL;
        s->nborrows = 0;
        s->borrows_cap = 0;
        s->next_borrow_id = 1;

        push_scope(s);
        for (pi = 0; pi < fn->nparams; pi++) {
            TypeId t = fn->params[pi].type.resolved;
            uint32_t slot = alloc_slot(s, t);
            scope_add(s, &s->scopes[s->scope_count - 1],
                      fn->params[pi].name, t, slot);
        }
        fn->result_slot = UINT32_MAX;
        fn->uses_result = false;
        if (fn->nparams > 0) {
            fn->old_slots = (uint32_t *)arena_alloc(
                s->arena, fn->nparams * sizeof(uint32_t));
            for (pi = 0; pi < fn->nparams; pi++) {
                fn->old_slots[pi] = UINT32_MAX;
            }
        } else {
            fn->old_slots = NULL;
        }
        for (ci = 0; ci < fn->nclauses; ci++) {
            ContractClause *cl = &fn->clauses[ci];
            if (!check_contract_clause(s, cl, true,
                                       cl->kind == CONTRACT_ENSURES)) {
                pop_scope(s);
                return false;
            }
            cl->index = s->contract_counts[cl->kind]++;
        }
        ok = check_block_items(s, fn->body);
        pop_scope(s);
        if (!ok) {
            return false;
        }
        if (s->cur_ret != TID_VOID) {
            if (!guarantees_return(fn->body)) {
                diag_set(s->diag, E0312, fn->body->u.block.rbrace_offset,
                         NULL);
                return false;
            }
        }
        if (s->local_types.len > (size_t)UINT32_MAX) {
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
    if (!check_type_decls(&s)) {
        return false;
    }
    if (!signature_pass(&s)) {
        return false;
    }
    if (!main_check(&s)) {
        return false;
    }
    return body_pass(&s);
}
