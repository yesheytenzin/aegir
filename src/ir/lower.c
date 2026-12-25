#include "ir/lower.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "common/diag.h"
#include "common/util.h"
#include "ir/builtins.h"
#include "sema/sema.h"

#define LOWER_MAX_LOOPS 300u
#define LOWER_MAX_DROP_SCOPES 300u
#define LOWER_MAX_TRYS 128u

typedef struct TryFrame {
    size_t drop_mark;
    uint32_t catch_slot;
    uint32_t *jumps;
    size_t njumps;
    size_t cap;
} TryFrame;

typedef struct InsVec {
    BcInstr *items;
    uint32_t len;
    uint32_t cap;
} InsVec;

typedef struct LoopFrame {
    uint32_t loop_id;
    uint32_t continue_target;
    uint32_t *break_patches;
    size_t break_count;
    size_t break_cap;
    uint32_t *continue_patches;
    size_t continue_count;
    size_t continue_cap;
    size_t drop_mark;
} LoopFrame;

typedef struct DropEntry {
    uint32_t value_slot;
    uint32_t flag_slot;
    uint32_t drop_fn;
    TypeId value_type;
    Stmt *defer_body;
    bool is_defer;
    bool is_scope_exit;
    bool is_field_drop; /* destroy the fields of the destructor's own self */
} DropEntry;

typedef struct LabelMark {
    uint32_t label_id;
    uint32_t addr;
    size_t drop_mark;
    bool defined;
} LabelMark;

typedef struct GotoFixup {
    uint32_t patch_idx;
    uint32_t label_id;
    size_t kw_offset;
    size_t src_ndrops;
    DropEntry *drops;
} GotoFixup;

typedef struct Lower {
    const Program *prog;
    const SourceFile *src;
    BcModule *mod;
    BcFunction *cur_fn;
    FunctionDecl *cur_fd;
    uint32_t str_cap;
    uint32_t cur_line;
    uint32_t cur_col;
    InsVec code;
    LoopFrame loops[LOWER_MAX_LOOPS];
    size_t loop_top;
    DropEntry *drops;
    size_t ndrops;
    size_t drops_cap;
    size_t drop_scope_marks[LOWER_MAX_DROP_SCOPES + 1u];
    size_t drop_scope_top;
    TryFrame trys[LOWER_MAX_TRYS];
    size_t try_top;
    uint32_t *slot_flag;
    size_t slot_flag_n;
    LabelMark *labels;
    size_t nlabels;
    size_t labels_cap;
    GotoFixup *fixups;
    size_t nfixups;
    size_t fixups_cap;
    bool suppress_labels;
} Lower;

AEGIR_NORETURN static void lower_fail(const char *detail) {
    internal_error_fatal(detail);
}

static uint64_t i64_to_bits(int64_t v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static void code_reserve(Lower *l, uint32_t need) {
    InsVec *v = &l->code;
    if (need <= v->cap) {
        return;
    }
    {
        uint32_t new_cap = v->cap == 0 ? 64u : v->cap;
        size_t bytes = 0;
        BcInstr *tmp;
        while (new_cap < need) {
            if (new_cap > UINT32_MAX / 2u) {
                new_cap = need;
                break;
            }
            new_cap *= 2u;
        }
        if (util_mul_overflow((size_t)new_cap, sizeof(BcInstr), &bytes)) {
            lower_fail("bytecode size overflow");
        }
        tmp = (BcInstr *)realloc(v->items, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory while lowering");
        }
        v->items = tmp;
        v->cap = new_cap;
    }
}

static void set_loc(Lower *l, size_t offset) {
    size_t line = 1;
    size_t col = 1;
    if (l->prog != NULL && l->prog->srcmap != NULL &&
        source_map_lookup(l->prog->srcmap, offset, &line, &col, NULL)) {
        l->cur_line = (uint32_t)line;
        l->cur_col = (uint32_t)col;
        return;
    }
    if (l->src == NULL) {
        l->cur_line = 0u;
        l->cur_col = 0u;
        return;
    }
    source_position(l->src, offset, &line, &col);
    l->cur_line = (uint32_t)line;
    l->cur_col = (uint32_t)col;
}

static uint32_t emit(Lower *l, BcOp op, uint32_t operand, uint64_t imm) {
    InsVec *v = &l->code;
    uint32_t idx;
    if (v->len == UINT32_MAX) {
        lower_fail("too many bytecode instructions");
    }
    code_reserve(l, v->len + 1u);
    idx = v->len;
    v->items[idx].op = (uint8_t)op;
    v->items[idx].operand = operand;
    v->items[idx].imm = imm;
    v->items[idx].line = l->cur_line;
    v->items[idx].col = l->cur_col;
    v->len++;
    return idx;
}

static void patch(Lower *l, uint32_t idx, uint32_t target) {
    if ((size_t)idx >= (size_t)l->code.len) {
        lower_fail("invalid bytecode patch index");
    }
    l->code.items[idx].operand = target;
}

static bool typekind_is_numeric_kind(TypeKind k) {
    return typekind_is_integer(k) || typekind_is_float(k);
}

static TypeKind lower_type_kind(const Lower *l, TypeId t) {
    if ((size_t)t >= l->prog->ntypes) {
        lower_fail("type id out of range during lowering");
    }
    return l->prog->types[t].kind;
}

static bool lower_type_is_ref(const Lower *l, TypeId t) {
    TypeKind k = lower_type_kind(l, t);
    return k == TY_REF_SHARED || k == TY_REF_MUT;
}

static bool lower_type_is_slice(const Lower *l, TypeId t) {
    TypeKind k = lower_type_kind(l, t);
    return k == TY_SLICE_SHARED || k == TY_SLICE_MUT;
}

static bool lower_type_is_ptr(const Lower *l, TypeId t) {
    TypeKind k = lower_type_kind(l, t);
    return k == TY_PTR || k == TY_PTR_MUT;
}

static TypeId lower_ref_inner(const Lower *l, TypeId t) {
    return l->prog->types[t].base;
}

static uint32_t add_string(Lower *l, const uint8_t *data, size_t len) {
    BcModule *mod = l->mod;
    BcString *s;
    uint32_t idx;
    if (len > BC_MAX_STRING_LEN) {
        lower_fail("string constant exceeds 65535 bytes");
    }
    if (mod->nstrings == UINT32_MAX) {
        lower_fail("too many string constants");
    }
    if ((size_t)mod->nstrings == (size_t)l->str_cap) {
        uint32_t new_cap = l->str_cap == 0 ? 8u : l->str_cap;
        size_t bytes = 0;
        BcString *tmp;
        while ((size_t)new_cap <= (size_t)mod->nstrings) {
            if (new_cap > UINT32_MAX / 2u) {
                new_cap = mod->nstrings + 1u;
                break;
            }
            new_cap *= 2u;
        }
        if (util_mul_overflow((size_t)new_cap, sizeof(BcString), &bytes)) {
            lower_fail("string table size overflow");
        }
        tmp = (BcString *)realloc(mod->strings, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory while lowering");
        }
        mod->strings = tmp;
        l->str_cap = new_cap;
    }
    idx = mod->nstrings;
    s = &mod->strings[idx];
    s->len = (uint32_t)len;
    s->data = NULL;
    if (len > 0) {
        if (data == NULL) {
            lower_fail("missing string constant bytes");
        }
        s->data = (uint8_t *)malloc(len);
        if (s->data == NULL) {
            lower_fail("out of memory while lowering");
        }
        memcpy(s->data, data, len);
    }
    mod->nstrings++;
    return idx;
}

static void loop_break_add(Lower *l, LoopFrame *lf, uint32_t idx) {
    if (lf->break_count == lf->break_cap) {
        size_t new_cap = lf->break_cap == 0 ? 8u : lf->break_cap * 2u;
        size_t bytes = 0;
        uint32_t *tmp;
        if (new_cap < lf->break_cap ||
            util_mul_overflow(new_cap, sizeof(uint32_t), &bytes)) {
            lower_fail("break patch table overflow");
        }
        tmp = (uint32_t *)realloc(lf->break_patches, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory while lowering");
        }
        lf->break_patches = tmp;
        lf->break_cap = new_cap;
    }
    lf->break_patches[lf->break_count++] = idx;
    (void)l;
}

static void loop_continue_add(Lower *l, LoopFrame *lf, uint32_t idx) {
    if (lf->continue_count == lf->continue_cap) {
        size_t new_cap = lf->continue_cap == 0 ? 8u : lf->continue_cap * 2u;
        size_t bytes = 0;
        uint32_t *tmp;
        if (new_cap < lf->continue_cap ||
            util_mul_overflow(new_cap, sizeof(uint32_t), &bytes)) {
            lower_fail("continue patch table overflow");
        }
        tmp = (uint32_t *)realloc(lf->continue_patches, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory while lowering");
        }
        lf->continue_patches = tmp;
        lf->continue_cap = new_cap;
    }
    lf->continue_patches[lf->continue_count++] = idx;
    (void)l;
}

static LoopFrame *lower_find_loop(Lower *l, const Stmt *st) {
    size_t i;
    uint32_t want = st->u.jump.target_loop_id;
    if (l->loop_top == 0) {
        return NULL;
    }
    if (want == 0) {
        return &l->loops[l->loop_top - 1];
    }
    for (i = l->loop_top; i > 0; i--) {
        if (l->loops[i - 1].loop_id == want) {
            return &l->loops[i - 1];
        }
    }
    return NULL;
}

static void emit_push_bool(Lower *l, bool value) {
    (void)emit(l, BC_PUSH_BOOL, 0, value ? 1u : 0u);
}

static void emit_int_const(Lower *l, TypeId t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    if (t == TID_I32) {
        int64_t v;
        if (neg) {
            if (mag > UINT64_C(2147483648)) {
                lower_fail("i32 literal out of range during lowering");
            }
            v = -(int64_t)mag;
        } else {
            if (mag > UINT64_C(2147483647)) {
                lower_fail("i32 literal out of range during lowering");
            }
            v = (int64_t)mag;
        }
        (void)emit(l, BC_PUSH_I32, 0, i64_to_bits(v));
        return;
    }
    if (t == TID_I64) {
        int64_t v;
        if (neg) {
            if (mag == UINT64_C(9223372036854775808)) {
                v = INT64_MIN;
            } else {
                if (mag > (uint64_t)INT64_MAX) {
                    lower_fail("i64 literal out of range during lowering");
                }
                v = -(int64_t)mag;
            }
        } else {
            if (mag > (uint64_t)INT64_MAX) {
                lower_fail("i64 literal out of range during lowering");
            }
            v = (int64_t)mag;
        }
        (void)emit(l, BC_PUSH_I64, 0, i64_to_bits(v));
        return;
    }
    if (t == TID_U32) {
        if (neg || mag > UINT64_C(4294967295)) {
            lower_fail("u32 literal out of range during lowering");
        }
        (void)emit(l, BC_PUSH_U32, 0, mag);
        return;
    }
    if (t == TID_U64) {
        if (neg) {
            lower_fail("u64 literal out of range during lowering");
        }
        (void)emit(l, BC_PUSH_U64, 0, mag);
        return;
    }
    lower_fail("integer constant with non-integer type");
}

static void emit_float_const(Lower *l, TypeId t, uint64_t bits) {
    if (t == TID_F32) {
        if (bits > UINT64_C(0xFFFFFFFF)) {
            lower_fail("f32 constant bits out of range during lowering");
        }
        (void)emit(l, BC_PUSH_F32, 0, bits);
        return;
    }
    if (t == TID_F64) {
        (void)emit(l, BC_PUSH_F64, 0, bits);
        return;
    }
    lower_fail("floating constant with non-float type");
}

static BcOp arith_opcode(BinOp op, TypeId t) {
    if (op == BIN_ADD) {
        if (t == TID_I32) return BC_ADD_I32;
        if (t == TID_I64) return BC_ADD_I64;
        if (t == TID_U32) return BC_ADD_U32;
        if (t == TID_U64) return BC_ADD_U64;
        if (t == TID_F32) return BC_ADD_F32;
        if (t == TID_F64) return BC_ADD_F64;
    } else if (op == BIN_SUB) {
        if (t == TID_I32) return BC_SUB_I32;
        if (t == TID_I64) return BC_SUB_I64;
        if (t == TID_U32) return BC_SUB_U32;
        if (t == TID_U64) return BC_SUB_U64;
        if (t == TID_F32) return BC_SUB_F32;
        if (t == TID_F64) return BC_SUB_F64;
    } else if (op == BIN_MUL) {
        if (t == TID_I32) return BC_MUL_I32;
        if (t == TID_I64) return BC_MUL_I64;
        if (t == TID_U32) return BC_MUL_U32;
        if (t == TID_U64) return BC_MUL_U64;
        if (t == TID_F32) return BC_MUL_F32;
        if (t == TID_F64) return BC_MUL_F64;
    } else if (op == BIN_DIV) {
        if (t == TID_I32) return BC_DIV_I32;
        if (t == TID_I64) return BC_DIV_I64;
        if (t == TID_U32) return BC_DIV_U32;
        if (t == TID_U64) return BC_DIV_U64;
        if (t == TID_F32) return BC_DIV_F32;
        if (t == TID_F64) return BC_DIV_F64;
    } else if (op == BIN_MOD) {
        if (t == TID_I32) return BC_MOD_I32;
        if (t == TID_I64) return BC_MOD_I64;
        if (t == TID_U32) return BC_MOD_U32;
        if (t == TID_U64) return BC_MOD_U64;
    } else if (op == BIN_BITAND) {
        if (t == TID_I32) return BC_AND_I32;
        if (t == TID_I64) return BC_AND_I64;
        if (t == TID_U32) return BC_AND_U32;
        if (t == TID_U64) return BC_AND_U64;
    } else if (op == BIN_BITOR) {
        if (t == TID_I32) return BC_OR_I32;
        if (t == TID_I64) return BC_OR_I64;
        if (t == TID_U32) return BC_OR_U32;
        if (t == TID_U64) return BC_OR_U64;
    } else if (op == BIN_BITXOR) {
        if (t == TID_I32) return BC_XOR_I32;
        if (t == TID_I64) return BC_XOR_I64;
        if (t == TID_U32) return BC_XOR_U32;
        if (t == TID_U64) return BC_XOR_U64;
    } else if (op == BIN_SHL) {
        if (t == TID_I32) return BC_SHL_I32;
        if (t == TID_I64) return BC_SHL_I64;
        if (t == TID_U32) return BC_SHL_U32;
        if (t == TID_U64) return BC_SHL_U64;
    } else if (op == BIN_SHR) {
        if (t == TID_I32) return BC_SHR_I32;
        if (t == TID_I64) return BC_SHR_I64;
        if (t == TID_U32) return BC_SHR_U32;
        if (t == TID_U64) return BC_SHR_U64;
    }
    lower_fail("invalid arithmetic operator");
    return BC_NOP;
}

static BcOp rel_opcode(BinOp op, TypeId t) {
    bool is_signed = (t == TID_I32 || t == TID_I64);
    bool is_32 = (t == TID_I32 || t == TID_U32);
    if (t == TID_F32 || t == TID_F64) {
        bool f32 = (t == TID_F32);
        if (op == BIN_LT) return f32 ? BC_LT_F32 : BC_LT_F64;
        if (op == BIN_LE) return f32 ? BC_LE_F32 : BC_LE_F64;
        if (op == BIN_GT) return f32 ? BC_GT_F32 : BC_GT_F64;
        if (op == BIN_GE) return f32 ? BC_GE_F32 : BC_GE_F64;
        lower_fail("invalid float relational operator");
    }
    if (op == BIN_LT) {
        if (t == TID_STR) return BC_LT_STR;
        if (is_signed) return is_32 ? BC_LT_I32 : BC_LT_I64;
        return is_32 ? BC_LT_U32 : BC_LT_U64;
    }
    if (op == BIN_LE) {
        if (t == TID_STR) return BC_LE_STR;
        if (is_signed) return is_32 ? BC_LE_I32 : BC_LE_I64;
        return is_32 ? BC_LE_U32 : BC_LE_U64;
    }
    if (op == BIN_GT) {
        if (t == TID_STR) return BC_GT_STR;
        if (is_signed) return is_32 ? BC_GT_I32 : BC_GT_I64;
        return is_32 ? BC_GT_U32 : BC_GT_U64;
    }
    if (op == BIN_GE) {
        if (t == TID_STR) return BC_GE_STR;
        if (is_signed) return is_32 ? BC_GE_I32 : BC_GE_I64;
        return is_32 ? BC_GE_U32 : BC_GE_U64;
    }
    lower_fail("invalid relational operator");
}

static BcOp eq_opcode(BinOp op, TypeId t) {
    bool is_eq = (op == BIN_EQ);
    if (t == TID_I32) return is_eq ? BC_EQ_I32 : BC_NE_I32;
    if (t == TID_I64) return is_eq ? BC_EQ_I64 : BC_NE_I64;
    if (t == TID_U32) return is_eq ? BC_EQ_U32 : BC_NE_U32;
    if (t == TID_U64) return is_eq ? BC_EQ_U64 : BC_NE_U64;
    if (t == TID_BOOL) return is_eq ? BC_EQ_BOOL : BC_NE_BOOL;
    if (t == TID_STR) return is_eq ? BC_EQ_STR : BC_NE_STR;
    if (t == TID_F32) return is_eq ? BC_EQ_F32 : BC_NE_F32;
    if (t == TID_F64) return is_eq ? BC_EQ_F64 : BC_NE_F64;
    lower_fail("invalid equality operand type");
}

static void lower_expr(Lower *l, Expr *e);

/* Push a reference to the struct a field path is rooted in, then narrow it
 * one field at a time. */
static void lower_field_ref(Lower *l, const Expr *place, uint32_t is_mut,
                            size_t off) {
    Expr *base;
    TypeId struct_ty;
    while (place->kind == EX_GROUP) {
        place = place->u.group.inner;
    }
    if (place->kind != EX_FIELD) {
        lower_fail("bad field borrow during lowering");
    }
    base = place->u.field.base;
    while (base->kind == EX_GROUP) {
        base = base->u.group.inner;
    }
    struct_ty = base->resolved_type;
    if (lower_type_is_ref(l, struct_ty)) {
        struct_ty = lower_ref_inner(l, struct_ty);
        lower_expr(l, base);
    } else if (base->kind == EX_VAR) {
        set_loc(l, off);
        (void)emit(l, BC_MAKE_REF, base->local_slot, is_mut);
    } else {
        lower_field_ref(l, base, is_mut, off);
    }
    set_loc(l, place->u.field.field.offset);
    (void)emit(l, BC_FIELD_REF, (uint32_t)struct_ty,
               ((uint64_t)place->field_index << 32) | is_mut);
}

static uint32_t lower_drop_fn_index(const Lower *l, TypeId t) {
    const TypeDef *td;
    if (l->prog == NULL || (size_t)t >= l->prog->ntypes) {
        return UINT32_MAX;
    }
    td = &l->prog->types[t];
    if (td->kind == TY_STRUCT && td->st != NULL && td->st->drop_fn != NULL) {
        return td->st->drop_fn->index;
    }
    return td->drop_glue != NULL ? td->drop_glue->index : UINT32_MAX;
}

static uint32_t lower_retain_fn_index(const Lower *l, TypeId t) {
    if (l->prog == NULL || (size_t)t >= l->prog->ntypes) {
        return UINT32_MAX;
    }
    return l->prog->types[t].retain_glue != NULL
               ? l->prog->types[t].retain_glue->index
               : UINT32_MAX;
}

static bool lower_has_copy_str(const Lower *l, TypeId t) {
    if (t == TID_STR) {
        return true;
    }
    return lower_retain_fn_index(l, t) != UINT32_MAX;
}

static bool lower_type_needs_cleanup(const Lower *l, TypeId t) {
    return t == TID_STR || lower_drop_fn_index(l, t) != UINT32_MAX;
}

static void lower_emit_retain(Lower *l, TypeId t) {
    if (t == TID_STR) {
        (void)emit(l, BC_STR_RETAIN, 0, 0);
        return;
    }
    {
        uint32_t rfn = lower_retain_fn_index(l, t);
        if (rfn != UINT32_MAX) {
            (void)emit(l, BC_CALL, rfn, 0);
        }
    }
}

static void lower_emit_cleanup_value(Lower *l, TypeId t) {
    if (t == TID_STR) {
        (void)emit(l, BC_STR_RELEASE, 0, 0);
        return;
    }
    {
        uint32_t dfn = lower_drop_fn_index(l, t);
        if (dfn != UINT32_MAX) {
            (void)emit(l, BC_CALL, dfn, 0);
        } else {
            (void)emit(l, BC_POP, 0, 0);
        }
    }
}

static uint32_t lower_alloc_temp(Lower *l, TypeId ty) {
    BcFunction *bf = l->cur_fn;
    uint32_t slot;
    TypeId *fresh;
    if (bf == NULL) {
        lower_fail("cannot allocate temp outside function");
    }
    slot = bf->local_count;
    if (slot == UINT32_MAX) {
        lower_fail("function local slot overflow");
    }
    fresh = (TypeId *)realloc(bf->local_types,
                              ((size_t)slot + 1u) * sizeof(TypeId));
    if (fresh == NULL) {
        lower_fail("out of memory allocating lowering temp");
    }
    fresh[slot] = ty;
    bf->local_types = fresh;
    bf->local_count = slot + 1u;
    return slot;
}

static bool lower_is_borrowed_str_expr(const Expr *e) {
    while (e != NULL && e->kind == EX_GROUP) {
        e = e->u.group.inner;
    }
    if (e == NULL || e->resolved_type != TID_STR) {
        return false;
    }
    if (e->is_const && e->const_kind == CONST_STR) {
        return true;
    }
    if (e->kind == EX_STR) {
        return true;
    }
    if (e->kind == EX_VAR && !e->is_global && !e->is_cb_ref && !e->is_fn_ref) {
        return true;
    }
    return false;
}

static void lower_expr_borrowed_str(Lower *l, Expr *e, bool *out_owned,
                                    uint32_t *out_temp) {
    Expr *u = e;
    while (u != NULL && u->kind == EX_GROUP) {
        u = u->u.group.inner;
    }
    if (u != NULL && u->resolved_type == TID_STR) {
        if (u->is_const && u->const_kind == CONST_STR) {
            uint32_t idx = add_string(l, u->const_str_data, u->const_str_len);
            set_loc(l, u->span.offset);
            (void)emit(l, BC_PUSH_STR, idx, 0);
            *out_owned = false;
            *out_temp = UINT32_MAX;
            return;
        }
        if (u->kind == EX_STR) {
            uint32_t idx = add_string(l, u->u.str_lit.data, u->u.str_lit.len);
            set_loc(l, u->span.offset);
            (void)emit(l, BC_PUSH_STR, idx, 0);
            *out_owned = false;
            *out_temp = UINT32_MAX;
            return;
        }
        if (u->kind == EX_VAR && !u->is_global && !u->is_cb_ref &&
            !u->is_fn_ref) {
            set_loc(l, u->span.offset);
            (void)emit(l, BC_LOAD, u->local_slot, 0);
            *out_owned = false;
            *out_temp = UINT32_MAX;
            return;
        }
    }
    lower_expr(l, e);
    *out_owned = true;
    *out_temp = lower_alloc_temp(l, TID_STR);
    (void)emit(l, BC_STORE, *out_temp, 0);
    (void)emit(l, BC_LOAD, *out_temp, 0);
}

static void lower_release_temp_if_owned(Lower *l, bool owned, uint32_t temp) {
    if (owned) {
        (void)emit(l, BC_LOAD, temp, 0);
        (void)emit(l, BC_STR_RELEASE, 0, 0);
    }
}

/* `buf_free[T](b, lo, hi)`: destroy the values in slots lo..hi, last first.
 * The three operands are on the stack. */
static void lower_slot_destroy(Lower *l, const Expr *e) {
    TypeId elem_ty = (TypeId)e->call_type_id;
    uint32_t base = e->call_cb_slot;
    uint32_t top;
    uint32_t done;
    if (base == UINT32_MAX || !lower_type_needs_cleanup(l, elem_ty)) {
        (void)emit(l, BC_POP, 0, 0);
        (void)emit(l, BC_POP, 0, 0);
        (void)emit(l, BC_POP, 0, 0);
        return;
    }
    (void)emit(l, BC_STORE, base + 2u, 0);
    (void)emit(l, BC_STORE, base + 1u, 0);
    (void)emit(l, BC_STORE, base, 0);
    top = l->code.len;
    (void)emit(l, BC_LOAD, base + 2u, 0);
    (void)emit(l, BC_LOAD, base + 1u, 0);
    (void)emit(l, BC_GT_I64, 0, 0);
    done = emit(l, BC_JMP_IF_FALSE, 0, 0);
    (void)emit(l, BC_LOAD, base + 2u, 0);
    (void)emit(l, BC_PUSH_I64, 0, 1u);
    (void)emit(l, BC_SUB_I64, 0, 0);
    (void)emit(l, BC_STORE, base + 2u, 0);
    (void)emit(l, BC_LOAD, base, 0);
    (void)emit(l, BC_LOAD, base + 2u, 0);
    (void)emit(l, BC_SLOT_LOAD, e->call_type_id, 0);
    lower_emit_cleanup_value(l, elem_ty);
    (void)emit(l, BC_JMP, top, 0);
    patch(l, done, l->code.len);
}

/* Destroy every drop-managed field of the struct in `slot`, last field first. */
static void emit_field_drops(Lower *l, uint32_t slot, TypeId t) {
    const StructDecl *sd = l->prog->types[t].st;
    size_t i = sd->nfields;
    while (i > 0) {
        TypeId fty;
        i--;
        fty = sd->fields[i].type.resolved;
        if (!lower_type_needs_cleanup(l, fty)) {
            continue;
        }
        (void)emit(l, BC_LOAD, slot, 0);
        (void)emit(l, BC_FIELD_GET, (uint32_t)t, (uint64_t)i);
        lower_emit_cleanup_value(l, fty);
    }
}

static bool lower_type_rec_depth(const Program *prog, TypeId root, TypeId id,
                                 uint8_t *seen) {
    const TypeDef *td;
    size_t i;
    if (prog == NULL || id == TID_INVALID || (size_t)id >= prog->ntypes) {
        return false;
    }
    td = &prog->types[id];
    if (td->kind == TY_STRUCT && td->st != NULL && td->st->fields != NULL) {
        if (seen[id]) {
            return false;
        }
        seen[id] = 1u;
        for (i = 0; i < td->st->nfields; i++) {
            TypeId fty = td->st->fields[i].type.resolved;
            if (fty == root || lower_type_rec_depth(prog, root, fty, seen)) {
                return true;
            }
        }
    } else if (td->kind == TY_ENUM && td->en != NULL &&
               td->en->variants != NULL) {
        if (seen[id]) {
            return false;
        }
        seen[id] = 1u;
        for (i = 0; i < td->en->nvariants; i++) {
            size_t pi;
            const VariantDecl *vd = &td->en->variants[i];
            if (vd->payload == NULL) {
                continue;
            }
            for (pi = 0; pi < vd->npayload; pi++) {
                TypeId pty = vd->payload[pi].resolved;
                if (pty == root ||
                    lower_type_rec_depth(prog, root, pty, seen)) {
                    return true;
                }
            }
        }
    } else if (td->kind == TY_ARRAY) {
        return td->base == root ||
               lower_type_rec_depth(prog, root, td->base, seen);
    }
    return false;
}

static bool lower_type_is_recursive(const Lower *l, TypeId id) {
    uint8_t *seen;
    bool out;
    if (l->prog == NULL || id == TID_INVALID ||
        (size_t)id >= l->prog->ntypes) {
        return false;
    }
    if (l->prog->types[id].kind != TY_STRUCT &&
        l->prog->types[id].kind != TY_ENUM) {
        return false;
    }
    seen = (uint8_t *)calloc(
        l->prog->ntypes == 0 ? 1u : l->prog->ntypes, sizeof(uint8_t));
    if (seen == NULL) {
        return false;
    }
    out = lower_type_rec_depth(l->prog, id, id, seen);
    free(seen);
    return out;
}

/* Body of a hidden destructor: fields in reverse for structs, the active
 * variant's payloads in reverse for enums, elements in reverse for arrays.
 * Recursive boxed types guard on non-NULL and release their outer box after
 * dropping children. */
static void lower_drop_glue(Lower *l, TypeId t) {
    const TypeDef *td = &l->prog->types[t];
    bool rec = lower_type_is_recursive(l, t);
    uint32_t jnull = UINT32_MAX;
    size_t vi;
    if (rec) {
        (void)emit(l, BC_LOAD, 0, 0);
        (void)emit(l, BC_BOX_NONNULL, (uint32_t)t, 0);
        jnull = emit(l, BC_JMP_IF_FALSE, 0, 0);
    }
    if (td->kind == TY_ARRAY) {
        TypeId elem_ty = td->base;
        if (lower_type_needs_cleanup(l, elem_ty) && td->array_len > 0u) {
            uint32_t idx = lower_alloc_temp(l, TID_I64);
            uint32_t top;
            uint32_t done;
            (void)emit(l, BC_PUSH_I64, 0, (uint64_t)td->array_len);
            (void)emit(l, BC_STORE, idx, 0);
            top = l->code.len;
            (void)emit(l, BC_LOAD, idx, 0);
            (void)emit(l, BC_PUSH_I64, 0, 0u);
            (void)emit(l, BC_GT_I64, 0, 0);
            done = emit(l, BC_JMP_IF_FALSE, 0, 0);
            (void)emit(l, BC_LOAD, idx, 0);
            (void)emit(l, BC_PUSH_I64, 0, 1u);
            (void)emit(l, BC_SUB_I64, 0, 0);
            (void)emit(l, BC_STORE, idx, 0);
            (void)emit(l, BC_LOAD, 0, 0);
            (void)emit(l, BC_LOAD, idx, 0);
            (void)emit(l, BC_ARRAY_GET, (uint32_t)t, 0);
            lower_emit_cleanup_value(l, elem_ty);
            (void)emit(l, BC_JMP, top, 0);
            patch(l, done, l->code.len);
        }
        (void)emit(l, BC_RETURN_VOID, 0, 0);
        return;
    }
    if (td->kind == TY_STRUCT) {
        emit_field_drops(l, 0, t);
        if (rec) {
            (void)emit(l, BC_LOAD, 0, 0);
            (void)emit(l, BC_BOX_FREE, (uint32_t)t, 0);
            patch(l, jnull, l->code.len);
        }
        (void)emit(l, BC_RETURN_VOID, 0, 0);
        return;
    }
    for (vi = 0; vi < td->en->nvariants; vi++) {
        const VariantDecl *vd = &td->en->variants[vi];
        uint32_t jnext = UINT32_MAX;
        size_t pi = vd->npayload;
        while (pi > 0) {
            TypeId pty;
            pi--;
            pty = vd->payload[pi].resolved;
            if (!lower_type_needs_cleanup(l, pty)) {
                continue;
            }
            if (jnext == UINT32_MAX) {
                (void)emit(l, BC_LOAD, 0, 0);
                (void)emit(l, BC_ENUM_TAG, (uint32_t)t, 0);
                (void)emit(l, BC_PUSH_U32, 0, (uint64_t)vi);
                (void)emit(l, BC_EQ_U32, 0, 0);
                jnext = emit(l, BC_JMP_IF_FALSE, 0, 0);
            }
            (void)emit(l, BC_LOAD, 0, 0);
            (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)t,
                       ((uint64_t)pi << 32) | (uint64_t)vi);
            lower_emit_cleanup_value(l, pty);
        }
        if (jnext != UINT32_MAX) {
            if (rec) {
                (void)emit(l, BC_LOAD, 0, 0);
                (void)emit(l, BC_BOX_FREE, (uint32_t)t, 0);
            }
            (void)emit(l, BC_RETURN_VOID, 0, 0);
            patch(l, jnext, l->code.len);
        }
    }
    if (rec) {
        (void)emit(l, BC_LOAD, 0, 0);
        (void)emit(l, BC_BOX_FREE, (uint32_t)t, 0);
        patch(l, jnull, l->code.len);
    }
    (void)emit(l, BC_RETURN_VOID, 0, 0);
}

/* Body of a hidden retain helper for Copy composites containing `str`. */
static void lower_retain_glue(Lower *l, TypeId t) {
    const TypeDef *td = &l->prog->types[t];
    size_t i;
    if (td->kind == TY_ARRAY) {
        TypeId elem_ty = td->base;
        if (lower_has_copy_str(l, elem_ty) && td->array_len > 0u) {
            uint32_t idx = lower_alloc_temp(l, TID_I64);
            uint32_t top;
            uint32_t done;
            (void)emit(l, BC_PUSH_I64, 0, 0u);
            (void)emit(l, BC_STORE, idx, 0);
            top = l->code.len;
            (void)emit(l, BC_LOAD, idx, 0);
            (void)emit(l, BC_PUSH_I64, 0, (uint64_t)td->array_len);
            (void)emit(l, BC_LT_I64, 0, 0);
            done = emit(l, BC_JMP_IF_FALSE, 0, 0);
            (void)emit(l, BC_LOAD, 0, 0);
            (void)emit(l, BC_LOAD, idx, 0);
            (void)emit(l, BC_ARRAY_GET, (uint32_t)t, 0);
            lower_emit_retain(l, elem_ty);
            (void)emit(l, BC_POP, 0, 0);
            (void)emit(l, BC_LOAD, idx, 0);
            (void)emit(l, BC_PUSH_I64, 0, 1u);
            (void)emit(l, BC_ADD_I64, 0, 0);
            (void)emit(l, BC_STORE, idx, 0);
            (void)emit(l, BC_JMP, top, 0);
            patch(l, done, l->code.len);
        }
        (void)emit(l, BC_LOAD, 0, 0);
        (void)emit(l, BC_RETURN_VALUE, 0, 0);
        return;
    }
    if (td->kind == TY_STRUCT) {
        const StructDecl *sd = td->st;
        for (i = 0; i < sd->nfields; i++) {
            TypeId fty = sd->fields[i].type.resolved;
            if (!lower_has_copy_str(l, fty)) {
                continue;
            }
            (void)emit(l, BC_LOAD, 0, 0);
            (void)emit(l, BC_FIELD_GET, (uint32_t)t, (uint64_t)i);
            lower_emit_retain(l, fty);
            (void)emit(l, BC_POP, 0, 0);
        }
        (void)emit(l, BC_LOAD, 0, 0);
        (void)emit(l, BC_RETURN_VALUE, 0, 0);
        return;
    }
    if (td->kind == TY_ENUM) {
        const EnumDecl *ed = td->en;
        for (i = 0; i < ed->nvariants; i++) {
            const VariantDecl *vd = &ed->variants[i];
            size_t pi;
            bool any = false;
            uint32_t jnext;
            for (pi = 0; pi < vd->npayload; pi++) {
                if (lower_has_copy_str(l, vd->payload[pi].resolved)) {
                    any = true;
                    break;
                }
            }
            if (!any) {
                continue;
            }
            (void)emit(l, BC_LOAD, 0, 0);
            (void)emit(l, BC_ENUM_TAG, (uint32_t)t, 0);
            (void)emit(l, BC_PUSH_U32, 0, (uint64_t)i);
            (void)emit(l, BC_EQ_U32, 0, 0);
            jnext = emit(l, BC_JMP_IF_FALSE, 0, 0);
            for (pi = 0; pi < vd->npayload; pi++) {
                TypeId pty = vd->payload[pi].resolved;
                if (!lower_has_copy_str(l, pty)) {
                    continue;
                }
                (void)emit(l, BC_LOAD, 0, 0);
                (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)t,
                           ((uint64_t)pi << 32) | (uint64_t)i);
                lower_emit_retain(l, pty);
                (void)emit(l, BC_POP, 0, 0);
            }
            (void)emit(l, BC_LOAD, 0, 0);
            (void)emit(l, BC_RETURN_VALUE, 0, 0);
            patch(l, jnext, l->code.len);
        }
        (void)emit(l, BC_LOAD, 0, 0);
        (void)emit(l, BC_RETURN_VALUE, 0, 0);
        return;
    }
    (void)emit(l, BC_LOAD, 0, 0);
    (void)emit(l, BC_RETURN_VALUE, 0, 0);
}

static void drop_scope_push(Lower *l) {
    if (l->drop_scope_top >= LOWER_MAX_DROP_SCOPES) {
        lower_fail("drop scope nesting overflow during lowering");
    }
    l->drop_scope_marks[l->drop_scope_top++] = l->ndrops;
}

static DropEntry *cleanup_append(Lower *l) {
    DropEntry *e;
    if (l->ndrops == l->drops_cap) {
        size_t new_cap = l->drops_cap == 0 ? 8u : l->drops_cap * 2u;
        DropEntry *tmp;
        if (new_cap < l->drops_cap ||
            new_cap > SIZE_MAX / sizeof(DropEntry)) {
            lower_fail("cleanup tracking table overflow");
        }
        tmp = (DropEntry *)realloc(l->drops, new_cap * sizeof(DropEntry));
        if (tmp == NULL) {
            lower_fail("out of memory tracking cleanups");
        }
        l->drops = tmp;
        l->drops_cap = new_cap;
    }
    e = &l->drops[l->ndrops++];
    memset(e, 0, sizeof(*e));
    return e;
}

static void drop_add(Lower *l, uint32_t value_slot, uint32_t flag_slot,
                     uint32_t drop_fn) {
    DropEntry *e = cleanup_append(l);
    e->value_slot = value_slot;
    e->flag_slot = flag_slot;
    e->drop_fn = drop_fn;
    e->value_type = TID_INVALID;
    e->defer_body = NULL;
    e->is_defer = false;
}

static void drop_add_uncond(Lower *l, uint32_t value_slot, TypeId value_type) {
    DropEntry *e = cleanup_append(l);
    e->value_slot = value_slot;
    e->flag_slot = UINT32_MAX;
    e->drop_fn = lower_drop_fn_index(l, value_type);
    e->value_type = value_type;
    e->defer_body = NULL;
    e->is_defer = false;
}

static void defer_add(Lower *l, Stmt *body) {
    DropEntry *e = cleanup_append(l);
    e->defer_body = body;
    e->is_defer = true;
}

static void scope_exit_add(Lower *l) {
    DropEntry *e = cleanup_append(l);
    e->is_scope_exit = true;
}

static void lower_stmt(Lower *l, Stmt *st);
static void drop_scope_pop(Lower *l);

static LabelMark *label_find(Lower *l, uint32_t label_id) {
    size_t i;
    for (i = 0; i < l->nlabels; i++) {
        if (l->labels[i].label_id == label_id) {
            return &l->labels[i];
        }
    }
    return NULL;
}

static void label_register(Lower *l, uint32_t label_id) {
    LabelMark *m;
    if (label_id == 0 || l->suppress_labels) {
        return;
    }
    if (label_find(l, label_id) != NULL) {
        lower_fail("duplicate label registered during lowering");
    }
    if (l->nlabels == l->labels_cap) {
        size_t new_cap = l->labels_cap == 0 ? 8u : l->labels_cap * 2u;
        LabelMark *tmp;
        if (new_cap < l->labels_cap ||
            new_cap > SIZE_MAX / sizeof(LabelMark)) {
            lower_fail("label table overflow");
        }
        tmp = (LabelMark *)realloc(l->labels, new_cap * sizeof(LabelMark));
        if (tmp == NULL) {
            lower_fail("out of memory tracking labels");
        }
        l->labels = tmp;
        l->labels_cap = new_cap;
    }
    m = &l->labels[l->nlabels++];
    m->label_id = label_id;
    m->addr = (uint32_t)l->code.len;
    m->drop_mark = l->ndrops;
    m->defined = true;
}

static void goto_fixup_add(Lower *l, uint32_t patch_idx, uint32_t label_id,
                           size_t kw_offset) {
    GotoFixup *fx;
    if (l->nfixups == l->fixups_cap) {
        size_t new_cap = l->fixups_cap == 0 ? 8u : l->fixups_cap * 2u;
        GotoFixup *tmp;
        if (new_cap < l->fixups_cap ||
            new_cap > SIZE_MAX / sizeof(GotoFixup)) {
            lower_fail("goto fixup table overflow");
        }
        tmp = (GotoFixup *)realloc(l->fixups, new_cap * sizeof(GotoFixup));
        if (tmp == NULL) {
            lower_fail("out of memory tracking gotos");
        }
        l->fixups = tmp;
        l->fixups_cap = new_cap;
    }
    fx = &l->fixups[l->nfixups++];
    fx->patch_idx = patch_idx;
    fx->label_id = label_id;
    fx->kw_offset = kw_offset;
    fx->src_ndrops = l->ndrops;
    fx->drops = NULL;
    if (l->ndrops > 0) {
        fx->drops = (DropEntry *)malloc(l->ndrops * sizeof(DropEntry));
        if (fx->drops == NULL) {
            lower_fail("out of memory copying goto cleanup state");
        }
        memcpy(fx->drops, l->drops, l->ndrops * sizeof(DropEntry));
    }
}

static void emit_cleanup_entry(Lower *l, const DropEntry *d) {
    uint32_t jfalse;
    uint32_t end_label;
    if (d->is_scope_exit) {
        (void)emit(l, BC_SCOPE_EXIT, 0, 0);
        return;
    }
    if (d->is_field_drop) {
        emit_field_drops(l, d->value_slot,
                         l->cur_fd->local_types[d->value_slot]);
        return;
    }
    if (d->is_defer) {
        size_t mark = l->ndrops;
        bool old_suppress = l->suppress_labels;
        l->suppress_labels = true;
        drop_scope_push(l);
        lower_stmt(l, d->defer_body);
        drop_scope_pop(l);
        l->suppress_labels = old_suppress;
        if (l->ndrops != mark) {
            lower_fail("defer body left cleanup entries active");
        }
        return;
    }
    if (d->flag_slot == UINT32_MAX) {
        (void)emit(l, BC_LOAD, d->value_slot, 0);
        if (d->value_type == TID_STR) {
            (void)emit(l, BC_STR_RELEASE, 0, 0);
        } else {
            (void)emit(l, BC_CALL, d->drop_fn, 0);
        }
        return;
    }
    (void)emit(l, BC_LOAD, d->flag_slot, 0);
    jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
    emit_push_bool(l, false);
    (void)emit(l, BC_STORE, d->flag_slot, 0);
    (void)emit(l, BC_LOAD, d->value_slot, 0);
    (void)emit(l, BC_CALL, d->drop_fn, 0);
    end_label = (uint32_t)l->code.len;
    patch(l, jfalse, end_label);
}

static void emit_drops_to(Lower *l, size_t mark) {
    size_t i = l->ndrops;
    while (i > mark) {
        DropEntry entry;
        i--;
        entry = l->drops[i];
        emit_cleanup_entry(l, &entry);
    }
}

static void drop_scope_pop(Lower *l) {
    size_t mark;
    if (l->drop_scope_top == 0) {
        lower_fail("drop scope underflow during lowering");
    }
    mark = l->drop_scope_marks[--l->drop_scope_top];
    emit_drops_to(l, mark);
    l->ndrops = mark;
}

static void emit_all_active_drops(Lower *l) {
    emit_drops_to(l, 0);
}

static void try_jump_add(Lower *l, TryFrame *tf, uint32_t patch_idx) {
    if (tf->njumps == tf->cap) {
        size_t new_cap = tf->cap == 0 ? 8u : tf->cap * 2u;
        size_t bytes = 0;
        uint32_t *tmp;
        if (new_cap < tf->cap ||
            util_mul_overflow(new_cap, sizeof(uint32_t), &bytes)) {
            lower_fail("try patch table overflow");
        }
        tmp = (uint32_t *)realloc(tf->jumps, bytes);
        if (tmp == NULL) {
            lower_fail("out of memory tracking try handlers");
        }
        tf->jumps = tmp;
        tf->cap = new_cap;
    }
    tf->jumps[tf->njumps++] = patch_idx;
    (void)l;
}

static void emit_exception_unwind(Lower *l) {
    if (l->try_top > 0) {
        TryFrame *tf = &l->trys[l->try_top - 1u];
        TypeId err_ty;
        uint32_t j;
        if (l->cur_fd == NULL || tf->catch_slot >= l->cur_fd->local_count) {
            lower_fail("invalid try catch slot during lowering");
        }
        err_ty = l->cur_fd->local_types[tf->catch_slot];
        emit_drops_to(l, tf->drop_mark);
        (void)emit(l, BC_EXC_TAKE, tf->catch_slot, (uint64_t)err_ty);
        j = emit(l, BC_JMP, 0, 0);
        try_jump_add(l, tf, j);
        return;
    }
    emit_all_active_drops(l);
    if (l->cur_fd == NULL) {
        lower_fail("missing function while lowering exception unwind");
    }
    if (l->cur_fd->ret_type_id == TID_VOID) {
        (void)emit(l, BC_RETURN_VOID, 0, 0);
    } else {
        (void)emit(l, BC_ZERO, (uint32_t)l->cur_fd->ret_type_id, 0);
        (void)emit(l, BC_RETURN_VALUE, 0, 0);
    }
}

static void emit_exception_check(Lower *l) {
    uint32_t check;
    uint32_t skip;
    check = emit(l, BC_EXC_CHECK, 0, 0);
    skip = emit(l, BC_JMP, 0, 0);
    patch(l, check, l->code.len);
    emit_exception_unwind(l);
    patch(l, skip, l->code.len);
}

static void lower_expr(Lower *l, Expr *e);
static void lower_stmt(Lower *l, Stmt *st);
static void lower_match_expr(Lower *l, Expr *e);
static void emit_contract_clauses(Lower *l, ContractClause *clauses,
                                  size_t nclauses, ContractKind kind);

/* Lower a call argument, retagging a `&mut` view passed as a shared one. */
static void lower_arg(Lower *l, Expr *arg) {
    lower_expr(l, arg);
    if (arg->shared_view != 0) {
        (void)emit(l, BC_CAST, arg->shared_view, 0);
    }
}

static void lower_expr(Lower *l, Expr *e) {
    if (e == NULL) {
        lower_fail("missing expression during lowering");
    }
    set_loc(l, e->span.offset);
    if (e->has_int_const) {
        if ((size_t)e->resolved_type >= l->prog->ntypes &&
            e->resolved_type != TID_INVALID) {
            lower_fail("constant expression has no resolved type");
        }
        emit_int_const(l, e->resolved_type, e->int_const_neg,
                       e->int_const_mag);
        return;
    }
    if (e->has_float_const) {
        if ((size_t)e->resolved_type >= l->prog->ntypes &&
            e->resolved_type != TID_INVALID) {
            lower_fail("float constant expression has no resolved type");
        }
        emit_float_const(l, e->resolved_type, e->float_const_bits);
        return;
    }
    if (e->is_const) {
        if (e->const_kind == CONST_BOOL) {
            emit_push_bool(l, e->const_bool);
            return;
        }
        if (e->const_kind == CONST_STR) {
            uint32_t idx = add_string(l, e->const_str_data,
                                      e->const_str_len);
            (void)emit(l, BC_PUSH_STR, idx, 0);
            return;
        }
        lower_fail("integer constant reference was not annotated");
    }
    switch (e->kind) {
    case EX_INT:
        lower_fail("integer literal was not annotated as a constant");
    case EX_FLOAT:
        lower_fail("floating-point literal was not annotated as a constant");
    case EX_BOOL:
        emit_push_bool(l, e->u.bool_lit.value);
        break;
    case EX_STR: {
        uint32_t idx = add_string(l, e->u.str_lit.data, e->u.str_lit.len);
        (void)emit(l, BC_PUSH_STR, idx, 0);
        break;
    }
    case EX_VAR:
        if (e->is_cb_ref) {
            (void)emit(l, BC_PUSH_FN, e->cb_ref_target,
                       (uint64_t)e->resolved_type);
            break;
        }
        if (e->is_fn_ref) {
            (void)emit(l, BC_MAKE_CLOSURE, e->fn_ref_target,
                       BC_CLOSURE_IMM(e->resolved_type, 0));
            break;
        }
        if (e->is_global) {
            (void)emit(l, BC_GLOBAL_LOAD, e->global_index, 0);
            if (lower_has_copy_str(l, e->resolved_type)) {
                lower_emit_retain(l, e->resolved_type);
            }
            break;
        }
        (void)emit(l, BC_LOAD, e->local_slot, 0);
        if (e->moved_out && l->slot_flag != NULL &&
            (size_t)e->local_slot < l->slot_flag_n) {
            uint32_t flag = l->slot_flag[e->local_slot];
            if (flag != UINT32_MAX) {
                emit_push_bool(l, false);
                (void)emit(l, BC_STORE, flag, 0);
            }
        } else if (!e->moved_out && lower_has_copy_str(l, e->resolved_type)) {
            lower_emit_retain(l, e->resolved_type);
        }
        break;
    case EX_CALL: {
        size_t i;
        bool skips_order = false;
        size_t nlower;
        uint64_t imm = 0;
        if (e->call_is_indirect && e->call_cb_type == 0) {
            for (i = 0; i < e->u.call.nargs; i++) {
                lower_expr(l, e->u.call.args[i]);
            }
            set_loc(l, e->u.call.callee.offset);
            if (e->call_indirect_global) {
                (void)emit(l, BC_GLOBAL_LOAD,
                           e->call_indirect_global_index, 0);
            } else {
                (void)emit(l, BC_LOAD, e->call_indirect_slot, 0);
            }
            (void)emit(l, BC_CALL_FN, e->call_type_id, 0);
            set_loc(l, e->span.offset);
            emit_exception_check(l);
            break;
        }
        if (e->call_is_builtin) {
            skips_order =
                bc_builtin_skips_ordering_arg(e->call_target);
            if (bc_builtin_is_generic_shape(e->call_target)) {
                imm = BC_BUILTIN_IMM_PACK(e->call_type_id,
                                          e->call_aux_type_id);
            }
        }
        if (e->call_is_builtin && !e->call_is_indirect) {
            BuiltinId bid = (BuiltinId)e->call_target;
            if (bid == BI_STR_LEN || bid == BI_PRINT_STR ||
                bid == BI_EPRINT_STR || bid == BI_FS_EXISTS) {
                bool ow = false;
                uint32_t tp = UINT32_MAX;
                lower_expr_borrowed_str(l, e->u.call.args[0], &ow, &tp);
                set_loc(l, e->u.call.callee.offset);
                (void)emit(l, BC_CALL_BUILTIN, e->call_target, imm);
                lower_release_temp_if_owned(l, ow, tp);
                break;
            }
            if (bid == BI_STR_BYTE) {
                bool ow = false;
                uint32_t tp = UINT32_MAX;
                lower_expr_borrowed_str(l, e->u.call.args[0], &ow, &tp);
                lower_arg(l, e->u.call.args[1]);
                set_loc(l, e->u.call.callee.offset);
                (void)emit(l, BC_CALL_BUILTIN, e->call_target, imm);
                lower_release_temp_if_owned(l, ow, tp);
                break;
            }
            if (bid == BI_STR_SLICE) {
                bool ow = false;
                uint32_t tp = UINT32_MAX;
                lower_expr_borrowed_str(l, e->u.call.args[0], &ow, &tp);
                lower_arg(l, e->u.call.args[1]);
                lower_arg(l, e->u.call.args[2]);
                set_loc(l, e->u.call.callee.offset);
                (void)emit(l, BC_CALL_BUILTIN, e->call_target, imm);
                lower_release_temp_if_owned(l, ow, tp);
                break;
            }
            if (bid == BI_STR_CONCAT || bid == BI_STR_EQ ||
                bid == BI_FS_WRITE_FILE) {
                bool ow0 = false, ow1 = false;
                uint32_t tp0 = UINT32_MAX, tp1 = UINT32_MAX;
                if (!lower_is_borrowed_str_expr(e->u.call.args[0]) ||
                    !lower_is_borrowed_str_expr(e->u.call.args[1])) {
                    lower_expr_borrowed_str(l, e->u.call.args[0], &ow0, &tp0);
                    if (ow0) {
                        (void)emit(l, BC_POP, 0, 0);
                    } else {
                        tp0 = lower_alloc_temp(l, TID_STR);
                        (void)emit(l, BC_STORE, tp0, 0);
                    }
                    lower_expr_borrowed_str(l, e->u.call.args[1], &ow1, &tp1);
                    if (ow1) {
                        (void)emit(l, BC_POP, 0, 0);
                    } else {
                        tp1 = lower_alloc_temp(l, TID_STR);
                        (void)emit(l, BC_STORE, tp1, 0);
                    }
                    (void)emit(l, BC_LOAD, tp0, 0);
                    (void)emit(l, BC_LOAD, tp1, 0);
                } else {
                    lower_expr_borrowed_str(l, e->u.call.args[0], &ow0, &tp0);
                    lower_expr_borrowed_str(l, e->u.call.args[1], &ow1, &tp1);
                }
                set_loc(l, e->u.call.callee.offset);
                (void)emit(l, BC_CALL_BUILTIN, e->call_target, imm);
                lower_release_temp_if_owned(l, ow1, tp1);
                lower_release_temp_if_owned(l, ow0, tp0);
                break;
            }
            if (bid == BI_FS_READ_FILE) {
                bool ow = false;
                uint32_t tp = UINT32_MAX;
                uint32_t tref = lower_alloc_temp(
                    l, e->u.call.args[1]->resolved_type);
                uint32_t told = lower_alloc_temp(l, TID_STR);
                uint32_t tok = lower_alloc_temp(l, TID_BOOL);
                uint32_t jskip;
                lower_expr_borrowed_str(l, e->u.call.args[0], &ow, &tp);
                if (ow) {
                    (void)emit(l, BC_POP, 0, 0);
                } else {
                    tp = lower_alloc_temp(l, TID_STR);
                    (void)emit(l, BC_STORE, tp, 0);
                }
                lower_arg(l, e->u.call.args[1]);
                (void)emit(l, BC_STORE, tref, 0);
                (void)emit(l, BC_LOAD, tref, 0);
                (void)emit(l, BC_DEREF_LOAD, 0, 0);
                (void)emit(l, BC_STORE, told, 0);
                (void)emit(l, BC_LOAD, tp, 0);
                (void)emit(l, BC_LOAD, tref, 0);
                set_loc(l, e->u.call.callee.offset);
                (void)emit(l, BC_CALL_BUILTIN, e->call_target, imm);
                (void)emit(l, BC_STORE, tok, 0);
                (void)emit(l, BC_LOAD, tok, 0);
                jskip = emit(l, BC_JMP_IF_FALSE, 0, 0);
                (void)emit(l, BC_LOAD, told, 0);
                (void)emit(l, BC_STR_RELEASE, 0, 0);
                patch(l, jskip, l->code.len);
                lower_release_temp_if_owned(l, ow, tp);
                (void)emit(l, BC_LOAD, tok, 0);
                break;
            }
        }
        nlower = e->u.call.nargs - (skips_order ? 1u : 0u);
        if (e->call_is_indirect && e->call_cb_type != 0) {
            (void)emit(l, BC_LOAD, e->call_cb_slot, 0);
        }
        for (i = 0; i < nlower; i++) {
            lower_arg(l, e->u.call.args[i]);
        }
        set_loc(l, e->u.call.callee.offset);
        if (e->call_is_indirect && e->call_cb_type != 0) {
            (void)emit(l, BC_CALL_INDIRECT, e->call_cb_type,
                       (uint64_t)e->u.call.nargs);
            emit_exception_check(l);
        } else if (e->call_is_builtin &&
            e->call_target == (uint32_t)BI_SLICE_LEN) {
            (void)emit(l, BC_SLICE_LEN, 0, 0);
        } else if (e->call_is_builtin &&
            (e->call_target == (uint32_t)BI_SLOT_LOAD ||
             e->call_target == (uint32_t)BI_SLOT_STORE)) {
            if (e->call_target == (uint32_t)BI_SLOT_LOAD &&
                lower_type_is_ref(l, e->resolved_type)) {
                (void)emit(l, BC_SLOT_REF, e->call_type_id,
                           lower_type_kind(l, e->resolved_type) == TY_REF_MUT
                               ? 1u
                               : 0u);
            } else if (e->call_target == (uint32_t)BI_SLOT_LOAD) {
                (void)emit(l, BC_SLOT_LOAD, e->call_type_id, 0);
            } else {
                (void)emit(l, BC_SLOT_STORE, e->call_type_id, 0);
            }
        } else if (e->call_is_builtin &&
                   e->call_target == (uint32_t)BI_SLOT_GET_OPT) {
            (void)emit(l, BC_SLOT_GET_OPT, e->call_type_id,
                       e->call_aux_type_id);
            if (lower_has_copy_str(l, (TypeId)e->call_type_id)) {
                uint32_t topt = lower_alloc_temp(l, e->resolved_type);
                uint32_t jnone;
                (void)emit(l, BC_STORE, topt, 0);
                (void)emit(l, BC_LOAD, topt, 0);
                (void)emit(l, BC_ENUM_TAG, (uint32_t)e->resolved_type, 0);
                (void)emit(l, BC_PUSH_U32, 0, 1u);
                (void)emit(l, BC_EQ_U32, 0, 0);
                jnone = emit(l, BC_JMP_IF_FALSE, 0, 0);
                (void)emit(l, BC_LOAD, topt, 0);
                (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)e->resolved_type, 1u);
                lower_emit_retain(l, (TypeId)e->call_type_id);
                (void)emit(l, BC_POP, 0, 0);
                patch(l, jnone, l->code.len);
                (void)emit(l, BC_LOAD, topt, 0);
            }
        } else if (e->call_is_builtin &&
                   e->call_target == (uint32_t)BI_SLOT_TRY_PUSH) {
            (void)emit(l, BC_SLOT_TRY_PUSH, e->call_type_id, 0);
        } else if (e->call_is_builtin &&
                   e->call_target == (uint32_t)BI_BUF_RESERVE &&
                   e->call_type_id != (uint32_t)TID_VOID) {
            (void)emit(l, BC_SLOT_RESERVE, e->call_type_id, 0);
        } else if (e->call_is_builtin &&
                   e->call_target == (uint32_t)BI_BUF_FREE &&
                   e->call_type_id != (uint32_t)TID_VOID) {
            if (e->u.call.nargs == 1u) {
                (void)emit(l, BC_CALL_BUILTIN, e->call_target, 1);
            } else {
                lower_slot_destroy(l, e);
            }
        } else if (e->call_is_builtin) {
            (void)emit(l, BC_CALL_BUILTIN, e->call_target, imm);
            if (e->call_target == (uint32_t)BI_JOIN ||
                e->call_target == (uint32_t)BI_AWAIT) {
                set_loc(l, e->span.offset);
                emit_exception_check(l);
            }
        } else {
            (void)emit(l, BC_CALL, e->call_target, 0);
            if ((size_t)e->call_target < l->prog->nfuncs &&
                l->prog->funcs[e->call_target] != NULL &&
                l->prog->funcs[e->call_target]->may_throw) {
                set_loc(l, e->span.offset);
                emit_exception_check(l);
            }
        }
        break;
    }
    case EX_FIELD: {
        TypeId base_ty = e->u.field.base->resolved_type;
        TypeId struct_id;
        Expr *bexpr = e->u.field.base;
        bool is_ref = lower_type_is_ref(l, base_ty);
        bool is_local_var;
        while (bexpr != NULL && bexpr->kind == EX_GROUP) {
            bexpr = bexpr->u.group.inner;
        }
        is_local_var = (!is_ref && bexpr != NULL && bexpr->kind == EX_VAR &&
                        !bexpr->is_global);
        struct_id = is_ref ? lower_ref_inner(l, base_ty) : base_ty;
        if (!is_ref && !is_local_var &&
            lower_has_copy_str(l, struct_id)) {
            uint32_t tbase = lower_alloc_temp(l, struct_id);
            uint32_t tres = lower_alloc_temp(l, e->resolved_type);
            lower_expr(l, e->u.field.base);
            (void)emit(l, BC_STORE, tbase, 0);
            set_loc(l, e->u.field.field.offset);
            (void)emit(l, BC_LOAD, tbase, 0);
            (void)emit(l, BC_FIELD_GET, (uint32_t)struct_id, e->field_index);
            if (lower_has_copy_str(l, e->resolved_type)) {
                lower_emit_retain(l, e->resolved_type);
            }
            (void)emit(l, BC_STORE, tres, 0);
            (void)emit(l, BC_LOAD, tbase, 0);
            lower_emit_cleanup_value(l, struct_id);
            (void)emit(l, BC_LOAD, tres, 0);
            break;
        }
        if (is_local_var) {
            set_loc(l, e->u.field.field.offset);
            (void)emit(l, BC_LOAD, bexpr->local_slot, 0);
        } else {
            lower_expr(l, e->u.field.base);
            set_loc(l, e->u.field.field.offset);
            if (is_ref) {
                (void)emit(l, BC_DEREF_LOAD, 0, 0);
            }
        }
        (void)emit(l, BC_FIELD_GET, (uint32_t)struct_id, e->field_index);
        if (e->moved_box) {
            if (is_local_var) {
                (void)emit(l, BC_ZERO, (uint32_t)e->resolved_type, 0);
                (void)emit(l, BC_FIELD_SET_LOCAL, (uint32_t)struct_id,
                           ((uint64_t)e->field_index << 32) |
                               (uint64_t)bexpr->local_slot);
            }
        } else if (lower_has_copy_str(l, e->resolved_type)) {
            lower_emit_retain(l, e->resolved_type);
        }
        break;
    }
    case EX_BORROW: {
        Expr *op = e->u.borrow.operand;
        if (op == NULL) {
            lower_fail("bad borrow expression during lowering");
        }
        if (op->kind == EX_SLICE && op->slice_from_array) {
            Expr *base = op->u.slice.base;
            set_loc(l, e->u.borrow.amp_offset);
            (void)emit(l, BC_MAKE_SLICE, (uint32_t)e->resolved_type,
                       (uint64_t)op->local_slot);
            if (base == NULL) {
                lower_fail("missing array slice base during lowering");
            }
            lower_expr(l, op->u.slice.lo);
            lower_expr(l, op->u.slice.hi);
            set_loc(l, op->u.slice.bracket_offset);
            (void)emit(l, BC_SLICE_RANGE, 0, 0);
            break;
        }
        if (op->kind == EX_VAR &&
            lower_type_kind(l, op->resolved_type) == TY_ARRAY) {
            set_loc(l, e->u.borrow.amp_offset);
            (void)emit(l, BC_MAKE_SLICE, (uint32_t)e->resolved_type,
                       (uint64_t)op->local_slot);
            break;
        }
        if (op->kind == EX_FIELD) {
            lower_field_ref(l, op, e->u.borrow.is_mut ? 1u : 0u,
                            e->u.borrow.amp_offset);
            break;
        }
        if (op->kind != EX_VAR) {
            lower_fail("bad borrow expression during lowering");
        }
        set_loc(l, e->u.borrow.amp_offset);
        if (op->is_global) {
            (void)emit(l, BC_MAKE_GLOBAL_REF, op->global_index,
                       e->u.borrow.is_mut ? 1u : 0u);
        } else {
            (void)emit(l, BC_MAKE_REF, op->local_slot,
                       e->u.borrow.is_mut ? 1u : 0u);
        }
        break;
    }
    case EX_VARIANT: {
        size_t i;
        for (i = 0; i < e->u.variant.nargs; i++) {
            lower_expr(l, e->u.variant.args[i]);
        }
        set_loc(l, e->u.variant.name_offset);
        (void)emit(l, BC_ENUM_NEW, (uint32_t)e->resolved_type,
                   ((uint64_t)e->u.variant.nargs << 32) |
                       (uint64_t)e->variant_index);
        break;
    }
    case EX_STRUCT_LIT: {
        TypeId st_id = e->u.struct_lit.struct_type;
        const StructDecl *sd;
        size_t i;
        if ((size_t)st_id >= l->prog->ntypes ||
            l->prog->types[st_id].kind != TY_STRUCT ||
            l->prog->types[st_id].st == NULL) {
            lower_fail("invalid struct literal during lowering");
        }
        sd = l->prog->types[st_id].st;
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            FieldInit *fi = &e->u.struct_lit.fields[i];
            lower_expr(l, fi->value);
            (void)emit(l, BC_STORE, fi->temp_slot, 0);
        }
        for (i = 0; i < sd->nfields; i++) {
            size_t j;
            bool found = false;
            for (j = 0; j < e->u.struct_lit.nfields; j++) {
                if (e->u.struct_lit.fields[j].field_index == (uint32_t)i) {
                    (void)emit(l, BC_LOAD,
                               e->u.struct_lit.fields[j].temp_slot, 0);
                    found = true;
                    break;
                }
            }
            if (!found) {
                lower_fail("missing struct literal field during lowering");
            }
        }
        set_loc(l, e->u.struct_lit.name_offset);
        (void)emit(l, BC_STRUCT_NEW, (uint32_t)st_id, 0);
        break;
    }
    case EX_CAST:
        set_loc(l, e->u.cast.as_offset);
        if (e->cast_is_null) {
            (void)emit(l, BC_PTR_NULL, e->cast_target, 0);
            break;
        }
        lower_expr(l, e->u.cast.operand);
        set_loc(l, e->u.cast.as_offset);
        (void)emit(l, BC_CAST, e->cast_target, 0);
        break;
    case EX_SPAWN: {
        size_t i;
        uint64_t imm;
        for (i = 0; i < e->u.spawn.nargs; i++) {
            lower_expr(l, e->u.spawn.args[i]);
        }
        set_loc(l, e->u.spawn.kw_offset);
        imm = (uint64_t)e->u.spawn.nargs |
              (e->u.spawn.is_async ? BC_SPAWN_ASYNC_FLAG : 0u);
        (void)emit(l, BC_SPAWN, e->call_target, imm);
        if (e->u.spawn.is_scoped) {
            (void)emit(l, BC_SCOPE_TRACK, 0, 0);
        }
        break;
    }
    case EX_METHOD_CALL: {
        size_t i;
        lower_expr(l, e->u.method_call.receiver);
        for (i = 0; i < e->u.method_call.nargs; i++) {
            lower_arg(l, e->u.method_call.args[i]);
        }
        set_loc(l, e->u.method_call.method_offset);
        (void)emit(l, BC_CALL, e->call_target, 0);
        break;
    }
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF) {
            lower_expr(l, e->u.unary.operand);
            set_loc(l, e->u.unary.op_offset);
            (void)emit(l, BC_DEREF_LOAD, 0, 0);
            if (lower_has_copy_str(l, e->resolved_type)) {
                lower_emit_retain(l, e->resolved_type);
            }
        } else if (e->u.unary.op == UNARY_NEG) {
            lower_expr(l, e->u.unary.operand);
            set_loc(l, e->u.unary.op_offset);
            if (e->resolved_type == TID_I32) {
                (void)emit(l, BC_NEG_I32, 0, 0);
            } else if (e->resolved_type == TID_I64) {
                (void)emit(l, BC_NEG_I64, 0, 0);
            } else if (e->resolved_type == TID_F32) {
                (void)emit(l, BC_NEG_F32, 0, 0);
            } else if (e->resolved_type == TID_F64) {
                (void)emit(l, BC_NEG_F64, 0, 0);
            } else {
                lower_fail("unary minus with invalid resolved type");
            }
        } else if (e->u.unary.op == UNARY_BITNOT) {
            lower_expr(l, e->u.unary.operand);
            set_loc(l, e->u.unary.op_offset);
            if (e->resolved_type == TID_I32) {
                (void)emit(l, BC_BITNOT_I32, 0, 0);
            } else if (e->resolved_type == TID_I64) {
                (void)emit(l, BC_BITNOT_I64, 0, 0);
            } else if (e->resolved_type == TID_U32) {
                (void)emit(l, BC_BITNOT_U32, 0, 0);
            } else if (e->resolved_type == TID_U64) {
                (void)emit(l, BC_BITNOT_U64, 0, 0);
            } else {
                lower_fail("bitwise not with invalid resolved type");
            }
        } else {
            lower_expr(l, e->u.unary.operand);
            set_loc(l, e->u.unary.op_offset);
            (void)emit(l, BC_NOT_BOOL, 0, 0);
        }
        break;
    case EX_GROUP:
        lower_expr(l, e->u.group.inner);
        break;
    case EX_CHAIN: {
        Expr *first = e->u.chain.first;
        size_t count = e->u.chain.count;
        BinOp op0;
        if (count == 0 || e->u.chain.ops == NULL ||
            e->u.chain.rest == NULL) {
            lower_fail("empty expression chain during lowering");
        }
        op0 = e->u.chain.ops[0].op;
        if (op0 == BIN_AND || op0 == BIN_OR) {
            bool is_and = (op0 == BIN_AND);
            uint32_t *jumps = (uint32_t *)malloc(count * sizeof(uint32_t));
            size_t i;
            uint32_t jend;
            uint32_t branch_label;
            uint32_t end_label;
            if (jumps == NULL) {
                lower_fail("out of memory while lowering");
            }
            for (i = 0; i < count; i++) {
                if (e->u.chain.ops[i].op != op0) {
                    free(jumps);
                    lower_fail("mixed logical operators in one chain");
                }
            }
            lower_expr(l, first);
            for (i = 0; i < count; i++) {
                set_loc(l, e->u.chain.ops[i].offset);
                jumps[i] = emit(l, is_and ? BC_JMP_IF_FALSE : BC_JMP_IF_TRUE,
                                0, 0);
                lower_expr(l, e->u.chain.rest[i]);
            }
            set_loc(l, e->span.offset);
            jend = emit(l, BC_JMP, 0, 0);
            branch_label = l->code.len;
            for (i = 0; i < count; i++) {
                patch(l, jumps[i], branch_label);
            }
            free(jumps);
            emit_push_bool(l, !is_and);
            end_label = l->code.len;
            patch(l, jend, end_label);
        } else {
            TypeId acc_ty = first->resolved_type;
            size_t i;
            if ((size_t)acc_ty >= l->prog->ntypes) {
                lower_fail("expression chain operand has no resolved type");
            }
            if (acc_ty == TID_STR && count == 1u) {
                BinOp op = e->u.chain.ops[0].op;
                bool ow0 = false, ow1 = false;
                uint32_t tp0 = UINT32_MAX, tp1 = UINT32_MAX;
                if (!lower_is_borrowed_str_expr(first) ||
                    !lower_is_borrowed_str_expr(e->u.chain.rest[0])) {
                    lower_expr_borrowed_str(l, first, &ow0, &tp0);
                    if (ow0) {
                        (void)emit(l, BC_POP, 0, 0);
                    } else {
                        tp0 = lower_alloc_temp(l, TID_STR);
                        (void)emit(l, BC_STORE, tp0, 0);
                    }
                    lower_expr_borrowed_str(l, e->u.chain.rest[0], &ow1, &tp1);
                    if (ow1) {
                        (void)emit(l, BC_POP, 0, 0);
                    } else {
                        tp1 = lower_alloc_temp(l, TID_STR);
                        (void)emit(l, BC_STORE, tp1, 0);
                    }
                    (void)emit(l, BC_LOAD, tp0, 0);
                    (void)emit(l, BC_LOAD, tp1, 0);
                } else {
                    lower_expr_borrowed_str(l, first, &ow0, &tp0);
                    lower_expr_borrowed_str(l, e->u.chain.rest[0], &ow1, &tp1);
                }
                set_loc(l, e->u.chain.ops[0].offset);
                if (op == BIN_LT || op == BIN_LE || op == BIN_GT ||
                    op == BIN_GE) {
                    (void)emit(l, rel_opcode(op, TID_STR), 0, 0);
                } else {
                    (void)emit(l, eq_opcode(op, TID_STR), 0, 0);
                }
                lower_release_temp_if_owned(l, ow1, tp1);
                lower_release_temp_if_owned(l, ow0, tp0);
                break;
            }
            lower_expr(l, first);
            for (i = 0; i < count; i++) {
                Expr *rhs = e->u.chain.rest[i];
                BinOp op = e->u.chain.ops[i].op;
                TypeId rhs_ty = rhs->resolved_type;
                if ((size_t)rhs_ty >= l->prog->ntypes) {
                    lower_fail("chain operand has no resolved type");
                }
                lower_expr(l, rhs);
                set_loc(l, e->u.chain.ops[i].offset);
                if (op == BIN_ADD || op == BIN_SUB || op == BIN_MUL ||
                    op == BIN_DIV || op == BIN_MOD ||
                    op == BIN_BITAND || op == BIN_BITOR ||
                    op == BIN_BITXOR || op == BIN_SHL || op == BIN_SHR) {
                    if (lower_type_is_ptr(l, acc_ty)) {
                        if ((op != BIN_ADD && op != BIN_SUB) ||
                            rhs_ty != TID_I64) {
                            lower_fail("pointer arithmetic type mismatch");
                        }
                        (void)emit(l,
                                   op == BIN_ADD ? BC_PTR_ADD : BC_PTR_SUB,
                                   acc_ty, 0);
                        continue;
                    }
                    if (acc_ty != rhs_ty ||
                        !typekind_is_numeric_kind(lower_type_kind(l, acc_ty))) {
                        lower_fail("numeric chain type mismatch");
                    }
                    if (op == BIN_MOD &&
                        !typekind_is_integer(lower_type_kind(l, acc_ty))) {
                        lower_fail("modulo chain requires integer operands");
                    }
                    (void)emit(l, arith_opcode(op, acc_ty), 0, 0);
                } else if (op == BIN_LT || op == BIN_LE || op == BIN_GT ||
                           op == BIN_GE) {
                    if (acc_ty != rhs_ty ||
                        (!typekind_is_numeric_kind(lower_type_kind(l, acc_ty)) &&
                         acc_ty != TID_STR)) {
                        lower_fail("relational chain type mismatch");
                    }
                    (void)emit(l, rel_opcode(op, acc_ty), 0, 0);
                    acc_ty = TID_BOOL;
                } else if (op == BIN_EQ || op == BIN_NE) {
                    if (acc_ty != rhs_ty ||
                        (!typekind_is_numeric_kind(lower_type_kind(l, acc_ty)) &&
                         acc_ty != TID_BOOL && acc_ty != TID_STR)) {
                        lower_fail("equality chain type mismatch");
                    }
                    (void)emit(l, eq_opcode(op, acc_ty), 0, 0);
                    acc_ty = TID_BOOL;
                } else {
                    lower_fail("unexpected logical operator in value chain");
                }
            }
        }
        break;
    }
    case EX_INDEX:
        if (e->index_is_str) {
            bool ow = false;
            uint32_t tp = UINT32_MAX;
            lower_expr_borrowed_str(l, e->u.index.base, &ow, &tp);
            lower_expr(l, e->u.index.index);
            set_loc(l, e->u.index.bracket_offset);
            (void)emit(l, BC_STR_GET, 0, 0);
            lower_release_temp_if_owned(l, ow, tp);
            break;
        }
        if (e->index_is_slice) {
            lower_expr(l, e->u.index.base);
            lower_expr(l, e->u.index.index);
            set_loc(l, e->u.index.bracket_offset);
            (void)emit(l, BC_SLICE_GET, 0, 0);
            if (lower_has_copy_str(l, e->resolved_type)) {
                lower_emit_retain(l, e->resolved_type);
            }
            break;
        }
        {
            Expr *bexpr = e->u.index.base;
            bool is_local_var;
            while (bexpr != NULL && bexpr->kind == EX_GROUP) {
                bexpr = bexpr->u.group.inner;
            }
            is_local_var = (bexpr != NULL && bexpr->kind == EX_VAR &&
                            !bexpr->is_global);
            if (!is_local_var &&
                lower_has_copy_str(l, (TypeId)e->array_type)) {
                uint32_t tbase = lower_alloc_temp(l, (TypeId)e->array_type);
                uint32_t tres = lower_alloc_temp(l, e->resolved_type);
                lower_expr(l, e->u.index.base);
                (void)emit(l, BC_STORE, tbase, 0);
                (void)emit(l, BC_LOAD, tbase, 0);
                lower_expr(l, e->u.index.index);
                set_loc(l, e->u.index.bracket_offset);
                (void)emit(l, BC_ARRAY_GET, e->array_type, 0);
                if (lower_has_copy_str(l, e->resolved_type)) {
                    lower_emit_retain(l, e->resolved_type);
                }
                (void)emit(l, BC_STORE, tres, 0);
                (void)emit(l, BC_LOAD, tbase, 0);
                lower_emit_cleanup_value(l, (TypeId)e->array_type);
                (void)emit(l, BC_LOAD, tres, 0);
                break;
            }
            if (is_local_var) {
                (void)emit(l, BC_LOAD, bexpr->local_slot, 0);
                lower_expr(l, e->u.index.index);
                set_loc(l, e->u.index.bracket_offset);
            } else {
                lower_expr(l, e->u.index.base);
                lower_expr(l, e->u.index.index);
                set_loc(l, e->u.index.bracket_offset);
            }
            (void)emit(l, BC_ARRAY_GET, e->array_type, 0);
            if (lower_has_copy_str(l, e->resolved_type)) {
                lower_emit_retain(l, e->resolved_type);
            }
        }
        break;
    case EX_SLICE:
        lower_expr(l, e->u.slice.base);
        lower_expr(l, e->u.slice.lo);
        lower_expr(l, e->u.slice.hi);
        set_loc(l, e->u.slice.bracket_offset);
        (void)emit(l, BC_SLICE_RANGE, 0, 0);
        break;
    case EX_ARRAY_LIT: {
        size_t i;
        for (i = 0; i < e->u.array_lit.count; i++) {
            lower_expr(l, e->u.array_lit.items[i]);
        }
        set_loc(l, e->u.array_lit.lbracket_offset);
        if (lower_type_is_slice(l, (TypeId)e->array_type)) {
            (void)emit(l, BC_SLICE_NEW, e->array_type,
                       (uint64_t)e->u.array_lit.count);
        } else {
            (void)emit(l, BC_ARRAY_NEW, e->array_type,
                       (uint64_t)e->u.array_lit.count);
        }
        break;
    }
    case EX_MATCH:
        lower_match_expr(l, e);
        break;
    case EX_INTERP: {
        size_t i;
        bool have_expr = false;
        size_t total = 0;
        for (i = 0; i < e->u.interp.nparts; i++) {
            InterpPart *part = &e->u.interp.parts[i];
            if (part->is_expr) {
                have_expr = true;
            } else {
                if (part->len > BC_MAX_STRING_LEN - total) {
                    lower_fail("interpolated literal exceeds 65535 bytes");
                }
                total += part->len;
            }
        }
        if (!have_expr) {
            uint8_t *tmp = NULL;
            uint32_t idx;
            if (total > 0) {
                size_t off = 0;
                tmp = (uint8_t *)malloc(total);
                if (tmp == NULL) {
                    lower_fail("out of memory while lowering");
                }
                for (i = 0; i < e->u.interp.nparts; i++) {
                    InterpPart *part = &e->u.interp.parts[i];
                    if (part->len > 0) {
                        memcpy(tmp + off, part->data, part->len);
                        off += part->len;
                    }
                }
            }
            idx = add_string(l, tmp, total);
            free(tmp);
            set_loc(l, e->span.offset);
            (void)emit(l, BC_PUSH_STR, idx, 0);
            break;
        }
        {
            bool have = false;
            bool acc_owned = false;
            uint32_t acc_temp = UINT32_MAX;
            for (i = 0; i < e->u.interp.nparts; i++) {
                InterpPart *part = &e->u.interp.parts[i];
                bool part_owned = false;
                uint32_t part_temp = UINT32_MAX;
                if (!part->is_expr) {
                    uint32_t idx;
                    if (part->len == 0) {
                        continue;
                    }
                    idx = add_string(l, part->data, part->len);
                    set_loc(l, e->span.offset);
                    (void)emit(l, BC_PUSH_STR, idx, 0);
                    part_owned = false;
                } else {
                    Expr *pe = part->expr;
                    if (pe->resolved_type != TID_STR || part->fmt.present) {
                        lower_expr(l, pe);
                        set_loc(l, e->span.offset);
                        (void)emit(l, BC_STR_FROM,
                                   (uint32_t)pe->resolved_type,
                                   part->fmt.present
                                       ? fmt_spec_pack(&part->fmt)
                                       : 0u);
                        part_owned = true;
                    } else {
                        lower_expr_borrowed_str(l, pe, &part_owned,
                                                &part_temp);
                    }
                }
                if (!have) {
                    have = true;
                    acc_owned = part_owned;
                    acc_temp = part_temp;
                    if (acc_owned && acc_temp == UINT32_MAX) {
                        acc_temp = lower_alloc_temp(l, TID_STR);
                        (void)emit(l, BC_STORE, acc_temp, 0);
                        (void)emit(l, BC_LOAD, acc_temp, 0);
                    }
                } else {
                    uint32_t t_acc = acc_temp;
                    uint32_t t_part = part_temp;
                    if (t_part == UINT32_MAX) {
                        t_part = lower_alloc_temp(l, TID_STR);
                        (void)emit(l, BC_STORE, t_part, 0);
                    } else {
                        (void)emit(l, BC_POP, 0, 0);
                    }
                    if (t_acc == UINT32_MAX) {
                        t_acc = lower_alloc_temp(l, TID_STR);
                        (void)emit(l, BC_STORE, t_acc, 0);
                    } else {
                        (void)emit(l, BC_POP, 0, 0);
                    }
                    (void)emit(l, BC_LOAD, t_acc, 0);
                    (void)emit(l, BC_LOAD, t_part, 0);
                    set_loc(l, e->span.offset);
                    (void)emit(l, BC_CALL_BUILTIN,
                               (uint32_t)BI_STR_CONCAT, 0);
                    lower_release_temp_if_owned(l, part_owned, t_part);
                    lower_release_temp_if_owned(l, acc_owned, t_acc);
                    acc_owned = true;
                    acc_temp = UINT32_MAX;
                }
            }
            if (have && !acc_owned) {
                (void)emit(l, BC_STR_RETAIN, 0, 0);
            }
        }
        break;
    }
    case EX_TRY: {
        TypeId en_ty = (TypeId)e->try_enum_type;
        TypeId ret_ty = (TypeId)e->try_ret_type;
        uint32_t temp = e->try_temp_slot;
        uint32_t jfalse;
        uint32_t ok_label;
        lower_expr(l, e->u.try_expr.operand);
        set_loc(l, e->u.try_expr.q_offset);
        (void)emit(l, BC_STORE, temp, 0);
        (void)emit(l, BC_LOAD, temp, 0);
        (void)emit(l, BC_ENUM_TAG, (uint32_t)en_ty, 0);
        (void)emit(l, BC_PUSH_U32, 0, (uint64_t)e->try_err_variant);
        (void)emit(l, BC_EQ_U32, 0, 0);
        jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
        if (e->try_ret_err_has_payload) {
            (void)emit(l, BC_LOAD, temp, 0);
            (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)en_ty,
                       e->try_err_variant);
            if (e->try_conv_fn != UINT32_MAX) {
                (void)emit(l, BC_CALL, e->try_conv_fn, 0);
                if ((size_t)e->try_conv_fn < l->prog->nfuncs &&
                    l->prog->funcs[e->try_conv_fn] != NULL &&
                    l->prog->funcs[e->try_conv_fn]->may_throw) {
                    set_loc(l, e->u.try_expr.q_offset);
                    emit_exception_check(l);
                }
            }
            (void)emit(l, BC_ENUM_NEW, (uint32_t)ret_ty,
                       ((uint64_t)1u << 32) | (uint64_t)e->try_err_variant);
        } else {
            const EnumDecl *ed = l->prog->types[en_ty].en;
            if (ed != NULL && e->try_err_variant < ed->nvariants &&
                ed->variants[e->try_err_variant].npayload > 0 &&
                lower_type_needs_cleanup(
                    l, ed->variants[e->try_err_variant].payload[0].resolved)) {
                (void)emit(l, BC_LOAD, temp, 0);
                (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)en_ty,
                           e->try_err_variant);
                lower_emit_cleanup_value(
                    l, ed->variants[e->try_err_variant].payload[0].resolved);
            }
            (void)emit(l, BC_ENUM_NEW, (uint32_t)ret_ty,
                       (uint64_t)e->try_err_variant);
        }
        if (l->cur_fd != NULL && l->cur_fd->result_slot != UINT32_MAX) {
            (void)emit(l, BC_STORE, l->cur_fd->result_slot, 0);
        }
        if (l->cur_fd != NULL) {
            emit_contract_clauses(l, l->cur_fd->clauses,
                                  l->cur_fd->nclauses,
                                  CONTRACT_ENSURES);
        }
        emit_all_active_drops(l);
        if (l->cur_fd != NULL && l->cur_fd->result_slot != UINT32_MAX) {
            (void)emit(l, BC_LOAD, l->cur_fd->result_slot, 0);
        }
        (void)emit(l, BC_RETURN_VALUE, 0, 0);
        ok_label = (uint32_t)l->code.len;
        patch(l, jfalse, ok_label);
        (void)emit(l, BC_LOAD, temp, 0);
        (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)en_ty,
                   (uint64_t)e->try_ok_variant);
        break;
    }
    case EX_LAMBDA: {
        size_t i;
        for (i = 0; i < e->u.lambda.ncap; i++) {
            (void)emit(l, BC_LOAD, e->u.lambda.cap_slots[i], 0);
        }
        (void)emit(l, BC_MAKE_CLOSURE, e->u.lambda.lambda_fn_index,
                   BC_CLOSURE_IMM(e->u.lambda.fn_type_id,
                                  e->u.lambda.ncap));
        break;
    }
    }
}

static void lower_block_items(Lower *l, Stmt *block) {
    size_t i;
    for (i = 0; i < block->u.block.count; i++) {
        lower_stmt(l, block->u.block.items[i]);
    }
}

static void lower_compound_assign(Lower *l, Stmt *st) {
    Expr *target = st->u.assign.target;
    TypeId target_type = target->resolved_type;
    uint32_t temp = st->u.assign.temp_slot;
    uint32_t temp2 = st->u.assign.temp_slot2;
    bool tgt_ptr = lower_type_is_ptr(l, target_type);
    BcOp aop = tgt_ptr
                   ? (st->u.assign.op == BIN_ADD ? BC_PTR_ADD : BC_PTR_SUB)
                   : arith_opcode(st->u.assign.op, target_type);
    uint32_t aop_operand = tgt_ptr ? (uint32_t)target_type : 0u;
    if (!tgt_ptr &&
        !typekind_is_numeric_kind(lower_type_kind(l, target_type))) {
        lower_fail("compound assignment target is not numeric");
    }
    if (target->kind == EX_VAR) {
        uint32_t slot = target->local_slot;
        lower_expr(l, st->u.assign.value);
        (void)emit(l, BC_STORE, temp, 0);
        if (target->is_global) {
            (void)emit(l, BC_GLOBAL_LOAD, target->global_index, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, aop_operand, 0);
            (void)emit(l, BC_GLOBAL_STORE, target->global_index, 0);
        } else {
            (void)emit(l, BC_LOAD, slot, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, aop_operand, 0);
            (void)emit(l, BC_STORE, slot, 0);
        }
    } else if (target->kind == EX_FIELD) {
        Expr *base = target->u.field.base;
        TypeId base_ty = base->resolved_type;
        TypeId struct_id;
        if (base->kind != EX_VAR && !lower_type_is_ref(l, base_ty)) {
            lower_fail("field assignment base is not a variable");
        }
        if (lower_type_is_ref(l, base_ty)) {
            struct_id = lower_ref_inner(l, base_ty);
            if (temp2 == UINT32_MAX) {
                lower_fail("missing compound field reference temp");
            }
            lower_expr(l, base);
            (void)emit(l, BC_STORE, temp2, 0);
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_LOAD, temp2, 0);
            (void)emit(l, BC_DEREF_LOAD, 0, 0);
            (void)emit(l, BC_FIELD_GET, (uint32_t)struct_id,
                       target->field_index);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, aop_operand, 0);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_LOAD, temp2, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            (void)emit(l, BC_FIELD_SET_REF, (uint32_t)struct_id,
                       target->field_index);
        } else if (base->is_global) {
            uint32_t btemp = st->u.assign.base_temp_slot;
            struct_id = base_ty;
            if (btemp == UINT32_MAX || temp2 == UINT32_MAX) {
                lower_fail("missing compound global field temp");
            }
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_GLOBAL_LOAD, base->global_index, 0);
            (void)emit(l, BC_STORE, btemp, 0);
            (void)emit(l, BC_LOAD, btemp, 0);
            (void)emit(l, BC_FIELD_GET, (uint32_t)struct_id,
                       target->field_index);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, 0, 0);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            (void)emit(l, BC_FIELD_SET_LOCAL, (uint32_t)struct_id,
                       ((uint64_t)target->field_index << 32) |
                           (uint64_t)btemp);
            (void)emit(l, BC_LOAD, btemp, 0);
            (void)emit(l, BC_GLOBAL_STORE, base->global_index, 0);
        } else {
            struct_id = base_ty;
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_LOAD, base->local_slot, 0);
            (void)emit(l, BC_FIELD_GET, (uint32_t)struct_id,
                       target->field_index);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, aop_operand, 0);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            (void)emit(l, BC_FIELD_SET_LOCAL, (uint32_t)struct_id,
                       ((uint64_t)target->field_index << 32) |
                           (uint64_t)base->local_slot);
        }
    } else if (target->kind == EX_INDEX) {
        Expr *base = target->u.index.base;
        uint32_t idx_temp = st->u.assign.temp_slot3;
        if (base->kind != EX_VAR) {
            lower_fail("array index assignment base is not a variable");
        }
        if (temp2 == UINT32_MAX || idx_temp == UINT32_MAX) {
            lower_fail("missing compound index temp");
        }
        lower_expr(l, target->u.index.index);
        (void)emit(l, BC_STORE, temp2, 0);
        lower_expr(l, st->u.assign.value);
        (void)emit(l, BC_STORE, temp, 0);
        if (target->index_is_slice) {
            lower_expr(l, base);
            (void)emit(l, BC_LOAD, temp2, 0);
            set_loc(l, target->u.index.bracket_offset);
            (void)emit(l, BC_SLICE_GET, 0, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, aop_operand, 0);
            (void)emit(l, BC_STORE, temp, 0);
            lower_expr(l, base);
            (void)emit(l, BC_LOAD, temp2, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, target->u.index.bracket_offset);
            (void)emit(l, BC_SLICE_SET, 0, 0);
        } else if (base->is_global) {
            uint32_t btemp = st->u.assign.base_temp_slot;
            if (btemp == UINT32_MAX) {
                lower_fail("missing compound global array temp");
            }
            (void)emit(l, BC_GLOBAL_LOAD, base->global_index, 0);
            (void)emit(l, BC_STORE, btemp, 0);
            (void)emit(l, BC_LOAD, btemp, 0);
            (void)emit(l, BC_LOAD, temp2, 0);
            set_loc(l, target->u.index.bracket_offset);
            (void)emit(l, BC_ARRAY_GET, target->array_type, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, aop_operand, 0);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_LOAD, temp2, 0);
            (void)emit(l, BC_STORE, idx_temp, 0);
            (void)emit(l, BC_LOAD, idx_temp, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, target->u.index.bracket_offset);
            (void)emit(l, BC_ARRAY_SET_LOCAL, target->array_type,
                       (uint64_t)btemp);
            (void)emit(l, BC_LOAD, btemp, 0);
            (void)emit(l, BC_GLOBAL_STORE, base->global_index, 0);
        } else {
            (void)emit(l, BC_LOAD, base->local_slot, 0);
            (void)emit(l, BC_LOAD, temp2, 0);
            set_loc(l, target->u.index.bracket_offset);
            (void)emit(l, BC_ARRAY_GET, target->array_type, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, st->u.assign.op_offset);
            (void)emit(l, aop, aop_operand, 0);
            (void)emit(l, BC_STORE, temp, 0);
            (void)emit(l, BC_LOAD, temp2, 0);
            (void)emit(l, BC_STORE, idx_temp, 0);
            (void)emit(l, BC_LOAD, idx_temp, 0);
            (void)emit(l, BC_LOAD, temp, 0);
            set_loc(l, target->u.index.bracket_offset);
            (void)emit(l, BC_ARRAY_SET_LOCAL, target->array_type,
                       (uint64_t)base->local_slot);
        }
    } else if (target->kind == EX_UNARY &&
               target->u.unary.op == UNARY_DEREF) {
        if (temp2 == UINT32_MAX) {
            lower_fail("missing compound deref temp");
        }
        lower_expr(l, target->u.unary.operand);
        (void)emit(l, BC_STORE, temp2, 0);
        lower_expr(l, st->u.assign.value);
        (void)emit(l, BC_STORE, temp, 0);
        (void)emit(l, BC_LOAD, temp2, 0);
        (void)emit(l, BC_DEREF_LOAD, 0, 0);
        (void)emit(l, BC_LOAD, temp, 0);
        set_loc(l, st->u.assign.op_offset);
        (void)emit(l, aop, aop_operand, 0);
        (void)emit(l, BC_STORE, temp, 0);
        (void)emit(l, BC_LOAD, temp2, 0);
        (void)emit(l, BC_LOAD, temp, 0);
        (void)emit(l, BC_DEREF_STORE, 0, 0);
    } else {
        lower_fail("bad compound assignment target during lowering");
    }
}

/* `place.field = value` over a drop-managed field: evaluate the new value,
 * destroy the old one, then store. */
static void lower_drop_field_assign(Lower *l, Stmt *st) {
    Expr *target = st->u.assign.target;
    Expr *base = target->u.field.base;
    TypeId base_ty = base->resolved_type;
    TypeId struct_id = base_ty;
    uint32_t rhs_slot = st->u.assign.temp_slot;
    uint32_t ref_slot = st->u.assign.temp_slot2;
    uint32_t btemp = st->u.assign.base_temp_slot;
    bool is_ref = lower_type_is_ref(l, base_ty);
    if (rhs_slot == UINT32_MAX || (is_ref && ref_slot == UINT32_MAX) ||
        (!is_ref && base->is_global && btemp == UINT32_MAX) ||
        (!is_ref && base->kind != EX_VAR)) {
        lower_fail("missing field assignment drop temp");
    }
    if (is_ref) {
        struct_id = lower_ref_inner(l, base_ty);
        lower_expr(l, base);
        (void)emit(l, BC_STORE, ref_slot, 0);
    }
    lower_expr(l, st->u.assign.value);
    (void)emit(l, BC_STORE, rhs_slot, 0);
    if (is_ref) {
        (void)emit(l, BC_LOAD, ref_slot, 0);
        (void)emit(l, BC_DEREF_LOAD, 0, 0);
    } else if (base->is_global) {
        (void)emit(l, BC_GLOBAL_LOAD, base->global_index, 0);
    } else {
        (void)emit(l, BC_LOAD, base->local_slot, 0);
    }
    (void)emit(l, BC_FIELD_GET, (uint32_t)struct_id, target->field_index);
    lower_emit_cleanup_value(l, target->resolved_type);
    if (is_ref) {
        (void)emit(l, BC_LOAD, ref_slot, 0);
        (void)emit(l, BC_LOAD, rhs_slot, 0);
        (void)emit(l, BC_FIELD_SET_REF, (uint32_t)struct_id,
                   target->field_index);
        return;
    }
    if (base->is_global) {
        (void)emit(l, BC_GLOBAL_LOAD, base->global_index, 0);
        (void)emit(l, BC_STORE, btemp, 0);
    }
    (void)emit(l, BC_LOAD, rhs_slot, 0);
    (void)emit(l, BC_FIELD_SET_LOCAL, (uint32_t)struct_id,
               ((uint64_t)target->field_index << 32) |
                   (uint64_t)(base->is_global ? btemp : base->local_slot));
    if (base->is_global) {
        (void)emit(l, BC_LOAD, btemp, 0);
        (void)emit(l, BC_GLOBAL_STORE, base->global_index, 0);
    }
}

static void lower_assign(Lower *l, Stmt *st) {
    Expr *target = st->u.assign.target;
    if (st->u.assign.is_compound) {
        lower_compound_assign(l, st);
        return;
    }
    if (target->kind == EX_VAR) {
        uint32_t slot = target->local_slot;
        uint32_t flag = UINT32_MAX;
        if (target->is_global) {
            if (lower_type_needs_cleanup(l, target->resolved_type) &&
                st->u.assign.temp_slot != UINT32_MAX) {
                lower_expr(l, st->u.assign.value);
                (void)emit(l, BC_STORE, st->u.assign.temp_slot, 0);
                (void)emit(l, BC_GLOBAL_LOAD, target->global_index, 0);
                lower_emit_cleanup_value(l, target->resolved_type);
                (void)emit(l, BC_LOAD, st->u.assign.temp_slot, 0);
                (void)emit(l, BC_GLOBAL_STORE, target->global_index, 0);
                return;
            }
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_GLOBAL_STORE, target->global_index, 0);
            return;
        }
        if (l->slot_flag != NULL && (size_t)slot < l->slot_flag_n) {
            flag = l->slot_flag[slot];
        }
        lower_expr(l, st->u.assign.value);
        if (flag != UINT32_MAX &&
            lower_type_needs_cleanup(l, target->resolved_type)) {
            uint32_t jfalse;
            uint32_t end_label;
            (void)emit(l, BC_LOAD, flag, 0);
            jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
            emit_push_bool(l, false);
            (void)emit(l, BC_STORE, flag, 0);
            (void)emit(l, BC_LOAD, slot, 0);
            lower_emit_cleanup_value(l, target->resolved_type);
            end_label = (uint32_t)l->code.len;
            patch(l, jfalse, end_label);
            (void)emit(l, BC_STORE, slot, 0);
            emit_push_bool(l, true);
            (void)emit(l, BC_STORE, flag, 0);
        } else if (lower_has_copy_str(l, target->resolved_type)) {
            uint32_t trhs = lower_alloc_temp(l, target->resolved_type);
            (void)emit(l, BC_STORE, trhs, 0);
            (void)emit(l, BC_LOAD, slot, 0);
            lower_emit_cleanup_value(l, target->resolved_type);
            (void)emit(l, BC_LOAD, trhs, 0);
            (void)emit(l, BC_STORE, slot, 0);
        } else {
            (void)emit(l, BC_STORE, slot, 0);
        }
    } else if (target->kind == EX_FIELD) {
        Expr *base = target->u.field.base;
        TypeId base_ty = base->resolved_type;
        TypeId struct_id;
        if (lower_type_needs_cleanup(l, target->resolved_type)) {
            lower_drop_field_assign(l, st);
            return;
        }
        if (lower_type_is_ref(l, base_ty)) {
            struct_id = lower_ref_inner(l, base_ty);
            lower_expr(l, base);
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_FIELD_SET_REF, (uint32_t)struct_id,
                       target->field_index);
        } else if (base->is_global) {
            uint32_t btemp = st->u.assign.base_temp_slot;
            struct_id = base_ty;
            if (btemp == UINT32_MAX) {
                lower_fail("missing global field assignment temp");
            }
            (void)emit(l, BC_GLOBAL_LOAD, base->global_index, 0);
            (void)emit(l, BC_STORE, btemp, 0);
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_FIELD_SET_LOCAL, (uint32_t)struct_id,
                       ((uint64_t)target->field_index << 32) |
                           (uint64_t)btemp);
            (void)emit(l, BC_LOAD, btemp, 0);
            (void)emit(l, BC_GLOBAL_STORE, base->global_index, 0);
        } else {
            if (base->kind != EX_VAR) {
                lower_fail("field assignment base is not a variable");
            }
            struct_id = base_ty;
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_FIELD_SET_LOCAL, (uint32_t)struct_id,
                       ((uint64_t)target->field_index << 32) |
                           (uint64_t)base->local_slot);
        }
    } else if (target->kind == EX_INDEX) {
        Expr *base = target->u.index.base;
        bool elem_clean = lower_type_needs_cleanup(l, target->resolved_type);
        if (base->kind != EX_VAR) {
            lower_fail("array index assignment base is not a variable");
        }
        if (target->index_is_slice) {
            if (elem_clean) {
                uint32_t tbase = lower_alloc_temp(l, base->resolved_type);
                uint32_t tidx = lower_alloc_temp(l, TID_I64);
                uint32_t trhs = lower_alloc_temp(l, target->resolved_type);
                lower_expr(l, base);
                (void)emit(l, BC_STORE, tbase, 0);
                lower_expr(l, target->u.index.index);
                (void)emit(l, BC_STORE, tidx, 0);
                lower_expr(l, st->u.assign.value);
                (void)emit(l, BC_STORE, trhs, 0);
                (void)emit(l, BC_LOAD, tbase, 0);
                (void)emit(l, BC_LOAD, tidx, 0);
                set_loc(l, target->u.index.bracket_offset);
                (void)emit(l, BC_SLICE_GET, 0, 0);
                lower_emit_cleanup_value(l, target->resolved_type);
                (void)emit(l, BC_LOAD, tbase, 0);
                (void)emit(l, BC_LOAD, tidx, 0);
                (void)emit(l, BC_LOAD, trhs, 0);
                (void)emit(l, BC_SLICE_SET, 0, 0);
            } else {
                lower_expr(l, base);
                lower_expr(l, target->u.index.index);
                lower_expr(l, st->u.assign.value);
                set_loc(l, target->u.index.bracket_offset);
                (void)emit(l, BC_SLICE_SET, 0, 0);
            }
        } else if (base->is_global) {
            uint32_t btemp = st->u.assign.base_temp_slot;
            if (btemp == UINT32_MAX) {
                lower_fail("missing global array assignment temp");
            }
            (void)emit(l, BC_GLOBAL_LOAD, base->global_index, 0);
            (void)emit(l, BC_STORE, btemp, 0);
            if (elem_clean) {
                uint32_t tidx = lower_alloc_temp(l, TID_I64);
                uint32_t trhs = lower_alloc_temp(l, target->resolved_type);
                lower_expr(l, target->u.index.index);
                (void)emit(l, BC_STORE, tidx, 0);
                lower_expr(l, st->u.assign.value);
                (void)emit(l, BC_STORE, trhs, 0);
                (void)emit(l, BC_LOAD, btemp, 0);
                (void)emit(l, BC_LOAD, tidx, 0);
                set_loc(l, target->u.index.bracket_offset);
                (void)emit(l, BC_ARRAY_GET, target->array_type, 0);
                lower_emit_cleanup_value(l, target->resolved_type);
                (void)emit(l, BC_LOAD, tidx, 0);
                (void)emit(l, BC_LOAD, trhs, 0);
            } else {
                lower_expr(l, target->u.index.index);
                lower_expr(l, st->u.assign.value);
            }
            (void)emit(l, BC_ARRAY_SET_LOCAL, target->array_type,
                       (uint64_t)btemp);
            (void)emit(l, BC_LOAD, btemp, 0);
            (void)emit(l, BC_GLOBAL_STORE, base->global_index, 0);
        } else {
            if (elem_clean) {
                uint32_t tidx = lower_alloc_temp(l, TID_I64);
                uint32_t trhs = lower_alloc_temp(l, target->resolved_type);
                lower_expr(l, target->u.index.index);
                (void)emit(l, BC_STORE, tidx, 0);
                lower_expr(l, st->u.assign.value);
                (void)emit(l, BC_STORE, trhs, 0);
                (void)emit(l, BC_LOAD, base->local_slot, 0);
                (void)emit(l, BC_LOAD, tidx, 0);
                set_loc(l, target->u.index.bracket_offset);
                (void)emit(l, BC_ARRAY_GET, target->array_type, 0);
                lower_emit_cleanup_value(l, target->resolved_type);
                (void)emit(l, BC_LOAD, tidx, 0);
                (void)emit(l, BC_LOAD, trhs, 0);
            } else {
                lower_expr(l, target->u.index.index);
                lower_expr(l, st->u.assign.value);
            }
            (void)emit(l, BC_ARRAY_SET_LOCAL, target->array_type,
                       (uint64_t)base->local_slot);
        }
    } else if (target->kind == EX_UNARY &&
               target->u.unary.op == UNARY_DEREF) {
        TypeId tty = target->resolved_type;
        if (lower_type_needs_cleanup(l, tty)) {
            uint32_t rhs_slot = st->u.assign.temp_slot;
            uint32_t ref_slot = st->u.assign.temp_slot2;
            if (rhs_slot == UINT32_MAX || ref_slot == UINT32_MAX) {
                lower_fail("missing deref assignment drop temp");
            }
            lower_expr(l, target->u.unary.operand);
            (void)emit(l, BC_STORE, ref_slot, 0);
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_STORE, rhs_slot, 0);
            (void)emit(l, BC_LOAD, ref_slot, 0);
            (void)emit(l, BC_DEREF_LOAD, 0, 0);
            lower_emit_cleanup_value(l, tty);
            (void)emit(l, BC_LOAD, ref_slot, 0);
            (void)emit(l, BC_LOAD, rhs_slot, 0);
            (void)emit(l, BC_DEREF_STORE, 0, 0);
        } else {
            lower_expr(l, target->u.unary.operand);
            lower_expr(l, st->u.assign.value);
            (void)emit(l, BC_DEREF_STORE, 0, 0);
        }
    } else {
        lower_fail("bad assignment target during lowering");
    }
}

static uint32_t lower_match_test(Lower *l, MatchArm *arm, uint32_t slot,
                                 TypeId scr_ty) {
    switch (arm->pat_kind) {
    case PAT_WILDCARD:
        return UINT32_MAX;
    case PAT_ENUM:
        (void)emit(l, BC_LOAD, slot, 0);
        (void)emit(l, BC_ENUM_TAG, (uint32_t)scr_ty, 0);
        (void)emit(l, BC_PUSH_U32, 0, arm->variant_index);
        (void)emit(l, BC_EQ_U32, 0, 0);
        return emit(l, BC_JMP_IF_FALSE, 0, 0);
    case PAT_BOOL:
        (void)emit(l, BC_LOAD, slot, 0);
        emit_push_bool(l, arm->bool_value);
        (void)emit(l, BC_EQ_BOOL, 0, 0);
        return emit(l, BC_JMP_IF_FALSE, 0, 0);
    case PAT_INT:
        (void)emit(l, BC_LOAD, slot, 0);
        emit_int_const(l, scr_ty, arm->int_neg, arm->int_mag);
        (void)emit(l, eq_opcode(BIN_EQ, scr_ty), 0, 0);
        return emit(l, BC_JMP_IF_FALSE, 0, 0);
    }
    lower_fail("unknown match pattern kind during lowering");
    return UINT32_MAX;
}

static void lower_match_bindings(Lower *l, MatchArm *arm, uint32_t slot,
                                 TypeId scr_ty) {
    size_t bi;
    if (arm->pat_kind != PAT_ENUM) {
        return;
    }
    for (bi = 0; bi < arm->nbinds; bi++) {
        uint32_t bslot = arm->bind_slots[bi];
        uint32_t bflag = arm->bind_flag_slots != NULL
                             ? arm->bind_flag_slots[bi]
                             : UINT32_MAX;
        TypeId bty = l->cur_fn->local_types[bslot];
        (void)emit(l, BC_LOAD, slot, 0);
        (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)scr_ty,
                   ((uint64_t)bi << 32) |
                       (uint64_t)arm->variant_index);
        if (bflag == UINT32_MAX && lower_has_copy_str(l, bty)) {
            lower_emit_retain(l, bty);
        }
        (void)emit(l, BC_STORE, bslot, 0);
    }
}

static void lower_match_register_copy_bindings(Lower *l,
                                               const MatchArm *arm) {
    size_t bi;
    if (arm->pat_kind != PAT_ENUM) {
        return;
    }
    for (bi = 0; bi < arm->nbinds; bi++) {
        uint32_t bslot = arm->bind_slots[bi];
        uint32_t bflag = arm->bind_flag_slots != NULL
                             ? arm->bind_flag_slots[bi]
                             : UINT32_MAX;
        TypeId bty = l->cur_fn->local_types[bslot];
        if (bflag == UINT32_MAX && lower_has_copy_str(l, bty)) {
            drop_add_uncond(l, bslot, bty);
        }
    }
}

static void lower_match_release_copy_bindings(Lower *l, const MatchArm *arm) {
    size_t bi;
    if (arm->pat_kind != PAT_ENUM) {
        return;
    }
    for (bi = arm->nbinds; bi > 0; bi--) {
        uint32_t bslot = arm->bind_slots[bi - 1u];
        uint32_t bflag = arm->bind_flag_slots != NULL
                             ? arm->bind_flag_slots[bi - 1u]
                             : UINT32_MAX;
        TypeId bty = l->cur_fn->local_types[bslot];
        if (bflag == UINT32_MAX && lower_has_copy_str(l, bty)) {
            (void)emit(l, BC_LOAD, bslot, 0);
            lower_emit_cleanup_value(l, bty);
        }
    }
}

/* Register an owned scrutinee: until an arm takes its payloads apart, leaving
 * the match destroys it whole. */
static void lower_match_own(Lower *l, uint32_t slot, uint32_t flag,
                            TypeId scr_ty) {
    uint32_t dfn = lower_drop_fn_index(l, scr_ty);
    if (dfn == UINT32_MAX) {
        lower_fail("missing match scrutinee drop function");
    }
    emit_push_bool(l, true);
    (void)emit(l, BC_STORE, flag, 0);
    drop_add(l, slot, flag, dfn);
}

/* Once an arm is selected its drop-managed bindings become the owners. */
static void lower_match_take(Lower *l, const MatchArm *arm, uint32_t slot,
                             uint32_t flag, TypeId scr_ty) {
    bool taken = false;
    size_t bi;
    if (flag == UINT32_MAX || arm->pat_kind != PAT_ENUM) {
        return;
    }
    for (bi = 0; bi < arm->nbinds; bi++) {
        uint32_t bslot = arm->bind_slots[bi];
        uint32_t bflag = arm->bind_flag_slots[bi];
        uint32_t dfn;
        if (bflag == UINT32_MAX) {
            continue;
        }
        if (!taken) {
            emit_push_bool(l, false);
            (void)emit(l, BC_STORE, flag, 0);
            taken = true;
        }
        dfn = lower_drop_fn_index(l, l->cur_fd->local_types[bslot]);
        if (dfn == UINT32_MAX || (size_t)bslot >= l->slot_flag_n) {
            lower_fail("missing match binding drop function");
        }
        l->slot_flag[bslot] = bflag;
        emit_push_bool(l, true);
        (void)emit(l, BC_STORE, bflag, 0);
        drop_add(l, bslot, bflag, dfn);
    }
    /* Free the outer box of a consumed recursive enum after extracting its
     * payloads; drop any managed payload the arm ignored. */
    if (taken && lower_type_is_recursive(l, scr_ty)) {
        const EnumDecl *ed = l->prog->types[scr_ty].en;
        const VariantDecl *vd = &ed->variants[arm->variant_index];
        size_t pi;
        for (pi = 0; pi < vd->npayload; pi++) {
            uint32_t dfn;
            if (pi < arm->nbinds && arm->bind_flag_slots[pi] != UINT32_MAX) {
                continue;
            }
            dfn = lower_drop_fn_index(l, vd->payload[pi].resolved);
            if (dfn == UINT32_MAX) {
                continue;
            }
            (void)emit(l, BC_LOAD, slot, 0);
            (void)emit(l, BC_ENUM_PAYLOAD, (uint32_t)scr_ty,
                       ((uint64_t)pi << 32) | (uint64_t)arm->variant_index);
            (void)emit(l, BC_CALL, dfn, 0);
        }
        (void)emit(l, BC_LOAD, slot, 0);
        (void)emit(l, BC_BOX_FREE, (uint32_t)scr_ty, 0);
    }
}

static void lower_match(Lower *l, Stmt *st) {
    uint32_t slot = st->u.match_s.scrutinee_slot;
    uint32_t flag = st->u.match_s.scrutinee_flag_slot;
    TypeId scr_ty = st->u.match_s.scrutinee->resolved_type;
    size_t narms = st->u.match_s.narms;
    uint32_t *end_jumps;
    size_t end_count = 0;
    size_t ai;
    uint32_t end_label;
    if (narms == 0) {
        lower_fail("match without arms during lowering");
    }
    if (st->u.match_s.scrutinee_is_temp) {
        lower_expr(l, st->u.match_s.scrutinee);
        (void)emit(l, BC_STORE, slot, 0);
    }
    drop_scope_push(l);
    if (flag != UINT32_MAX) {
        lower_match_own(l, slot, flag, scr_ty);
    } else if (st->u.match_s.scrutinee_is_temp &&
               lower_has_copy_str(l, scr_ty)) {
        drop_add_uncond(l, slot, scr_ty);
    }
    end_jumps = (uint32_t *)malloc(narms * sizeof(uint32_t));
    if (end_jumps == NULL) {
        lower_fail("out of memory while lowering");
    }
    for (ai = 0; ai < narms; ai++) {
        MatchArm *arm = &st->u.match_s.arms[ai];
        uint32_t jpat;
        uint32_t jguard = UINT32_MAX;
        uint32_t jguard_skip = UINT32_MAX;
        uint32_t next_label;
        jpat = lower_match_test(l, arm, slot, scr_ty);
        lower_match_bindings(l, arm, slot, scr_ty);
        if (arm->guard != NULL) {
            uint32_t jgok;
            lower_expr(l, arm->guard);
            jguard = emit(l, BC_JMP_IF_FALSE, 0, 0);
            jgok = emit(l, BC_JMP, 0, 0);
            patch(l, jguard, l->code.len);
            lower_match_release_copy_bindings(l, arm);
            jguard_skip = emit(l, BC_JMP, 0, 0);
            patch(l, jgok, l->code.len);
        }
        drop_scope_push(l);
        lower_match_register_copy_bindings(l, arm);
        lower_match_take(l, arm, slot, flag, scr_ty);
        lower_stmt(l, arm->body);
        drop_scope_pop(l);
        end_jumps[end_count++] = emit(l, BC_JMP, 0, 0);
        next_label = l->code.len;
        if (jpat != UINT32_MAX) {
            patch(l, jpat, next_label);
        }
        if (jguard_skip != UINT32_MAX) {
            patch(l, jguard_skip, next_label);
        }
    }
    end_label = l->code.len;
    for (ai = 0; ai < end_count; ai++) {
        patch(l, end_jumps[ai], end_label);
    }
    free(end_jumps);
    drop_scope_pop(l);
}

static void lower_match_expr(Lower *l, Expr *e) {
    uint32_t slot = e->u.match_e.scrutinee_slot;
    uint32_t flag = e->u.match_e.scrutinee_flag_slot;
    TypeId scr_ty = e->u.match_e.scrutinee->resolved_type;
    size_t narms = e->u.match_e.narms;
    uint32_t *end_jumps;
    size_t end_count = 0;
    size_t ai;
    uint32_t end_label;
    if (narms == 0) {
        lower_fail("match expression without arms during lowering");
    }
    if (e->u.match_e.scrutinee_is_temp) {
        lower_expr(l, e->u.match_e.scrutinee);
        (void)emit(l, BC_STORE, slot, 0);
    }
    drop_scope_push(l);
    if (flag != UINT32_MAX) {
        lower_match_own(l, slot, flag, scr_ty);
    } else if (e->u.match_e.scrutinee_is_temp &&
               lower_has_copy_str(l, scr_ty)) {
        drop_add_uncond(l, slot, scr_ty);
    }
    end_jumps = (uint32_t *)malloc(narms * sizeof(uint32_t));
    if (end_jumps == NULL) {
        lower_fail("out of memory while lowering");
    }
    for (ai = 0; ai < narms; ai++) {
        MatchArm *arm = &e->u.match_e.arms[ai];
        uint32_t jpat;
        uint32_t jguard = UINT32_MAX;
        uint32_t jguard_skip = UINT32_MAX;
        uint32_t next_label;
        jpat = lower_match_test(l, arm, slot, scr_ty);
        lower_match_bindings(l, arm, slot, scr_ty);
        if (arm->guard != NULL) {
            uint32_t jgok;
            lower_expr(l, arm->guard);
            jguard = emit(l, BC_JMP_IF_FALSE, 0, 0);
            jgok = emit(l, BC_JMP, 0, 0);
            patch(l, jguard, l->code.len);
            lower_match_release_copy_bindings(l, arm);
            jguard_skip = emit(l, BC_JMP, 0, 0);
            patch(l, jgok, l->code.len);
        }
        drop_scope_push(l);
        lower_match_register_copy_bindings(l, arm);
        lower_match_take(l, arm, slot, flag, scr_ty);
        lower_expr(l, arm->value);
        drop_scope_pop(l);
        end_jumps[end_count++] = emit(l, BC_JMP, 0, 0);
        next_label = l->code.len;
        if (jpat != UINT32_MAX) {
            patch(l, jpat, next_label);
        }
        if (jguard_skip != UINT32_MAX) {
            patch(l, jguard_skip, next_label);
        }
    }
    (void)emit(l, BC_TRAP_INTERNAL, 0, 0);
    end_label = l->code.len;
    for (ai = 0; ai < end_count; ai++) {
        patch(l, end_jumps[ai], end_label);
    }
    free(end_jumps);
    drop_scope_pop(l);
}

static void emit_contract_clauses(Lower *l, ContractClause *clauses,
                                  size_t nclauses, ContractKind kind) {
    size_t i;
    if (clauses == NULL) {
        return;
    }
    for (i = 0; i < nclauses; i++) {
        ContractClause *cl = &clauses[i];
        if (cl->kind != kind) {
            continue;
        }
        lower_expr(l, cl->expr);
        set_loc(l, cl->kw_offset);
        (void)emit(l, BC_CONTRACT_CHECK, (uint32_t)kind, 0);
    }
}

static void emit_loop_entry_checks(Lower *l, ContractClause *clauses,
                                   size_t nclauses) {
    size_t ci;
    for (ci = 0; ci < nclauses; ci++) {
        ContractClause *cl = &clauses[ci];
        if (cl->kind == CONTRACT_INVARIANT) {
            lower_expr(l, cl->expr);
            set_loc(l, cl->kw_offset);
            (void)emit(l, BC_CONTRACT_CHECK,
                       (uint32_t)CONTRACT_INVARIANT, 0);
        } else {
            TypeId mt = cl->expr->resolved_type;
            lower_expr(l, cl->expr);
            (void)emit(l, BC_STORE, cl->slot, 0);
            (void)emit(l, BC_LOAD, cl->slot, 0);
            set_loc(l, cl->expr->span.offset);
            emit_int_const(l, mt, false, 0);
            set_loc(l, cl->kw_offset);
            (void)emit(l, rel_opcode(BIN_GE, mt), 0, 0);
            set_loc(l, cl->kw_offset);
            (void)emit(l, BC_CONTRACT_CHECK,
                       (uint32_t)CONTRACT_DECREASES, 0);
        }
    }
}

static void emit_loop_post_checks(Lower *l, ContractClause *clauses,
                                  size_t nclauses) {
    size_t ci;
    for (ci = 0; ci < nclauses; ci++) {
        ContractClause *cl = &clauses[ci];
        if (cl->kind == CONTRACT_INVARIANT) {
            lower_expr(l, cl->expr);
            set_loc(l, cl->kw_offset);
            (void)emit(l, BC_CONTRACT_CHECK,
                       (uint32_t)CONTRACT_INVARIANT, 0);
        } else {
            TypeId mt = cl->expr->resolved_type;
            lower_expr(l, cl->expr);
            (void)emit(l, BC_STORE, cl->temp_slot, 0);
            (void)emit(l, BC_LOAD, cl->temp_slot, 0);
            set_loc(l, cl->expr->span.offset);
            emit_int_const(l, mt, false, 0);
            set_loc(l, cl->kw_offset);
            (void)emit(l, rel_opcode(BIN_GE, mt), 0, 0);
            set_loc(l, cl->kw_offset);
            (void)emit(l, BC_CONTRACT_CHECK,
                       (uint32_t)CONTRACT_DECREASES, 0);
            (void)emit(l, BC_LOAD, cl->temp_slot, 0);
            (void)emit(l, BC_LOAD, cl->slot, 0);
            set_loc(l, cl->kw_offset);
            (void)emit(l, rel_opcode(BIN_LT, mt), 0, 0);
            set_loc(l, cl->kw_offset);
            (void)emit(l, BC_CONTRACT_CHECK,
                       (uint32_t)CONTRACT_DECREASES, 0);
            (void)emit(l, BC_LOAD, cl->temp_slot, 0);
            (void)emit(l, BC_STORE, cl->slot, 0);
        }
    }
}

static void lower_stmt(Lower *l, Stmt *st) {
    set_loc(l, st->span.offset);
    switch (st->kind) {
    case ST_BLOCK:
        drop_scope_push(l);
        lower_block_items(l, st);
        drop_scope_pop(l);
        break;
    case ST_LOCAL: {
        uint32_t slot = st->u.local.slot;
        uint32_t flag = st->u.local.drop_flag_slot;
        lower_expr(l, st->u.local.init);
        (void)emit(l, BC_STORE, slot, 0);
        if (flag != UINT32_MAX) {
            uint32_t dfn = lower_drop_fn_index(
                l, st->u.local.type.resolved);
            if (dfn == UINT32_MAX) {
                lower_fail("missing drop function during lowering");
            }
            if (l->slot_flag != NULL && (size_t)slot < l->slot_flag_n) {
                l->slot_flag[slot] = flag;
            }
            emit_push_bool(l, true);
            (void)emit(l, BC_STORE, flag, 0);
            drop_add(l, slot, flag, dfn);
        } else if (lower_has_copy_str(l, st->u.local.type.resolved)) {
            drop_add_uncond(l, slot, st->u.local.type.resolved);
        }
        break;
    }
    case ST_IF: {
        uint32_t jfalse;
        lower_expr(l, st->u.if_s.cond);
        jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
        lower_stmt(l, st->u.if_s.then_stmt);
        if (st->u.if_s.else_stmt != NULL) {
            uint32_t jend = emit(l, BC_JMP, 0, 0);
            uint32_t else_label = l->code.len;
            patch(l, jfalse, else_label);
            lower_stmt(l, st->u.if_s.else_stmt);
            patch(l, jend, l->code.len);
        } else {
            patch(l, jfalse, l->code.len);
        }
        break;
    }
    case ST_WHILE: {
        uint32_t loop_start;
        uint32_t jfalse;
        uint32_t loop_end;
        uint32_t continue_target;
        LoopFrame *lf;
        size_t i;
        if (l->loop_top >= LOWER_MAX_LOOPS) {
            lower_fail("loop nesting overflow during lowering");
        }
        if (st->u.while_s.has_label) {
            label_register(l, st->u.while_s.label_id);
        }
        if (st->u.while_s.nclauses > 0) {
            uint32_t jcond;
            uint32_t step_label;
            uint32_t cond_label;
            emit_loop_entry_checks(l, st->u.while_s.clauses,
                                   st->u.while_s.nclauses);
            jcond = emit(l, BC_JMP, 0, 0);
            step_label = l->code.len;
            emit_loop_post_checks(l, st->u.while_s.clauses,
                                  st->u.while_s.nclauses);
            cond_label = l->code.len;
            patch(l, jcond, cond_label);
            lower_expr(l, st->u.while_s.cond);
            jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
            continue_target = step_label;
        } else {
            loop_start = l->code.len;
            lower_expr(l, st->u.while_s.cond);
            jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
            continue_target = loop_start;
        }
        lf = &l->loops[l->loop_top++];
        lf->loop_id = st->u.while_s.loop_id;
        lf->continue_target = continue_target;
        lf->drop_mark = l->ndrops;
        lf->break_patches = NULL;
        lf->break_count = 0;
        lf->break_cap = 0;
        lf->continue_patches = NULL;
        lf->continue_count = 0;
        lf->continue_cap = 0;
        lower_stmt(l, st->u.while_s.body);
        for (i = 0; i < lf->continue_count; i++) {
            patch(l, lf->continue_patches[i], continue_target);
        }
        (void)emit(l, BC_JMP, continue_target, 0);
        loop_end = l->code.len;
        patch(l, jfalse, loop_end);
        for (i = 0; i < lf->break_count; i++) {
            patch(l, lf->break_patches[i], loop_end);
        }
        free(lf->break_patches);
        free(lf->continue_patches);
        lf->break_patches = NULL;
        lf->continue_patches = NULL;
        l->loop_top--;
        break;
    }
    case ST_FOR: {
        uint32_t loop_start;
        uint32_t jfalse;
        uint32_t loop_end;
        uint32_t step_label;
        LoopFrame *lf;
        size_t i;
        if (l->loop_top >= LOWER_MAX_LOOPS) {
            lower_fail("loop nesting overflow during lowering");
        }
        if (st->u.for_s.has_label) {
            label_register(l, st->u.for_s.label_id);
        }
        drop_scope_push(l);
        if (st->u.for_s.init != NULL) {
            lower_stmt(l, st->u.for_s.init);
        }
        if (st->u.for_s.nclauses > 0) {
            emit_loop_entry_checks(l, st->u.for_s.clauses,
                                   st->u.for_s.nclauses);
        }
        loop_start = l->code.len;
        lower_expr(l, st->u.for_s.cond);
        jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
        lf = &l->loops[l->loop_top++];
        lf->loop_id = st->u.for_s.loop_id;
        lf->drop_mark = l->ndrops;
        lf->continue_target = 0;
        lf->break_patches = NULL;
        lf->break_count = 0;
        lf->break_cap = 0;
        lf->continue_patches = NULL;
        lf->continue_count = 0;
        lf->continue_cap = 0;
        lower_stmt(l, st->u.for_s.body);
        step_label = l->code.len;
        for (i = 0; i < lf->continue_count; i++) {
            patch(l, lf->continue_patches[i], step_label);
        }
        if (st->u.for_s.step != NULL) {
            lower_stmt(l, st->u.for_s.step);
        }
        if (st->u.for_s.nclauses > 0) {
            emit_loop_post_checks(l, st->u.for_s.clauses,
                                  st->u.for_s.nclauses);
        }
        (void)emit(l, BC_JMP, loop_start, 0);
        loop_end = l->code.len;
        patch(l, jfalse, loop_end);
        for (i = 0; i < lf->break_count; i++) {
            patch(l, lf->break_patches[i], loop_end);
        }
        free(lf->break_patches);
        free(lf->continue_patches);
        l->loop_top--;
        drop_scope_pop(l);
        break;
    }
    case ST_LOOP: {
        uint32_t loop_start;
        uint32_t loop_end;
        LoopFrame *lf;
        size_t i;
        if (l->loop_top >= LOWER_MAX_LOOPS) {
            lower_fail("loop nesting overflow during lowering");
        }
        if (st->u.loop_s.has_label) {
            label_register(l, st->u.loop_s.label_id);
        }
        loop_start = l->code.len;
        lf = &l->loops[l->loop_top++];
        lf->loop_id = st->u.loop_s.loop_id;
        lf->continue_target = loop_start;
        lf->drop_mark = l->ndrops;
        lf->break_patches = NULL;
        lf->break_count = 0;
        lf->break_cap = 0;
        lf->continue_patches = NULL;
        lf->continue_count = 0;
        lf->continue_cap = 0;
        lower_stmt(l, st->u.loop_s.body);
        for (i = 0; i < lf->continue_count; i++) {
            patch(l, lf->continue_patches[i], loop_start);
        }
        (void)emit(l, BC_JMP, loop_start, 0);
        loop_end = l->code.len;
        for (i = 0; i < lf->break_count; i++) {
            patch(l, lf->break_patches[i], loop_end);
        }
        free(lf->break_patches);
        free(lf->continue_patches);
        lf->break_patches = NULL;
        lf->continue_patches = NULL;
        l->loop_top--;
        break;
    }
    case ST_DO_WHILE: {
        uint32_t body_start;
        uint32_t cond_label;
        uint32_t loop_end;
        LoopFrame *lf;
        size_t i;
        if (l->loop_top >= LOWER_MAX_LOOPS) {
            lower_fail("loop nesting overflow during lowering");
        }
        if (st->u.do_s.has_label) {
            label_register(l, st->u.do_s.label_id);
        }
        body_start = l->code.len;
        lf = &l->loops[l->loop_top++];
        lf->loop_id = st->u.do_s.loop_id;
        lf->continue_target = 0;
        lf->drop_mark = l->ndrops;
        lf->break_patches = NULL;
        lf->break_count = 0;
        lf->break_cap = 0;
        lf->continue_patches = NULL;
        lf->continue_count = 0;
        lf->continue_cap = 0;
        lower_stmt(l, st->u.do_s.body);
        cond_label = l->code.len;
        for (i = 0; i < lf->continue_count; i++) {
            patch(l, lf->continue_patches[i], cond_label);
        }
        lower_expr(l, st->u.do_s.cond);
        (void)emit(l, BC_JMP_IF_TRUE, body_start, 0);
        loop_end = l->code.len;
        for (i = 0; i < lf->break_count; i++) {
            patch(l, lf->break_patches[i], loop_end);
        }
        free(lf->break_patches);
        free(lf->continue_patches);
        lf->break_patches = NULL;
        lf->continue_patches = NULL;
        l->loop_top--;
        break;
    }
    case ST_RETURN:
        if (st->u.return_s.value != NULL) {
            lower_expr(l, st->u.return_s.value);
            if (l->cur_fd != NULL && l->cur_fd->result_slot != UINT32_MAX) {
                (void)emit(l, BC_STORE, l->cur_fd->result_slot, 0);
            }
            if (l->cur_fd != NULL) {
                emit_contract_clauses(l, l->cur_fd->clauses,
                                      l->cur_fd->nclauses,
                                      CONTRACT_ENSURES);
            }
            emit_all_active_drops(l);
            if (l->cur_fd != NULL && l->cur_fd->result_slot != UINT32_MAX) {
                (void)emit(l, BC_LOAD, l->cur_fd->result_slot, 0);
            }
            (void)emit(l, BC_RETURN_VALUE, 0, 0);
        } else {
            if (l->cur_fd != NULL) {
                emit_contract_clauses(l, l->cur_fd->clauses,
                                      l->cur_fd->nclauses,
                                      CONTRACT_ENSURES);
            }
            emit_all_active_drops(l);
            (void)emit(l, BC_RETURN_VOID, 0, 0);
        }
        break;
    case ST_BREAK: {
        LoopFrame *target = lower_find_loop(l, st);
        uint32_t j;
        if (target == NULL) {
            lower_fail("break outside loop during lowering");
        }
        emit_drops_to(l, target->drop_mark);
        j = emit(l, BC_JMP, 0, 0);
        loop_break_add(l, target, j);
        break;
    }
    case ST_CONTINUE: {
        LoopFrame *target = lower_find_loop(l, st);
        uint32_t j;
        if (target == NULL) {
            lower_fail("continue outside loop during lowering");
        }
        emit_drops_to(l, target->drop_mark);
        j = emit(l, BC_JMP, 0, 0);
        loop_continue_add(l, target, j);
        break;
    }
    case ST_ASSIGN:
        lower_assign(l, st);
        break;
    case ST_EXPR: {
        TypeId ety;
        lower_expr(l, st->u.expr_s.expr);
        ety = st->u.expr_s.expr->resolved_type;
        if (ety == TID_INVALID) {
            lower_fail("expression statement has no resolved type");
        }
        if (ety != TID_VOID) {
            if (lower_type_needs_cleanup(l, ety)) {
                lower_emit_cleanup_value(l, ety);
            } else {
                (void)emit(l, BC_POP, 0, 0);
            }
        }
        break;
    }
    case ST_MATCH:
        lower_match(l, st);
        break;
    case ST_UNCHECKED:
        lower_stmt(l, st->u.unchecked_s.body);
        break;
    case ST_SCOPE: {
        size_t mark = l->ndrops;
        scope_exit_add(l);
        (void)emit(l, BC_SCOPE_ENTER, 0, 0);
        lower_stmt(l, st->u.scope_s.body);
        emit_drops_to(l, mark);
        l->ndrops = mark;
        emit_exception_check(l);
        break;
    }
    case ST_SELECT: {
        size_t n = st->u.select_s.narms;
        uint32_t slot = st->u.select_s.index_slot;
        uint32_t *end_jumps;
        size_t end_count = 0;
        size_t ai;
        (void)emit(l, BC_SELECT_BEGIN, 0, 0);
        for (ai = 0; ai < n; ai++) {
            SelectArm *arm = &st->u.select_s.arms[ai];
            if (arm->kind == SELECT_RECV || arm->kind == SELECT_SEND) {
                lower_expr(l, arm->action->u.call.args[0]);
                lower_expr(l, arm->action->u.call.args[1]);
            } else if (arm->kind == SELECT_CLOSED) {
                lower_expr(l, arm->action->u.call.args[0]);
            }
            set_loc(l, arm->span.offset);
            (void)emit(l, BC_SELECT_ARM, (uint32_t)arm->kind, 0);
        }
        (void)emit(l, BC_SELECT_RUN, 0, 0);
        (void)emit(l, BC_STORE, slot, 0);
        end_jumps = (uint32_t *)malloc((n == 0 ? 1u : n) * sizeof(uint32_t));
        if (end_jumps == NULL) {
            lower_fail("out of memory lowering select");
        }
        for (ai = 0; ai < n; ai++) {
            SelectArm *arm = &st->u.select_s.arms[ai];
            uint32_t jfalse;
            (void)emit(l, BC_LOAD, slot, 0);
            (void)emit(l, BC_PUSH_I64, 0, i64_to_bits((int64_t)ai));
            (void)emit(l, BC_EQ_I64, 0, 0);
            jfalse = emit(l, BC_JMP_IF_FALSE, 0, 0);
            lower_stmt(l, arm->body);
            end_jumps[end_count++] = emit(l, BC_JMP, 0, 0);
            patch(l, jfalse, (uint32_t)l->code.len);
        }
        {
            uint32_t end_label = (uint32_t)l->code.len;
            for (ai = 0; ai < end_count; ai++) {
                patch(l, end_jumps[ai], end_label);
            }
        }
        free(end_jumps);
        break;
    }
    case ST_CONST:
        break;
    case ST_DEFER:
        defer_add(l, st->u.defer_s.body);
        break;
    case ST_LABEL:
        if (st->u.label_s.label_id != 0) {
            label_register(l, st->u.label_s.label_id);
        }
        lower_stmt(l, st->u.label_s.body);
        break;
    case ST_GOTO: {
        uint32_t id = st->u.goto_s.label_id;
        LabelMark *m;
        uint32_t j;
        if (id == 0) {
            lower_fail("unresolved goto during lowering");
        }
        m = label_find(l, id);
        if (m != NULL && m->defined) {
            if (m->drop_mark > l->ndrops) {
                lower_fail("goto target has more active cleanup than source");
            }
            emit_drops_to(l, m->drop_mark);
            (void)emit(l, BC_JMP, m->addr, 0);
        } else {
            j = emit(l, BC_JMP, 0, 0);
            goto_fixup_add(l, j, id, st->u.goto_s.kw_offset);
        }
        break;
    }
    case ST_THROW: {
        TypeId err_ty = st->u.throw_s.value->resolved_type;
        lower_expr(l, st->u.throw_s.value);
        set_loc(l, st->u.throw_s.kw_offset);
        (void)emit(l, BC_THROW, (uint32_t)err_ty, 0);
        emit_exception_unwind(l);
        break;
    }
    case ST_TRY: {
        TryFrame *tf;
        uint32_t jend;
        uint32_t catch_label;
        size_t i;
        if (l->try_top >= LOWER_MAX_TRYS) {
            lower_fail("try nesting overflow during lowering");
        }
        tf = &l->trys[l->try_top++];
        memset(tf, 0, sizeof(*tf));
        tf->drop_mark = l->ndrops;
        tf->catch_slot = st->u.try_s.catch_slot;
        lower_stmt(l, st->u.try_s.body);
        l->try_top--;
        jend = emit(l, BC_JMP, 0, 0);
        catch_label = l->code.len;
        for (i = 0; i < tf->njumps; i++) {
            patch(l, tf->jumps[i], catch_label);
        }
        free(tf->jumps);
        tf->jumps = NULL;
        tf->njumps = 0;
        tf->cap = 0;
        {
            TypeId cty = l->cur_fn->local_types[st->u.try_s.catch_slot];
            drop_scope_push(l);
            if (lower_type_needs_cleanup(l, cty)) {
                drop_add_uncond(l, st->u.try_s.catch_slot, cty);
            }
            lower_stmt(l, st->u.try_s.catch_body);
            drop_scope_pop(l);
        }
        patch(l, jend, l->code.len);
        break;
    }
    case ST_EMPTY:
        break;
    }
}

static uint32_t lower_finalize_gotos(Lower *l) {
    uint32_t tramp_start = l->code.len;
    size_t fi;
    for (fi = 0; fi < l->nfixups; fi++) {
        GotoFixup *fx = &l->fixups[fi];
        LabelMark *m = label_find(l, fx->label_id);
        if (m == NULL || !m->defined) {
            lower_fail("goto target label was not lowered");
        }
        if (m->drop_mark > fx->src_ndrops) {
            lower_fail("goto target has more active cleanup than source");
        }
        if (m->drop_mark == fx->src_ndrops) {
            patch(l, fx->patch_idx, m->addr);
        } else {
            uint32_t start = l->code.len;
            size_t i;
            size_t save_ndrops = l->ndrops;
            size_t save_scope = l->drop_scope_top;
            bool save_suppress = l->suppress_labels;
            l->ndrops = 0;
            l->drop_scope_top = 0;
            l->suppress_labels = true;
            set_loc(l, fx->kw_offset);
            for (i = fx->src_ndrops; i > m->drop_mark; i--) {
                emit_cleanup_entry(l, &fx->drops[i - 1u]);
            }
            if (l->ndrops != 0) {
                lower_fail("goto cleanup trampoline left drops active");
            }
            l->ndrops = save_ndrops;
            l->drop_scope_top = save_scope;
            l->suppress_labels = save_suppress;
            (void)emit(l, BC_JMP, m->addr, 0);
            patch(l, fx->patch_idx, start);
        }
        free(fx->drops);
        fx->drops = NULL;
    }
    return (uint32_t)(l->code.len - tramp_start);
}

/* Old layout: [body 0..body_end) [terminator at body_end]
 * [trampolines at body_end+1..old_len). New layout:
 * [entry jump][trampolines][body][terminator]. A jump to old body_end
 * reaches the terminator; cleanup trampolines start strictly after it so
 * existing end-of-body branch targets are never confused with trampolines. */
static void lower_reorder_trampolines(Lower *l, uint32_t body_end,
                                      uint32_t tramp_len) {
    uint32_t old_len = l->code.len;
    uint32_t total = old_len + 1u;
    BcInstr *old = l->code.items;
    BcInstr *fresh;
    uint32_t i;
    if (tramp_len == 0 || old_len != body_end + 1u + tramp_len) {
        lower_fail("invalid trampoline layout during lowering");
    }
    fresh = (BcInstr *)calloc(total, sizeof(BcInstr));
    if (fresh == NULL) {
        lower_fail("out of memory reordering goto trampolines");
    }
    memset(&fresh[0], 0, sizeof(BcInstr));
    fresh[0].op = (uint8_t)BC_JMP;
    fresh[0].operand = 1u + tramp_len;
    fresh[0].line = old_len > 0 ? old[0].line : 0u;
    fresh[0].col = old_len > 0 ? old[0].col : 0u;
    memcpy(&fresh[1], &old[body_end + 1u],
           (size_t)tramp_len * sizeof(BcInstr));
    if (body_end > 0) {
        memcpy(&fresh[1u + tramp_len], &old[0],
               (size_t)body_end * sizeof(BcInstr));
    }
    fresh[old_len] = old[body_end];
    for (i = 1; i < old_len; i++) {
        BcOp op = (BcOp)fresh[i].op;
        uint32_t t;
        if (op != BC_JMP && op != BC_JMP_IF_FALSE &&
            op != BC_JMP_IF_TRUE) {
            continue;
        }
        t = fresh[i].operand;
        if (t < body_end) {
            fresh[i].operand = 1u + tramp_len + t;
        } else if (t == body_end) {
            fresh[i].operand = old_len;
        } else if (t < old_len) {
            fresh[i].operand = 1u + (t - (body_end + 1u));
        } else {
            lower_fail("jump target out of range reordering trampolines");
        }
    }
    free(old);
    l->code.items = fresh;
    l->code.len = total;
    l->code.cap = total;
}

static bool copy_types(const Program *prog, BcModule *mod, const char **err) {
    size_t i;
    size_t bytes = 0;
    if (prog->ntypes == 0 || prog->ntypes > (size_t)UINT32_MAX) {
        *err = "missing program type table";
        return false;
    }
    mod->ntypes = (uint32_t)prog->ntypes;
    if (util_mul_overflow((size_t)mod->ntypes, sizeof(BcTypeDef), &bytes)) {
        *err = "type table size overflow";
        return false;
    }
    mod->types = (BcTypeDef *)calloc(1, bytes);
    if (mod->types == NULL) {
        *err = "out of memory while lowering";
        return false;
    }
    for (i = 0; i < prog->ntypes; i++) {
        const TypeDef *src = &prog->types[i];
        BcTypeDef *dst = &mod->types[i];
        dst->kind = (uint32_t)src->kind;
        dst->base = src->base;
        dst->array_len = src->array_len;
        if (src->kind == TY_CTOR) {
            dst->array_len = src->ctor_hash;
            dst->nfields = src->ctor_arity;
        }
        if (src->kind == TY_STRUCT && src->st != NULL &&
            src->st->name.data != NULL && src->st->name.len <= 255u) {
            dst->name_len = (uint32_t)src->st->name.len;
            dst->name = (char *)malloc(src->st->name.len + 1u);
            if (dst->name == NULL) {
                *err = "out of memory while lowering";
                return false;
            }
            memcpy(dst->name, src->st->name.data, src->st->name.len);
            dst->name[src->st->name.len] = '\0';
        }
        if (src->kind == TY_ARRAY) {
            if (src->array_len == 0 || src->base >= prog->ntypes) {
                *err = "invalid array type during lowering";
                return false;
            }
        } else if (src->kind == TY_STRUCT) {
            const StructDecl *sd = src->st;
            size_t j;
            size_t fbytes = 0;
            if (sd == NULL || sd->nfields == 0 ||
                sd->nfields > (size_t)UINT32_MAX) {
                *err = "invalid struct type during lowering";
                return false;
            }
            dst->nfields = (uint32_t)sd->nfields;
            if (util_mul_overflow((size_t)dst->nfields, sizeof(TypeId),
                                  &fbytes)) {
                *err = "struct field table size overflow";
                return false;
            }
            dst->field_types = (TypeId *)malloc(fbytes);
            if (dst->field_types == NULL) {
                *err = "out of memory while lowering";
                return false;
            }
            for (j = 0; j < sd->nfields; j++) {
                dst->field_types[j] = sd->fields[j].type.resolved;
            }
        } else if (src->kind == TY_FN_PTR) {
            uint32_t j;
            size_t fbytes = 0;
            dst->nfields = src->nfn_params;
            if (dst->nfields > 16u || src->base == TID_INVALID) {
                *err = "invalid function pointer type during lowering";
                return false;
            }
            if (dst->nfields > 0) {
                if (src->fn_params == NULL) {
                    *err = "missing function pointer parameters";
                    return false;
                }
                if (util_mul_overflow((size_t)dst->nfields,
                                      sizeof(TypeId), &fbytes)) {
                    *err = "function pointer parameter table overflow";
                    return false;
                }
                dst->field_types = (TypeId *)malloc(fbytes);
                if (dst->field_types == NULL) {
                    *err = "out of memory while lowering";
                    return false;
                }
                for (j = 0; j < dst->nfields; j++) {
                    dst->field_types[j] = src->fn_params[j];
                }
            }
        } else if (src->kind == TY_FN) {
            size_t j;
            size_t fbytes = 0;
            if (src->nfn_params > (uint32_t)AEGIR_MAX_PARAMS ||
                (src->nfn_params > 0 && src->fn_params == NULL) ||
                src->fn_ret >= prog->ntypes) {
                *err = "invalid function type during lowering";
                return false;
            }
            dst->base = src->fn_ret;
            dst->nfields = src->nfn_params;
            if (src->nfn_params > 0) {
                if (util_mul_overflow((size_t)src->nfn_params,
                                      sizeof(TypeId), &fbytes)) {
                    *err = "function type parameter table size overflow";
                    return false;
                }
                dst->field_types = (TypeId *)malloc(fbytes);
                if (dst->field_types == NULL) {
                    *err = "out of memory while lowering";
                    return false;
                }
                for (j = 0; j < (size_t)src->nfn_params; j++) {
                    dst->field_types[j] = src->fn_params[j];
                }
            }
        } else if (src->kind == TY_ENUM) {
            const EnumDecl *ed = src->en;
            size_t j;
            size_t vbytes = 0;
            if (ed == NULL || ed->nvariants == 0 ||
                ed->nvariants > (size_t)UINT32_MAX) {
                *err = "invalid enum type during lowering";
                return false;
            }
            dst->nvariants = (uint32_t)ed->nvariants;
            if (util_mul_overflow((size_t)dst->nvariants,
                                  sizeof(BcVariantDef), &vbytes)) {
                *err = "enum variant table size overflow";
                return false;
            }
            dst->variants = (BcVariantDef *)calloc(1, vbytes);
            if (dst->variants == NULL) {
                *err = "out of memory while lowering";
                return false;
            }
            for (j = 0; j < ed->nvariants; j++) {
                const VariantDecl *vd = &ed->variants[j];
                size_t k;
                size_t pbytes = 0;
                dst->variants[j].nfields = (uint32_t)vd->npayload;
                if (vd->npayload == 0) {
                    continue;
                }
                if (util_mul_overflow(vd->npayload, sizeof(TypeId),
                                      &pbytes)) {
                    *err = "enum payload table size overflow";
                    return false;
                }
                dst->variants[j].field_types =
                    (TypeId *)malloc(pbytes);
                if (dst->variants[j].field_types == NULL) {
                    *err = "out of memory while lowering";
                    return false;
                }
                for (k = 0; k < vd->npayload; k++) {
                    dst->variants[j].field_types[k] =
                        vd->payload[k].resolved;
                }
            }
        }
    }
    return true;
}

static uint64_t global_init_bits(const GlobalDecl *gd) {
    if (gd->value_kind == CONST_BOOL) {
        return gd->bool_value ? 1u : 0u;
    }
    if (gd->type_id == TID_I32) {
        uint32_t mag = (uint32_t)gd->int_mag;
        return (uint64_t)(gd->int_neg ? (uint32_t)(0u - mag) : mag);
    }
    if (gd->type_id == TID_I64) {
        return gd->int_neg ? (UINT64_C(0) - gd->int_mag) : gd->int_mag;
    }
    if (gd->type_id == TID_U32) {
        return gd->int_mag & UINT64_C(0xFFFFFFFF);
    }
    return gd->int_mag;
}

static bool copy_globals(const Program *prog, BcModule *mod,
                         const char **err) {
    size_t i;
    size_t bytes = 0;
    if (prog->nglobals > (size_t)UINT32_MAX) {
        *err = "too many module globals";
        return false;
    }
    mod->nglobals = (uint32_t)prog->nglobals;
    if (mod->nglobals == 0) {
        return true;
    }
    if (util_mul_overflow((size_t)mod->nglobals, sizeof(BcGlobal), &bytes)) {
        *err = "global table size overflow";
        return false;
    }
    mod->globals = (BcGlobal *)calloc(1, bytes);
    if (mod->globals == NULL) {
        *err = "out of memory lowering globals";
        return false;
    }
    for (i = 0; i < prog->nglobals; i++) {
        const GlobalDecl *gd = prog->globals[i];
        if (gd == NULL || gd->type_id == TID_INVALID) {
            *err = "invalid global declaration during lowering";
            return false;
        }
        {
            TypeKind gk = prog->types[gd->type_id].kind;
            uint32_t flags = 0;
            if (gd->thread_local) {
                flags |= BC_GLOBAL_TLS;
            } else if (gk == TY_BOOL || typekind_is_integer(gk) ||
                       typekind_is_float(gk)) {
                flags |= BC_GLOBAL_ATOMIC;
            }
            if (!gd->is_runtime_init) {
                flags |= BC_GLOBAL_STATIC;
            }
            if (gd->needs_fini) {
                flags |= BC_GLOBAL_DROP;
            }
            mod->globals[i].type = gd->type_id;
            mod->globals[i].flags = flags;
            mod->globals[i].init_bits =
                (flags & BC_GLOBAL_STATIC) != 0 ? global_init_bits(gd) : 0;
        }
    }
    return true;
}

bool ir_lower_program(const Program *prog, const SourceFile *src,
                      BcModule **out, const char **err) {
    Lower l;
    BcModule *mod;
    size_t fi;

    *out = NULL;
    *err = NULL;
    if (prog == NULL || prog->nfuncs == 0 || prog->nfuncs > UINT32_MAX ||
        prog->main_index >= prog->nfuncs) {
        *err = "program has no valid function table";
        return false;
    }

    memset(&l, 0, sizeof(l));
    l.prog = prog;
    l.src = src;
    mod = (BcModule *)calloc(1, sizeof(BcModule));
    if (mod == NULL) {
        *err = "out of memory while lowering";
        return false;
    }
    l.mod = mod;
    mod->init_index = UINT32_MAX;
    mod->fini_index = UINT32_MAX;
    if (!copy_types(prog, mod, err)) {
        bc_module_destroy(mod);
        free(mod);
        return false;
    }
    bc_module_index_types(mod);
    if (!copy_globals(prog, mod, err)) {
        bc_module_destroy(mod);
        free(mod);
        return false;
    }
    mod->main_index = prog->main_index;
    mod->nfuncs = (uint32_t)prog->nfuncs;
    {
        size_t bytes = 0;
        if (util_mul_overflow((size_t)mod->nfuncs, sizeof(BcFunction),
                              &bytes)) {
            bc_module_destroy(mod);
            free(mod);
            *err = "function table size overflow";
            return false;
        }
        mod->funcs = (BcFunction *)calloc(1, bytes);
        if (mod->funcs == NULL) {
            bc_module_destroy(mod);
            free(mod);
            *err = "out of memory while lowering";
            return false;
        }
    }

    for (fi = 0; fi < prog->nfuncs; fi++) {
        FunctionDecl *fd = prog->funcs[fi];
        BcFunction *bf = &mod->funcs[fi];
        size_t li;
        if (fd == NULL) {
            bc_module_destroy(mod);
            free(mod);
            *err = "missing function during lowering";
            return false;
        }
        if (fd->name.len > 255u || fd->name.data == NULL) {
            bc_module_destroy(mod);
            free(mod);
            *err = "invalid function name during lowering";
            return false;
        }
        bf->name_len = (uint32_t)fd->name.len;
        bf->name = (uint8_t *)malloc(fd->name.len);
        if (bf->name == NULL) {
            bc_module_destroy(mod);
            free(mod);
            *err = "out of memory while lowering";
            return false;
        }
        memcpy(bf->name, fd->name.data, fd->name.len);
        if (fd->is_template) {
            /* Generic templates are instantiated on demand; emit an inert
             * placeholder so function indices remain stable. */
            bf->nparams = 0;
            bf->local_count = 0;
            bf->ret_type = TID_VOID;
            bf->flags = 0;
            bf->code_len = 1;
            bf->code = (BcInstr *)calloc(1, sizeof(BcInstr));
            if (bf->code == NULL) {
                bc_module_destroy(mod);
                free(mod);
                *err = "out of memory while lowering";
                return false;
            }
            bf->code[0].op = (uint8_t)BC_RETURN_VOID;
            continue;
        }
        bf->nparams = (uint32_t)fd->nparams;
        bf->local_count = fd->local_count;
        bf->ret_type = fd->ret_type_id;
        bf->flags = fd->is_extern ? BC_FUNC_EXTERN :
                    (fd->is_export ? BC_FUNC_EXPORT : 0u);
        if (fd->is_extern) {
            if (fd->body != NULL || fd->local_count != fd->nparams) {
                bc_module_destroy(mod);
                free(mod);
                *err = "malformed extern declaration during lowering";
                return false;
            }
            bf->local_count = (uint32_t)fd->nparams;
            if (bf->local_count > 0) {
                size_t bytes = 0;
                if (util_mul_overflow((size_t)bf->local_count,
                                      sizeof(TypeId), &bytes)) {
                    bc_module_destroy(mod);
                    free(mod);
                    *err = "extern parameter table overflow";
                    return false;
                }
                bf->local_types = (TypeId *)malloc(bytes);
                if (bf->local_types == NULL) {
                    bc_module_destroy(mod);
                    free(mod);
                    *err = "out of memory while lowering";
                    return false;
                }
                for (li = 0; li < (size_t)bf->local_count; li++) {
                    bf->local_types[li] = fd->params[li].type.resolved;
                }
            }
            bf->code = NULL;
            bf->code_len = 0;
            continue;
        }
        if (fd->body == NULL && !fd->is_init && !fd->is_fini &&
            !fd->is_drop_glue && !fd->is_retain_glue) {
            bc_module_destroy(mod);
            free(mod);
            *err = "missing function body during lowering";
            return false;
        }
        if (bf->nparams > bf->local_count) {
            bc_module_destroy(mod);
            free(mod);
            *err = "function parameter count exceeds locals";
            return false;
        }
        if (bf->local_count > 0) {
            size_t bytes = 0;
            if (fd->local_types == NULL ||
                util_mul_overflow((size_t)bf->local_count, sizeof(TypeId),
                                  &bytes)) {
                bc_module_destroy(mod);
                free(mod);
                *err = "invalid function local table";
                return false;
            }
            bf->local_types = (TypeId *)malloc(bytes);
            if (bf->local_types == NULL) {
                bc_module_destroy(mod);
                free(mod);
                *err = "out of memory while lowering";
                return false;
            }
            for (li = 0; li < (size_t)bf->local_count; li++) {
                bf->local_types[li] = fd->local_types[li];
            }
        }
        l.cur_fn = bf;
        l.cur_fd = fd;
        l.code.items = NULL;
        l.code.len = 0;
        l.code.cap = 0;
        l.loop_top = 0;
        l.cur_line = 0;
        l.cur_col = 0;
        l.ndrops = 0;
        l.drop_scope_top = 0;
        l.labels = NULL;
        l.nlabels = 0;
        l.labels_cap = 0;
        l.fixups = NULL;
        l.nfixups = 0;
        l.fixups_cap = 0;
        l.suppress_labels = false;
        l.try_top = 0;
        l.slot_flag_n = (size_t)bf->local_count;
        l.slot_flag = NULL;
        if (l.slot_flag_n > 0) {
            size_t si;
            l.slot_flag = (uint32_t *)malloc(l.slot_flag_n * sizeof(uint32_t));
            if (l.slot_flag == NULL) {
                bc_module_destroy(mod);
                free(mod);
                *err = "out of memory lowering drops";
                return false;
            }
            for (si = 0; si < l.slot_flag_n; si++) {
                l.slot_flag[si] = UINT32_MAX;
            }
        }
        if (fd->is_init || fd->is_fini || fd->is_drop_glue ||
            fd->is_retain_glue) {
            set_loc(&l, fd->name_offset);
            if (fd->is_drop_glue) {
                lower_drop_glue(&l, fd->local_types[0]);
            } else if (fd->is_retain_glue) {
                lower_retain_glue(&l, fd->local_types[0]);
            } else if (fd->is_init) {
                size_t oi;
                for (oi = 0; oi < prog->ninit_order; oi++) {
                    uint32_t gi = prog->init_order[oi];
                    const GlobalDecl *gd;
                    if ((size_t)gi >= prog->nglobals) {
                        lower_fail("invalid global init order during lowering");
                    }
                    gd = prog->globals[gi];
                    set_loc(&l, gd->init->span.offset);
                    lower_expr(&l, gd->init);
                    set_loc(&l, gd->name_offset);
                    (void)emit(&l, BC_GLOBAL_STORE, gd->index, 0);
                }
            } else {
                size_t oi = prog->ninit_order;
                while (oi > 0) {
                    const GlobalDecl *gd;
                    oi--;
                    gd = prog->globals[prog->init_order[oi]];
                    if (!gd->needs_fini) {
                        continue;
                    }
                    if (!lower_type_needs_cleanup(&l, gd->type_id)) {
                        lower_fail("missing global drop function during lowering");
                    }
                    set_loc(&l, gd->name_offset);
                    (void)emit(&l, BC_GLOBAL_LOAD, gd->index, 0);
                    lower_emit_cleanup_value(&l, gd->type_id);
                }
            }
            if (!fd->is_drop_glue && !fd->is_retain_glue) {
                (void)emit(&l, BC_RETURN_VOID, 0, 0);
            }
            free(l.slot_flag);
            l.slot_flag = NULL;
            l.slot_flag_n = 0;
            free(l.drops);
            l.drops = NULL;
            l.ndrops = 0;
            l.drops_cap = 0;
            bf->code = l.code.items;
            bf->code_len = l.code.len;
            continue;
        }
        drop_scope_push(&l);
        if (fd->is_drop) {
            cleanup_append(&l)->is_field_drop = true;
        }
        for (li = 0; li < (size_t)fd->nparams; li++) {
            uint32_t flag = UINT32_MAX;
            if (fd->param_drop_flags != NULL) {
                flag = fd->param_drop_flags[li];
            }
            if (flag != UINT32_MAX) {
                uint32_t dfn = lower_drop_fn_index(
                    &l, fd->params[li].type.resolved);
                if (dfn == UINT32_MAX) {
                    lower_fail("missing parameter drop function");
                }
                if ((size_t)li < l.slot_flag_n) {
                    l.slot_flag[li] = flag;
                }
                emit_push_bool(&l, true);
                (void)emit(&l, BC_STORE, flag, 0);
                drop_add(&l, (uint32_t)li, flag, dfn);
            } else if (!fd->is_drop &&
                       lower_has_copy_str(&l, fd->params[li].type.resolved)) {
                drop_add_uncond(&l, (uint32_t)li,
                                fd->params[li].type.resolved);
            }
        }
        set_loc(&l, fd->name_offset);
        if (fd->old_slots != NULL) {
            size_t oi;
            for (oi = 0; oi < fd->nparams; oi++) {
                if (fd->old_slots[oi] != UINT32_MAX) {
                    TypeId pt = fd->params[oi].type.resolved;
                    (void)emit(&l, BC_LOAD, (uint32_t)oi, 0);
                    if (lower_has_copy_str(&l, pt)) {
                        lower_emit_retain(&l, pt);
                        (void)emit(&l, BC_STORE, fd->old_slots[oi], 0);
                        drop_add_uncond(&l, fd->old_slots[oi], pt);
                    } else {
                        (void)emit(&l, BC_STORE, fd->old_slots[oi], 0);
                    }
                }
            }
        }
        emit_contract_clauses(&l, fd->clauses, fd->nclauses,
                              CONTRACT_REQUIRES);
        lower_block_items(&l, fd->body);
        if (bf->ret_type == TID_VOID) {
            emit_contract_clauses(&l, fd->clauses, fd->nclauses,
                                  CONTRACT_ENSURES);
        }
        drop_scope_pop(&l);
        {
            uint32_t body_end = (uint32_t)l.code.len;
            uint32_t tramp_len;
            if (bf->ret_type == TID_VOID) {
                (void)emit(&l, BC_RETURN_VOID, 0, 0);
            } else {
                (void)emit(&l, BC_TRAP_INTERNAL, 0, 0);
            }
            tramp_len = lower_finalize_gotos(&l);
            if (tramp_len > 0) {
                lower_reorder_trampolines(&l, body_end, tramp_len);
            }
        }
        free(l.slot_flag);
        l.slot_flag = NULL;
        l.slot_flag_n = 0;
        free(l.drops);
        l.drops = NULL;
        l.ndrops = 0;
        l.drops_cap = 0;
        free(l.labels);
        l.labels = NULL;
        l.nlabels = 0;
        l.labels_cap = 0;
        free(l.fixups);
        l.fixups = NULL;
        l.nfixups = 0;
        l.fixups_cap = 0;
        bf->code = l.code.items;
        bf->code_len = l.code.len;
        if (bf->code_len == 0) {
            bc_module_destroy(mod);
            free(mod);
            *err = "function lowered to empty code";
            return false;
        }
    }

    if (prog->init_fn != NULL) {
        mod->init_index = prog->init_fn->index;
    }
    if (prog->fini_fn != NULL) {
        mod->fini_index = prog->fini_fn->index;
    }
    *out = mod;
    return true;
}
